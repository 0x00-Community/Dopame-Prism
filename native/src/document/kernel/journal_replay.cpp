#include "journal_replay.hpp"

#include "editor/assets/store/journal.hpp"
#include "editor/assets/store/wal_frame.hpp"
#include "kernel_internal.hpp"
#include "editor/base/mapped_file.hpp"
#include "editor/base/sha256.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/document/kernel/transaction.hpp"
#include "editor/model/mask.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <new>
#include <set>
#include <vector>

namespace editor {
namespace journal_replay {

using namespace kernel_internal;

namespace {

enum class RecordKind : std::uint8_t { Snapshot, Step, Recover, Link };

struct TileRef {
  std::string layer;
  int tx = 0;
  int ty = 0;
  std::string sha;
};

struct MaskDelta {
  std::string key;
  bool removed = false;
  std::uint8_t value = 255;
  bool enabled = true;
  std::vector<TileRef> tiles;
};

struct SnapshotDelta {
  std::string name;
  int width = 0;
  int height = 0;
  Json nodes;
  Json channels;
  Json paths;
  Json comps;
  Json annotations;
  Json light;
  Json guides;
  Json info;
  Json psd_kept;
  int depth = 8;
  std::string mode;
  Json palette;
  Json duotone;
};

struct RecordDelta {
  RecordKind kind = RecordKind::Step;
  std::uint64_t revision = 0;
  std::int64_t time_ms = 0;
  bool has_snapshot = false;
  SnapshotDelta snapshot;
  bool has_profile = false;
  Json profile;
  bool has_canvas = false;
  int width = 0;
  int height = 0;
  bool has_tiles = false;
  std::vector<TileRef> tiles;
  std::vector<MaskDelta> masks;
  int selection = 0;
  std::uint64_t selection_generation = 0;
  std::vector<TileRef> selection_tiles;
  bool has_nodes = false;
  Json nodes;
  bool has_channels = false;
  Json channels;
  bool has_paths = false;
  Json paths;
  bool has_comps = false;
  Json comps;
  bool has_light = false;
  Json light;
  bool has_annotations = false;
  Json annotations;
  bool has_guides = false;
  Json guides;
  bool has_info = false;
  Json info;
  bool has_depth = false;
  int depth = 8;
  bool has_mode = false;
  std::string mode;
  Json palette;
  Json duotone;
  std::vector<std::string> ids;
  std::string document_id;
  bool has_receipts = false;
  std::vector<ReceiptRecord> receipts;
  bool has_request = false;
  ReceiptRecord request;
  std::string transaction_id;
  std::string from;
  std::string to;
  bool has_precision = false;
  std::vector<PrecisionNote> precision;
  bool has_aliases = false;
  std::vector<std::pair<std::string, std::string>> aliases;
  std::string next;
  std::vector<std::string> link_packs;
};

[[noreturn]] void damage(const std::string &why) { throw RecordDamage(why); }

const Json *field(const Json &object, const char *key) {
  auto it = object.find(key);
  return it == object.end() ? nullptr : &*it;
}

std::uint64_t whole(const Json &v, const char *what) {
  if (v.is_number_unsigned()) {
    return v.get<std::uint64_t>();
  }
  if (v.is_number_integer() && v.get<std::int64_t>() >= 0) {
    return static_cast<std::uint64_t>(v.get<std::int64_t>());
  }
  damage(std::string(what) + " is not a whole number");
}

int bounded(const Json &v, std::int64_t lo, std::int64_t hi, const char *what) {
  std::int64_t n = 0;
  if (v.is_number_unsigned()) {
    const std::uint64_t u = v.get<std::uint64_t>();
    if (u > static_cast<std::uint64_t>(hi)) {
      damage(std::string(what) + " is out of range");
    }
    n = static_cast<std::int64_t>(u);
  } else if (v.is_number_integer()) {
    n = v.get<std::int64_t>();
  } else {
    damage(std::string(what) + " is not an integer");
  }
  if (n < lo || n > hi) {
    damage(std::string(what) + " is out of range");
  }
  return static_cast<int>(n);
}

std::string text(const Json &v, const char *what) {
  if (!v.is_string()) {
    damage(std::string(what) + " is not a string");
  }
  return v.get<std::string>();
}

std::int64_t time_value(const Json &v) {
  // Unsigned first: is_number_integer() holds for unsigned values too, and reading one above INT64_MAX as signed
  // would wrap it.
  if (v.is_number_unsigned()) {
    const std::uint64_t u = v.get<std::uint64_t>();
    if (u > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
      damage("time_ms is out of range");
    }
    return static_cast<std::int64_t>(u);
  }
  if (v.is_number_integer()) {
    return v.get<std::int64_t>();
  }
  damage(v.is_number_float() ? "time_ms is not a whole number" : "time_ms is not a number");
}

bool sha_hex(const std::string &s) {
  if (s.size() != 64) {
    return false;
  }
  for (const char c : s) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
      return false;
    }
  }
  return true;
}

void check_blob(const PackSet *packs, const std::string &sha, std::size_t size) {
  if (!packs) {
    return;
  }
  auto it = packs->index.find(sha);
  if (it == packs->index.end() || it->second.size != size) {
    damage("tile " + sha.substr(0, 12) + " is missing from the tile packs");
  }
}

std::vector<TileRef> tile_refs(const Json &tiles, bool layered, std::size_t blob, const PackSet *packs) {
  if (!tiles.is_array()) {
    damage("tiles is not an array");
  }
  std::vector<TileRef> out;
  out.reserve(tiles.size());
  for (const Json &t : tiles) {
    if (!t.is_object()) {
      damage("a tile entry is not an object");
    }
    TileRef ref;
    if (layered) {
      const Json *layer = field(t, "layer_id");
      if (!layer) {
        damage("a tile entry has no layer_id");
      }
      ref.layer = text(*layer, "tile layer_id");
    }
    const Json *tx = field(t, "tx");
    const Json *ty = field(t, "ty");
    const Json *sha = field(t, "sha256");
    if (!tx || !ty || !sha) {
      damage("a tile entry is incomplete");
    }
    ref.tx = bounded(*tx, 0, kMaxCanvas, "tile tx");
    ref.ty = bounded(*ty, 0, kMaxCanvas, "tile ty");
    if (!sha->is_null()) {
      ref.sha = text(*sha, "tile sha256");
      if (!sha_hex(ref.sha)) {
        damage("tile sha256 is not a lowercase SHA-256");
      }
      check_blob(packs, ref.sha, blob);
    }
    out.push_back(std::move(ref));
  }
  return out;
}

bool snapshot_kind(const std::string &kind) {
  return kind == "create" || kind == "duplicate" || kind == "checkpoint" || kind.compare(0, 4, "open") == 0;
}

RecordKind classify(const Json &rec, bool legacy, bool snapshot) {
  const Json *k = field(rec, "kind");
  if (!k) {
    if (!legacy) {
      damage("the record has no kind");
    }
    return snapshot ? RecordKind::Snapshot : RecordKind::Step;
  }
  const std::string kind = text(*k, "kind");
  if (kind == "commit" || kind == "undo" || kind == "redo") {
    return RecordKind::Step;
  }
  if (kind == "recover") {
    return RecordKind::Recover;
  }
  if (kind == "segment" && legacy) {
    return RecordKind::Link;
  }
  if (snapshot_kind(kind)) {
    return RecordKind::Snapshot;
  }
  damage("unknown record kind " + kind);
}

bool valid_color_mode(const std::string &mode) {
  return mode == "rgb" || mode == "gray" || mode == "indexed" || mode == "duotone" || mode == "bitmap";
}

void check_palette(const Json &palette) {
  if (!palette.is_array()) {
    damage("palette is not an array");
  }
  for (const Json &p : palette) {
    if (!p.is_array() || p.size() != 3) {
      damage("a palette entry is not [r, g, b]");
    }
    for (const Json &c : p) {
      (void)bounded(c, 0, 255, "palette component");
    }
  }
}

void check_object(const Json &v, const char *what) {
  if (!v.is_object()) {
    damage(std::string(what) + " is not an object");
  }
}

void check_array(const Json &v, const char *what) {
  if (!v.is_array()) {
    damage(std::string(what) + " is not an array");
  }
}

void check_node_ids(const Json &nodes) {
  check_array(nodes, "nodes");
  for (const Json &n : nodes) {
    if (!n.is_object() || !n.contains("id") || !n.at("id").is_string()) {
      damage("a layer node has no id");
    }
  }
}

void check_channel_ids(const Json &channels) {
  check_array(channels, "channels");
  for (const Json &c : channels) {
    if (!c.is_object() || !c.contains("id") || !c.at("id").is_string()) {
      damage("a channel has no id");
    }
  }
}

void take_receipt(const Json &j, ReceiptRecord &out, const char *what) {
  if (!receipt_from_json(j, out)) {
    damage(std::string(what) + " is not a valid receipt");
  }
}

void decode_snapshot(Json &snap, RecordDelta &d, const Replay &r) {
  check_object(snap, "snapshot");
  SnapshotDelta &s = d.snapshot;
  const Json *name = field(snap, "name");
  const Json *width = field(snap, "width");
  const Json *height = field(snap, "height");
  const Json *nodes = field(snap, "nodes");
  if (!name || !width || !height || !nodes) {
    damage("the snapshot is incomplete");
  }
  s.name = text(*name, "snapshot name");
  s.width = bounded(*width, 1, kMaxCanvas, "snapshot width");
  s.height = bounded(*height, 1, kMaxCanvas, "snapshot height");
  check_node_ids(*nodes);
  validate_nodes(*nodes, nullptr, r.depth);
  s.channels = Json::array();
  s.paths = Json::array();
  s.comps = Json::array();
  s.annotations = Json::object();
  s.light = Json::object();
  s.guides = Json::object();
  s.info = Json::object();
  s.palette = Json::array();
  s.duotone = Json::array();
  if (const Json *v = field(snap, "channels")) {
    check_channel_ids(*v);
    validate_channels(*v);
  }
  if (const Json *v = field(snap, "paths")) {
    check_array(*v, "paths");
    validate_paths(*v);
  }
  if (const Json *v = field(snap, "global_light")) {
    check_object(*v, "global_light");
  }
  if (const Json *v = field(snap, "guides")) {
    check_object(*v, "guides");
  }
  s.depth = 8;
  if (const Json *v = field(snap, "bit_depth")) {
    s.depth = bounded(*v, 8, 16, "bit_depth");
    if (s.depth != 8 && s.depth != 16) {
      damage("bit_depth is neither 8 nor 16");
    }
  }
  s.mode = "rgb";
  if (const Json *v = field(snap, "color_mode")) {
    s.mode = text(*v, "color_mode");
    if (!valid_color_mode(s.mode)) {
      damage("unknown color_mode " + s.mode);
    }
  }
  if (const Json *v = field(snap, "palette")) {
    check_palette(*v);
  }
  Json inks = Json::array();
  if (const Json *v = field(snap, "duotone"); v && v->is_object()) {
    if (const Json *i = field(*v, "inks")) {
      check_array(*i, "duotone inks");
      inks = *i;
    }
  }
  validate_document_fields(field(snap, "guides") ? snap.at("guides") : Json::object(),
                           field(snap, "global_light") ? snap.at("global_light") : Json::object(), inks,
                           field(snap, "psd_kept"));
  s.nodes = std::move(snap.at("nodes"));
  for (auto [key, into] : {std::pair<const char *, Json *>{"channels", &s.channels}, {"paths", &s.paths},
                           {"comps", &s.comps},       {"annotations", &s.annotations}, {"global_light", &s.light},
                           {"guides", &s.guides},     {"info", &s.info},               {"palette", &s.palette}}) {
    auto it = snap.find(key);
    if (it != snap.end()) {
      *into = std::move(*it);
    }
  }
  s.duotone = std::move(inks);
  if (auto it = snap.find("psd_kept"); it != snap.end()) {
    s.psd_kept = std::move(*it);
  }
  d.has_snapshot = true;
}

void decode_masks(const Json &masks, RecordDelta &d, const PackSet *packs) {
  check_array(masks, "masks");
  for (const Json &m : masks) {
    check_object(m, "a mask entry");
    MaskDelta md;
    const Json *id = field(m, "layer_id");
    if (!id) {
      damage("a mask entry has no layer_id");
    }
    md.key = text(*id, "mask layer_id");
    const Json *mask = field(m, "mask");
    if (mask && mask->is_null()) {
      md.removed = true;
      d.masks.push_back(std::move(md));
      continue;
    }
    const Json *value = field(m, "default");
    const Json *enabled = field(m, "enabled");
    const Json *tiles = field(m, "tiles");
    if (!value || !enabled || !tiles || !enabled->is_boolean()) {
      damage("a mask entry is incomplete");
    }
    md.value = static_cast<std::uint8_t>(bounded(*value, 0, 255, "mask default"));
    md.enabled = enabled->get<bool>();
    md.tiles = tile_refs(*tiles, false, kMaskTilePixels, packs);
    d.masks.push_back(std::move(md));
  }
}

void decode_selection(const Json &sel, RecordDelta &d, const PackSet *packs) {
  if (sel.is_null()) {
    d.selection = 1;
    return;
  }
  check_object(sel, "selection");
  const Json *generation = field(sel, "generation");
  const Json *tiles = field(sel, "tiles");
  if (!generation || !tiles) {
    damage("the selection is incomplete");
  }
  d.selection = 2;
  d.selection_generation = whole(*generation, "selection generation");
  d.selection_tiles = tile_refs(*tiles, false, kMaskTilePixels, packs);
}

void decode_link(const Json &seg, RecordDelta &d) {
  check_object(seg, "segment");
  const Json *next = field(seg, "next");
  if (!next || !next->is_string() || !valid_segment_name(next->get<std::string>())) {
    damage("the segment link is malformed");
  }
  d.next = next->get<std::string>();
  if (const Json *packs = field(seg, "packs")) {
    check_array(*packs, "segment packs");
    for (const Json &p : *packs) {
      if (!p.is_string() || !valid_segment_name(p.get<std::string>())) {
        damage("a segment pack name is malformed");
      }
      d.link_packs.push_back(p.get<std::string>());
    }
  }
}

RecordDelta decode_record(Json &rec, const Replay &r, bool legacy, const PackSet *packs) {
  if (!rec.is_object()) {
    damage("the record is not an object");
  }
  RecordDelta d;
  const Json *rev = field(rec, "revision");
  if (!rev) {
    damage("the record has no revision");
  }
  d.revision = whole(*rev, "revision");
  d.kind = classify(rec, legacy, field(rec, "snapshot") != nullptr);
  if (d.kind == RecordKind::Snapshot) {
    if (r.started) {
      damage("a snapshot record follows the start of the journal");
    }
    if (!field(rec, "snapshot")) {
      damage("the first record has no snapshot");
    }
  } else if (!r.started) {
    damage("the journal does not start with a snapshot");
  } else if (d.kind == RecordKind::Step ? d.revision != r.revision + 1 : d.revision != r.revision) {
    damage("revision " + std::to_string(d.revision) + " does not follow revision " + std::to_string(r.revision));
  }
  if (const Json *t = field(rec, "time_ms")) {
    d.time_ms = time_value(*t);
  }
  for (const char *key : {"document_id", "from", "to"}) {
    if (const Json *v = field(rec, key)) {
      const std::string id = text(*v, key);
      d.ids.push_back(id);
      if (std::strcmp(key, "document_id") == 0) {
        d.document_id = id;
      } else if (std::strcmp(key, "from") == 0) {
        d.from = id;
      } else {
        d.to = id;
      }
    }
  }
  if (d.kind == RecordKind::Recover) {
    if (d.from.empty() || d.to.empty() || d.from == d.to) {
      damage("the recovery record does not name both documents");
    }
    // A recovery only renames: a field that changes document content does not belong in it.
    constexpr const char *kAllowed[] = {"kind", "document_id", "from", "to", "revision", "journal_id", "time_ms",
                                        "request"};
    for (auto it = rec.begin(); it != rec.end(); ++it) {
      if (std::none_of(std::begin(kAllowed), std::end(kAllowed),
                       [&](const char *k) { return it.key() == k; })) {
        damage("the recovery record carries " + it.key());
      }
    }
  }
  if (const Json *v = field(rec, "transaction_id")) {
    d.transaction_id = text(*v, "transaction_id");
  }
  if (const Json *seg = field(rec, "segment")) {
    if (!legacy) {
      damage("a segment link appears in a version 2 log");
    }
    decode_link(*seg, d);
  }
  const int depth_before = r.depth;
  if (Json *snap = rec.contains("snapshot") ? &rec["snapshot"] : nullptr) {
    decode_snapshot(*snap, d, r);
  }
  if (const Json *v = field(rec, "profile")) {
    d.has_profile = true;
    d.profile = *v;
  }
  if (const Json *v = field(rec, "canvas")) {
    check_object(*v, "canvas");
    const Json *w = field(*v, "width");
    const Json *h = field(*v, "height");
    if (!w || !h) {
      damage("the canvas is incomplete");
    }
    d.has_canvas = true;
    d.width = bounded(*w, 1, kMaxCanvas, "canvas width");
    d.height = bounded(*h, 1, kMaxCanvas, "canvas height");
  }
  if (const Json *v = field(rec, "tiles")) {
    d.has_tiles = true;
    d.tiles = tile_refs(*v, true, kTileBytes, packs);
  }
  if (const Json *v = field(rec, "masks")) {
    decode_masks(*v, d, packs);
  }
  if (const Json *v = field(rec, "selection")) {
    decode_selection(*v, d, packs);
  }
  if (const Json *v = field(rec, "bit_depth")) {
    d.has_depth = true;
    d.depth = bounded(*v, 8, 16, "bit_depth");
    if (d.depth != 8 && d.depth != 16) {
      damage("bit_depth is neither 8 nor 16");
    }
  }
  if (const Json *v = field(rec, "nodes")) {
    check_node_ids(*v);
    validate_nodes(*v, &r.nodes, d.has_depth ? d.depth : depth_before);
  }
  if (const Json *v = field(rec, "channels")) {
    check_channel_ids(*v);
    validate_channels(*v);
  }
  if (const Json *v = field(rec, "paths")) {
    check_array(*v, "paths");
    validate_paths(*v);
  }
  if (const Json *v = field(rec, "global_light")) {
    check_object(*v, "global_light");
    validate_document_fields(Json::object(), *v, Json::array(), nullptr);
  }
  if (const Json *v = field(rec, "guides")) {
    validate_document_fields(*v, Json::object(), Json::array(), nullptr);
  }
  if (const Json *v = field(rec, "color_mode")) {
    d.has_mode = true;
    d.mode = text(*v, "color_mode");
    if (!valid_color_mode(d.mode)) {
      damage("unknown color_mode " + d.mode);
    }
    d.palette = Json::array();
    d.duotone = Json::array();
    if (const Json *p = field(rec, "palette")) {
      check_palette(*p);
      d.palette = *p;
    }
    if (const Json *ink = field(rec, "duotone"); ink && !ink->is_null()) {
      check_array(*ink, "duotone");
      validate_document_fields(Json::object(), Json::object(), *ink, nullptr);
      d.duotone = *ink;
    }
  }
  if (const Json *v = field(rec, "receipts")) {
    check_array(*v, "receipts");
    d.has_receipts = true;
    for (const Json &j : *v) {
      ReceiptRecord one;
      take_receipt(j, one, "a receipt in the window");
      d.receipts.push_back(std::move(one));
    }
  }
  if (const Json *v = field(rec, "request")) {
    d.has_request = true;
    take_receipt(*v, d.request, "the request stamp");
  }
  if (const Json *v = field(rec, "precision_state")) {
    check_array(*v, "precision_state");
    d.has_precision = true;
    d.precision = precision_from_json(*v);
  } else if (d.kind == RecordKind::Snapshot || d.kind == RecordKind::Step) {
    d.has_precision = true;
  }
  if (const Json *v = field(rec, "aliases")) {
    check_array(*v, "aliases");
    d.has_aliases = true;
    for (const Json &a : *v) {
      if (!a.is_array() || a.size() != 2 || !a[0].is_string() || !a[1].is_string()) {
        damage("an alias is not [from, to]");
      }
      d.aliases.emplace_back(a[0].get<std::string>(), a[1].get<std::string>());
    }
  }
  for (auto [key, flag, into] :
       {std::tuple<const char *, bool *, Json *>{"nodes", &d.has_nodes, &d.nodes},
        {"channels", &d.has_channels, &d.channels},
        {"paths", &d.has_paths, &d.paths},
        {"comps", &d.has_comps, &d.comps},
        {"global_light", &d.has_light, &d.light},
        {"annotations", &d.has_annotations, &d.annotations},
        {"guides", &d.has_guides, &d.guides},
        {"info", &d.has_info, &d.info}}) {
    auto it = rec.find(key);
    if (it != rec.end()) {
      *flag = true;
      *into = std::move(*it);
    }
  }
  return d;
}

void apply_refs(TileMap &map, const std::vector<TileRef> &refs) {
  for (const TileRef &t : refs) {
    const std::pair<int, int> key{t.tx, t.ty};
    if (t.sha.empty()) {
      map.erase(key);
    } else {
      map[key] = t.sha;
    }
  }
}

void apply(Replay &r, RecordDelta &&d) {
  if (d.has_snapshot) {
    SnapshotDelta &s = d.snapshot;
    r.name = std::move(s.name);
    r.width = s.width;
    r.height = s.height;
    r.nodes = std::move(s.nodes);
    r.channels = std::move(s.channels);
    r.paths = std::move(s.paths);
    r.comps = std::move(s.comps);
    r.annotations = std::move(s.annotations);
    r.light = std::move(s.light);
    r.guides = std::move(s.guides);
    r.info = std::move(s.info);
    r.psd_kept = std::move(s.psd_kept);
    r.depth = s.depth;
    r.mode = std::move(s.mode);
    r.gray = r.mode == "gray" || r.mode == "duotone" || r.mode == "bitmap";
    r.palette = std::move(s.palette);
    r.duotone = std::move(s.duotone);
    r.profile = nullptr;
    r.layers.clear();
    r.masks.clear();
    r.selection = false;
    r.selection_tiles.clear();
    r.started = true;
  }
  if (d.has_profile) {
    r.profile = std::move(d.profile);
  }
  if (d.has_canvas) {
    r.width = d.width;
    r.height = d.height;
  }
  for (const TileRef &t : d.tiles) {
    TileMap &map = r.layers[t.layer];
    if (t.sha.empty()) {
      map.erase({t.tx, t.ty});
    } else {
      map[{t.tx, t.ty}] = t.sha;
    }
  }
  for (MaskDelta &m : d.masks) {
    if (m.removed) {
      r.masks.erase(m.key);
      continue;
    }
    MaskReplay &mask = r.masks[m.key];
    mask.value = m.value;
    mask.enabled = m.enabled;
    apply_refs(mask.tiles, m.tiles);
  }
  if (d.selection == 1) {
    r.selection = false;
    r.selection_tiles.clear();
  } else if (d.selection == 2) {
    r.selection = true;
    r.selection_generation = d.selection_generation;
    apply_refs(r.selection_tiles, d.selection_tiles);
  }
  if (d.has_nodes) {
    r.nodes = std::move(d.nodes);
  }
  if (d.has_channels) {
    r.channels = std::move(d.channels);
  }
  if (d.has_paths) {
    r.paths = std::move(d.paths);
  }
  if (d.has_comps) {
    r.comps = std::move(d.comps);
  }
  if (d.has_light) {
    r.light = std::move(d.light);
  }
  if (d.has_annotations) {
    r.annotations = std::move(d.annotations);
  }
  if (d.has_guides) {
    r.guides = std::move(d.guides);
  }
  if (d.has_info) {
    r.info = std::move(d.info);
  }
  if (d.has_depth) {
    r.depth = d.depth;
  }
  if (d.has_mode) {
    r.mode = std::move(d.mode);
    r.gray = r.mode == "gray" || r.mode == "duotone" || r.mode == "bitmap";
    r.palette = std::move(d.palette);
    r.duotone = std::move(d.duotone);
  }
  std::map<std::string, TileMap> kept;
  std::map<std::string, MaskReplay> kept_masks;
  for (const Json &node : r.nodes) {
    const std::string &id = node.at("id").get_ref<const std::string &>();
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
        it != r.masks.end() && node.contains("smart") && node.at("smart").is_object() && node.at("smart").contains("mask")) {
      kept_masks[filter_mask_key(id)] = std::move(it->second);
    }
    if (auto it = r.masks.find(id); it != r.masks.end() && node.contains("mask")) {
      kept_masks[id] = std::move(it->second);
    }
    if (auto it = r.masks.find(mask_outside_key(id));
        it != r.masks.end() && node.contains("mask") && node.at("mask").is_object() && node.at("mask").contains("outside")) {
      kept_masks[mask_outside_key(id)] = std::move(it->second);
    }
  }
  for (const Json &ch : r.channels) {
    const std::string key = channel_key(ch.at("id").get_ref<const std::string &>());
    if (auto it = r.masks.find(key); it != r.masks.end()) {
      kept_masks[key] = std::move(it->second);
    }
  }
  r.layers = std::move(kept);
  r.masks = std::move(kept_masks);
  r.revision = d.revision;
  r.time_ms = d.time_ms;
  for (std::string &id : d.ids) {
    r.ids.insert(std::move(id));
  }
  if (d.kind == RecordKind::Snapshot && !d.document_id.empty()) {
    r.public_id = d.document_id;
  }
  if (d.has_aliases) {
    r.aliases = std::move(d.aliases);
  }
  if (d.has_receipts) {
    r.receipts.assign(std::make_move_iterator(d.receipts.begin()), std::make_move_iterator(d.receipts.end()));
  }
  if (d.has_request) {
    ReceiptRecord one = std::move(d.request);
    one.revision = r.revision;
    one.time_ms = r.time_ms;
    one.transaction_id = d.transaction_id;
    one.from = d.from;
    r.receipts.push_back(std::move(one));
  }
  while (r.receipts.size() > kReceiptWindow) {
    r.receipts.pop_front();
  }
  if (d.has_precision && d.kind != RecordKind::Recover && d.kind != RecordKind::Link) {
    r.precision = std::move(d.precision);
  }
  if (d.kind == RecordKind::Recover) {
    r.recover_from = d.from;
    r.recover_to = d.to;
    r.public_id = d.to;
    r.aliases.emplace_back(d.from, d.to);
  } else if (d.kind != RecordKind::Link) {
    r.recover_from.clear();
    r.recover_to.clear();
    ++r.records;
  }
  if (!d.next.empty()) {
    r.next = std::move(d.next);
    r.link_packs = std::move(d.link_packs);
  }
}

