#include "op_context_internal.hpp"

#include "editor/document/args/args.hpp"
#include "editor/document/path.hpp"
#include "editor/document/vector_mask.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/selection.hpp"

#include <algorithm>
#include <string>

namespace editor {

namespace ops {

namespace {

std::size_t path_index(OpContext &c, const Json &args) {
  const std::string id = get_string(args, "path_id");
  const int idx = find_path(c.state, id);
  if (idx < 0) {
    fail(StatusCode::NotFound, "path " + id + " not found");
  }
  return static_cast<std::size_t>(idx);
}

std::size_t vector_mask_layer(OpContext &c, const std::string &path_id) {
  const std::string layer_id = path_id.substr(std::string(kVectorMaskPathPrefix).size());
  const int idx = find_layer(c.state, layer_id);
  if (idx < 0 || !c.state.layers[static_cast<std::size_t>(idx)].vmask) {
    fail(StatusCode::NotFound, "path " + path_id + " not found");
  }
  return static_cast<std::size_t>(idx);
}

std::size_t type_path_layer(OpContext &c, const std::string &path_id) {
  const std::string layer_id = path_id.substr(std::string(kTypePathPrefix).size());
  const int idx = find_layer(c.state, layer_id);
  if (idx < 0 || !c.state.layers[static_cast<std::size_t>(idx)].text ||
      !c.state.layers[static_cast<std::size_t>(idx)].text->contains("path")) {
    fail(StatusCode::NotFound, "path " + path_id + " not found");
  }
  return static_cast<std::size_t>(idx);
}

const Json &subpaths_of(OpContext &c, const Json &args) {
  const std::string id = get_string(args, "path_id");
  if (is_type_path(id)) {
    return (*c.state.layers[type_path_layer(c, id)].text)["path"]["subpaths"];
  }
  if (is_vector_mask_path(id)) {
    return c.state.layers[vector_mask_layer(c, id)].vmask->subpaths;
  }
  return c.state.paths[path_index(c, args)].subpaths;
}

std::string new_path_id(const DocState &state) {
  std::uint64_t top = 0;
  for (const PathItem &p : state.paths) {
    if (p.id.size() > 1 && p.id[0] == 'P' && p.id.find_first_not_of("0123456789", 1) == std::string::npos) {
      top = std::max<std::uint64_t>(top, std::stoull(p.id.substr(1)));
    }
  }
  return "P" + std::to_string(top + 1);
}

void op_path_set(OpContext &c, const Json &args) {
  Json subpaths = parse_subpaths(require_field(args, "subpaths"));
  if (!has_field(args, "path_id")) {
    PathItem p;
    p.id = new_path_id(c.state);
    p.name = has_field(args, "name") ? get_string(args, "name") : "Work Path";
    p.subpaths = std::move(subpaths);
    c.state.paths.push_back(std::move(p));
    return;
  }
  const std::string id = get_string(args, "path_id");
  if (is_type_path(id)) {
    const std::size_t idx = type_path_layer(c, id);
    Json text = *c.state.layers[idx].text;
    text["path"]["subpaths"] = std::move(subpaths);
    replace_text(c, idx, Json{{"text", std::move(text)}});
    return;
  }
  if (is_vector_mask_path(id)) {
    const std::size_t idx = vector_mask_layer(c, id);
    require_unlocked(c, idx);
    VectorMask &vm = *c.state.layers[idx].vmask;
    const IRect reach = unite(vector_mask_reach(vm.subpaths, vm.feather), vector_mask_reach(subpaths, vm.feather));
    vm.subpaths = std::move(subpaths);
    c.mask_rects[c.state.layers[idx].id] = reach.empty() ? canvas_of(c.state) : intersect(reach, canvas_of(c.state));
    return;
  }
  PathItem &p = c.state.paths[path_index(c, args)];
  p.subpaths = std::move(subpaths);
  if (has_field(args, "name")) {
    p.name = get_string(args, "name");
  }
}

void op_path_rename(OpContext &c, const Json &args) {
  if (is_type_path(get_string(args, "path_id"))) {
    fail(StatusCode::InvalidArgument, "a type path cannot be renamed");
  }
  if (is_vector_mask_path(get_string(args, "path_id"))) {
    fail(StatusCode::InvalidArgument, "a vector mask path cannot be renamed");
  }
  const std::size_t idx = path_index(c, args);
  const std::string name = get_string(args, "name");
  if (name.empty()) {
    fail(StatusCode::InvalidArgument, "name must not be empty");
  }
  c.state.paths[idx].name = name;
}

void op_path_delete(OpContext &c, const Json &args) {
  const std::string id = get_string(args, "path_id");
  if (is_type_path(id)) {
    fail(StatusCode::InvalidArgument, "a type path is deleted with its type layer");
  }
  if (is_vector_mask_path(id)) {
    const std::size_t idx = vector_mask_layer(c, id);
    require_unlocked(c, idx);
    c.state.layers[idx].vmask.reset();
    c.mask_rects[c.state.layers[idx].id] = canvas_of(c.state);
    return;
  }
  const std::size_t idx = path_index(c, args);
  c.state.paths.erase(c.state.paths.begin() + static_cast<std::ptrdiff_t>(idx));
}

SelectionPtr area_of(OpContext &c, const Json &args) {
  const Json &subpaths = subpaths_of(c, args);
  const bool antialias = !has_field(args, "antialias") || get_bool(args, "antialias");
  return path_area(subpaths, antialias, c.state.width, c.state.height, c.pool);
}

void op_selection_from_path(OpContext &c, const Json &args) {
  const SelectMode mode = get_enum_or(args, "mode", kSelectModeNames, SelectMode::Replace, true);
  const double feather = get_number_or(args, "feather", 0.0);
  if (!(feather >= 0.0 && feather <= kMaxFeather)) {
    fail(StatusCode::InvalidArgument, "feather must be in [0, 250]");
  }
  SelectionPtr area = area_of(c, args);
  Coverage coverage{area ? *area : Mask(c.state.width, c.state.height), 255};
  c.state.selection = apply_coverage(selection_of(c.state), coverage, feather, mode, c.pool);
  if (!c.state.selection) {
    c.warnings.push_back(c.prefix + "no pixels are selected");
  }
}

void op_path_from_selection(OpContext &c, const Json &args) {
  const Mask *selection = selection_of(c.state);
  if (!selection) {
    fail(StatusCode::InvalidArgument, "there is no selection to make a path from");
  }
  const double tolerance = get_number_or(args, "tolerance", 2.0);
  if (!(tolerance >= 0.5 && tolerance <= 10.0)) {
    fail(StatusCode::InvalidArgument, "tolerance must be in [0.5, 10]");
  }
  PathItem p;
  p.id = new_path_id(c.state);
  p.name = has_field(args, "name") ? get_string(args, "name") : "Work Path";
  p.subpaths = trace_selection(*selection, tolerance, c.pool);
  if (p.subpaths.empty()) {
    fail(StatusCode::InvalidArgument, "the selection has no edge to trace");
  }
  c.state.paths.push_back(std::move(p));
}

void op_path_fill(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  pixels_only(args);
  const Rgba8 color = parse_color(require_field(args, "color"), 4, "color");
  require_paintable(c, idx);
  SelectionPtr area = area_of(c, args);
  if (!area) {
    c.warnings.push_back(c.prefix + "the path encloses no pixels");
    return;
  }
  Layer &layer = c.state.layers[idx];
  const IRect filled = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    return fill_over(layer.raster, area->bounds(), color, c.pool, area.get());
  });
  add_rect(c, layer.id, filled);
}

}

void add_path_ops(OpTable &table) {
  table.insert(table.end(), {
      {"path.set", adapt<&op_path_set>(), {"name", "path_id", "subpaths"}, no_binary},
      {"path.rename", adapt<&op_path_rename>(), {"name", "path_id"}, no_binary},
      {"path.delete", adapt<&op_path_delete>(), {"path_id"}, no_binary},
      {"path.fill", op_path_fill, {"antialias", "channel", "channel_id", "color", "path_id"}, no_binary},
      {"path.from_selection", adapt<&op_path_from_selection>(), {"name", "tolerance"}, no_binary},
      {"selection.from_path", adapt<&op_selection_from_path>(), {"antialias", "feather", "mode", "path_id"}, no_binary},
  });
}

}

}
