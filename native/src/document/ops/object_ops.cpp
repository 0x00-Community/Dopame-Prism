#include "op_context_internal.hpp"

#include "editor/document/args/args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/operators/composite/composite.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/segment/grabcut.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace editor {

namespace ops {

namespace {

struct PixelSource {
  std::size_t idx = 0;
  bool composite = false;
  bool drops_transparent = false;
  std::vector<CompositeLayer> layers;
};

PixelSource pixel_source(OpContext &c, const Json &op, const Json &args) {
  PixelSource s;
  s.idx = source_layer(c, op);
  const std::string sample = get_string_or(args, "sample", "layer");
  if (sample != "layer" && sample != "composite") {
    fail(StatusCode::InvalidArgument, "sample must be \"layer\" or \"composite\"");
  }
  s.composite = sample == "composite";
  if (s.composite) {
    s.layers = composite_layers(c.state);
  }
  const Layer &layer = c.state.layers[s.idx];
  s.drops_transparent = !s.composite && !layer.shape && !layer.fill_layer && !layer.smart;
  return s;
}

RgbaReader reader_of(OpContext &c, const PixelSource &s) {
  const Raster &raster = c.state.layers[s.idx].raster;
  return [&c, &s, &raster](const IRect &rect, std::uint8_t *dst, std::size_t stride) {
    if (s.composite) {
      composite_region(s.layers, rect, dst, stride, c.pool);
    } else {
      read_pixels(raster, rect, dst, stride, c.pool);
    }
  };
}

void combine(OpContext &c, const PixelSource &s, SelectMode mode, const SegmentResult &seg) {
  MaskPtr grid = mask_from_bytes(c.state.width, c.state.height, 0, seg.rect, seg.cover.data(),
                                 static_cast<std::size_t>(seg.rect.w), c.pool);
  Coverage coverage;
  coverage.grid = *grid;
  if (s.drops_transparent && !grid->empty()) {
    const Coverage opaque = opaque_coverage(c.state.layers[s.idx].raster, *grid, c.pool);
    SelectionPtr kept = apply_coverage(grid.get(), opaque, 0.0, SelectMode::Intersect, c.pool);
    coverage.grid = kept ? *kept : Mask(c.state.width, c.state.height);
  }
  c.state.selection = apply_coverage(selection_of(c.state), coverage, 0.0, mode, c.pool);
}

void nothing_found(OpContext &c, SelectMode mode, const char *what) {
  c.warnings.push_back(c.prefix + what);
  if (mode == SelectMode::Replace) {
    c.state.selection = nullptr;
  }
}

IRect bounds_of(const SelectionShape &shape) {
  if (shape.kind == ShapeKind::Rect) {
    const double x0 = std::floor(shape.x);
    const double y0 = std::floor(shape.y);
    const double x1 = std::ceil(shape.x + shape.w);
    const double y1 = std::ceil(shape.y + shape.h);
    return {static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(x1 - x0), static_cast<int>(y1 - y0)};
  }
  double x0 = std::numeric_limits<double>::max();
  double y0 = x0;
  double x1 = -x0;
  double y1 = -x0;
  for (std::size_t i = 0; i + 1 < shape.points.size(); i += 2) {
    x0 = std::min(x0, shape.points[i]);
    y0 = std::min(y0, shape.points[i + 1]);
    x1 = std::max(x1, shape.points[i]);
    y1 = std::max(y1, shape.points[i + 1]);
  }
  return {static_cast<int>(std::floor(x0)), static_cast<int>(std::floor(y0)),
          static_cast<int>(std::ceil(x1) - std::floor(x0)), static_cast<int>(std::ceil(y1) - std::floor(y0))};
}

void op_selection_object(OpContext &c, const Json &op, const Json &args) {
  const SelectMode mode = get_enum_or(args, "mode", kSelectModeNames, SelectMode::Replace, true);
  const SelectionShape shape = parse_selection_shape(args);
  if (shape.kind != ShapeKind::Rect && shape.kind != ShapeKind::Polygon) {
    fail(StatusCode::InvalidArgument, "shape.kind must be \"rect\" or \"polygon\"");
  }
  const bool hard_edge = get_bool_or(args, "hard_edge", false);
  const bool object_subtract = get_bool_or(args, "object_subtract", true);
  const PixelSource source = pixel_source(c, op, args);
  if (mode == SelectMode::Subtract && !object_subtract) {
    const Coverage coverage = rasterize_shape(shape, !hard_edge, c.state.width, c.state.height, c.pool);
    c.state.selection = apply_coverage(selection_of(c.state), coverage, 0.0, mode, c.pool);
    return;
  }
  if (source.drops_transparent && c.state.layers[source.idx].raster.bounds().empty()) {
    nothing_found(c, mode, "the layer has no pixels to select");
    return;
  }
  ObjectSeed seed;
  seed.box = bounds_of(shape);
  if (shape.kind == ShapeKind::Polygon) {
    seed.polygon = shape.points;
  }
  SegmentResult seg;
  if (!object_select(reader_of(c, source), c.state.width, c.state.height, seed, hard_edge, c.pool, seg)) {
    nothing_found(c, mode, "no object was found in the region");
    return;
  }
  combine(c, source, mode, seg);
}

SubjectBackend parse_backend(const Json &args) {
  static constexpr NameEntry<SubjectBackend> kBackends[] = {{"classic", SubjectBackend::Classic},
                                                            {"model", SubjectBackend::Model}};
  const SubjectBackend backend = name_to_enum(get_string_or(args, "backend", "classic"), kBackends, "backend", true);
  if (backend == SubjectBackend::Model) {
    fail(StatusCode::Unsupported, "backend \"model\": no segmentation model is installed");
  }
  return backend;
}

void op_selection_subject(OpContext &c, const Json &op, const Json &args) {
  const SelectMode mode = get_enum_or(args, "mode", kSelectModeNames, SelectMode::Replace, true);
  const bool hard_edge = get_bool_or(args, "hard_edge", false);
  const SubjectBackend backend = parse_backend(args);
  const PixelSource source = pixel_source(c, op, args);
  if (source.drops_transparent && c.state.layers[source.idx].raster.bounds().empty()) {
    nothing_found(c, mode, "the layer has no pixels to select");
    return;
  }
  SegmentResult seg;
  if (!subject_select(reader_of(c, source), c.state.width, c.state.height, backend, nullptr, hard_edge, c.pool,
                      seg)) {
    nothing_found(c, mode, "no subject was found");
    return;
  }
  combine(c, source, mode, seg);
}

}

void add_object_ops(OpTable &table) {
  table.insert(table.end(), {
      {"selection.object", op_selection_object, {"hard_edge", "mode", "object_subtract", "sample", "shape"}, no_binary},
      {"selection.subject", op_selection_subject, {"backend", "hard_edge", "mode", "sample"}, no_binary},
  });
}

}

}