bool all_zero(const char *text, std::size_t from, std::size_t to) {
  for (std::size_t i = from; i < to; ++i) {
    if (text[i] != 0) {
      return false;
    }
  }
  return true;
}

bool hex_char(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }

bool frame_incomplete(const char *text, std::size_t size, std::size_t pos, bool legacy) {
  if (pos >= size || all_zero(text, pos, size)) {
    return true;
  }
  while (size > pos && text[size - 1] == 0) {
    --size;
  }
  static constexpr char kTag[] = "R1 ";
  std::size_t at = pos;
  for (std::size_t i = 0; i < 3; ++i, ++at) {
    if (at >= size) {
      return true;
    }
    if (text[at] != kTag[i]) {
      return legacy && std::memchr(text + pos, '\n', size - pos) == nullptr;
    }
  }
  std::uint64_t length = 0;
  std::size_t digits = 0;
  while (at < size && text[at] >= '0' && text[at] <= '9' && digits < 10) {
    length = length * 10 + static_cast<std::uint64_t>(text[at] - '0');
    ++at;
    ++digits;
  }
  if (at >= size) {
    return true;
  }
  if (digits == 0 || text[at] != ' ') {
    return false;
  }
  ++at;
  for (std::size_t i = 0; i < 8; ++i, ++at) {
    if (at >= size) {
      return true;
    }
    if (!hex_char(text[at])) {
      return false;
    }
  }
  if (at >= size) {
    return true;
  }
  if (text[at] != ' ') {
    return false;
  }
  ++at;
  // A torn append is a prefix of one frame, and a frame holds its only newline at its end: a shorter remainder that
  // already has a newline is a damaged record, not an interrupted one.
  return size - at < length + 1 && std::memchr(text + at, '\n', size - at) == nullptr;
}

