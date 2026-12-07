#include "editor/document/kernel/persistence.hpp"

#include "editor/assets/store/journal.hpp"
#include "editor/assets/store/wal_frame.hpp"
#include "kernel_internal.hpp"
#include "editor/base/mapped_file.hpp"
#include "editor/base/sha256.hpp"
#include "editor/base/tile_grid.hpp"
#include "editor/document/args/adjust_args.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/args/blend_if_args.hpp"
#include "editor/document/args/fill_layer_args.hpp"
#include "editor/document/args/filter_args.hpp"
#include "editor/document/args/shape_args.hpp"
#include "editor/document/args/style_args.hpp"
#include "editor/document/smart_filter.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/filter/palette.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <deque>
#include <limits>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <vector>
#include <sys/stat.h>

namespace editor {

using namespace kernel_internal;


namespace {

using TileMap = std::map<std::pair<int, int>, std::string>;

struct MaskReplay {
  std::uint8_t value = 255;
  bool enabled = true;
  TileMap tiles;
};

struct Replay {
  std::string name;
  int width = 0;
  int height = 0;
  std::uint64_t revision = 0;
  std::int64_t time_ms = 0;
  Json nodes = Json::array();
  std::map<std::string, TileMap> layers;
  std::map<std::string, MaskReplay> masks;
  bool selection = false;
  std::uint64_t selection_generation = 0;
  TileMap selection_tiles;
  Json channels = Json::array();
  Json paths = Json::array();
  Json comps = Json::array();
  Json annotations = Json::object();
  Json light = Json::object();
  Json palette = Json::array();
  Json duotone = Json::array();
  Json guides = Json::object();
  Json info = Json::object();
  Json psd_kept;
  int depth = 8;
  bool gray = false;
  std::string mode = "rgb";
  Json profile;
  std::size_t records = 0;
  std::uint64_t valid_bytes = 0;
  std::uint64_t bad_at = 0;
  bool corrupt = false;
  bool stopped = false;
  std::set<std::string> ids;
  std::string next;
  std::vector<std::string> packs;
  std::deque<ReceiptRecord> receipts;
  std::vector<PrecisionNote> precision;
  std::string recover_from;
  std::string recover_to;
};

struct PackEntry {
  const std::uint8_t *base = nullptr;
  std::size_t offset = 0;
  std::uint32_t size = 0;
  Sha256Digest digest{};
};

bool file_exists(const std::string &path) {
  struct stat st{};
  return ::stat(path.c_str(), &st) == 0;
}

void apply_tile(TileMap &map, const Json &t) {
  const std::pair<int, int> key{t.at("tx").get<int>(), t.at("ty").get<int>()};
  const Json &sha = t.at("sha256");
  if (sha.is_null()) {
    map.erase(key);
  } else {
    map[key] = sha.get<std::string>();
  }
}

void apply_tiles(TileMap &map, const Json &tiles) {
  for (const Json &t : tiles) {
    apply_tile(map, t);
  }
}

bool whole_number(const Json &j) { return j.is_number_unsigned() || (j.is_number_integer() && j.get<std::int64_t>() >= 0); }

bool fits_int(const Json &j) {
  if (j.is_number_unsigned()) {
    return j.get<std::uint64_t>() <= static_cast<std::uint64_t>(std::numeric_limits<int>::max());
  }
  if (j.is_number_integer()) {
    const std::int64_t v = j.get<std::int64_t>();
    return v >= std::numeric_limits<int>::min() && v <= std::numeric_limits<int>::max();
  }
  if (j.is_number_float()) {
    const double v = j.get<double>();
    return std::isfinite(v) && std::fabs(v) <= 2147483647.0;
  }
  return true;
}

bool field_fits(const Json &object, const char *key, bool (*check)(const Json &)) {
  return !object.is_object() || !object.contains(key) || check(object.at(key));
}

bool tiles_fit(const Json &tiles) {
  if (!tiles.is_array()) {
    return true;
  }
  for (const Json &t : tiles) {
    if (!field_fits(t, "tx", fits_int) || !field_fits(t, "ty", fits_int)) {
      return false;
    }
  }
  return true;
}

bool converted_numbers_fit(const Json &rec) {
  for (const char *holder : {"snapshot", "canvas"}) {
    if (rec.contains(holder) &&
        (!field_fits(rec.at(holder), "width", fits_int) || !field_fits(rec.at(holder), "height", fits_int) ||
         !field_fits(rec.at(holder), "bit_depth", fits_int))) {
      return false;
    }
  }
  if (!field_fits(rec, "bit_depth", fits_int) || (rec.contains("tiles") && !tiles_fit(rec.at("tiles")))) {
    return false;
  }
  if (rec.contains("masks") && rec.at("masks").is_array()) {
    for (const Json &m : rec.at("masks")) {
      if (!field_fits(m, "default", fits_int) || (m.is_object() && m.contains("tiles") && !tiles_fit(m.at("tiles")))) {
        return false;
      }
    }
  }
  if (rec.contains("selection") && rec.at("selection").is_object()) {
    const Json &sel = rec.at("selection");
    if (!field_fits(sel, "generation", whole_number) || (sel.contains("tiles") && !tiles_fit(sel.at("tiles")))) {
      return false;
    }
  }
  return !rec.contains("time_ms") || rec.at("time_ms").is_number_integer() || rec.at("time_ms").is_number_float();
}

void note_ids(Replay &r, const Json &rec) {
  for (const char *field : {"document_id", "from", "to"}) {
    if (rec.contains(field) && rec[field].is_string()) {
      r.ids.insert(rec[field].get<std::string>());
    }
  }
}

bool read_link(const Json &rec, std::string &next, std::vector<std::string> &packs) {
  const Json &seg = rec.at("segment");
  if (!seg.is_object() || !seg.contains("next") || !seg.at("next").is_string() ||
      !valid_segment_name(seg.at("next").get<std::string>())) {
    return false;
  }
  next = seg.at("next").get<std::string>();
  packs.clear();
  if (seg.contains("packs")) {
    if (!seg.at("packs").is_array()) {
      return false;
    }
    for (const Json &p : seg.at("packs")) {
      if (!p.is_string() || !valid_segment_name(p.get<std::string>())) {
        return false;
      }
      packs.push_back(p.get<std::string>());
    }
  }
  return true;
}

void replay_receipts(Replay &r, const Json &rec) {
  if (rec.contains("receipts") && rec["receipts"].is_array()) {
    r.receipts.clear();
    for (const Json &j : rec["receipts"]) {
      ReceiptRecord one;
      if (receipt_from_json(j, one)) {
        r.receipts.push_back(std::move(one));
      }
    }
  }
  if (rec.contains("request")) {
    ReceiptRecord one;
    if (receipt_from_json(rec["request"], one)) {
      one.revision = r.revision;
      one.time_ms = r.time_ms;
      one.transaction_id = rec.contains("transaction_id") && rec["transaction_id"].is_string()
                               ? rec["transaction_id"].get<std::string>()
                               : "";
      one.from = rec.contains("from") && rec["from"].is_string() ? rec["from"].get<std::string>() : "";
      r.receipts.push_back(std::move(one));
    }
  }
  while (r.receipts.size() > kReceiptWindow) {
    r.receipts.pop_front();
  }
}

void replay_into(Replay &r, const std::uint8_t *data, std::size_t size) {
  r.valid_bytes = 0;
  r.corrupt = false;
  r.stopped = false;
  std::size_t pos = 0;
  bool framed = false;
  const char *text = reinterpret_cast<const char *>(data);
  auto stop = [&] {
    r.next.clear();
    r.bad_at = pos;
    r.stopped = true;
    r.corrupt = wal_frame_follows(text, size, pos + 1);
  };
  while (pos < size) {
    const WalFrame frame = read_wal_frame(text, size, pos);
    if (frame.kind == WalFrameKind::Bad || (frame.kind == WalFrameKind::Legacy && framed)) {
      stop();
      break;
    }
    framed = framed || frame.kind == WalFrameKind::Framed;
    try {
      const Json rec = Json::parse(text + frame.json, text + frame.json + frame.size);
      if (!rec.is_object() || !rec.contains("revision") || !whole_number(rec.at("revision")) ||
          !converted_numbers_fit(rec)) {
        stop();
        break;
      }
      if (rec.contains("segment") && !read_link(rec, r.next, r.packs)) {
        stop();
        break;
      }
      if (rec.contains("snapshot")) {
        const Json &snap = rec.at("snapshot");
        r.name = snap.at("name").get<std::string>();
        r.width = snap.at("width").get<int>();
        r.height = snap.at("height").get<int>();
        r.nodes = snap.at("nodes");
        r.channels = snap.value("channels", Json::array());
        r.paths = snap.value("paths", Json::array());
        r.comps = snap.value("comps", Json::array());
        r.annotations = snap.value("annotations", Json::object());
        r.light = snap.value("global_light", Json::object());
        r.guides = snap.value("guides", Json::object());
        r.info = snap.value("info", Json::object());
        r.psd_kept = snap.value("psd_kept", Json());
        r.depth = snap.value("bit_depth", 8);
        r.mode = snap.value("color_mode", std::string("rgb"));
        r.gray = r.mode == "gray" || r.mode == "duotone" || r.mode == "bitmap";
        r.palette = snap.value("palette", Json::array());
        r.duotone = snap.contains("duotone") && snap["duotone"].is_object() ? snap["duotone"].value("inks", Json::array())
                                                                             : Json::array();
        r.profile = nullptr;
        r.layers.clear();
        r.masks.clear();
        r.selection = false;
        r.selection_tiles.clear();
      }
      if (rec.contains("profile")) {
        r.profile = rec.at("profile");
      }
      if (rec.contains("canvas")) {
        r.width = rec.at("canvas").at("width").get<int>();
        r.height = rec.at("canvas").at("height").get<int>();
      }
      if (rec.contains("tiles")) {
        for (const Json &t : rec.at("tiles")) {
          apply_tile(r.layers[t.at("layer_id").get<std::string>()], t);
        }
      }
      if (rec.contains("masks")) {
        for (const Json &m : rec.at("masks")) {
          const std::string id = m.at("layer_id").get<std::string>();
          if (m.contains("mask") && m.at("mask").is_null()) {
            r.masks.erase(id);
            continue;
          }
          MaskReplay &mask = r.masks[id];
          mask.value = static_cast<std::uint8_t>(m.at("default").get<int>());
          mask.enabled = m.at("enabled").get<bool>();
          apply_tiles(mask.tiles, m.at("tiles"));
        }
      }
      if (rec.contains("selection")) {
        const Json &sel = rec.at("selection");
        if (sel.is_null()) {
          r.selection = false;
          r.selection_tiles.clear();
        } else {
          r.selection = true;
          r.selection_generation = sel.at("generation").get<std::uint64_t>();
          apply_tiles(r.selection_tiles, sel.at("tiles"));
        }
      }
      if (rec.contains("nodes")) {
        r.nodes = rec.at("nodes");
      }
      if (rec.contains("channels")) {
        r.channels = rec.at("channels");
      }
      if (rec.contains("paths")) {
        r.paths = rec.at("paths");
      }
      if (rec.contains("comps")) {
        r.comps = rec.at("comps");
      }
      if (rec.contains("global_light")) {
        r.light = rec.at("global_light");
      }
      if (rec.contains("annotations")) {
        r.annotations = rec.at("annotations");
      }
      if (rec.contains("guides")) {
        r.guides = rec.at("guides");
      }
      if (rec.contains("info")) {
        r.info = rec.at("info");
      }
      if (rec.contains("bit_depth")) {
        r.depth = rec.at("bit_depth").get<int>();
      }
      if (rec.contains("color_mode")) {
        r.mode = rec.at("color_mode").get<std::string>();
        r.gray = r.mode == "gray" || r.mode == "duotone" || r.mode == "bitmap";
        r.palette = rec.value("palette", Json::array());
        r.duotone = rec.value("duotone", Json::array());
      }
      std::map<std::string, TileMap> kept;
      std::map<std::string, MaskReplay> kept_masks;
      for (const Json &node : r.nodes) {
        const std::string id = node.at("id").get<std::string>();
        if (auto it = r.layers.find(id); it != r.layers.end()) {
          kept[id] = std::move(it->second);
        }
        if (node.contains("smart")) {
          if (auto it = r.layers.find(smart_source_key(id)); it != r.layers.end()) {
            kept[smart_source_key(id)] = std::move(it->second);
          }
        }
        if (node.contains("fill_layer")) {
          if (auto it = r.layers.find(fill_pattern_key(id)); it != r.layers.end()) {
            kept[fill_pattern_key(id)] = std::move(it->second);
          }
        }
        if (auto it = r.layers.find(outside_key(id)); it != r.layers.end() && node.contains("outside")) {
          kept[outside_key(id)] = std::move(it->second);
        }
        for (const std::string &key : {low_key(id), low_outside_key(id)}) {
          if (auto it = r.layers.find(key); it != r.layers.end() && r.depth == 16) {
            kept[key] = std::move(it->second);
          }
        }
        for (const std::string &key : {style_pattern_key(id), stroke_pattern_key(id), bevel_texture_key(id)}) {
          if (auto it = r.layers.find(key); it != r.layers.end() && node.contains("style")) {
            kept[key] = std::move(it->second);
          }
        }
        if (auto it = r.masks.find(filter_mask_key(id));
            it != r.masks.end() && node.contains("smart") && node.at("smart").contains("mask")) {
          kept_masks[filter_mask_key(id)] = std::move(it->second);
        }
        if (auto it = r.masks.find(id); it != r.masks.end() && node.contains("mask")) {
          kept_masks[id] = std::move(it->second);
        }
        if (auto it = r.masks.find(mask_outside_key(id));
            it != r.masks.end() && node.contains("mask") && node.at("mask").contains("outside")) {
          kept_masks[mask_outside_key(id)] = std::move(it->second);
        }
      }
      for (const Json &ch : r.channels) {
        const std::string key = channel_key(ch.at("id").get<std::string>());
        if (auto it = r.masks.find(key); it != r.masks.end()) {
          kept_masks[key] = std::move(it->second);
        }
      }
      r.layers = std::move(kept);
      r.masks = std::move(kept_masks);
      r.revision = rec.at("revision").get<std::uint64_t>();
      r.time_ms = rec.value("time_ms", std::int64_t{0});
      note_ids(r, rec);
      replay_receipts(r, rec);
      const std::string kind = rec.value("kind", "");
      if (rec.contains("snapshot") || kind == "commit" || kind == "undo" || kind == "redo") {
        r.precision = precision_from_json(rec.value("precision_state", Json::array()));
      }
      if (kind == "recover") {
        r.recover_from = rec.value("from", "");
        r.recover_to = rec.value("to", "");
      } else if (kind != "segment") {
        r.recover_from.clear();
        r.recover_to.clear();
        ++r.records;
      }
    } catch (const Json::exception &) {
      stop();
      break;
    }
    pos = frame.next;
    r.valid_bytes = pos;
    if (!r.next.empty()) {
      break;
    }
  }
}

struct Chain {
  Replay r;
  std::vector<std::string> segments;
  std::vector<std::string> packs;
  std::string last;
  std::uint64_t last_size = 0;
  std::uint64_t bytes = 0;
  std::string missing;
  bool corrupt = false;
  std::string corrupt_file;
  std::string placed;
  std::size_t linked_segments = 0;
  std::vector<std::string> unplaced;
};

bool split_segment(const std::string &name, std::string &prefix, std::uint64_t &revision) {
  const std::size_t last = name.rfind('-');
  if (last == std::string::npos || last == 0) {
    return false;
  }
  const std::size_t middle = name.rfind('-', last - 1);
  if (middle == std::string::npos || middle == 0 || middle + 1 == last) {
    return false;
  }
  std::uint64_t value = 0;
  for (std::size_t i = middle + 1; i < last; ++i) {
    if (name[i] < '0' || name[i] > '9' || value > (UINT64_MAX - 9) / 10) {
      return false;
    }
    value = value * 10 + static_cast<std::uint64_t>(name[i] - '0');
  }
  prefix = name.substr(0, middle);
  revision = value;
  return true;
}

bool first_record_revision(const std::string &path, std::uint64_t &revision) {
  MappedFile file(path);
  const char *text = reinterpret_cast<const char *>(file.data());
  const WalFrame frame = read_wal_frame(text, file.size(), 0);
  if (frame.kind != WalFrameKind::Framed) {
    return false;
  }
  const Json rec = Json::parse(text + frame.json, text + frame.json + frame.size, nullptr, false);
  if (!rec.is_object() || !rec.contains("revision") || !whole_number(rec["revision"])) {
    return false;
  }
  revision = rec["revision"].get<std::uint64_t>();
  return true;
}

void place_successor(const Journal &journal, Chain &c, const std::set<std::string> &seen, const std::string &file) {
  if (!c.r.stopped || c.r.corrupt || !c.r.next.empty()) {
    return;
  }
  std::vector<std::string> candidates;
  std::vector<std::uint64_t> firsts;
  for (const std::string &s : journal.segments()) {
    std::string prefix;
    std::uint64_t revision = 0;
    std::uint64_t first = 0;
    if (seen.count(s) != 0 || !split_segment(s, prefix, revision) || c.r.ids.count(prefix) == 0 ||
        (c.r.records > 0 && revision < c.r.revision) || !file_exists(journal.segment_path(s)) ||
        !first_record_revision(journal.segment_path(s), first)) {
      continue;
    }
    candidates.push_back(s);
    firsts.push_back(first);
  }
  if (candidates.empty()) {
    return;
  }
  std::vector<std::size_t> immediate;
  for (std::size_t i = 0; i < candidates.size(); ++i) {
    std::string prefix;
    std::uint64_t revision = 0;
    if (c.r.records > 0 && split_segment(candidates[i], prefix, revision) && revision == c.r.revision) {
      immediate.push_back(i);
    }
  }
  if (immediate.size() == 1 && firsts[immediate[0]] == c.r.revision + 1) {
    c.r.next = candidates[immediate[0]];
    if (c.placed.empty()) {
      c.placed = c.r.next;
      c.linked_segments = c.segments.size();
    }
    return;
  }
  c.corrupt = true;
  c.corrupt_file = file;
  c.unplaced = std::move(candidates);
}

Chain read_chain(const Journal &journal, const std::string &id) {
  Chain c;
  c.r.ids.insert(id);
  {
    MappedFile wal(journal.path_for(id));
    replay_into(c.r, wal.data(), wal.size());
    c.last_size = wal.size();
    c.bytes = wal.size();
  }
  if (c.r.corrupt) {
    c.corrupt = true;
    c.corrupt_file = id + ".wal";
  }
  std::set<std::string> seen;
  place_successor(journal, c, seen, id + ".wal");
  while (!c.r.next.empty()) {
    const std::string next = c.r.next;
    c.r.next.clear();
    c.packs.insert(c.packs.end(), c.r.packs.begin(), c.r.packs.end());
    c.r.packs.clear();
    if (!seen.insert(next).second || !file_exists(journal.segment_path(next))) {
      c.missing = next;
      break;
    }
    MappedFile seg(journal.segment_path(next));
    replay_into(c.r, seg.data(), seg.size());
    c.segments.push_back(next);
    c.last = next;
    c.last_size = seg.size();
    c.bytes += seg.size();
    if (c.r.corrupt) {
      c.corrupt = true;
      c.corrupt_file = next + ".seg";
    }
    place_successor(journal, c, seen, next + ".seg");
  }
  return c;
}

std::vector<std::string> chain_files(const Journal &journal, const Chain &c) {
  std::vector<std::string> out;
  for (const std::vector<std::string> *list : {&c.segments, &c.packs}) {
    for (const std::string &s : *list) {
      if (std::find(out.begin(), out.end(), s) == out.end() &&
          (file_exists(journal.segment_path(s)) || file_exists(journal.segment_pack_path(s)))) {
        out.push_back(s);
      }
    }
  }
  return out;
}

std::vector<std::string> removable_files(const Journal &journal, const Chain &c) {
  if (c.placed.empty()) {
    return chain_files(journal, c);
  }
  const std::set<std::string> inferred(c.segments.begin() + static_cast<std::ptrdiff_t>(c.linked_segments), c.segments.end());
  std::vector<std::string> out;
  for (const std::string &s : chain_files(journal, c)) {
    if (inferred.count(s) == 0) {
      out.push_back(s);
    }
  }
  return out;
}

std::map<std::string, PackEntry> index_pack(const std::uint8_t *data, std::size_t size, std::uint64_t &valid,
                                            ThreadPool &pool) {
  std::vector<PackEntry> entries;
  std::size_t pos = 0;
  while (pos + kPackHeader <= size && has_pack_magic(data + pos)) {
    const PackHeader header = decode_pack_header(data + pos);
    PackEntry e;
    e.base = data;
    e.digest = header.digest;
    e.size = header.size;
    e.offset = pos + kPackHeader;
    if (e.offset + e.size > size) {
      break;
    }
    entries.push_back(e);
    pos = e.offset + e.size;
  }
  std::vector<char> good(entries.size(), 0);
  pool.parallel_for(entries.size(), [&](std::size_t i) {
    good[i] = sha256(data + entries[i].offset, entries[i].size) == entries[i].digest ? 1 : 0;
  });
  std::map<std::string, PackEntry> index;
  valid = 0;
  for (std::size_t i = 0; i < entries.size() && good[i]; ++i) {
    index.emplace(to_hex(entries[i].digest), entries[i]);
    valid = entries[i].offset + entries[i].size;
  }
  return index;
}

std::uint64_t numeric_id(const std::string &id, char prefix) {
  if (id.size() < 2 || id[0] != prefix) {
    return 0;
  }
  std::uint64_t n = 0;
  for (std::size_t i = 1; i < id.size(); ++i) {
    if (id[i] < '0' || id[i] > '9') {
      return 0;
    }
    n = n * 10 + static_cast<std::uint64_t>(id[i] - '0');
  }
  return n;
}

struct Restored {
  DocState state;
  std::string name;
  std::uint64_t revision = 0;
  std::size_t records = 0;
  std::uint64_t valid_bytes = 0;
  std::uint64_t discarded = 0;
  std::uint64_t pack_valid = 0;
  std::uint64_t clock = 0;
  std::size_t restored = 0;
  std::vector<std::string> packed;
  std::string last;
  std::vector<std::string> packs;
  std::vector<std::pair<std::string, std::string>> where;
  std::vector<PrecisionNote> precision;
};

struct JournalRestore {
  JournalRestore(const Replay &replayed, const std::map<std::string, PackEntry> &pack_index)
      : r(replayed), index(pack_index) {}

