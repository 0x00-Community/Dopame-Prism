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

namespace {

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

}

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
}