struct LogScan {
  std::uint64_t valid = 0;
  bool torn = false;
};

void replay_log(Replay &r, const char *text, std::size_t limit, std::size_t from, bool legacy, bool last,
                const PackSet *packs, const std::string &file, Damage &bad, LogScan &scan) {
  std::size_t pos = from;
  bool framed = !legacy;
  scan.valid = pos;
  while (pos < limit) {
    const WalFrame frame = read_wal_frame(text, limit, pos);
    if (frame.kind == WalFrameKind::Bad || (frame.kind == WalFrameKind::Legacy && (framed || !legacy))) {
      if (last && frame_incomplete(text, limit, pos, legacy) && !wal_frame_follows(text, limit, pos + 1)) {
        scan.torn = true;
        return;
      }
      bad.file = file;
      bad.offset = pos;
      bad.reason = "the record at byte " + std::to_string(pos) + " fails its length or checksum";
      return;
    }
    framed = framed || frame.kind == WalFrameKind::Framed;
    try {
      Json rec = Json::parse(text + frame.json, text + frame.json + frame.size);
      RecordDelta d = decode_record(rec, r, legacy, packs);
      apply(r, std::move(d));
    } catch (const std::bad_alloc &) {
      throw;
    } catch (const std::exception &e) {
      bad.file = file;
      bad.offset = pos;
      bad.reason = e.what();
      return;
    }
    pos = frame.next;
    scan.valid = pos;
    if (legacy && !r.next.empty()) {
      return;
    }
  }
}

