#include "op_context_internal.hpp"

#include "editor/operators/composite/overflow.hpp"
#include "editor/operators/composite/plane.hpp"
#include "editor/operators/selection/layer_mask.hpp"

#include <cmath>

namespace editor {

namespace ops {

bool pixels_are_source(const Layer &layer) {
  return !layer.group && !layer.adjust && !layer.fill_layer && !layer.smart && !layer.shape;
}

void map_vector_mask(OpContext &c, Layer &layer, const Projective &h, bool force) {
  if (!layer.vmask || (!force && !layer.vmask->linked)) {
    return;
  }
  auto snap = [](double v) { return std::round(v * 100.0) / 100.0; };
  for (Json &sub : layer.vmask->subpaths) {
    for (Json &a : sub["anchors"]) {
      for (std::size_t k = 0; k < 6; k += 2) {
        const double x = a[k].get<double>();
        const double y = a[k + 1].get<double>();
        const double w = h.m[6] * x + h.m[7] * y + h.m[8];
        const double s = std::abs(w) > 1e-12 ? 1.0 / w : 0.0;
        a[k] = snap((h.m[0] * x + h.m[1] * y + h.m[2]) * s);
        a[k + 1] = snap((h.m[3] * x + h.m[4] * y + h.m[5]) * s);
      }
    }
  }
  add_mask_rect(c, layer.id, canvas_of(c.state));
}

bool shift_mask_plane(OpContext &c, Layer &layer, int dx, int dy, MaskPart part) {
  const bool vector = layer.vmask && (part == MaskPart::Vector || (part == MaskPart::Linked && layer.vmask->linked));
  if (vector && (dx != 0 || dy != 0)) {
    Projective t;
    t.m[2] = dx;
    t.m[5] = dy;
    map_vector_mask(c, layer, t, true);
  }
  if (!layer.mask || part == MaskPart::Vector || (part == MaskPart::Linked && !layer.mask->linked)) {
    return vector;
  }
  LayerMask &m = *layer.mask;
  const MaskPlane plane{m.value};
  if (plane_bounds(plane, *m.grid, m.outside).empty()) {
    return false;
  }
  const IRect before = intersect(stored_bounds(*m.grid), canvas_of(c.state));
  Mask after = plane.shift(*m.grid, dx, dy, c.state.width, c.state.height, c.pool);
  m.outside = relayout_plane(plane, *m.grid, m.outside, after, dx, dy, c.pool);
  m.grid = std::make_shared<const Mask>(std::move(after));
  const IRect moved = intersect({before.x + dx, before.y + dy, before.w, before.h}, canvas_of(c.state));
  add_mask_rect(c, layer.id, unite(unite(before, moved), intersect(stored_bounds(*m.grid), canvas_of(c.state))));
  return true;
}

bool shift_pixel_plane(OpContext &c, Layer &layer, int dx, int dy) {
  if (!pixels_are_source(layer) || content_bounds(layer.raster, layer.outside).empty()) {
    return false;
  }
  const IRect before = layer.raster.bounds();
  const RasterPlane plane;
  Raster after = plane.shift(layer.raster, dx, dy, c.state.width, c.state.height, c.pool);
  layer.outside = relayout_plane(plane, layer.raster, layer.outside, after, dx, dy, c.pool);
  layer.raster = std::move(after);
  add_rect(c, layer.id, unite(before, layer.raster.bounds()));
  return true;
}

void transform_mask_plane(OpContext &c, Layer &layer, const Projective &h, bool affine, Resample mode) {
  map_vector_mask(c, layer, h);
  if (!layer.mask || !layer.mask->linked) {
    return;
  }
  LayerMask &m = *layer.mask;
  const MaskPlane plane{m.value};
  if (plane_bounds(plane, *m.grid, m.outside).empty()) {
    return;
  }
  const IRect before = intersect(stored_bounds(*m.grid), canvas_of(c.state));
  Mask grid = *m.grid;
  transform_plane(plane, grid, m.outside, h, affine, mode, c.pool);
  m.grid = std::make_shared<const Mask>(std::move(grid));
  add_mask_rect(c, layer.id, unite(before, intersect(stored_bounds(*m.grid), canvas_of(c.state))));
}

void transform_pixel_plane(OpContext &c, Layer &layer, const Projective &h, bool affine, Resample mode) {
  if (!pixels_are_source(layer) || content_bounds(layer.raster, layer.outside).empty()) {
    return;
  }
  const IRect before = layer.raster.bounds();
  transform_plane(RasterPlane{}, layer.raster, layer.outside, h, affine, mode, c.pool);
  add_rect(c, layer.id, unite(before, layer.raster.bounds()));
}

void edit_layer_planes(OpContext &c, Layer &layer, const IRect &reach, const PlaneEdit &edit) {
  if (layer.mask) {
    LayerMask &m = *layer.mask;
    const MaskPlane plane{m.value};
    const IRect before = intersect(stored_bounds(*m.grid), canvas_of(c.state));
    const IRect frame = plane_frame(plane, *m.grid, m.outside, reach);
    Raster image = mask_as_raster(gather_plane(plane, *m.grid, m.outside, frame, c.pool), m.value, c.pool);
    edit(image, frame);
    const Mask full = raster_as_mask(image, nullptr, m.value, c.pool);
    Mask next(c.state.width, c.state.height);
    m.outside = scatter_plane(plane, full, frame, next, c.pool);
    m.grid = std::make_shared<const Mask>(std::move(next));
    add_mask_rect(c, layer.id, unite(before, intersect(stored_bounds(*m.grid), canvas_of(c.state))));
  }
  if (!pixels_are_source(layer)) {
    return;
  }
  const RasterPlane plane;
  const IRect before = layer.raster.bounds();
  const IRect frame = plane_frame(plane, layer.raster, layer.outside, reach);
  Raster full = gather_plane(plane, layer.raster, layer.outside, frame, c.pool);
  edit(full, frame);
  Raster next(c.state.width, c.state.height);
  layer.outside = scatter_plane(plane, full, frame, next, c.pool);
  layer.raster = std::move(next);
  add_rect(c, layer.id, unite(before, layer.raster.bounds()));
}

void install_render(OpContext &c, Layer &layer, const IRect &content, const FrameRender &render) {
  const IRect canvas = canvas_of(c.state);
  const IRect limit{-kMaxOffCanvas, -kMaxOffCanvas, c.state.width + 2 * kMaxOffCanvas,
                    c.state.height + 2 * kMaxOffCanvas};
  const IRect frame = intersect(unite(canvas, content), limit);
  if (frame == canvas) {
    layer.raster = render(canvas);
    layer.outside = nullptr;
    return;
  }
  const Raster full = render(frame);
  Raster next(c.state.width, c.state.height);
  layer.outside = scatter_plane(RasterPlane{}, full, frame, next, c.pool);
  layer.raster = std::move(next);
}

std::vector<LayerPlanes> capture_planes(const DocState &state) {
  std::vector<LayerPlanes> out;
  out.reserve(state.layers.size());
  for (const Layer &l : state.layers) {
    LayerPlanes p;
    p.raster = l.raster;
    p.outside = l.outside;
    if (l.mask) {
      p.mask = l.mask->grid;
      p.mask_outside = l.mask->outside;
    }
    out.push_back(std::move(p));
  }
  return out;
}

void relayout_planes(OpContext &c, const std::vector<LayerPlanes> &before, int dx, int dy, bool keep) {
  for (std::size_t i = 0; i < c.state.layers.size() && i < before.size(); ++i) {
    Layer &l = c.state.layers[i];
    const LayerPlanes &old = before[i];
    l.outside = keep && pixels_are_source(l)
                    ? relayout_plane(RasterPlane{}, old.raster, old.outside, l.raster, dx, dy, c.pool)
                    : nullptr;
    if (l.mask && old.mask) {
      const MaskPlane plane{l.mask->value};
      Mask grid = *l.mask->grid;
      l.mask->outside = keep ? relayout_plane(plane, *old.mask, old.mask_outside, grid, dx, dy, c.pool) : nullptr;
      l.mask->grid = std::make_shared<const Mask>(std::move(grid));
    }
  }
}

void resample_outside(OpContext &c, double sx, double sy, Resample mode) {
  for (Layer &l : c.state.layers) {
    l.outside = l.outside && pixels_are_source(l) ? resample_off_canvas(RasterPlane{}, *l.outside, sx, sy, mode, c.pool)
                                                  : nullptr;
    if (l.mask && l.mask->outside) {
      l.mask->outside = resample_off_canvas(MaskPlane{l.mask->value}, *l.mask->outside, sx, sy, mode, c.pool);
    }
  }
}

void rotate_outside(OpContext &c, Rotation r, int width, int height) {
  for (Layer &l : c.state.layers) {
    l.outside = l.outside && pixels_are_source(l)
                    ? rotate_off_canvas(RasterPlane{}, *l.outside, r, width, height, c.pool)
                    : nullptr;
    if (l.mask && l.mask->outside) {
      l.mask->outside = rotate_off_canvas(MaskPlane{l.mask->value}, *l.mask->outside, r, width, height, c.pool);
    }
  }
}

}

}