  const PackEntry *fetch(const std::string &sha, std::size_t want) {
    auto it = index.find(sha);
    if (it == index.end() || it->second.size != want) {
      ++missing;
      return nullptr;
    }
    ++restored;
    return &it->second;
  }

  KeptBytes load_kept(const std::string &sha, std::size_t size) {
    const PackEntry *e = fetch(sha, size);
    if (!e) {
      return nullptr;
    }
    return std::make_shared<const std::vector<std::uint8_t>>(e->base + e->offset, e->base + e->offset + e->size);
  }

  DocState document_state() {
    DocState state;
    state.width = r.width;
    state.height = r.height;
    state.profile = profile_from_record(r.profile);
    state.comps = r.comps;
    state.annotations = r.annotations;
    state.light_angle = r.light.value("angle", 120.0);
    state.light_altitude = r.light.value("altitude", 30.0);
    state.guides = parse_guides(r.guides);
    state.info = r.info.is_object() ? r.info : Json::object();
    state.psd_kept = parse_doc_kept(r.psd_kept, kept);
    state.depth = r.depth == 16 ? 16 : 8;
    state.gray = r.gray;
    state.bitmap = r.mode == "bitmap";
    for (const Json &p : r.palette) {
      if (p.is_array() && p.size() == 3) {
        state.palette.push_back({p[0].get<std::uint8_t>(), p[1].get<std::uint8_t>(), p[2].get<std::uint8_t>()});
      }
    }
    if (r.duotone.is_array() && !r.duotone.empty()) {
      state.duotone = parse_duotone_inks(r.duotone, "duotone");
      state.duotone_map = duotone_map(state.duotone);
    }
    if (!state.palette.empty()) {
      ThreadPool pool(2);
      state.palette_lut = palette_lut(state.palette, pool);
    }
    return state;
  }