bool read_header(const char *text, std::size_t size, LogHeader &h, std::size_t &next) {
  const WalFrame frame = read_wal_frame(text, size, 0);
  if (frame.kind != WalFrameKind::Framed) {
    return false;
  }
  const Json j = Json::parse(text + frame.json, text + frame.json + frame.size, nullptr, false);
  if (!header_from_json(j, h)) {
    return false;
  }
  next = frame.next;
  return true;
}

void index_one(const std::uint8_t *data, std::size_t size, bool hashed, ThreadPool *pool, std::vector<PackEntry> &out,
               std::uint64_t &skipped) {
  std::vector<PackEntry> entries;
  std::size_t pos = 0;
  while (pos + kPackHeader <= size) {
    if (!has_pack_magic(data + pos)) {
      const void *hit = pos + 1 < size ? std::memchr(data + pos + 1, 'D', size - pos - 1) : nullptr;
      std::size_t at = hit ? static_cast<std::size_t>(static_cast<const std::uint8_t *>(hit) - data) : size;
      while (at + kPackHeader <= size && !has_pack_magic(data + at)) {
        const void *again = std::memchr(data + at + 1, 'D', size - at - 1);
        at = again ? static_cast<std::size_t>(static_cast<const std::uint8_t *>(again) - data) : size;
      }
      skipped += std::min(at, size) - pos;
      pos = at;
      continue;
    }
    const PackHeader header = decode_pack_header(data + pos);
    PackEntry e;
    e.base = data;
    e.digest = header.digest;
    e.size = header.size;
    e.offset = pos + kPackHeader;
    if (e.offset + e.size > size || header.kind > PackKind::Blob) {
      skipped += 1;
      pos += 1;
      continue;
    }
    entries.push_back(e);
    pos = e.offset + e.size;
  }
  if (pos < size) {
    skipped += size - pos;
  }
  std::vector<char> good(entries.size(), 1);
  if (hashed && pool) {
    pool->parallel_for(entries.size(), [&](std::size_t i) {
      good[i] = sha256(data + entries[i].offset, entries[i].size) == entries[i].digest ? 1 : 0;
    });
  }
  for (std::size_t i = 0; i < entries.size(); ++i) {
    if (good[i]) {
      out.push_back(entries[i]);
    } else {
      skipped += kPackHeader + entries[i].size;
    }
  }
}

}

