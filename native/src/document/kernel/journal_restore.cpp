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

[[noreturn]] void bad(const std::string &why) { throw RecordDamage(why); }

int checked_int(const Json &v, std::int64_t lo, std::int64_t hi, const char *what) {
  std::int64_t n = 0;
  if (v.is_number_unsigned()) {
    const std::uint64_t u = v.get<std::uint64_t>();
    if (u > static_cast<std::uint64_t>(hi)) {
      bad(std::string(what) + " is out of range");
    }
    n = static_cast<std::int64_t>(u);
  } else if (v.is_number_integer()) {
    n = v.get<std::int64_t>();
  } else {
    bad(std::string(what) + " is not an integer");
  }
  if (n < lo || n > hi) {
    bad(std::string(what) + " is out of range");
  }
  return static_cast<int>(n);
}

int int_or(const Json &object, const char *key, int fallback, std::int64_t lo, std::int64_t hi) {
  auto it = object.find(key);
  return it == object.end() ? fallback : checked_int(*it, lo, hi, key);
}

std::uint64_t count_or(const Json &object, const char *key, std::uint64_t fallback) {
  auto it = object.find(key);
  if (it == object.end()) {
    return fallback;
  }
  if (it->is_number_unsigned()) {
    return it->get<std::uint64_t>();
  }
  if (it->is_number_integer() && it->get<std::int64_t>() >= 0) {
    return static_cast<std::uint64_t>(it->get<std::int64_t>());
  }
  bad(std::string(key) + " is not a whole number");
}

double number_or(const Json &object, const char *key, double fallback) {
  auto it = object.find(key);
  if (it == object.end()) {
    return fallback;
  }
  if (!it->is_number() || !std::isfinite(it->get<double>())) {
    bad(std::string(key) + " is not a finite number");
  }
  return it->get<double>();
}

constexpr std::int64_t kFrameReach = std::int64_t{1} << 30;
constexpr std::int64_t kFrameSize = 65536;

struct JournalRestore {
  JournalRestore(const Replay &replayed, const PackSet *pack_set) : r(replayed), packs(pack_set) {}