  void load_tiles(const std::string &key, Raster &raster) {
    if (auto it = r.layers.find(key); it != r.layers.end()) {
      for (const auto &kv : it->second) {
        const auto [tx, ty] = kv.first;
        if (tx < 0 || ty < 0 || tx >= raster.tiles_x() || ty >= raster.tiles_y()) {
          continue;
        }
        const PackEntry *e = fetch(kv.second, kTileBytes);
        if (!e) {
          continue;
        }
        TilePtr tile = make_zero_tile();
        std::memcpy(tile->px, e->base + e->offset, kTileBytes);
        tile->digest = e->digest;
        tile->digest_valid = true;
        if (!update_tile_bounds(*tile)) {
          raster.set_tile(tx, ty, std::move(tile));
        }
      }
    }
  }

  void load_mask_tiles(const TileMap &tiles, Mask &grid, std::uint8_t value) {
    for (const auto &kv : tiles) {
      const auto [tx, ty] = kv.first;
      if (tx < 0 || ty < 0 || tx >= grid.tiles_x() || ty >= grid.tiles_y()) {
        continue;
      }
      const PackEntry *e = fetch(kv.second, kMaskTilePixels);
      if (!e) {
        continue;
      }
      auto tile = std::make_shared<MaskTile>();
      std::memcpy(tile->px, e->base + e->offset, kMaskTilePixels);
      tile->digest = e->digest;
      tile->digest_valid = true;
      grid.set_tile(tx, ty, finish_mask_tile(std::move(tile), local_of(grid.tile_rect(tx, ty), tx, ty), value));
    }
  }