PackSet index_packs(const Journal &journal, const std::vector<std::string> &packs, bool hashed, ThreadPool *pool) {
  PackSet out;
  out.hashed = hashed;
  out.files.reserve(packs.size());
  for (const std::string &name : packs) {
    if (!journal.exists(name)) {
      continue;
    }
    out.files.emplace_back(journal.path(name));
    const MappedFile &f = out.files.back();
    std::vector<PackEntry> entries;
    std::uint64_t skipped = 0;
    index_one(f.data(), f.size(), hashed, pool, entries, skipped);
    if (skipped > 0) {
      out.damaged[name] = skipped;
    }
    for (const PackEntry &e : entries) {
      std::string hex = to_hex(e.digest);
      if (out.index.emplace(hex, e).second) {
        out.where.emplace(std::move(hex), name);
      }
    }
  }
  return out;
}

bool read_manifest(const Journal &journal, const std::string &name, Manifest &out, std::string &why) {
  MappedFile f(journal.path(name));
  const char *text = reinterpret_cast<const char *>(f.data());
  const WalFrame frame = read_wal_frame(text, f.size(), 0);
  if (frame.kind != WalFrameKind::Framed || frame.next != f.size()) {
    why = "the layout file " + name + " fails its length or checksum";
    return false;
  }
  const Json j = Json::parse(text + frame.json, text + frame.json + frame.size, nullptr, false);
  if (!manifest_from_json(j, out, why)) {
    why = "the layout file " + name + ": " + why;
    return false;
  }
  std::string journal_id;
  std::uint64_t generation = 0;
  if (!parse_manifest_name(name, journal_id, generation) || journal_id != out.journal || generation != out.generation) {
    why = "the layout file " + name + " names another journal or generation";
    return false;
  }
  return true;
}

