#include "op_context.hpp"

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

}

void set_shape(OpContext &c, std::size_t idx, const ShapeSpec &shape) {
  Layer &layer = c.state.layers[idx];
  Raster raster = render_shape(shape, c.state.width, c.state.height, c.pool);
  const IRect rect = unite(layer.raster.bounds(), raster.bounds());
  layer.raster = std::move(raster);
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
          {"shape.update", [](OpContext &c, const Json &op, const Json &args) { op_shape_update(c, op, args); }, false},
      });
}

}

}