  void load_mask(const std::string &key, Mask &grid, std::uint8_t value) {
    if (auto it = r.masks.find(key); it != r.masks.end()) {
      load_mask_tiles(it->second.tiles, grid, value);
    }
  }

  static IRect load_frame(const Json &f) {
    return IRect{f.value("x", 0), f.value("y", 0), f.value("w", 0), f.value("h", 0)};
  }

  void read_layer_fields(Layer &layer, const Json &node) {
    layer.id = node.at("id").get<std::string>();
    layer.name = node.at("name").get<std::string>();
    layer.visible = node.at("visible").get<bool>();
    layer.opacity = node.at("opacity").get<double>();
    layer.generation = node.value("generation", std::uint64_t{0});
    clock = std::max(clock, layer.generation);
    layer.content = node.value("content", layer.generation);
    layer.group = node.value("kind", std::string()) == "group";
    layer.parent =
        node.contains("parent_id") && node.at("parent_id").is_string() ? node.at("parent_id").get<std::string>() : "";
    const std::string blend = node.at("blend_mode").get<std::string>();
    layer.pass_through = blend == "pass-through";
    layer.clipped = node.value("clipped", false);
    layer.link = node.value("link", std::string());
    layer.fx_hidden = node.value("effects_hidden", false);
    parse_layer_color(node.value("color_label", std::string("none")), layer.color_label);
    BlendMode mode = BlendMode::Normal;
    parse_blend_mode(blend, mode);
    layer.blend = mode;
    if (node.contains("adjustment")) {
      layer.adjust = parse_adjust(node.at("adjustment"));
    }
    if (node.contains("artboard")) {
      layer.artboard = parse_artboard(node.at("artboard"), Artboard{});
    }
    if (node.contains("psd_kept")) {
      layer.psd_kept = parse_layer_kept(node.at("psd_kept"), kept);
    }
    layer.fill = node.value("fill", 1.0);
    if (node.contains("blend_if")) {
      layer.blend_if = parse_blend_if(node.at("blend_if"));
    }
    if (node.contains("locks") && node.at("locks").is_object()) {
      const Json &locks = node.at("locks");
      layer.locks = static_cast<std::uint8_t>((locks.value("transparent", false) ? kLockTransparent : 0) |
                                              (locks.value("pixels", false) ? kLockPixels : 0) |
                                              (locks.value("position", false) ? kLockPosition : 0) |
                                              (locks.value("all", false) ? kLockAll : 0));
    }
    if (node.contains("shape") && node.at("shape").is_object()) {
      layer.shape = parse_shape(node.at("shape"));
    }
    if (node.contains("vector_mask") && node.at("vector_mask").is_object()) {
      layer.vmask = parse_vector_mask(node.at("vector_mask"));
      layer.vmask->in_pixels = node.at("vector_mask").value("in_pixels", false);
    }
  }

