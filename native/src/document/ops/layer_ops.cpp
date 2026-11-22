#include "op_context.hpp"

#include "editor/args.hpp"
#include "editor/blend.hpp"
#include "editor/layer_mask.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"

namespace editor {

namespace ops {

namespace {

void op_layer_create(OpContext &c, const Json &args) {
  Layer layer;
  layer.id = new_layer_id(c);
  layer.name = get_string_or(args, "name", "Layer " + std::to_string(c.state.layers.size() + 1));
  layer.raster = Raster(c.state.width, c.state.height);
  std::size_t index = insert_index(c, args);
  if (has_field(args, "fill")) {
    fill_raw(layer.raster, parse_color(args["fill"], 4, "fill"));
  }
  c.touched.insert(layer.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(index), std::move(layer));
}

void op_layer_delete(OpContext &c, const Json &op) {
  std::size_t idx = target_index(c, op);
  if (c.state.layers.size() <= 1) {
    fail(StatusCode::InvalidArgument, "the last layer cannot be deleted");
  }
  std::string id = c.state.layers[idx].id;
  c.state.layers.erase(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx));
  c.rects.erase(id);
  c.mask_rects.erase(id);
  c.touched.erase(id);
}

void op_layer_duplicate(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  Layer copy = c.state.layers[idx];
  copy.id = new_layer_id(c);
  copy.name = get_string_or(args, "name", c.state.layers[idx].name + " copy");
  c.touched.insert(copy.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx + 1), std::move(copy));
}

void op_layer_reorder(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  std::size_t to =
      static_cast<std::size_t>(get_int_in(args, "index", 0, static_cast<std::int64_t>(c.state.layers.size()) - 1));
  if (to == idx) {
    return;
  }
  Layer moved = std::move(c.state.layers[idx]);
  c.state.layers.erase(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx));
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(to), std::move(moved));
}

void op_layer_translate(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  translate_layer(c, idx, get_int(args, "dx"), get_int(args, "dy"));
}

void op_layer_merge_down(OpContext &c, const Json &op) {
  std::size_t idx = target_index(c, op);
  if (idx == 0) {
    fail(StatusCode::InvalidArgument, "the bottom layer has no layer below");
  }
  Layer &upper = c.state.layers[idx];
  Layer &lower = c.state.layers[idx - 1];
  c.touched.insert(lower.id);
  lower.text.reset();
  IRect rect;
  if (upper.visible && upper.opacity > 0.0) {
    const LayerMask *mask = upper.mask && upper.mask->enabled ? &*upper.mask : nullptr;
    rect = merge_onto(lower.raster, upper.raster, static_cast<float>(upper.opacity), upper.blend, c.pool,
                      mask ? mask->grid.get() : nullptr, mask ? mask->value : 255);
  }
  add_rect(c, lower.id, rect);
  std::string id = upper.id;
  c.state.layers.erase(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx));
  c.rects.erase(id);
  c.mask_rects.erase(id);
  c.touched.erase(id);
}

void op_layer_rename(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  c.state.layers[idx].name = get_string(args, "name");
}

void op_layer_opacity_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  c.state.layers[idx].opacity = get_unit(args, "opacity", 1.0, true);
}

void op_layer_visibility_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  c.state.layers[idx].visible = get_bool(args, "visible");
}

void op_layer_blend_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  BlendMode mode;
  if (!parse_blend_mode(get_string(args, "mode"), mode)) {
    fail(StatusCode::InvalidArgument, "unknown blend mode " + args["mode"].get<std::string>());
  }
  c.state.layers[idx].blend = mode;
}

}

void add_layer_ops(OpTable &table) {
  table.insert(
      table.end(),
      {
          {"layer.create", [](OpContext &c, const Json &, const Json &args) { op_layer_create(c, args); }, false},
          {"layer.delete", [](OpContext &c, const Json &op, const Json &) { op_layer_delete(c, op); }, false},
          {"layer.duplicate", [](OpContext &c, const Json &op, const Json &args) { op_layer_duplicate(c, op, args); },
           false},
          {"layer.reorder", [](OpContext &c, const Json &op, const Json &args) { op_layer_reorder(c, op, args); },
           false},
          {"layer.translate", [](OpContext &c, const Json &op, const Json &args) { op_layer_translate(c, op, args); },
           false},
          {"layer.merge_down", [](OpContext &c, const Json &op, const Json &) { op_layer_merge_down(c, op); }, false},
          {"layer.rename", [](OpContext &c, const Json &op, const Json &args) { op_layer_rename(c, op, args); }, false},
          {"layer.opacity.set",
           [](OpContext &c, const Json &op, const Json &args) { op_layer_opacity_set(c, op, args); }, false},
          {"layer.visibility.set",
           [](OpContext &c, const Json &op, const Json &args) { op_layer_visibility_set(c, op, args); }, false},
          {"layer.blend.set", [](OpContext &c, const Json &op, const Json &args) { op_layer_blend_set(c, op, args); },
           false},
      });
}

}

}