JournalRead read_journal(const Journal &journal, const Manifest &m, const PackSet *packs) {
  JournalRead out;
  out.manifest = m;
  out.manifest_file = manifest_name(m.journal, m.generation);
  Replay &r = out.r;
  for (std::size_t i = 0; i < m.logs.size(); ++i) {
    const LogEntry &e = m.logs[i];
    LogRead lr;
    if (!journal.exists(e.name)) {
      out.damage = Damage{e.name, 0, e.name + " is missing", i};
      out.logs.push_back(lr);
      break;
    }
    MappedFile f(journal.path(e.name));
    const char *text = reinterpret_cast<const char *>(f.data());
    lr.size = f.size();
    lr.read = true;
    out.bytes += f.size();
    // A sealed log that lost its end still holds whole records before the loss: they replay, and the damage is
    // placed after the last of them.
    const bool shortened = e.sealed && e.end > f.size();
    const std::size_t limit = e.sealed && !shortened ? static_cast<std::size_t>(e.end) : f.size();
    std::size_t from = 0;
    const bool last = i + 1 == m.logs.size();
    if (!e.legacy) {
      LogHeader h;
      if (last && !e.sealed && frame_incomplete(text, limit, 0, false) && !wal_frame_follows(text, limit, 1)) {
        out.logs.push_back(lr);
        continue;
      }
      if (!read_header(text, limit, h, from) || h.journal != m.journal || h.file != e.name ||
          (i > 0 && h.base_revision != r.revision) ||
          h.base_revision != e.base_revision) {
        out.damage = Damage{e.name, 0, e.name + " does not carry the header this layout expects", i};
        out.logs.push_back(lr);
        break;
      }
    } else if (i > 0 && r.started && e.base_revision != r.revision) {
      out.damage = Damage{e.name, 0, e.name + " does not continue at revision " + std::to_string(r.revision), i};
      out.logs.push_back(lr);
      break;
    }
    LogScan scan;
    replay_log(r, text, limit, from, e.legacy, last && !e.sealed, packs, e.name, out.damage, scan);
    lr.valid = scan.valid;
    if (shortened && (out.damage.empty() || (out.damage.file == e.name && out.damage.offset == scan.valid))) {
      out.damage = Damage{e.name, scan.valid, e.name + " is shorter than its recorded end", i};
    }
    r.next.clear();
    if (e.legacy && !m.adopted.empty()) {
      r.public_id = m.adopted;
    }
    out.logs.push_back(lr);
    if (!out.damage.empty()) {
      out.damage.log = i;
      break;
    }
    if (i == 0 && !r.started && !last) {
      out.damage = Damage{e.name, from, e.name + " holds no complete first record", i};
      break;
    }
  }
  if (out.damage.empty() && !m.stop.empty()) {
    out.damage = Damage{m.stop.file, m.stop.offset, m.stop.reason, m.logs.size()};
  }
  return out;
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
  if (!rec.is_object() || !rec.contains("revision") ||
      !(rec["revision"].is_number_unsigned() || (rec["revision"].is_number_integer() && rec["revision"].get<std::int64_t>() >= 0))) {
    return false;
  }
  revision = rec["revision"].get<std::uint64_t>();
  return true;
}

