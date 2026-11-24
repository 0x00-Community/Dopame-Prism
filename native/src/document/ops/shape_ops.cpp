#include "op_context.hpp"

#include "editor/fill_layer_args.hpp"
#include "editor/layer_mask.hpp"
#include "editor/layer_tree.hpp"
#include "editor/shape_args.hpp"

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
  const std::int64_t bi = get_int(fill, "binary_index");
  if (bi < 0 || static_cast<std::size_t>(bi) >= c.binaries.size()) {
    fail(StatusCode::InvalidArgument, "binary_index " + std::to_string(bi) + " has no binary in the request");
  }
  const BinarySlice &slice = c.binaries[static_cast<std::size_t>(bi)];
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
  table.insert(
      table.end(),
      {
          {"shape.create", [](OpContext &c, const Json &, const Json &args) { op_shape_create(c, args); }, false},
          {"shape.update", op_shape_update, false},
          {"fill_layer.create", [](OpContext &c, const Json &, const Json &args) { op_fill_layer_create(c, args); },
           true},
          {"fill_layer.update", op_fill_layer_update, true},
      });
}

}

}
