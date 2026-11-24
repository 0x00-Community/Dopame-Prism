#include "op_context.hpp"

#include "editor/args.hpp"
#include "editor/layer_mask.hpp"
#include "editor/layer_tree.hpp"

namespace editor {

namespace ops {

namespace {

void op_mask_add(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  MaskSource source = MaskSource::RevealAll;
  if (has_field(args, "from") && !parse_mask_source(get_string(args, "from"), source)) {
    fail(StatusCode::InvalidArgument,
         "from must be \"reveal_all\", \"hide_all\", \"selection\" or \"selection_inverse\"");
  }
  require_unlocked(c, idx);
  Layer &layer = c.state.layers[idx];
  if (layer.mask) {
    fail(StatusCode::InvalidArgument, "layer " + layer.id + " already has a mask");
  }
  MaskPtr selection = selection_of(c.state) ? c.state.selection : nullptr;
  layer.mask = make_layer_mask(source, selection, c.state.width, c.state.height, c.pool);
  c.mask_rects[layer.id] = canvas_of(c.state);
}

void op_mask_delete(OpContext &c, const Json &op) {
  std::size_t idx = target_index(c, op);
  mask_for(c, idx);
  Layer &layer = c.state.layers[idx];
  layer.mask.reset();
  c.mask_rects[layer.id] = canvas_of(c.state);
}

void op_mask_properties(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  LayerMask &mask = mask_for(c, idx);
  if (has_field(args, "density")) {
    mask.density = get_number_in(args, "density", 0.0, 1.0);
  }
  if (has_field(args, "feather")) {
    mask.feather = get_number_in(args, "feather", 0.0, 1000.0);
  }
  c.mask_rects[c.state.layers[idx].id] = canvas_of(c.state);
}

void op_mask_apply(OpContext &c, const Json &op) {
  std::size_t idx = target_index(c, op);
  LayerMask &mask = mask_for(c, idx);
  require_paintable(c, idx);
  if (layer_locked(c, idx, kLockTransparent)) {
    fail(StatusCode::InvalidArgument, "the layer's transparent pixels are locked");
  }
  Layer &layer = c.state.layers[idx];
  IRect rect = apply_mask_to_alpha(layer.raster, display_view(mask), c.pool);
  if (!rect.empty()) {
    add_rect(c, layer.id, rect);
  }
  layer.mask.reset();
  c.mask_rects[layer.id] = canvas_of(c.state);
}

void op_mask_enable(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  bool enabled = get_bool(args, "enabled");
  mask_for(c, idx).enabled = enabled;
}

}

void add_mask_ops(OpTable &table) {
  table.insert(table.end(),
               {
                   {"mask.add", op_mask_add, false},
                   {"mask.delete", [](OpContext &c, const Json &op, const Json &) { op_mask_delete(c, op); }, false},
                   {"mask.apply", [](OpContext &c, const Json &op, const Json &) { op_mask_apply(c, op); }, false},
                   {"mask.enable", op_mask_enable, false},
                   {"mask.properties", op_mask_properties, false},
               });
}

}

}