std::vector<std::string> legacy_segments(const Journal &journal) {
  std::set<std::string> out;
  for (const std::string &name : journal.names()) {
    for (const char *suffix : {".seg", ".segpack"}) {
      const std::size_t n = std::strlen(suffix);
      if (name.size() > n && name.compare(name.size() - n, n, suffix) == 0 && valid_segment_name(name.substr(0, name.size() - n))) {
        out.insert(name.substr(0, name.size() - n));
      }
    }
  }
  return std::vector<std::string>(out.begin(), out.end());
}

void legacy_place(const Journal &journal, LegacyChain &c, const std::set<std::string> &seen, const std::string &file) {
  if (!c.stopped || !c.r.next.empty()) {
    return;
  }
  std::vector<std::string> candidates;
  std::vector<std::uint64_t> firsts;
  for (const std::string &s : legacy_segments(journal)) {
    std::string prefix;
    std::uint64_t revision = 0;
    std::uint64_t first = 0;
    if (seen.count(s) != 0 || !split_segment(s, prefix, revision) || c.r.ids.count(prefix) == 0 ||
        (c.r.records > 0 && revision < c.r.revision) || !journal.exists(s + ".seg") ||
        !first_record_revision(journal.path(s + ".seg"), first)) {
      continue;
    }
    candidates.push_back(s);
    firsts.push_back(first);
  }
  if (candidates.empty()) {
    return;
  }
  if (!c.corrupt) {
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
      }
      return;
    }
  }
  c.corrupt = true;
  if (c.corrupt_file.empty()) {
    c.corrupt_file = file;
  }
  c.unplaced = std::move(candidates);
}

