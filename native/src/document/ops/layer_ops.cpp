#include "op_context.hpp"

#include "editor/adjust_args.hpp"
#include "editor/args.hpp"
#include "editor/blend.hpp"
#include "editor/layer_mask.hpp"
#include "editor/layer_tree.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/style_args.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <unordered_map>

#include "layer_ops_internal.hpp"

namespace editor {

namespace ops {

using namespace layer_internal;

namespace {

void op_layer_create(OpContext &c, const Json &args) {
  Layer layer;
  layer.id = new_layer_id(c);
  layer.name = get_string_or(args, "name", "Layer " + std::to_string(c.state.layers.size() + 1));
  layer.raster = Raster(c.state.width, c.state.height);
  std::size_t index = insert_index(c, args);
  layer.parent = parent_for_insert(c.state, index);
  if (has_field(args, "fill")) {
    fill_raw(layer.raster, parse_color(args["fill"], 4, "fill"));
  }
  c.touched.insert(layer.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(index), std::move(layer));
}

// Layer > New Adjustment Layer: like Photoshop, the new layer comes with a
// reveal-all mask so the adjustment can be painted out.
void op_adjustment_create(OpContext &c, const Json &args) {
  Layer layer;
  layer.id = new_layer_id(c);
  layer.adjust = parse_adjust(args);
  layer.name = get_string_or(args, "name", adjust_kind_name(layer.adjust->kind));
  layer.raster = Raster(c.state.width, c.state.height);
  layer.mask = make_layer_mask(MaskSource::RevealAll, nullptr, c.state.width, c.state.height, c.pool);
  std::size_t index = insert_index(c, args);
  layer.parent = parent_for_insert(c.state, index);
  c.touched.insert(layer.id);
  c.mask_rects[layer.id] = canvas_of(c.state);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(index), std::move(layer));
}

void op_adjustment_update(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  Layer &layer = c.state.layers[idx];
  if (!layer.adjust) {
    fail(StatusCode::InvalidArgument, "layer " + layer.id + " is not an adjustment layer");
  }
  require_unlocked(c, idx);
  AdjustParams params = parse_adjust(args);
  if (params.kind != layer.adjust->kind) {
    fail(StatusCode::InvalidArgument, std::string("kind: this layer is a ") + adjust_kind_name(layer.adjust->kind) +
                                          " adjustment and cannot change kind");
  }
  layer.adjust = params;
  ++layer.adjust_version;
}

void op_layer_delete(OpContext &c, const Json &op) {
  std::size_t idx = target_index(c, op);
  const std::size_t start = subtree_start(c.state, idx);
  std::size_t remaining = 0;
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    if ((i < start || i > idx) && !c.state.layers[i].group) {
      ++remaining;
    }
  }
  if (remaining == 0) {
    fail(StatusCode::InvalidArgument, "the last layer cannot be deleted");
  }
  for (std::size_t i = start; i <= idx; ++i) {
    forget(c, c.state.layers[i].id);
  }
  c.state.layers.erase(c.state.layers.begin() + static_cast<std::ptrdiff_t>(start),
                       c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx) + 1);
}

void op_layer_duplicate(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  const std::size_t start = subtree_start(c.state, idx);
  std::vector<Layer> copies(c.state.layers.begin() + static_cast<std::ptrdiff_t>(start),
                            c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx) + 1);
  std::unordered_map<std::string, std::string> renamed;
  for (Layer &l : copies) {
    const std::string fresh = new_layer_id(c);
    renamed[l.id] = fresh;
    l.id = fresh;
    c.touched.insert(fresh);
  }
  for (Layer &l : copies) {
    if (auto it = renamed.find(l.parent); it != renamed.end()) {
      l.parent = it->second;
    }
  }
  copies.back().name = get_string_or(args, "name", c.state.layers[idx].name + " copy");
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx + 1),
                        std::make_move_iterator(copies.begin()), std::make_move_iterator(copies.end()));
}