  void restore_fill_layer(Layer &layer, const Json &node) {
    if (node.contains("fill_layer") && node.at("fill_layer").is_object()) {
      layer.fill_layer = parse_fill_layer(node.at("fill_layer"));
      if (layer.fill_layer->kind == FillLayerKind::Pattern) {
        auto pattern = std::make_shared<Raster>(layer.fill_layer->pattern_w, layer.fill_layer->pattern_h);
        load_tiles(fill_pattern_key(layer.id), *pattern);
        layer.fill_layer->pattern = std::move(pattern);
      }
    }
  }

  void restore_outside(Layer &layer, const Json &node) {
    if (node.contains("outside") && node.at("outside").is_object()) {
      const Json &f = node.at("outside");
      auto outside = std::make_shared<Overflow>();
      outside->frame = load_frame(f);
      if (outside->frame.w > 0 && outside->frame.h > 0) {
        outside->pixels = Raster(outside->frame.w, outside->frame.h);
        load_tiles(outside_key(layer.id), outside->pixels);
        if (!outside->pixels.bounds().empty()) {
          layer.outside = std::move(outside);
        }
      }
    }
  }

  void restore_style(Layer &layer, const Json &node) {
    if (node.contains("style") && !node.at("style").is_null()) {
      layer.style = parse_style(node.at("style"));
      PatternOverlay &po = layer.style->pattern_overlay;
      if (po.w > 0 && po.h > 0 && r.layers.count(style_pattern_key(layer.id))) {
        auto pattern = std::make_shared<Raster>(po.w, po.h);
        load_tiles(style_pattern_key(layer.id), *pattern);
        po.pattern = std::move(pattern);
      }
      PatternOverlay &sp = layer.style->stroke.pattern;
      if (sp.w > 0 && sp.h > 0 && r.layers.count(stroke_pattern_key(layer.id))) {
        auto pattern = std::make_shared<Raster>(sp.w, sp.h);
        load_tiles(stroke_pattern_key(layer.id), *pattern);
        sp.pattern = std::move(pattern);
      }
      PatternOverlay &bt = layer.style->bevel.texture;
      if (bt.w > 0 && bt.h > 0 && r.layers.count(bevel_texture_key(layer.id))) {
        auto pattern = std::make_shared<Raster>(bt.w, bt.h);
        load_tiles(bevel_texture_key(layer.id), *pattern);
        bt.pattern = std::move(pattern);
      }
      layer.style_version = 1;
    }
  }

  void restore_pixels(Layer &layer) {
    layer.raster = Raster(r.width, r.height);
    load_tiles(layer.id, layer.raster);
    if (r.depth == 16) {
      layer.low = Raster(r.width, r.height);
      load_tiles(low_key(layer.id), layer.low);
      for (int ty = 0; ty < layer.low.tiles_y(); ++ty) {
        for (int tx = 0; tx < layer.low.tiles_x(); ++tx) {
          if (!layer.low.tile(tx, ty)) {
            layer.low.set_tile(tx, ty, layer.raster.tile_ptr(tx, ty));
          }
        }
      }
    }
    if (r.depth == 16 && layer.outside) {
      auto low = std::make_shared<Overflow>();
      low->frame = layer.outside->frame;
      low->pixels = Raster(low->frame.w, low->frame.h);
      load_tiles(low_outside_key(layer.id), low->pixels);
      for (int ty = 0; ty < low->pixels.tiles_y(); ++ty) {
        for (int tx = 0; tx < low->pixels.tiles_x(); ++tx) {
          if (!low->pixels.tile(tx, ty)) {
            low->pixels.set_tile(tx, ty, layer.outside->pixels.tile_ptr(tx, ty));
          }
        }
      }
      layer.low_outside = std::move(low);
    }
  }

  void restore_smart(Layer &layer, const Json &node) {
    if (node.contains("smart") && node.at("smart").is_object()) {
      const Json &sm = node.at("smart");
      auto smart = std::make_shared<SmartObject>();
      smart->source = Raster(sm.at("w").get<int>(), sm.at("h").get<int>());
      load_tiles(smart_source_key(layer.id), smart->source);
      const Json &m = sm.at("matrix");
      for (std::size_t k = 0; k < 9 && k < m.size(); ++k) {
        smart->matrix.m[k] = m[k].get<double>();
      }
      if (sm.contains("filters") && sm.at("filters").is_array()) {
        for (const Json &f : sm.at("filters")) {
          Json args = f.value("args", Json::object());
          const bool enabled = f.value("enabled", true);
          auto params = Parsed<FilterParams>::from([&] { return parse_filter_params(args); });
          SmartFilter filter = make_smart_filter(std::move(params), std::move(args), enabled);
          parse_blend_mode(f.value("blend", std::string("normal")), filter.blend);
          filter.opacity = std::clamp(f.value("opacity", 1.0), 0.0, 1.0);
          smart->filters.push_back(std::move(filter));
        }
      }
      if (sm.contains("file") && sm.at("file").is_object()) {
        const Json &f = sm.at("file");
        const std::string sha = f.value("sha256", std::string());
        if (f.value("linked", false)) {
          auto file = std::make_shared<SmartFile>();
          file->id = f.value("id", std::string());
          file->name = f.value("name", std::string());
          file->type = f.value("type", std::string());
          smart->file = std::move(file);
        } else if (KeptBytes bytes = load_kept(sha, f.value("size", std::size_t{0})); bytes && to_hex(sha256(bytes->data(), bytes->size())) == sha) {
          auto file = std::make_shared<SmartFile>();
          file->id = f.value("id", std::string());
          file->name = f.value("name", std::string());
          file->type = f.value("type", std::string());
          file->digest = sha256(bytes->data(), bytes->size());
          file->data = std::move(bytes);
          smart->file = std::move(file);
        }
      }
      if (sm.contains("mask") && sm.at("mask").is_object()) {
        const Json &meta = sm.at("mask");
        LayerMask mask;
        mask.value = static_cast<std::uint8_t>(meta.value("default", 255));
        mask.enabled = meta.value("enabled", true);
        mask.linked = meta.value("linked", false);
        mask.generation = meta.value("generation", std::uint64_t{0});
        clock = std::max(clock, mask.generation);
        Mask grid(r.width, r.height);
        load_mask(filter_mask_key(layer.id), grid, mask.value);
        mask.grid = std::make_shared<const Mask>(std::move(grid));
        smart->mask = std::move(mask);
      }
      layer.smart = std::move(smart);
      layer.smart_version = sm.value("version", std::uint64_t{1});
    }
  }

