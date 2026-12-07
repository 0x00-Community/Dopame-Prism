#include "journal_replay.hpp"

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
namespace journal_replay {

using namespace kernel_internal;

bool file_exists(const std::string &path) {
  struct stat st{};
  return ::stat(path.c_str(), &st) == 0;
}

namespace {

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

namespace {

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

}
}
