#include "op_context.hpp"

#include "editor/args.hpp"
#include "editor/path.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"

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

std::string new_path_id(const DocState &state) {
  std::uint64_t top = 0;
  for (const PathItem &p : state.paths) {
    if (p.id.size() > 1 && p.id[0] == 'P' && p.id.find_first_not_of("0123456789", 1) == std::string::npos) {
      top = std::max<std::uint64_t>(top, std::stoull(p.id.substr(1)));
    }
  }
  return "P" + std::to_string(top + 1);
}

// Pen tool: creates a path (default name "Work Path") or replaces one's geometry.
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
  PathItem &p = c.state.paths[path_index(c, args)];
  p.subpaths = std::move(subpaths);
  if (has_field(args, "name")) {
    p.name = get_string(args, "name");
  }
}

void op_path_rename(OpContext &c, const Json &args) {
  const std::size_t idx = path_index(c, args);
  const std::string name = get_string(args, "name");
  if (name.empty()) {
    fail(StatusCode::InvalidArgument, "name must not be empty");
  }
  c.state.paths[idx].name = name;
}

void op_path_delete(OpContext &c, const Json &args) {
  const std::size_t idx = path_index(c, args);
  c.state.paths.erase(c.state.paths.begin() + static_cast<std::ptrdiff_t>(idx));
}

SelectionPtr area_of(OpContext &c, const Json &args) {
  const PathItem &p = c.state.paths[path_index(c, args)];
  const bool antialias = !has_field(args, "antialias") || get_bool(args, "antialias");
  return path_area(p.subpaths, antialias, c.state.width, c.state.height, c.pool);
}

// Paths panel "Load path as a selection" / Cmd-Enter (Make Selection).
void op_selection_from_path(OpContext &c, const Json &args) {
  SelectMode mode = SelectMode::Replace;
  if (has_field(args, "mode") && !parse_select_mode(get_string(args, "mode"), mode)) {
    fail(StatusCode::InvalidArgument, "mode must be \"replace\", \"add\", \"subtract\" or \"intersect\"");
  }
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

// Paths panel "Make work path from selection".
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

// Paths panel "Fill path with foreground color": the path's area, not the selection.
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
  table.insert(
      table.end(),
      {
          {"path.set", [](OpContext &c, const Json &, const Json &args) { op_path_set(c, args); }, false},
          {"path.rename", [](OpContext &c, const Json &, const Json &args) { op_path_rename(c, args); }, false},
          {"path.delete", [](OpContext &c, const Json &, const Json &args) { op_path_delete(c, args); }, false},
          {"path.fill", [](OpContext &c, const Json &op, const Json &args) { op_path_fill(c, op, args); }, false},
          {"path.from_selection", [](OpContext &c, const Json &, const Json &args) { op_path_from_selection(c, args); },
           false},
          {"selection.from_path", [](OpContext &c, const Json &, const Json &args) { op_selection_from_path(c, args); },
           false},
      });
}

}

}
