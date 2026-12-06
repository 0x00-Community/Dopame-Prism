#include "op_context_internal.hpp"

#include "editor/document/args/fill_layer_args.hpp"
#include "editor/document/args/shape_args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/vector_mask.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/style/fill_layer.hpp"
#include "editor/operators/style/shape.hpp"

#include <algorithm>
#include <map>

namespace editor {

namespace ops {

namespace {

void op_shape_create(OpContext &c, const Json &args) {
  Layer layer;
  layer.id = new_layer_id(c);
  layer.shape = parse_shape(require_field(args, "shape"));
  const ShapeLayerKind k = layer.shape->kind;
  layer.name = get_string_or(args, "name",
                             k == ShapeLayerKind::Ellipse       ? "Ellipse"
                             : k == ShapeLayerKind::RoundedRect ? "Rounded Rectangle"
                             : k == ShapeLayerKind::Polygon     ? "Polygon"
                             : k == ShapeLayerKind::Line        ? "Line"
                             : k == ShapeLayerKind::Triangle    ? "Triangle"
                                                                : "Rectangle");
  layer.raster = render_shape(*layer.shape, c.state.width, c.state.height, c.pool);
  std::size_t index = insert_index(c, args);
  layer.parent = parent_for_insert(c.state, index);
  c.touched.insert(layer.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(index), std::move(layer));
}

void op_shape_update(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  Layer &layer = c.state.layers[idx];
  if (!layer.shape) {
    fail(StatusCode::InvalidArgument, "layer " + layer.id + " is not a shape layer");
  }
  if (layer_locked(c, idx, kLockPixels)) {
    fail(StatusCode::InvalidArgument, "the layer's pixels are locked");
  }
  set_shape(c, idx, parse_shape(require_field(args, "shape")));
}

FillLayerSpec parse_fill_with_pattern(OpContext &c, const Json &fill, const FillLayerSpec *old) {
  FillLayerSpec spec = parse_fill_layer(fill);
  if (spec.kind != FillLayerKind::Pattern) {
    return spec;
  }
  if (!has_field(fill, "binary_index")) {
    if (old && old->kind == FillLayerKind::Pattern && old->pattern && old->pattern_w == spec.pattern_w &&
        old->pattern_h == spec.pattern_h) {
      spec.pattern = old->pattern;
      return spec;
    }
    fail(StatusCode::InvalidArgument, "fill.binary_index: a new pattern needs its pixels");
  }
  const BinarySlice &slice = request_binary(c, fill);
  const std::size_t stride = static_cast<std::size_t>(spec.pattern_w) * 4;
  if (slice.size != stride * static_cast<std::size_t>(spec.pattern_h)) {
    fail(StatusCode::InvalidArgument, "the pattern binary must hold w * h * 4 bytes");
  }
  auto pattern = std::make_shared<Raster>(spec.pattern_w, spec.pattern_h);
  write_pixels(*pattern, 0, 0, slice.data, spec.pattern_w, spec.pattern_h, stride, c.pool);
  spec.pattern = std::move(pattern);
  return spec;
}

void op_fill_layer_create(OpContext &c, const Json &args) {
  Layer layer;
  layer.id = new_layer_id(c);
  layer.fill_layer = parse_fill_with_pattern(c, require_field(args, "fill"), nullptr);
  const FillLayerKind kind = layer.fill_layer->kind;
  layer.name = get_string_or(args, "name",
                             kind == FillLayerKind::Solid      ? "Color Fill"
                             : kind == FillLayerKind::Gradient ? "Gradient Fill"
                                                               : "Pattern Fill");
  layer.raster = render_fill_layer(*layer.fill_layer, c.state.width, c.state.height, c.pool);
  if (has_field(args, "vector_mask")) {
    layer.vmask = parse_vector_mask(args.at("vector_mask"));
    c.mask_rects[layer.id] = canvas_of(c.state);
  }
  if (selection_of(c.state)) {
    layer.mask = make_layer_mask(MaskSource::Selection, c.state.selection, c.state.width, c.state.height, c.pool);
  }
  std::size_t index = insert_index(c, args);
  layer.parent = parent_for_insert(c.state, index);
  c.touched.insert(layer.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(index), std::move(layer));
}

void op_fill_layer_update(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  Layer &layer = c.state.layers[idx];
  if (!layer.fill_layer) {
    fail(StatusCode::InvalidArgument, "layer " + layer.id + " is not a fill layer");
  }
  if (layer_locked(c, idx, kLockPixels)) {
    fail(StatusCode::InvalidArgument, "the layer's pixels are locked");
  }
  const FillLayerSpec old = *layer.fill_layer;
  layer.fill_layer = parse_fill_with_pattern(c, require_field(args, "fill"), &old);
  layer.raster = render_fill_layer(*layer.fill_layer, c.state.width, c.state.height, c.pool);
  ++layer.fill_layer_version;
  add_rect(c, layer.id, canvas_of(c.state));
}

}

void settle_shapes_in_pixels(OpContext &c, const DocState &before) {
  const auto baked = [](const Layer &l) { return l.vmask && l.vmask->in_pixels; };
  if (std::none_of(before.layers.begin(), before.layers.end(), baked)) {
    return;
  }
  std::map<std::string, const Layer *> was_of;
  for (const Layer &l : before.layers) {
    if (baked(l)) {
      was_of[l.id] = &l;
    }
  }
  const IRect canvas = canvas_of(c.state);
  for (Layer &layer : c.state.layers) {
    const auto it = was_of.find(layer.id);
    if (it == was_of.end()) {
      continue;
    }
    const Layer &was = *it->second;
    const bool refilled = layer.fill_layer && layer.fill_layer_version != was.fill_layer_version;
    const auto touched = c.rects.find(layer.id);
    const bool same_fill = static_cast<bool>(layer.fill_layer) == static_cast<bool>(was.fill_layer) && !refilled;
    const bool kept = baked(layer) && same_fill && layer.vmask->enabled == was.vmask->enabled &&
                      same_vector_geometry(*layer.vmask, *was.vmask) &&
                      (touched == c.rects.end() || touched->second.empty());
    if (kept) {
      continue;
    }
    const FillLayerSpec *spec = layer.fill_layer ? &*layer.fill_layer : was.fill_layer ? &*was.fill_layer : nullptr;
    if (spec && !refilled) {
      layer.raster = render_fill_layer(*spec, c.state.width, c.state.height, c.pool);
      layer.outside.reset();
      add_rect(c, layer.id, canvas);
    }
    if (layer.vmask) {
      layer.vmask->in_pixels = false;
      IRect &slot = c.mask_rects[layer.id];
      slot = unite(slot, canvas);
    }
  }
}

void set_shape(OpContext &c, std::size_t idx, const ShapeSpec &shape) {
  Layer &layer = c.state.layers[idx];
  const IRect before = layer.raster.bounds();
  install_render(c, layer, shape_bounds(shape), [&](const IRect &frame) {
    ShapeSpec local = shape;
    local.x -= frame.x;
    local.y -= frame.y;
    return render_shape(local, frame.w, frame.h, c.pool);
  });
  const IRect rect = unite(before, layer.raster.bounds());
  layer.shape = shape;
  ++layer.shape_version;
  if (!rect.empty()) {
    add_rect(c, layer.id, rect);
  }
}

void add_shape_ops(OpTable &table) {
  table.insert(table.end(), {
      {"shape.create", adapt<&op_shape_create>(), {"index", "name", "shape"}, no_binary},
      {"shape.update", op_shape_update, {"shape"}, no_binary},
      {"fill_layer.create", adapt<&op_fill_layer_create>(), {"fill", "index", "name", "vector_mask"}, one_binary},
      {"fill_layer.update", op_fill_layer_update, {"fill"}, one_binary},
  });
}

}

}