  void restore_mask(Layer &layer, const Json &node) {
    if (node.contains("mask")) {
      const Json &meta = node.at("mask");
      LayerMask mask;
      mask.value = static_cast<std::uint8_t>(meta.at("default").get<int>());
      mask.enabled = meta.at("enabled").get<bool>();
      mask.linked = meta.value("linked", true);
      mask.generation = meta.value("generation", std::uint64_t{0});
      mask.density = meta.value("density", 1.0);
      mask.feather = meta.value("feather", 0.0);
      clock = std::max(clock, mask.generation);
      Mask grid(r.width, r.height);
      load_mask(layer.id, grid, mask.value);
      if (meta.contains("outside") && meta.at("outside").is_object()) {
        auto outside = std::make_shared<OffCanvas<Mask>>();
        outside->frame = load_frame(meta.at("outside"));
        if (outside->frame.w > 0 && outside->frame.h > 0) {
          outside->pixels = Mask(outside->frame.w, outside->frame.h);
          load_mask(mask_outside_key(layer.id), outside->pixels, mask.value);
          mask.outside = std::move(outside);
        }
      }
      mask.grid = std::make_shared<const Mask>(std::move(grid));
      layer.mask = std::move(mask);
    }
  }

  Layer restore_layer(const Json &node) {
    Layer layer;
    read_layer_fields(layer, node);
    restore_fill_layer(layer, node);
    restore_outside(layer, node);
    restore_style(layer, node);
    if (node.contains("text")) {
      layer.text = node.at("text");
    }
    restore_pixels(layer);
    restore_smart(layer, node);
    restore_mask(layer, node);
    return layer;
  }

  void restore_paths(DocState &state) {
    for (const Json &meta : r.paths) {
      if (meta.contains("vector_mask")) {
        continue;
      }
      PathItem path;
      path.id = meta.at("id").get<std::string>();
      path.name = meta.at("name").get<std::string>();
      path.subpaths = parse_subpaths(meta.at("subpaths"));
      state.paths.push_back(std::move(path));
    }
  }

  void restore_channels(DocState &state) {
    for (const Json &meta : r.channels) {
      AlphaChannel ch;
      ch.id = meta.at("id").get<std::string>();
      ch.name = meta.at("name").get<std::string>();
      ch.mask.value = static_cast<std::uint8_t>(meta.at("default").get<int>());
      ch.mask.generation = meta.value("generation", std::uint64_t{0});
      if (meta.contains("color") && meta["color"].is_array() && meta["color"].size() == 3) {
        for (std::size_t k = 0; k < 3; ++k) {
          ch.color[k] = static_cast<std::uint8_t>(std::clamp(meta["color"][k].get<int>(), 0, 255));
        }
      }
      ch.opacity = std::clamp(meta.value("opacity", 0.5), 0.0, 1.0);
      ch.selected_areas = meta.value("selected_areas", false);
      clock = std::max(clock, ch.mask.generation);
      Mask grid(r.width, r.height);
      load_mask(channel_key(ch.id), grid, ch.mask.value);
      ch.mask.grid = std::make_shared<const Mask>(std::move(grid));
      state.channels.push_back(std::move(ch));
    }
  }

  void restore_selection(DocState &state) {
    if (r.selection) {
      Mask grid(r.width, r.height);
      load_mask_tiles(r.selection_tiles, grid, 0);
      state.selection = std::make_shared<const Mask>(std::move(grid));
      state.selection_generation = r.selection_generation;
      clock = std::max(clock, r.selection_generation);
    }
  }

