#include "op_context_internal.hpp"

#include "editor/document/args/args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/path.hpp"
#include "editor/document/vector_mask.hpp"
#include "editor/operators/selection/layer_mask.hpp"

namespace editor {

namespace ops {

namespace {

enum class VectorMaskFrom : std::uint8_t { RevealAll, HideAll, Path };

constexpr NameEntry<VectorMaskFrom> kVectorMaskFrom[] = {
    {"reveal_all", VectorMaskFrom::RevealAll}, {"hide_all", VectorMaskFrom::HideAll}, {"path", VectorMaskFrom::Path}};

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
  if (c.state.layers[idx].vmask) {
    c.mask_rects[c.state.layers[idx].id] = canvas_of(c.state);
  }
}

VectorMask &vector_mask_for(OpContext &c, std::size_t idx) {
  Layer &layer = c.state.layers[idx];
  if (!layer.vmask) {
    fail(StatusCode::NotFound, "layer " + layer.id + " has no vector mask");
  }
  return *layer.vmask;
}

void op_mask_link(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  mask_for(c, idx).linked = get_bool(args, "linked");
}

void op_vector_mask_link(OpContext &c, const Json &op, const Json &args);

void vector_mask_changed(OpContext &c, std::size_t idx) {
  c.mask_rects[c.state.layers[idx].id] = canvas_of(c.state);
}

void op_vector_mask_add(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  require_unlocked(c, idx);
  Layer &layer = c.state.layers[idx];
  if (layer.vmask) {
    fail(StatusCode::InvalidArgument, "layer " + layer.id + " already has a vector mask");
  }
  const VectorMaskFrom from = name_to_enum(get_string_or(args, "from", "reveal_all"), kVectorMaskFrom, "from", true);
  VectorMask m;
  if (from == VectorMaskFrom::RevealAll) {
    m.invert = true;
  } else if (from == VectorMaskFrom::HideAll) {
    m.invert = false;
  } else {
    if (has_field(args, "subpaths")) {
      m.subpaths = parse_subpaths(args.at("subpaths"));
    } else {
      const std::string id = get_string(args, "path_id");
      const int p = find_path(c.state, id);
      if (p < 0) {
        fail(StatusCode::NotFound, "path " + id + " not found");
      }
      m.subpaths = c.state.paths[static_cast<std::size_t>(p)].subpaths;
    }
  }
  layer.vmask = std::move(m);
  vector_mask_changed(c, idx);
}

void op_vector_mask_delete(OpContext &c, const Json &op) {
  const std::size_t idx = target_index(c, op);
  vector_mask_for(c, idx);
  require_unlocked(c, idx);
  c.state.layers[idx].vmask.reset();
  vector_mask_changed(c, idx);
}

void op_vector_mask_enable(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  vector_mask_for(c, idx).enabled = get_bool(args, "enabled");
  vector_mask_changed(c, idx);
}

void op_vector_mask_properties(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  VectorMask &m = vector_mask_for(c, idx);
  if (has_field(args, "density")) {
    m.density = get_number_in(args, "density", 0.0, 1.0);
  }
  if (has_field(args, "feather")) {
    m.feather = get_number_in(args, "feather", 0.0, 1000.0);
  }
  if (has_field(args, "invert")) {
    m.invert = get_bool(args, "invert");
  }
  vector_mask_changed(c, idx);
}

void op_vector_mask_link(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  vector_mask_for(c, idx).linked = get_bool(args, "linked");
}

void op_vector_mask_rasterize(OpContext &c, const Json &op) {
  const std::size_t idx = target_index(c, op);
  vector_mask_for(c, idx);
  require_unlocked(c, idx);
  Layer &layer = c.state.layers[idx];
  refresh_vector_mask(layer, c.state.width, c.state.height, c.pool);
  const VectorMask &v = *layer.vmask;
  if (layer.mask) {
    LayerMask &pixel = *layer.mask;
    std::uint8_t value = 0;
    pixel.grid = multiply_masks(*pixel.grid, pixel.value, *v.coverage, v.coverage_value, value, c.pool);
    pixel.value = value;
    pixel.outside = nullptr;
  } else {
    layer.mask = LayerMask(v.coverage, v.coverage_value, v.enabled, 0);
  }
  layer.vmask.reset();
  vector_mask_changed(c, idx);
}

}

void add_mask_ops(OpTable &table) {
  table.insert(table.end(), {
      {"mask.add", op_mask_add, {"from"}, no_binary},
      {"mask.delete", adapt_op<&op_mask_delete>(), {}, no_binary},
      {"mask.apply", adapt_op<&op_mask_apply>(), {}, no_binary},
      {"mask.enable", op_mask_enable, {"enabled"}, no_binary},
      {"mask.properties", op_mask_properties, {"density", "feather"}, no_binary},
      {"mask.link", op_mask_link, {"linked"}, no_binary},
      {"vector_mask.link", op_vector_mask_link, {"linked"}, no_binary},
      {"vector_mask.add", op_vector_mask_add, {"from", "path_id", "subpaths"}, no_binary},
      {"vector_mask.delete", adapt_op<&op_vector_mask_delete>(), {}, no_binary},
      {"vector_mask.enable", op_vector_mask_enable, {"enabled"}, no_binary},
      {"vector_mask.properties", op_vector_mask_properties, {"density", "feather", "invert"}, no_binary},
      {"vector_mask.rasterize", adapt_op<&op_vector_mask_rasterize>(), {}, no_binary},
  });
}

}

}