// Layer > New > Layer via Copy / Layer via Cut: the target's pixels under the selection
// (alpha times coverage) on a new layer just above it; Cut also removes them from the
// target (cleared, or `fill` composited at the coverage, as pixels.move does on the
// Background). Without a selection Layer via Copy copies all the pixels.
void op_layer_via_copy(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_raster(c, idx);
  const bool cut = get_bool_or(args, "cut", false);
  const bool has_fill = has_field(args, "fill") && !args["fill"].is_null();
  const Rgba8 fill = has_fill ? parse_color(args["fill"], 4, "fill") : Rgba8{};
  const SelectionPtr selection = selection_of(c.state) ? c.state.selection : nullptr;
  if (cut) {
    if (!selection) {
      fail(StatusCode::InvalidArgument, "Layer via Cut needs a selection");
    }
    require_paintable(c, idx);
    if (layer_locked(c, idx, kLockTransparent) && !has_fill) {
      fail(StatusCode::InvalidArgument, "the layer's transparent pixels are locked");
    }
  }
  Layer &src = c.state.layers[idx];
  Layer layer;
  layer.id = new_layer_id(c);
  layer.name = get_string_or(args, "name", "Layer");
  layer.parent = src.parent;
  layer.raster = Raster(c.state.width, c.state.height);
  merge_onto(layer.raster, src.raster, 1.0f, BlendMode::Normal, c.pool, selection.get(), 0);
  if (layer.raster.bounds().empty()) {
    fail(StatusCode::InvalidArgument, "the selected area is empty");
  }
  if (cut) {
    const IRect at = intersect(selection->bounds(), canvas_of(c.state));
    add_rect(c, src.id,
             has_fill ? fill_over(src.raster, at, fill, c.pool, selection.get())
                      : clear_pixels(src.raster, at, c.pool, selection.get()));
  }
  c.touched.insert(layer.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx + 1), std::move(layer));
}

void op_layer_translate(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  const std::int64_t dx = get_int(args, "dx");
  const std::int64_t dy = get_int(args, "dy");
  require_movable(c, idx);
  // Groups have no pixels, but a group's mask moves with its contents.
  for (std::size_t i = subtree_start(c.state, idx); i <= idx; ++i) {
    if (!c.state.layers[i].group || c.state.layers[i].mask) {
      translate_layer(c, i, dx, dy);
    }
  }
}

// Layer > Layer Style: replaces the whole style (null removes it). Groups and
// adjustment layers have no pixels to derive effects from.
void op_layer_style_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_unlocked(c, idx);
  Layer &layer = c.state.layers[idx];
  if (layer.group || layer.adjust) {
    fail(StatusCode::Unsupported, "layer styles on groups and adjustment layers are not supported yet");
  }
  if (args.is_object() && args.contains("style") && args["style"].is_null()) {
    layer.style.reset();
  } else {
    layer.style = parse_style(require_field(args, "style"));
  }
  ++layer.style_version;
}

void op_layer_fill_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_unlocked(c, idx);
  c.state.layers[idx].fill = get_unit(args, "fill", 1.0, true);
}

void op_layer_rename(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  c.state.layers[idx].name = get_string(args, "name");
}

void op_layer_opacity_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_unlocked(c, idx);
  c.state.layers[idx].opacity = get_unit(args, "opacity", 1.0, true);
}

// Layers panel lock buttons: replaces all four locks (a missing field is unlocked).
void op_layer_locks_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  if (!args.is_object()) {
    fail(StatusCode::InvalidArgument, "args must be an object");
  }
  std::uint8_t locks = 0;
  const std::pair<const char *, std::uint8_t> names[] = {
      {"transparent", kLockTransparent}, {"pixels", kLockPixels}, {"position", kLockPosition}, {"all", kLockAll}};
  for (const auto &[name, bit] : names) {
    if (has_field(args, name) && get_bool(args, name)) {
      locks |= bit;
    }
  }
  c.state.layers[idx].locks = locks;
}