  const Replay &r;
  const std::map<std::string, PackEntry> &index;
  std::size_t missing = 0;
  std::size_t restored = 0;
  std::uint64_t clock = 0;
  const KeptLoader kept = [this](const std::string &sha, std::size_t size) { return load_kept(sha, size); };
};

Restored restore_journal(const std::string &old_id, const Journal &journal, ThreadPool &pool, bool truncate_corrupt) {
  const Chain c = read_chain(journal, old_id);
  if (c.corrupt && !truncate_corrupt) {
    std::string later = "later records are intact";
    if (!c.unplaced.empty()) {
      later = "segment";
      for (const std::string &s : c.unplaced) {
        later += " " + s;
      }
      later += " may continue it";
    }
    throw JournalCorrupt("journal " + old_id + " is damaged at byte " + std::to_string(c.r.bad_at) + " of " +
                             c.corrupt_file + ": that record fails its length or checksum while " + later +
                             ", so every file was left as it is. The last intact revision is " +
                             std::to_string(c.r.revision) +
                             "; recover with truncate_corrupt to keep the edits up to it (the cut bytes are kept in a "
                             ".cut file)",
                         c.corrupt_file, c.r.bad_at, c.r.revision);
  }
  if (!c.placed.empty()) {
    std::fprintf(stderr, "[editor-worker] journal %s: followed segment %s past a damaged final record\n", old_id.c_str(),
                 c.placed.c_str());
  }
  if (!c.missing.empty()) {
    fail(StatusCode::Interrupted, "journal " + old_id + " continues in segment " + c.missing +
                                      ", which is missing or repeats, so its later edits cannot be recovered");
  }
  const Replay &r = c.r;
  if (r.records == 0 || r.width <= 0 || r.height <= 0) {
    fail(StatusCode::Interrupted, "journal " + old_id + " has no complete record");
  }
  if (r.width > kMaxCanvas || r.height > kMaxCanvas) {
    fail(StatusCode::Interrupted, "journal " + old_id + " records a canvas larger than the editor supports");
  }
  const std::vector<std::string> segments = chain_files(journal, c);
  std::vector<std::string> stems{""};
  stems.insert(stems.end(), segments.begin(), segments.end());
  std::vector<MappedFile> packs;
  std::map<std::string, PackEntry> index;
  std::vector<std::pair<std::string, std::string>> where;
  std::uint64_t pack_valid = 0;
  for (const std::string &stem : stems) {
    const std::string path = journal.pack_file(old_id, stem);
    if (!file_exists(path)) {
      continue;
    }
    packs.emplace_back(path);
    std::uint64_t valid = 0;
    std::map<std::string, PackEntry> part = index_pack(packs.back().data(), packs.back().size(), valid, pool);
    for (const auto &kv : part) {
      if (index.insert(kv).second) {
        where.emplace_back(kv.first, stem);
      }
    }
    if (stem == c.last) {
      pack_valid = valid;
    }
  }
  JournalRestore jr(r, index);
  DocState state = jr.document_state();
  for (const Json &node : r.nodes) {
    state.layers.push_back(jr.restore_layer(node));
  }
  jr.restore_paths(state);
  jr.restore_channels(state);
  jr.restore_selection(state);
  if (jr.missing > 0) {
    fail(StatusCode::Interrupted, "journal " + old_id + " cannot be recovered: " + std::to_string(jr.missing) +
                                      " tiles are missing from its tile pack");
  }
  refresh_effects(state, pool);
  Restored out;
  out.state = std::move(state);
  out.name = r.name;
  out.revision = r.revision;
  out.records = r.records;
  out.valid_bytes = r.valid_bytes;
  out.discarded = c.last_size - r.valid_bytes;
  out.pack_valid = pack_valid;
  out.last = c.last;
  out.where = std::move(where);
  for (const std::string &s : segments) {
    if (s != c.last) {
      out.packs.push_back(s);
    }
  }
  out.clock = jr.clock;
  out.restored = jr.restored;
  out.precision = r.precision;
  out.packed.reserve(index.size());
  for (const auto &kv : index) {
    out.packed.push_back(kv.first);
  }
  return out;
}

}

namespace {

std::uint64_t leading_id(const std::string &name) {
  if (name.size() < 2 || name[0] != 'D' || name[1] < '0' || name[1] > '9') {
    return 0;
  }
  std::uint64_t n = 0;
  for (std::size_t i = 1; i < name.size() && name[i] >= '0' && name[i] <= '9'; ++i) {
    if (n > (UINT64_MAX - 9) / 10) {
      return 0;
    }
    n = n * 10 + static_cast<std::uint64_t>(name[i] - '0');
  }
  return n;
}

std::string journal_fingerprint(const Journal &journal, const std::string &id) {
  MappedFile wal(journal.path_for(id));
  return to_hex(sha256(wal.data(), wal.size()));
}

std::size_t next_frame(const char *text, std::size_t size, std::size_t from) {
  for (std::size_t at = from; at < size; ++at) {
    const void *hit = std::memchr(text + at, 'R', size - at);
    if (!hit) {
      return size;
    }
    at = static_cast<std::size_t>(static_cast<const char *>(hit) - text);
    if (read_wal_frame(text, size, at).kind == WalFrameKind::Framed) {
      return at;
    }
  }
  return size;
}

}

void Persistence::report_kept(const std::set<std::string> &referenced, bool complete) {
  for (const KeptFile &f : journal_.temporaries()) {
    health_.kept.push_back(f);
  }
  const std::vector<std::string> ids = journal_.list();
  const std::set<std::string> wals(ids.begin(), ids.end());
  for (const std::string &name : journal_.names()) {
    if (name.find(".cut-") != std::string::npos) {
      health_.kept.push_back(KeptFile{name, journal_.file_bytes(name)});
      continue;
    }
    for (const char *suffix : {".segpack", ".seg", ".pack"}) {
      const std::size_t n = std::strlen(suffix);
      if (name.size() > n && name.compare(name.size() - n, n, suffix) == 0) {
        const std::string stem = name.substr(0, name.size() - n);
        const bool segment = std::strcmp(suffix, ".pack") != 0;
        if ((segment && referenced.count(stem) == 0) || (!segment && wals.count(stem) == 0)) {
          health_.kept.push_back(KeptFile{name, journal_.file_bytes(name)});
        }
        break;
      }
    }
  }
  if (health_.kept.empty()) {
    return;
  }
  std::uint64_t bytes = 0;
  for (const KeptFile &f : health_.kept) {
    bytes += f.bytes;
  }
  std::fprintf(stderr,
               "[editor-worker] kept %zu journal file(s) (%llu bytes) that no journal refers to or that an interrupted "
               "compaction left%s\n",
               health_.kept.size(), static_cast<unsigned long long>(bytes),
               complete ? "" : "; some journals are damaged, so they may still belong to one");
}

std::string Persistence::roll_forward(const std::string &id, const std::string &from, const std::string &to) {
  if (from.empty() || to.empty() || from == to || !valid_segment_name(to) || !valid_segment_name(from)) {
    return id;
  }
  if (from == id && !file_exists(journal_.path_for(to))) {
    if (file_exists(journal_.pack_path(to))) {
      std::fprintf(stderr,
                   "[editor-worker] did not finish the recovery of journal %s as %s: a tile pack named %s is already "
                   "there; both are kept\n",
                   from.c_str(), to.c_str(), to.c_str());
      return id;
    }
    journal_.rename(from, to);
    std::fprintf(stderr, "[editor-worker] finished the recovery of journal %s as %s\n", from.c_str(), to.c_str());
    return to;
  }
  if (to == id && file_exists(journal_.pack_path(from)) && file_exists(journal_.pack_path(to))) {
    std::fprintf(stderr,
                 "[editor-worker] the tile pack of %s is still named %s, but a pack named %s is already there; both are "
                 "kept\n",
                 to.c_str(), from.c_str(), to.c_str());
  } else if (to == id && file_exists(journal_.pack_path(from))) {
    if (journal_.rename_pack(from, to)) {
      std::fprintf(stderr, "[editor-worker] finished renaming the tile pack of %s to %s\n", from.c_str(), to.c_str());
    } else {
      std::fprintf(stderr, "[editor-worker] the tile pack of %s could not be renamed to %s\n", from.c_str(), to.c_str());
    }
  }
  return id;
}

void Persistence::load_receipts() {
  health_ = JournalHealth{};
  std::set<std::string> referenced;
  bool complete = true;
  for (const std::string &id : journal_.list()) {
    try {
      const Chain c = read_chain(journal_, id);
      for (const std::string &s : chain_files(journal_, c)) {
        referenced.insert(s);
      }
      complete = complete && !c.corrupt;
      const std::string now = roll_forward(id, c.r.recover_from, c.r.recover_to);
      for (const ReceiptRecord &r : c.r.receipts) {
        receipts_.add(now, r);
      }
      if (!c.r.recover_from.empty() && c.r.recover_to == now) {
        receipts_.rename(c.r.recover_from, now);
      }
    } catch (const std::exception &e) {
      complete = false;
      std::fprintf(stderr, "[editor-worker] receipts of journal %s not indexed: %s\n", id.c_str(), e.what());
    }
  }
  report_kept(referenced, complete);
  if (!file_exists(journal_.requests_path())) {
    return;
  }
  std::vector<std::string> lines;
  std::uint64_t good_end = 0;
  bool torn = false;
  {
    MappedFile log(journal_.requests_path());
    const char *text = reinterpret_cast<const char *>(log.data());
    std::size_t pos = 0;
    while (pos < log.size()) {
      const WalFrame f = read_wal_frame(text, log.size(), pos);
      if (f.kind == WalFrameKind::Framed) {
        lines.emplace_back(text + f.json, f.size);
        pos = f.next;
        good_end = pos;
        continue;
      }
      const std::size_t resume = next_frame(text, log.size(), pos + 1);
      if (resume >= log.size()) {
        torn = true;
        break;
      }
      health_.request_log = "damaged";
      std::fprintf(stderr, "[editor-worker] request log: skipped %zu damaged bytes at %zu\n", resume - pos, pos);
      pos = resume;
    }
  }
  if (torn) {
    if (journal_.seal_requests(good_end)) {
      std::fprintf(stderr, "[editor-worker] request log: removed an unfinished record after byte %llu\n",
                   static_cast<unsigned long long>(good_end));
    } else {
      health_.request_log = "unsealed";
      std::fprintf(stderr, "[editor-worker] request log: an unfinished record after byte %llu could not be removed\n",
                   static_cast<unsigned long long>(good_end));
    }
  }
  for (const std::string &line : lines) {
    const Json j = Json::parse(line, nullptr, false);
    if (!j.is_object()) {
      continue;
    }
    for (const char *field : {"from", "document_id"}) {
      if (j.contains(field) && j[field].is_string()) {
        logged_high_ = std::max(logged_high_, leading_id(j[field].get<std::string>()));
      }
    }
  }
  const std::size_t keep_from = lines.size() > kReceiptWindow ? lines.size() - kReceiptWindow : 0;
  for (std::size_t i = keep_from; i < lines.size(); ++i) {
    ReceiptRecord r;
    if (!receipt_from_json(Json::parse(lines[i], nullptr, false), r)) {
      continue;
    }
    if (r.outcome == ReceiptOutcome::Discarded && !r.from.empty() && file_exists(journal_.path_for(r.from)) &&
        !finish_discard(r)) {
      continue;
    }
    receipts_.log(std::move(r));
  }
  if (lines.size() > 2 * kReceiptWindow && health_.request_log == "ok") {
    try {
      journal_.rewrite_requests(std::vector<std::string>(lines.begin() + static_cast<std::ptrdiff_t>(keep_from), lines.end()));
    } catch (const std::exception &e) {
      std::fprintf(stderr, "[editor-worker] request log not compacted: %s\n", e.what());
    }
  }
}

bool Persistence::finish_discard(const ReceiptRecord &r) {
  std::string now;
  try {
    now = journal_fingerprint(journal_, r.from);
  } catch (const std::exception &) {
  }
  if (r.fingerprint.empty() || now != r.fingerprint) {
    health_.undiscarded.push_back(r.from);
    std::fprintf(stderr,
                 "[editor-worker] kept journal %s: a discard of that name is recorded, but %s, so it may be another "
                 "document\n",
                 r.from.c_str(), r.fingerprint.empty() ? "the record does not identify the file" : "the file differs from the one discarded");
    return true;
  }
  try {
    const std::vector<std::string> failed = journal_.remove(r.from, removable_files(journal_, read_chain(journal_, r.from)));
    if (!failed.empty()) {
      health_.remove_failed.push_back(r.from);
      std::fprintf(stderr, "[editor-worker] journal %s only partly discarded: %s could not be removed\n", r.from.c_str(),
                   failed.front().c_str());
      return !file_exists(journal_.path_for(r.from));
    }
    receipts_.drop(r.from);
    std::fprintf(stderr, "[editor-worker] finished discarding journal %s\n", r.from.c_str());
    return true;
  } catch (const std::exception &e) {
    std::fprintf(stderr, "[editor-worker] journal %s not discarded: %s\n", r.from.c_str(), e.what());
  }
  return !file_exists(journal_.path_for(r.from));
}

void Persistence::log_request(const ReceiptRecord &record, bool sync, const char *point) {
  journal_.append_request(dump_line(receipt_json(record)), sync, point);
}

void Persistence::reject(const RequestStamp &request, const std::string &code) noexcept {
  if (request.empty()) {
    return;
  }
  try {
    ReceiptRecord r;
    r.key = request.key;
    r.method = request.method;
    r.digest = request.digest;
    r.outcome = ReceiptOutcome::Rejected;
    r.error = code;
    r.time_ms = now_ms();
    log_request(r, false, nullptr);
    receipts_.log(std::move(r));
  } catch (...) {
  }
}

void Persistence::reserve_ids(DocumentTable &documents) {
  documents.raise_number(logged_high_);
  for (const std::string &name : journal_.names()) {
    documents.raise_number(leading_id(name));
  }
}

JournalHealth Persistence::health() const {
  JournalHealth out = health_;
  out.read_only = journal_.broken_ids();
  return out;
}

std::vector<JournalSummary> Persistence::journals(const DocumentTable &documents) {
  std::vector<JournalSummary> out;
  for (const std::string &id : journal_.list()) {
    if (documents.contains(id)) {
      continue;
    }
    const Chain c = read_chain(journal_, id);
    const Replay &r = c.r;
    if (r.records == 0 && !c.corrupt) {
      continue;
    }
    JournalSummary summary{id, r.name, r.revision, r.width, r.height, r.time_ms, r.records,
                           static_cast<std::size_t>(c.bytes), file_exists(journal_.pack_path(id)), "", 0, 0, {}};
    if (c.corrupt) {
      summary.damaged_file = c.corrupt_file;
      summary.damaged_at = r.bad_at;
      summary.damaged_revision = r.revision;
      summary.unplaced = c.unplaced;
    }
    out.push_back(std::move(summary));
  }
  return out;
}

void Persistence::discard(const DocumentTable &documents, const std::string &id, const RequestStamp &request) {
  if (documents.contains(id)) {
    fail(StatusCode::InvalidArgument, "journal " + id + " belongs to an open document");
  }
  if (!file_exists(journal_.path_for(id))) {
    fail(StatusCode::NotFound, "journal " + id + " not found");
  }
  const std::vector<std::string> files = removable_files(journal_, read_chain(journal_, id));
  ReceiptRecord r;
  if (!request.empty()) {
    r.key = request.key;
    r.method = request.method;
    r.digest = request.digest;
    r.outcome = ReceiptOutcome::Discarded;
    r.from = id;
    r.fingerprint = journal_fingerprint(journal_, id);
    r.time_ms = now_ms();
    log_request(r, true, "discard.recorded");
  }
  const std::vector<std::string> failed = journal_.remove(id, files);
  if (failed.empty()) {
    receipts_.drop(id);
  }
  if (!request.empty() && !file_exists(journal_.path_for(id))) {
    receipts_.log(std::move(r));
  }
  if (!failed.empty()) {
    health_.remove_failed.push_back(id);
    throw JournalFailure("journal: the discard of " + id + " was recorded, but " + failed.front() +
                             " could not be removed; the files that are left are kept and listed again",
                         false);
  }
}

Recovery Persistence::recover(DocumentTable &documents, const std::string &old_id, bool truncate_corrupt,
                              const RequestStamp &request) {
  if (documents.contains(old_id)) {
    fail(StatusCode::InvalidArgument, "journal " + old_id + " belongs to an open document");
  }
  if (!file_exists(journal_.path_for(old_id))) {
    fail(StatusCode::NotFound, "journal " + old_id + " not found");
  }
  Restored rs = restore_journal(old_id, journal_, pool_, truncate_corrupt);
  journal_.truncate(old_id, rs.last, rs.valid_bytes, rs.pack_valid);
  auto doc = std::make_unique<Document>();
  doc->id = "D" + std::to_string(documents.reserve_number());
  doc->name = rs.name;
  doc->revision = rs.revision;
  doc->generation_clock = rs.clock;
  doc->state = std::move(rs.state);
  doc->base_precision = std::move(rs.precision);
  doc->chain.segment = rs.last;
  doc->chain.packs = rs.packs;
  doc->chain.where = std::unordered_map<std::string, std::string>(rs.where.begin(), rs.where.end());
  for (const std::string &sha : rs.packed) {
    doc->packed.insert(sha);
  }
  for (const Layer &l : doc->state.layers) {
    documents.raise_layer_counter(numeric_id(l.id, 'L'));
  }
  const std::string new_id = doc->id;
  Json record{{"kind", "recover"},  {"document_id", old_id}, {"from", old_id},
              {"to", new_id},       {"revision", rs.revision}, {"journal_id", journal_id(rs.revision)},
              {"time_ms", now_ms()}};
  if (!request.empty()) {
    record["request"] = request_json(request);
  }
  journal_.append(old_id, rs.last, dump_line(record));
  journal_.close(old_id, rs.last);
  journal_.rename(old_id, new_id);
  receipts_.rename(old_id, new_id);
  if (!request.empty()) {
    ReceiptRecord r;
    r.key = request.key;
    r.method = request.method;
    r.digest = request.digest;
    r.revision = rs.revision;
    r.from = old_id;
    r.time_ms = now_ms();
    receipts_.add(new_id, std::move(r));
  }
  Document &ref = documents.install(std::move(doc));
  return Recovery{&ref, old_id, rs.revision, rs.records, rs.discarded, rs.restored};
}

}
