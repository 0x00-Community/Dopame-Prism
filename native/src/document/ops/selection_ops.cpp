#include "op_context.hpp"

#include "editor/args.hpp"
#include "editor/flood.hpp"
#include "editor/layer_tree.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/selection_modify.hpp"

#include <algorithm>

namespace editor {

namespace ops {

namespace {

SelectMode parse_mode(const Json &args) {
  SelectMode mode = SelectMode::Replace;
  if (has_field(args, "mode") && !parse_select_mode(get_string(args, "mode"), mode)) {
    fail(StatusCode::InvalidArgument, "mode must be \"replace\", \"add\", \"subtract\" or \"intersect\"");
  }
  return mode;
}

SelectionShape parse_shape(const Json &args) {
  const Json &shape = require_object(args, "shape");
  std::string kind = get_string(shape, "kind");
  SelectionShape out;
  if (kind == "all") {
    out.kind = ShapeKind::All;
    return out;
  }
  if (kind == "rect" || kind == "ellipse") {
    out.kind = kind == "rect" ? ShapeKind::Rect : ShapeKind::Ellipse;
    out.x = finite_coordinate(require_field(shape, "x"), "x");
    out.y = finite_coordinate(require_field(shape, "y"), "y");
    out.w = finite_coordinate(require_field(shape, "w"), "w");
    out.h = finite_coordinate(require_field(shape, "h"), "h");
    if (out.w <= 0.0 || out.h <= 0.0) {
      fail(StatusCode::InvalidArgument, "shape: w and h must be > 0");
    }
    return out;
  }
  if (kind != "polygon") {
    fail(StatusCode::InvalidArgument, "shape.kind must be \"rect\", \"ellipse\", \"polygon\" or \"all\"");
  }
  out.kind = ShapeKind::Polygon;
  const Json &points = require_field(shape, "points");
  if (!points.is_array() || points.size() % 2 != 0 || points.size() < 6) {
    fail(StatusCode::InvalidArgument, "shape.points must be [x0, y0, x1, y1, ...] with at least 3 points");
  }
  out.points.reserve(points.size());
  for (const Json &v : points) {
    out.points.push_back(finite_coordinate(v, "points"));
  }
  return out;
}

double parse_feather(const Json &args, const char *key, bool required) {
  double v = required ? get_number(args, key) : get_number_or(args, key, 0.0);
  if (v < 0.0 || v > kMaxFeather || (required && v <= 0.0)) {
    fail(StatusCode::InvalidArgument, std::string(key) + (required ? " must be in (0, 250]" : " must be in [0, 250]"));
  }
  return v;
}

void op_selection_set(OpContext &c, const Json &args) {
  SelectMode mode = parse_mode(args);
  SelectionShape shape = parse_shape(args);
  bool antialias = get_bool_or(args, "antialias", true);
  double feather = parse_feather(args, "feather", false);
  Coverage coverage = rasterize_shape(shape, antialias, c.state.width, c.state.height, c.pool);
  c.state.selection = apply_coverage(selection_of(c.state), coverage, feather, mode, c.pool);
}

std::size_t source_layer(OpContext &c, const Json &op) {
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
  if (c.state.layers[static_cast<std::size_t>(idx)].group) {
    fail(StatusCode::InvalidArgument, "the source is a layer group, which has no pixels");
  }
  if (c.state.layers[static_cast<std::size_t>(idx)].adjust) {
    fail(StatusCode::InvalidArgument, "the source is an adjustment layer, which has no pixels");
  }
  return static_cast<std::size_t>(idx);
}

void op_selection_wand(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = source_layer(c, op);
  const IRect canvas = canvas_of(c.state);
  std::int64_t x = get_int(args, "x");
  std::int64_t y = get_int(args, "y");
  if (x < 0 || y < 0 || x >= canvas.w || y >= canvas.h) {
    fail(StatusCode::InvalidArgument, "seed (x, y) lies outside the canvas");
  }
  FloodParams p;
  p.x = static_cast<int>(x);
  p.y = static_cast<int>(y);
  p.tolerance = static_cast<int>(has_field(args, "tolerance") ? get_int_in(args, "tolerance", 0, 255) : 0);
  p.contiguous = get_bool_or(args, "contiguous", true);
  std::string sample = get_string_or(args, "sample", "layer");
  if (sample != "layer" && sample != "composite") {
    fail(StatusCode::InvalidArgument, "sample must be \"layer\" or \"composite\"");
  }
  SelectMode mode = parse_mode(args);
  const Raster &raster = c.state.layers[idx].raster;
  Coverage coverage;
  if (sample == "composite") {
    std::vector<CompositeLayer> layers = composite_layers(c.state);
    coverage.grid = flood_select(raster, p, &layers, c.pool);
  } else {
    coverage.grid = flood_select(raster, p, nullptr, c.pool);
  }
  c.state.selection = apply_coverage(selection_of(c.state), coverage, 0.0, mode, c.pool);
}

void op_selection_from_alpha(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = source_layer(c, op);
  SelectMode mode = parse_mode(args);
  Coverage coverage = alpha_coverage(c.state.layers[idx].raster, c.pool);
  c.state.selection = apply_coverage(selection_of(c.state), coverage, 0.0, mode, c.pool);
}

void op_selection_feather(OpContext &c, const Json &args) {
  double radius = parse_feather(args, "radius", true);
  const Mask *current = selection_of(c.state);
  if (!current) {
    fail(StatusCode::InvalidArgument, "there is no selection to feather");
  }
  c.state.selection = feather_selection(*current, radius, c.pool);
}

void op_selection_translate(OpContext &c, const Json &args) {
  std::int64_t dx = get_int(args, "dx");
  std::int64_t dy = get_int(args, "dy");
  const Mask *current = selection_of(c.state);
  if (!current) {
    c.warnings.push_back(c.prefix + "no selection");
    return;
  }
  if (dx == 0 && dy == 0) {
    return;
  }
  dx = std::clamp<std::int64_t>(dx, -static_cast<std::int64_t>(c.state.width), c.state.width);
  dy = std::clamp<std::int64_t>(dy, -static_cast<std::int64_t>(c.state.height), c.state.height);
  c.state.selection = translate_selection(*current, static_cast<int>(dx), static_cast<int>(dy), c.pool);
}

void op_selection_clear(OpContext &c) {
  if (!c.state.selection) {
    c.warnings.push_back(c.prefix + "no selection");
  } else {
    c.state.last_selection = c.state.selection;
  }
  c.state.selection = nullptr;
}

// Select > Color Range.
void op_selection_color_range(OpContext &c, const Json &op, const Json &args) {
  ColorRangeSpec spec;
  const std::string range = get_string_or(args, "range", "sampled");
  using Range = ColorRangeSpec::Range;
  if (range == "sampled") {
    const Json &colors = require_field(args, "colors");
    if (!colors.is_array() || colors.empty() || colors.size() > 32) {
      fail(StatusCode::InvalidArgument, "colors must be 1 to 32 [r, g, b] colours");
    }
    for (const Json &col : colors) {
      const Rgba8 v = parse_color(col, 3, "colors");
      spec.colors.push_back({v[0], v[1], v[2]});
    }
  } else if (range == "highlights") {
    spec.range = Range::Highlights;
  } else if (range == "midtones") {
    spec.range = Range::Midtones;
  } else if (range == "shadows") {
    spec.range = Range::Shadows;
  } else {
    fail(StatusCode::InvalidArgument, "range must be \"sampled\", \"highlights\", \"midtones\" or \"shadows\"");
  }
  spec.fuzziness = static_cast<int>(has_field(args, "fuzziness") ? get_int_in(args, "fuzziness", 0, 200) : 40);
  const std::string sample = get_string_or(args, "sample", "composite");
  if (sample != "layer" && sample != "composite") {
    fail(StatusCode::InvalidArgument, "sample must be \"layer\" or \"composite\"");
  }
  const SelectMode mode = parse_mode(args);
  Coverage coverage;
  if (sample == "composite") {
    std::vector<CompositeLayer> layers = composite_layers(c.state);
    coverage = color_range_coverage(c.state.layers.front().raster, &layers, spec, c.pool);
  } else {
    coverage = color_range_coverage(c.state.layers[source_layer(c, op)].raster, nullptr, spec, c.pool);
  }
  c.state.selection = apply_coverage(selection_of(c.state), coverage, 0.0, mode, c.pool);
  if (!c.state.selection) {
    c.warnings.push_back(c.prefix + "no pixels are selected");
  }
}

// Select > Modify > Expand / Contract / Border / Smooth.
void op_selection_modify(OpContext &c, const Json &args) {
  ModifyKind kind;
  if (!parse_modify_kind(get_string(args, "kind"), kind)) {
    fail(StatusCode::InvalidArgument, "kind must be \"expand\", \"contract\", \"border\" or \"smooth\"");
  }
  const int radius = static_cast<int>(get_int_in(args, "radius", 1, kind == ModifyKind::Border ? 200 : 500));
  const Mask *current = selection_of(c.state);
  if (!current) {
    fail(StatusCode::InvalidArgument, "there is no selection to modify");
  }
  c.state.selection = modify_selection(*current, kind, radius, c.pool);
  if (!c.state.selection) {
    c.warnings.push_back(c.prefix + "no pixels are selected");
  }
}

// Select > Reselect: the selection the last Deselect removed.
void op_selection_reselect(OpContext &c) {
  if (!c.state.last_selection) {
    fail(StatusCode::InvalidArgument, "there is no selection to reselect");
  }
  if (find_channel(c.state, kQuickMaskId) >= 0) {
    fail(StatusCode::InvalidArgument, "leave Quick Mask mode first");
  }
  c.state.selection = c.state.last_selection;
}

void op_selection_invert(OpContext &c, const Json &, const Json &) {
  c.state.selection = invert_selection(selection_of(c.state), c.state.width, c.state.height, c.pool);
}

}

void add_selection_ops(OpTable &table) {
  table.insert(
      table.end(),
      {
          {"selection.set", [](OpContext &c, const Json &, const Json &args) { op_selection_set(c, args); }, false},
          {"selection.wand", [](OpContext &c, const Json &op, const Json &args) { op_selection_wand(c, op, args); },
           false},
          {"selection.from_alpha",
           [](OpContext &c, const Json &op, const Json &args) { op_selection_from_alpha(c, op, args); }, false},
          {"selection.feather", [](OpContext &c, const Json &, const Json &args) { op_selection_feather(c, args); },
           false},
          {"selection.translate", [](OpContext &c, const Json &, const Json &args) { op_selection_translate(c, args); },
           false},
          {"selection.clear", [](OpContext &c, const Json &, const Json &) { op_selection_clear(c); }, false},
          {"selection.reselect", [](OpContext &c, const Json &, const Json &) { op_selection_reselect(c); }, false},
          {"selection.modify", [](OpContext &c, const Json &, const Json &args) { op_selection_modify(c, args); },
           false},
          {"selection.color_range",
           [](OpContext &c, const Json &op, const Json &args) { op_selection_color_range(c, op, args); }, false},
          {"selection.invert", [](OpContext &c, const Json &op, const Json &args) { op_selection_invert(c, op, args); },
           false},
      });
}

}

}
