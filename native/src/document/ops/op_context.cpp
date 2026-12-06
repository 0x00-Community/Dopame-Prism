#include "op_context_internal.hpp"

#include "editor/document/layer_tree.hpp"

#include "editor/document/args/args.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/mask_transform.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/operators/style/smart_object.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace editor {

namespace ops {

namespace {

enum class ChannelTarget : std::uint8_t { Pixels, Mask, Alpha, FilterMask };

constexpr NameEntry<ChannelTarget> kChannelTargets[] = {
    {"pixels", ChannelTarget::Pixels},
    {"mask", ChannelTarget::Mask},
    {"alpha", ChannelTarget::Alpha},
    {"filter_mask", ChannelTarget::FilterMask}};

constexpr NameEntry<bool> kSampleSources[] = {{"layer", false}, {"composite", true}};

constexpr NameEntry<ShapeKind> kSelectionShapes[] = {
    {"rect", ShapeKind::Rect}, {"ellipse", ShapeKind::Ellipse}, {"polygon", ShapeKind::Polygon}, {"all", ShapeKind::All}};

}

std::size_t no_binary(const Json &) { return 0; }

std::size_t one_binary(const Json &) { return 1; }

KeyList with_keys(KeyList base, std::initializer_list<const char *> more) {
  base.insert(base.end(), more.begin(), more.end());
  return base;
}

IRect canvas_of(const DocState &state) { return {0, 0, state.width, state.height}; }

const Mask *selection_of(const DocState &state) {
  const Mask *m = state.selection.get();
  return m && m->width() == state.width && m->height() == state.height ? m : nullptr;
}

std::size_t target_index(OpContext &c, const Json &op) {
  if (!has_field(op, "target_id")) {
    fail(StatusCode::InvalidArgument, "target_id is required");
  }
  const Json &t = op["target_id"];
  if (!t.is_string()) {
    fail(StatusCode::InvalidArgument, "target_id must be a string");
  }
  int idx = find_layer(c.state, t.get<std::string>());
  if (idx < 0) {
    fail(StatusCode::NotFound, "layer " + t.get<std::string>() + " not found");
  }
  c.touched.insert(c.state.layers[static_cast<std::size_t>(idx)].id);
  return static_cast<std::size_t>(idx);
}

void add_rect(OpContext &c, const std::string &id, const IRect &rect) {
  if (rect.empty()) {
    c.warnings.push_back(c.prefix + "no pixels affected");
    return;
  }
  IRect &slot = c.rects[id];
  slot = unite(slot, rect);
}

void add_mask_rect(OpContext &c, const std::string &id, const IRect &rect) {
  if (rect.empty()) {
    c.warnings.push_back(c.prefix + "no mask values affected");
    return;
  }
  IRect &slot = c.mask_rects[id];
  slot = unite(slot, rect);
}

void add_channel_rect(OpContext &c, const std::string &channel_id, const IRect &rect) {
  add_mask_rect(c, channel_key(channel_id), rect);
}

AlphaChannel *alpha_target(OpContext &c, const Json &args) {
  if (get_string_or(args, "channel", "pixels") != "alpha") {
    return nullptr;
  }
  const std::string id = get_string(args, "channel_id");
  const int idx = find_channel(c.state, id);
  if (idx < 0) {
    fail(StatusCode::NotFound, "channel " + id + " not found");
  }
  return &c.state.channels[static_cast<std::size_t>(idx)];
}

Mask channel_grid(const LayerMask &channel, ThreadPool &pool) {
  Mask out = *channel.grid;
  if (channel.value == 0) {
    return out;
  }
  const std::size_t count = static_cast<std::size_t>(out.tiles_x()) * static_cast<std::size_t>(out.tiles_y());
  pool.parallel_for(count, [&](std::size_t i) {
    const int tx = static_cast<int>(i % static_cast<std::size_t>(out.tiles_x()));
    const int ty = static_cast<int>(i / static_cast<std::size_t>(out.tiles_x()));
    if (out.tile(tx, ty)) {
      return;
    }
    out.set_tile(tx, ty,
                 channel.value == 255 ? full_mask_tile() : editable_mask_tile(*channel.grid, channel.value, tx, ty));
  });
  return out;
}

bool composite_sample(const Json &args, const char *fallback) {
  return name_to_enum(get_string_or(args, "sample", fallback), kSampleSources, "sample", true);
}

bool mask_channel(const Json &args) {
  const ChannelTarget channel = name_to_enum(get_string_or(args, "channel", "pixels"), kChannelTargets, "channel", true);
  if (channel == ChannelTarget::Alpha) {
    fail(StatusCode::Unsupported, "this op does not work on alpha channels yet");
  }
  return channel == ChannelTarget::Mask || channel == ChannelTarget::FilterMask;
}

void pixels_only(const Json &args) {
  if (mask_channel(args)) {
    fail(StatusCode::InvalidArgument, "channel \"mask\" is not supported by this op");
  }
}

LayerMask &mask_for(OpContext &c, std::size_t idx) {
  Layer &layer = c.state.layers[idx];
  if (!layer.mask) {
    fail(StatusCode::NotFound, "layer " + layer.id + " has no mask");
  }
  require_unlocked(c, idx);
  return *layer.mask;
}

LayerMask &mask_for(OpContext &c, std::size_t idx, const Json &args) {
  if (get_string_or(args, "channel", "pixels") == "filter_mask") {
    return filter_mask_for(c, idx);
  }
  return mask_for(c, idx);
}

const BinarySlice &request_binary(const OpContext &c, const Json &obj, const char *label) {
  const std::int64_t bi = get_int_or(obj, "binary_index", 0);
  if (bi < 0 || static_cast<std::size_t>(bi) >= c.binaries.size()) {
    fail(StatusCode::InvalidArgument, std::string(label) + " " + std::to_string(bi) + " has no binary in the request");
  }
  return c.binaries[static_cast<std::size_t>(bi)];
}

void require_raster(OpContext &c, std::size_t idx) {
  if (c.state.layers[idx].group) {
    fail(StatusCode::InvalidArgument, "the target is a layer group, which has no pixels");
  }
  if (c.state.layers[idx].text) {
    fail(StatusCode::InvalidArgument, "rasterize the type layer first");
  }
  if (c.state.layers[idx].adjust) {
    fail(StatusCode::InvalidArgument, "the target is an adjustment layer, which has no pixels");
  }
  if (c.state.layers[idx].shape) {
    fail(StatusCode::InvalidArgument, "rasterize the shape layer first");
  }
  if (c.state.layers[idx].smart) {
    fail(StatusCode::InvalidArgument, "rasterize the smart object first");
  }
  if (c.state.layers[idx].fill_layer) {
    fail(StatusCode::InvalidArgument, "rasterize the fill layer first");
  }
}

bool deep_layer(const OpContext &c, const Layer &layer) {
  return c.state.depth == 16 && layer.low.width() == layer.raster.width() && layer.low.height() == layer.raster.height();
}

bool layer_locked(const OpContext &c, std::size_t idx, std::uint8_t bit) {
  const Layer *layer = &c.state.layers[idx];
  while (true) {
    if (locked(*layer, bit)) {
      return true;
    }
    if (layer->parent.empty()) {
      return false;
    }
    const int p = find_layer(c.state, layer->parent);
    if (p < 0) {
      return false;
    }
    layer = &c.state.layers[static_cast<std::size_t>(p)];
  }
}

void require_paintable(OpContext &c, std::size_t idx) {
  require_raster(c, idx);
  if (layer_locked(c, idx, kLockPixels)) {
    fail(StatusCode::InvalidArgument, "the layer's pixels are locked");
  }
}

void require_movable(OpContext &c, std::size_t idx) {
  for (std::size_t i = subtree_start(c.state, idx); i <= idx; ++i) {
    if (layer_locked(c, i, kLockPosition)) {
      fail(StatusCode::InvalidArgument, "the layer's position is locked");
    }
  }
}

void require_unlocked(OpContext &c, std::size_t idx) {
  if (layer_locked(c, idx, kLockAll)) {
    fail(StatusCode::InvalidArgument, "the layer is locked");
  }
}

AlphaLock::AlphaLock(OpContext &c, std::size_t idx, Mode mode, bool deep) : c_(c), idx_(idx), deep_(deep) {
  Layer &layer = c.state.layers[idx];
  if (!layer_locked(c, idx, kLockTransparent)) {
    return;
  }
  active_ = true;
  original_ = layer.raster;
  if (deep_) {
    open_deep(mode);
    return;
  }
  if (mode == Mode::Restore) {
    return;
  }
  const std::size_t count =
      static_cast<std::size_t>(layer.raster.tiles_x()) * static_cast<std::size_t>(layer.raster.tiles_y());
  c.pool.parallel_for(count, [&](std::size_t i) {
    const int tx = static_cast<int>(i % static_cast<std::size_t>(layer.raster.tiles_x()));
    const int ty = static_cast<int>(i / static_cast<std::size_t>(layer.raster.tiles_x()));
    const Tile *t = layer.raster.tile(tx, ty);
    if (!t) {
      return;
    }
    bool opaque = true;
    for (std::size_t p = 0; p < static_cast<std::size_t>(kTileSize) * kTileSize && opaque; ++p) {
      opaque = t->px[p * 4 + 3] == 255;
    }
    if (opaque) {
      return;
    }
    TilePtr copy = clone_tile(*t);
    for (std::size_t p = 0; p < static_cast<std::size_t>(kTileSize) * kTileSize; ++p) {
      copy->px[p * 4 + 3] = 255;
    }
    update_tile_bounds(*copy);
    layer.raster.set_tile(tx, ty, std::move(copy));
  });
}

void AlphaLock::open_deep(Mode mode) {
  Layer &layer = c_.state.layers[idx_];
  original_low_ = layer.low;
  if (mode == Mode::Restore) {
    return;
  }
  Raster &raster = layer.raster;
  Raster &low = layer.low;
  const std::size_t count = static_cast<std::size_t>(raster.tiles_x()) * static_cast<std::size_t>(raster.tiles_y());
  const std::size_t pixels = static_cast<std::size_t>(kTileSize) * kTileSize;
  c_.pool.parallel_for(count, [&](std::size_t i) {
    const int tx = static_cast<int>(i % static_cast<std::size_t>(raster.tiles_x()));
    const int ty = static_cast<int>(i / static_cast<std::size_t>(raster.tiles_x()));
    const Tile *h = raster.tile(tx, ty);
    if (!h) {
      return;
    }
    const Tile *l = low.tile(tx, ty);
    bool opaque = true;
    for (std::size_t p = 0; p < pixels && opaque; ++p) {
      opaque = h->px[p * 4 + 3] == 255 && (!l || l->px[p * 4 + 3] == 255);
    }
    if (opaque) {
      return;
    }
    TilePtr hi = clone_tile(*h);
    TilePtr lo = l ? clone_tile(*l) : nullptr;
    for (std::size_t p = 0; p < pixels; ++p) {
      hi->px[p * 4 + 3] = 255;
      if (lo) {
        lo->px[p * 4 + 3] = 255;
      }
    }
    update_tile_bounds(*hi);
    raster.set_tile(tx, ty, std::move(hi));
    if (lo) {
      update_tile_bounds(*lo);
      low.set_tile(tx, ty, std::move(lo));
    }
  });
}

void AlphaLock::finish_deep() {
  Raster &raster = c_.state.layers[idx_].raster;
  Raster &low = c_.state.layers[idx_].low;
  const std::size_t count = static_cast<std::size_t>(raster.tiles_x()) * static_cast<std::size_t>(raster.tiles_y());
  const std::size_t pixels = static_cast<std::size_t>(kTileSize) * kTileSize;
  c_.pool.parallel_for(count, [&](std::size_t i) {
    const int tx = static_cast<int>(i % static_cast<std::size_t>(raster.tiles_x()));
    const int ty = static_cast<int>(i / static_cast<std::size_t>(raster.tiles_x()));
    const TilePtr &bh = original_.tile_ptr(tx, ty);
    const TilePtr &bl = original_low_.tile_ptr(tx, ty);
    const TilePtr &ah = raster.tile_ptr(tx, ty);
    const TilePtr &al = low.tile_ptr(tx, ty);
    if (bh == ah && bl == al) {
      return;
    }
    if (!bh && !bl) {
      raster.set_tile(tx, ty, nullptr);
      low.set_tile(tx, ty, nullptr);
      return;
    }
    if (!ah && !al) {
      raster.set_tile(tx, ty, bh);
      low.set_tile(tx, ty, bl);
      return;
    }
    const TilePtr zero = bh && ah ? nullptr : make_zero_tile();
    const Tile &before_hi = bh ? *bh : *zero;
    const Tile &before_low = bl ? *bl : before_hi;
    const Tile &after_hi = ah ? *ah : *zero;
    TilePtr hi = clone_tile(after_hi);
    TilePtr lo = clone_tile(al ? *al : after_hi);
    for (std::size_t p = 0; p < pixels; ++p) {
      if (before_hi.px[p * 4 + 3] == 0 && before_low.px[p * 4 + 3] == 0) {
        std::memcpy(hi->px + p * 4, before_hi.px + p * 4, 4);
        std::memcpy(lo->px + p * 4, before_low.px + p * 4, 4);
      } else {
        hi->px[p * 4 + 3] = before_hi.px[p * 4 + 3];
        lo->px[p * 4 + 3] = before_low.px[p * 4 + 3];
      }
    }
    const bool hi_empty = update_tile_bounds(*hi);
    const bool lo_empty = update_tile_bounds(*lo);
    raster.set_tile(tx, ty, hi_empty ? nullptr : std::move(hi));
    low.set_tile(tx, ty, hi_empty && lo_empty ? nullptr : std::move(lo));
  });
  active_ = false;
}

void AlphaLock::finish() {
  if (!active_) {
    return;
  }
  if (deep_) {
    finish_deep();
    return;
  }
  Raster &raster = c_.state.layers[idx_].raster;
  const std::size_t count = static_cast<std::size_t>(raster.tiles_x()) * static_cast<std::size_t>(raster.tiles_y());
  c_.pool.parallel_for(count, [&](std::size_t i) {
    const int tx = static_cast<int>(i % static_cast<std::size_t>(raster.tiles_x()));
    const int ty = static_cast<int>(i / static_cast<std::size_t>(raster.tiles_x()));
    const TilePtr &before = original_.tile_ptr(tx, ty);
    const TilePtr &after = raster.tile_ptr(tx, ty);
    if (before == after) {
      return;
    }
    if (!before) {
      raster.set_tile(tx, ty, nullptr);
      return;
    }
    if (!after) {
      raster.set_tile(tx, ty, before);
      return;
    }
    TilePtr out = clone_tile(*after);
    for (std::size_t p = 0; p < static_cast<std::size_t>(kTileSize) * kTileSize; ++p) {
      const std::uint8_t a = before->px[p * 4 + 3];
      if (a == 0) {
        std::memcpy(out->px + p * 4, before->px + p * 4, 4);
      } else {
        out->px[p * 4 + 3] = a;
      }
    }
    if (update_tile_bounds(*out)) {
      raster.set_tile(tx, ty, nullptr);
    } else {
      raster.set_tile(tx, ty, std::move(out));
    }
  });
  active_ = false;
}

void shift_anchor(Json &text, std::int64_t dx, std::int64_t dy) {
  auto shift = [](Json &v, std::int64_t d) {
    if (v.is_number_integer()) {
      v = v.get<std::int64_t>() + d;
    } else {
      v = v.get<double>() + static_cast<double>(d);
    }
  };
  shift(text["x"], dx);
  shift(text["y"], dy);
  if (text.contains("path") && text["path"].contains("subpaths")) {
    for (Json &sp : text["path"]["subpaths"]) {
      for (Json &anchor : sp["anchors"]) {
        for (std::size_t i = 0; i < anchor.size(); ++i) {
          anchor[i] = anchor[i].get<double>() + static_cast<double>(i % 2 == 0 ? dx : dy);
        }
      }
    }
  }
}

std::string new_layer_id(OpContext &c) { return "L" + std::to_string(++c.next_layer_id); }

std::size_t insert_index(OpContext &c, const Json &args) {
  std::int64_t n = static_cast<std::int64_t>(c.state.layers.size());
  return static_cast<std::size_t>(has_field(args, "index") ? get_int_in(args, "index", 0, n) : n);
}

std::string insert_parent(OpContext &c, const Json &args, std::size_t index) {
  if (!has_field(args, "parent") || args["parent"].is_null()) {
    return parent_for_insert(c.state, index);
  }
  const std::string parent = get_string(args, "parent");
  const int p = find_layer(c.state, parent);
  if (p < 0 || !c.state.layers[static_cast<std::size_t>(p)].group) {
    fail(StatusCode::InvalidArgument, "parent " + parent + " is not a layer group");
  }
  const std::size_t at = static_cast<std::size_t>(p);
  if (index < subtree_start(c.state, at) || index > at) {
    fail(StatusCode::InvalidArgument, "index is not inside group " + parent);
  }
  return parent;
}

void translate_layer(OpContext &c, std::size_t idx, std::int64_t dx, std::int64_t dy) {
  Layer &layer = c.state.layers[idx];
  dx = std::clamp<std::int64_t>(dx, -static_cast<std::int64_t>(c.state.width) - kMaxOffCanvas,
                                c.state.width + kMaxOffCanvas);
  dy = std::clamp<std::int64_t>(dy, -static_cast<std::int64_t>(c.state.height) - kMaxOffCanvas,
                                c.state.height + kMaxOffCanvas);
  const int x = static_cast<int>(dx);
  const int y = static_cast<int>(dy);
  if (x == 0 && y == 0) {
    add_rect(c, layer.id, {});
    return;
  }
  if (layer.text) {
    shift_anchor(*layer.text, dx, dy);
  }
  const bool mask_moved = shift_mask_plane(c, layer, x, y);
  if (layer.smart) {
    Projective t;
    t.m[2] = static_cast<double>(dx);
    t.m[5] = static_cast<double>(dy);
    set_smart(c, idx, compose(t, layer.smart->matrix), &t);
    return;
  }
  if (layer.shape) {
    ShapeSpec moved = *layer.shape;
    moved.x += static_cast<double>(dx);
    moved.y += static_cast<double>(dy);
    set_shape(c, idx, moved);
    return;
  }
  if (!shift_pixel_plane(c, layer, x, y) && !mask_moved) {
    add_rect(c, layer.id, {});
  }
}

std::vector<CompositeLayer> composite_layers(const DocState &state) { return composite_program(state); }

SelectionShape parse_selection_shape(const Json &args) {
  const Json &shape = require_object(args, "shape");
  SelectionShape out;
  out.kind = name_to_enum(get_string(shape, "kind"), kSelectionShapes, "shape.kind", true);
  if (out.kind == ShapeKind::All) {
    return out;
  }
  if (out.kind == ShapeKind::Rect || out.kind == ShapeKind::Ellipse) {
    out.x = finite_coordinate(require_field(shape, "x"), "x");
    out.y = finite_coordinate(require_field(shape, "y"), "y");
    out.w = finite_coordinate(require_field(shape, "w"), "w");
    out.h = finite_coordinate(require_field(shape, "h"), "h");
    if (out.w <= 0.0 || out.h <= 0.0) {
      fail(StatusCode::InvalidArgument, "shape: w and h must be > 0");
    }
    return out;
  }
  const Json &points = require_field(shape, "points");
  if (!points.is_array() || points.size() % 2 != 0 || points.size() < 6) {
    fail(StatusCode::InvalidArgument, "shape.points must be [x0, y0, x1, y1, ...] with at least 3 points");
  }
  out.points.reserve(points.size());
  for (const Json &v : points) {
    out.points.push_back(finite_coordinate(v, "points"));
  }
  return out;
}

std::size_t source_layer(OpContext &c, const Json &op) {
  if (!has_field(op, "target_id")) {
    fail(StatusCode::InvalidArgument, "target_id is required");
  }
  const Json &t = op["target_id"];
  if (!t.is_string()) {
    fail(StatusCode::InvalidArgument, "target_id must be a string");
  }
  int idx = find_layer(c.state, t.get<std::string>());
  if (idx < 0) {
    fail(StatusCode::NotFound, "layer " + t.get<std::string>() + " not found");
  }
  if (c.state.layers[static_cast<std::size_t>(idx)].group) {
    fail(StatusCode::InvalidArgument, "the source is a layer group, which has no pixels");
  }
  if (c.state.layers[static_cast<std::size_t>(idx)].adjust) {
    fail(StatusCode::InvalidArgument, "the source is an adjustment layer, which has no pixels");
  }
  return static_cast<std::size_t>(idx);
}

}

}