  const PackEntry *fetch(const std::string &sha, std::size_t want) {
    if (!packs) {
      return nullptr;
    }
    auto it = packs->index.find(sha);
    if (it == packs->index.end() || it->second.size != want) {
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
    state.light_angle = number_or(r.light, "angle", 120.0);
    state.light_altitude = number_or(r.light, "altitude", 30.0);
    state.guides = parse_guides(r.guides);
    state.info = r.info.is_object() ? r.info : Json::object();
    state.psd_kept = parse_doc_kept(r.psd_kept, kept);
    state.depth = r.depth == 16 ? 16 : 8;
    state.gray = r.gray;
    state.bitmap = r.mode == "bitmap";
    for (const Json &p : r.palette) {
      if (p.is_array() && p.size() == 3) {
        state.palette.push_back({static_cast<std::uint8_t>(checked_int(p[0], 0, 255, "palette")),
                                 static_cast<std::uint8_t>(checked_int(p[1], 0, 255, "palette")),
                                 static_cast<std::uint8_t>(checked_int(p[2], 0, 255, "palette"))});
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
    if (!packs) {
      return;
    }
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
    if (!packs) {
      return;
    }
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
    return IRect{int_or(f, "x", 0, -kFrameReach, kFrameReach), int_or(f, "y", 0, -kFrameReach, kFrameReach),
                 int_or(f, "w", 0, 0, kFrameSize), int_or(f, "h", 0, 0, kFrameSize)};
  }

  void read_layer_fields(Layer &layer, const Json &node) {
    layer.id = node.at("id").get<std::string>();
    layer.name = node.at("name").get<std::string>();
    layer.visible = node.at("visible").get<bool>();
    layer.opacity = node.at("opacity").get<double>();
    layer.generation = count_or(node, "generation", 0);
    clock = std::max(clock, layer.generation);
    layer.content = count_or(node, "content", layer.generation);
    layer.group = node.value("kind", std::string()) == "group";
    layer.parent =
        node.contains("parent_id") && node.at("parent_id").is_string() ? node.at("parent_id").get<std::string>() : "";
    const std::string blend = node.at("blend_mode").get<std::string>();
    layer.pass_through = blend == "pass-through";
    layer.clipped = node.value("clipped", false);
    layer.link = node.value("link", std::string());
    layer.fx_hidden = node.value("effects_hidden", false);
    parse_layer_color(node.value("color_label", std::string("none")), layer.color_label);
    if (const auto ko = node.find("knockout"); ko != node.end()) {
      const std::string name = ko->is_string() ? ko->get<std::string>() : std::string();
      if (name != "none" && name != "shallow" && name != "deep") {
        bad("knockout is not none, shallow or deep");
      }
      layer.knockout = knockout_from_name(name);
    }
    if (const auto bg = node.find("background"); bg != node.end()) {
      if (!bg->is_boolean()) {
        bad("background is not a boolean");
      }
      layer.background = bg->get<bool>();
    }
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
    layer.fill = number_or(node, "fill", 1.0);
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
      if (layer.fill_layer->kind == FillLayerKind::Pattern && packs) {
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
      if (outside->frame.w > 0 && outside->frame.h > 0 && packs) {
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
      if (!packs) {
        return;
      }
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
    if (!packs) {
      return;
    }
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
      const int sw = checked_int(sm.at("w"), 0, kMaxCanvas, "smart object width");
      const int sh = checked_int(sm.at("h"), 0, kMaxCanvas, "smart object height");
      if (packs) {
        smart->source = Raster(sw, sh);
        load_tiles(smart_source_key(layer.id), smart->source);
      }
      const Json &m = sm.at("matrix");
      for (std::size_t k = 0; k < 9 && k < m.size(); ++k) {
        smart->matrix.m[k] = m[k].get<double>();
      }
      if (sm.contains("filters") && sm.at("filters").is_array()) {
        for (const Json &f : sm.at("filters")) {
          Json args = f.value("args", Json::object());
          const bool enabled = f.value("enabled", true);
          if (!packs) {
            (void)f.value("blend", std::string("normal"));
            (void)number_or(f, "opacity", 1.0);
            continue;
          }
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
        } else if (KeptBytes bytes = load_kept(sha, static_cast<std::size_t>(count_or(f, "size", 0))); bytes && to_hex(sha256(bytes->data(), bytes->size())) == sha) {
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
        mask.value = static_cast<std::uint8_t>(int_or(meta, "default", 255, 0, 255));
        mask.enabled = meta.value("enabled", true);
        mask.linked = meta.value("linked", false);
        mask.generation = count_or(meta, "generation", 0);
        clock = std::max(clock, mask.generation);
        if (packs) {
          Mask grid(r.width, r.height);
          load_mask(filter_mask_key(layer.id), grid, mask.value);
          mask.grid = std::make_shared<const Mask>(std::move(grid));
        }
        smart->mask = std::move(mask);
      }
      layer.smart = std::move(smart);
      layer.smart_version = count_or(sm, "version", 1);
    }
  }

  void restore_mask(Layer &layer, const Json &node) {
    if (node.contains("mask")) {
      const Json &meta = node.at("mask");
      LayerMask mask;
      mask.value = static_cast<std::uint8_t>(checked_int(meta.at("default"), 0, 255, "mask default"));
      mask.enabled = meta.at("enabled").get<bool>();
      mask.linked = meta.value("linked", true);
      mask.generation = count_or(meta, "generation", 0);
      mask.density = number_or(meta, "density", 1.0);
      mask.feather = number_or(meta, "feather", 0.0);
      clock = std::max(clock, mask.generation);
      if (meta.contains("outside") && meta.at("outside").is_object()) {
        (void)load_frame(meta.at("outside"));
      }
      if (!packs) {
        layer.mask = std::move(mask);
        return;
      }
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

  void restore_paths(DocState &state, const Json &list) {
    for (const Json &meta : list) {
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

  void restore_channels(DocState &state, const Json &list) {
    for (const Json &meta : list) {
      AlphaChannel ch;
      ch.id = meta.at("id").get<std::string>();
      ch.name = meta.at("name").get<std::string>();
      ch.mask.value = static_cast<std::uint8_t>(checked_int(meta.at("default"), 0, 255, "channel default"));
      ch.mask.generation = count_or(meta, "generation", 0);
      if (meta.contains("color") && meta.at("color").is_array() && meta.at("color").size() == 3) {
        for (std::size_t k = 0; k < 3; ++k) {
          ch.color[k] = static_cast<std::uint8_t>(checked_int(meta.at("color")[k], 0, 255, "channel color"));
        }
      }
      ch.opacity = std::clamp(number_or(meta, "opacity", 0.5), 0.0, 1.0);
      ch.selected_areas = meta.value("selected_areas", false);
      clock = std::max(clock, ch.mask.generation);
      if (!packs) {
        state.channels.push_back(std::move(ch));
        continue;
      }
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
  const PackSet *packs;
  std::size_t missing = 0;
  std::size_t restored = 0;
  std::uint64_t clock = 0;
  const KeptLoader kept = [this](const std::string &sha, std::size_t size) { return load_kept(sha, size); };
};

}

Restored restore_state(const std::string &journal_id, const Replay &r, const PackSet &packs, ThreadPool &pool) {
  if (r.records == 0 || r.width <= 0 || r.height <= 0) {
    fail(StatusCode::Interrupted, "journal " + journal_id + " has no complete record");
  }
  JournalRestore jr(r, &packs);
  DocState state = jr.document_state();
  for (const Json &node : r.nodes) {
    state.layers.push_back(jr.restore_layer(node));
  }
  jr.restore_paths(state, r.paths);
  jr.restore_channels(state, r.channels);
  jr.restore_selection(state);
  if (jr.missing > 0) {
    fail(StatusCode::Interrupted, "journal " + journal_id + " cannot be recovered: " + std::to_string(jr.missing) +
                                      " tiles are missing from its tile packs");
  }
  refresh_effects(state, pool);
  Restored out;
  out.state = std::move(state);
  out.name = r.name;
  out.revision = r.revision;
  out.records = r.records;
  out.clock = jr.clock;
  out.restored = jr.restored;
  out.precision = r.precision;
  out.packed.reserve(packs.index.size());
  for (const auto &kv : packs.index) {
    out.packed.push_back(kv.first);
  }
  out.where.assign(packs.where.begin(), packs.where.end());
  return out;
}

void validate_nodes(const Json &nodes, const Json *previous, int depth) {
  Replay probe;
  probe.depth = depth;
  JournalRestore jr(probe, nullptr);
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    if (previous && previous->is_array() && i < previous->size() && (*previous)[i] == nodes[i]) {
      continue;
    }
    (void)jr.restore_layer(nodes[i]);
  }
}

void validate_channels(const Json &channels) {
  Replay probe;
  JournalRestore jr(probe, nullptr);
  DocState state;
  jr.restore_channels(state, channels);
}

void validate_paths(const Json &paths) {
  Replay probe;
  JournalRestore jr(probe, nullptr);
  DocState state;
  jr.restore_paths(state, paths);
}

void validate_document_fields(const Json &guides, const Json &light, const Json &duotone, const Json *psd_kept) {
  (void)parse_guides(guides.is_null() ? Json::object() : guides);
  (void)number_or(light, "angle", 120.0);
  (void)number_or(light, "altitude", 30.0);
  if (duotone.is_array() && !duotone.empty()) {
    (void)parse_duotone_inks(duotone, "duotone");
  }
  if (psd_kept && !psd_kept->is_null()) {
    const KeptLoader none = [](const std::string &, std::size_t) { return KeptBytes(); };
    (void)parse_doc_kept(*psd_kept, none);
  }
}

}
}