// Edit > Fade (protocol §5.15): the layer as History step `step` left it, faded back
// towards the state before that step. Normal: the premultiplied mix at `opacity`;
// another mode: the step's result blended over the previous pixels at `opacity`.
void op_history_fade(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  const std::int64_t step = get_int(args, "step");
  if (step < 1) {
    fail(StatusCode::InvalidArgument, "step must be a History step (1 or more)");
  }
  const DocState &before = history_state(c.doc, step - 1);
  const DocState &after = history_state(c.doc, step);
  Layer &layer = c.state.layers[idx];
  const int b = find_layer(before, layer.id);
  const int a = find_layer(after, layer.id);
  if (b < 0 || a < 0 || canvas_changed(before, c.state) || canvas_changed(after, c.state)) {
    fail(StatusCode::InvalidArgument, "Could not fade because the step did not change this layer's pixels.");
  }
  require_paintable(c, idx);
  const double opacity_arg = get_number(args, "opacity");
  if (!(opacity_arg >= 0.0 && opacity_arg <= 1.0)) {
    fail(StatusCode::InvalidArgument, "opacity must be between 0 and 1");
  }
  const float opacity = static_cast<float>(opacity_arg);
  BlendMode mode = BlendMode::Normal;
  if (has_field(args, "mode") && !parse_blend_mode(get_string(args, "mode"), mode)) {
    fail(StatusCode::InvalidArgument, "unknown blend mode");
  }
  const Raster &old_px = before.layers[static_cast<std::size_t>(b)].raster;
  const Raster &new_px = after.layers[static_cast<std::size_t>(a)].raster;
  const IRect rect = unite(unite(old_px.bounds(), new_px.bounds()), layer.raster.bounds());
  if (mode != BlendMode::Normal) {
    Raster out = old_px;
    merge_onto(out, new_px, opacity, mode, c.pool, nullptr, 255);
    layer.raster = std::move(out);
  } else if (!rect.empty()) {
    const std::size_t stride = static_cast<std::size_t>(rect.w) * 4;
    std::vector<std::uint8_t> o(stride * static_cast<std::size_t>(rect.h));
    std::vector<std::uint8_t> n(o.size());
    read_pixels(old_px, rect, o.data(), stride, c.pool);
    read_pixels(new_px, rect, n.data(), stride, c.pool);
    c.pool.parallel_for(static_cast<std::size_t>(rect.h), [&](std::size_t r) {
      for (int x = 0; x < rect.w; ++x) {
        std::uint8_t *p = o.data() + r * stride + static_cast<std::size_t>(x) * 4;
        const std::uint8_t *q = n.data() + r * stride + static_cast<std::size_t>(x) * 4;
        const float ao = unorm8(p[3]);
        const float an = unorm8(q[3]);
        const float am = ao + (an - ao) * opacity;
        for (int k = 0; k < 3; ++k) {
          const float v = unorm8(p[k]) * ao + (unorm8(q[k]) * an - unorm8(p[k]) * ao) * opacity;
          p[k] = am > 0.0f ? quantize8(std::min(v / am, 1.0f)) : 0;
        }
        p[3] = quantize8(am);
        if (p[3] == 0) {
          p[0] = p[1] = p[2] = 0;
        }
      }
    });
    write_pixels(layer.raster, rect.x, rect.y, o.data(), rect.w, rect.h, stride, c.pool);
  }
  add_rect(c, layer.id, rect);
}

// Layer > Create / Release Clipping Mask (protocol §6.3).
void op_layer_clip_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  Layer &layer = c.state.layers[idx];
  const bool clipped = get_bool(args, "clipped");
  if (clipped && layer.group) {
    fail(StatusCode::Unsupported, "a group cannot be clipped in this version");
  }
  layer.clipped = clipped;
}

void op_layer_visibility_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  c.state.layers[idx].visible = get_bool(args, "visible");
}

void op_layer_blend_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  const std::string name = get_string(args, "mode");
  require_unlocked(c, idx);
  Layer &layer = c.state.layers[idx];
  if (name == "pass-through") {
    if (!layer.group) {
      fail(StatusCode::InvalidArgument, "pass-through is only for layer groups");
    }
    layer.pass_through = true;
    return;
  }
  BlendMode mode;
  if (!parse_blend_mode(name, mode)) {
    fail(StatusCode::InvalidArgument, "unknown blend mode " + name);
  }
  layer.blend = mode;
  layer.pass_through = false;
}

}

void add_layer_ops(OpTable &table) {
  table.insert(
      table.end(),
      {
          {"layer.create", [](OpContext &c, const Json &, const Json &args) { op_layer_create(c, args); }, false},
          {"layer.via_copy", op_layer_via_copy, false},
          {"layer.delete", [](OpContext &c, const Json &op, const Json &) { op_layer_delete(c, op); }, false},
          {"layer.duplicate", op_layer_duplicate, false},
          {"layer.translate", op_layer_translate, false},
          {"adjustment.create", [](OpContext &c, const Json &, const Json &args) { op_adjustment_create(c, args); },
           false},
          {"adjustment.update", op_adjustment_update, false},
          {"layer.style.set", op_layer_style_set, false},
          {"layer.fill.set", op_layer_fill_set, false},
          {"layer.rename", op_layer_rename, false},
          {"layer.opacity.set", op_layer_opacity_set, false},
          {"layer.clip.set", op_layer_clip_set, false},
          {"history.fade", op_history_fade, false},
          {"layer.locks.set", op_layer_locks_set, false},
          {"layer.visibility.set", op_layer_visibility_set, false},
          {"layer.blend.set", op_layer_blend_set, false},
      });
}

}

}