void legacy_scan(const Journal &journal, LegacyChain &c, const std::string &name) {
  MappedFile f(journal.path(name));
  const char *text = reinterpret_cast<const char *>(f.data());
  Damage bad;
  LogScan scan;
  c.r.next.clear();
  c.bases.push_back(c.r.revision);
  replay_log(c.r, text, f.size(), 0, true, false, nullptr, name, bad, scan);
  c.logs.push_back(name);
  c.ends.push_back(scan.valid);
  c.stopped = !bad.empty();
  c.bad_at = bad.offset;
  if (!bad.empty()) {
    c.r.next.clear();
    c.torn = !wal_frame_follows(text, f.size(), bad.offset + 1) && frame_incomplete(text, f.size(), bad.offset, true);
    c.corrupt = !c.torn;
    if (c.corrupt) {
      c.corrupt_file = name;
      c.reason = bad.reason;
    }
  }
}

}

LegacyChain read_legacy_chain(const Journal &journal, const std::string &id) {
  LegacyChain c;
  c.r.ids.insert(id);
  legacy_scan(journal, c, id + ".wal");
  std::set<std::string> seen;
  legacy_place(journal, c, seen, id + ".wal");
  while (!c.r.next.empty() && !c.corrupt) {
    const std::string next = c.r.next;
    c.r.next.clear();
    c.packs.insert(c.packs.end(), c.r.link_packs.begin(), c.r.link_packs.end());
    c.r.link_packs.clear();
    if (!seen.insert(next).second || !journal.exists(next + ".seg")) {
      c.missing = next;
      break;
    }
    legacy_scan(journal, c, next + ".seg");
    legacy_place(journal, c, seen, c.logs.back());
  }
  return c;
}

}
}
