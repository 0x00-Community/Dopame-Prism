#include "op_context.hpp"

#include "editor/layer_tree.hpp"

#include "editor/args.hpp"
#include "editor/layer_mask.hpp"
#include "editor/mask_transform.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace editor {

namespace ops {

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

bool mask_channel(const Json &args) {
  std::string channel = get_string_or(args, "channel", "pixels");
  if (channel == "pixels") {
    return false;
  }
  if (channel == "alpha") {
    fail(StatusCode::Unsupported, "this op does not work on alpha channels yet");
  }
  if (channel != "mask") {
    fail(StatusCode::InvalidArgument, "channel must be \"pixels\", \"mask\" or \"alpha\"");
  }
  return true;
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

AlphaLock::AlphaLock(OpContext &c, std::size_t idx, Mode mode) : c_(c), idx_(idx) {
  Layer &layer = c.state.layers[idx];
  if (!layer_locked(c, idx, kLockTransparent)) {
    return;
  }
  active_ = true;
  original_ = layer.raster;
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

void AlphaLock::finish() {
  if (!active_) {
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
}

std::string new_layer_id(OpContext &c) { return "L" + std::to_string(++c.next_layer_id); }

std::size_t insert_index(OpContext &c, const Json &args) {
  std::int64_t n = static_cast<std::int64_t>(c.state.layers.size());
  return static_cast<std::size_t>(has_field(args, "index") ? get_int_in(args, "index", 0, n) : n);
}

void translate_layer(OpContext &c, std::size_t idx, std::int64_t dx, std::int64_t dy) {
  Layer &layer = c.state.layers[idx];
  dx = std::clamp<std::int64_t>(dx, -static_cast<std::int64_t>(c.state.width) - kMaxOffCanvas,
                                c.state.width + kMaxOffCanvas);
  dy = std::clamp<std::int64_t>(dy, -static_cast<std::int64_t>(c.state.height) - kMaxOffCanvas,
                                c.state.height + kMaxOffCanvas);
  if (dx == 0 && dy == 0) {
    add_rect(c, layer.id, {});
    return;
  }
  if (layer.text) {
    shift_anchor(*layer.text, dx, dy);
  }
  if (layer.smart) {
    Projective t;
    t.m[2] = static_cast<double>(dx);
    t.m[5] = static_cast<double>(dy);
    if (layer.mask) {
      const IRect stored = stored_bounds(*layer.mask->grid);
      if (!stored.empty()) {
        layer.mask->grid = shift_mask(*layer.mask->grid, layer.mask->value, c.state.width, c.state.height,
                                      static_cast<int>(dx), static_cast<int>(dy), c.pool);
        add_mask_rect(c, layer.id,
                      unite(stored, intersect({stored.x + static_cast<int>(dx), stored.y + static_cast<int>(dy),
                                               stored.w, stored.h},
                                              canvas_of(c.state))));
      }
    }
    set_smart(c, idx, compose(t, layer.smart->matrix));
    return;
  }
  if (layer.shape) {
    layer.shape->x += static_cast<double>(dx);
    layer.shape->y += static_cast<double>(dy);
    ++layer.shape_version;
  }
  bool moved_mask = false;
  if (layer.mask) {
    const Mask &grid = *layer.mask->grid;
    IRect stored = stored_bounds(grid);
    if (!stored.empty()) {
      layer.mask->grid = shift_mask(grid, layer.mask->value, c.state.width, c.state.height, static_cast<int>(dx),
                                    static_cast<int>(dy), c.pool);
      IRect shifted = intersect({stored.x + static_cast<int>(dx), stored.y + static_cast<int>(dy), stored.w, stored.h},
                                canvas_of(c.state));
      add_mask_rect(c, layer.id, unite(stored, shifted));
      moved_mask = true;
    }
  }
  IRect before = layer.raster.bounds();
  if (content_bounds(layer.raster, layer.outside).empty() || layer.fill_layer) {
    if (!moved_mask) {
      add_rect(c, layer.id, {});
    }
    return;
  }
  const Raster old = layer.raster;
  const bool far = std::llabs(dx) >= c.state.width || std::llabs(dy) >= c.state.height;
  layer.raster = far ? Raster(c.state.width, c.state.height)
                     : translate_raster(old, static_cast<int>(dx), static_cast<int>(dy), c.pool);
  layer.outside = relayout(old, layer.outside, layer.raster, static_cast<int>(dx), static_cast<int>(dy), c.pool);
  add_rect(c, layer.id, unite(before, layer.raster.bounds()));
}

std::vector<CompositeLayer> composite_layers(const DocState &state) { return composite_program(state); }

double finite_coordinate(const Json &value, const char *key) {
  double v = as_number(value, key);
  if (std::fabs(v) > 1.0e7) {
    fail(StatusCode::InvalidArgument, std::string(key) + ": must be within +-1e7");
  }
  return v;
}

}

}
