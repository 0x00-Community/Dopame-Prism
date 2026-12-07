#include "editor/operators/composite/overflow.hpp"

#include "editor/operators/composite/plane.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/geometry/transform.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/mask_transform.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/operators/style/smart_object.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace editor {

namespace {

constexpr int kStrip = 256;

Projective shift_matrix(double tx, double ty) {
  Projective t;
  t.m[2] = tx;
  t.m[5] = ty;
  return t;
}

bool map_point(const Projective &h, double x, double y, double &ox, double &oy) {
  const double w = h.m[6] * x + h.m[7] * y + h.m[8];
  if (w <= 1.0e-6) {
    return false;
  }
  ox = (h.m[0] * x + h.m[1] * y + h.m[2]) / w;
  oy = (h.m[3] * x + h.m[4] * y + h.m[5]) / w;
  return true;
}

IRect limits(int width, int height) {
  return {-kMaxOffCanvas, -kMaxOffCanvas, width + 2 * kMaxOffCanvas, height + 2 * kMaxOffCanvas};
}

template <class G> IRect doc_rect(const OffCanvas<G> &o, const IRect &local) {
  return local.empty() ? IRect{} : IRect{local.x + o.frame.x, local.y + o.frame.y, local.w, local.h};
}

void write_mask_rect(Mask &dst, std::uint8_t value, int x, int y, const std::uint8_t *bytes, int w, int h,
                     std::size_t stride) {
  const IRect target = intersect({x, y, w, h}, dst.canvas());
  if (target.empty()) {
    return;
  }
  for (int ty = target.y / kTileSize; ty <= (target.bottom() - 1) / kTileSize; ++ty) {
    for (int tx = target.x / kTileSize; tx <= (target.right() - 1) / kTileSize; ++tx) {
      const IRect tr = dst.tile_rect(tx, ty);
      const IRect part = intersect(tr, target);
      auto tile = editable_mask_tile(dst, value, tx, ty);
      for (int row = part.y; row < part.bottom(); ++row) {
        std::memcpy(tile->px + static_cast<std::size_t>(row - tr.y) * kTileSize +
                        static_cast<std::size_t>(part.x - tr.x),
                    bytes + static_cast<std::size_t>(row - y) * stride + static_cast<std::size_t>(part.x - x),
                    static_cast<std::size_t>(part.w));
      }
      dst.set_tile(tx, ty, finish_mask_tile(std::move(tile), {0, 0, tr.w, tr.h}, value));
    }
  }
}

}

std::vector<IRect> subtract_rect(const IRect &a, const IRect &cut) {
  const IRect inner = intersect(a, cut);
  if (inner.empty()) {
    return a.empty() ? std::vector<IRect>{} : std::vector<IRect>{a};
  }
  std::vector<IRect> out;
  const IRect parts[4] = {
      {a.x, a.y, a.w, inner.y - a.y},
      {a.x, inner.bottom(), a.w, a.bottom() - inner.bottom()},
      {a.x, inner.y, inner.x - a.x, inner.h},
      {inner.right(), inner.y, a.right() - inner.right(), inner.h},
  };
  for (const IRect &p : parts) {
    if (!p.empty()) {
      out.push_back(p);
    }
  }
  return out;
}

void RasterPlane::copy(const Raster &src, int sx, int sy, Raster &dst, int dx, int dy, const IRect &rect,
                       ThreadPool &pool) const {
  if (rect.empty()) {
    return;
  }
  const std::size_t stride = static_cast<std::size_t>(rect.w) * 4;
  std::vector<std::uint8_t> buf(stride * static_cast<std::size_t>(std::min(rect.h, kStrip)));
  for (int y = rect.y; y < rect.bottom(); y += kStrip) {
    const int n = std::min(kStrip, rect.bottom() - y);
    const IRect from{rect.x - sx, y - sy, rect.w, n};
    if (intersect(from, src.bounds()).empty()) {
      continue;
    }
    read_pixels(src, from, buf.data(), stride, pool);
    write_pixels(dst, rect.x - dx, y - dy, buf.data(), rect.w, n, stride, pool);
  }
}

Raster RasterPlane::shift(const Raster &grid, int dx, int dy, int width, int height, ThreadPool &pool) const {
  if (width == grid.width() && height == grid.height()) {
    if (std::abs(dx) >= width || std::abs(dy) >= height) {
      return Raster(width, height);
    }
    return translate_raster(grid, dx, dy, pool);
  }
  return std::move(resize_canvas({&grid}, width, height, dx, dy, nullptr, pool)[0]);
}

Raster RasterPlane::transform(const Raster &grid, const Projective &h, bool affine, Resample mode,
                              ThreadPool &pool) const {
  if (affine) {
    const Affine m{h.m[0], h.m[3], h.m[1], h.m[4], h.m[2], h.m[5]};
    return transform_raster(grid, m, mode, pool);
  }
  return transform_raster_projective(grid, h, mode, pool);
}

Raster RasterPlane::resample(const Raster &grid, int width, int height, Resample mode, ThreadPool &pool) const {
  return std::move(resample_layers({&grid}, width, height, mode, pool)[0]);
}

Raster RasterPlane::rotate(const Raster &grid, Rotation r, ThreadPool &pool) const {
  return rotate_raster(grid, r, pool);
}

IRect MaskPlane::content(const Mask &grid) const { return stored_bounds(grid); }

void MaskPlane::copy(const Mask &src, int sx, int sy, Mask &dst, int dx, int dy, const IRect &rect,
                     ThreadPool &pool) const {
  if (rect.empty()) {
    return;
  }
  const IRect from{rect.x - sx, rect.y - sy, rect.w, rect.h};
  const IRect inside = intersect(from, src.canvas());
  std::vector<std::uint8_t> buf(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h), value);
  if (!inside.empty()) {
    std::vector<std::uint8_t> part(static_cast<std::size_t>(inside.w) * static_cast<std::size_t>(inside.h));
    read_selection(src, inside, part.data(), static_cast<std::size_t>(inside.w), pool, value);
    for (int y = 0; y < inside.h; ++y) {
      std::memcpy(buf.data() + static_cast<std::size_t>(inside.y - from.y + y) * rect.w + (inside.x - from.x),
                  part.data() + static_cast<std::size_t>(y) * inside.w, static_cast<std::size_t>(inside.w));
    }
  }
  write_mask_rect(dst, value, rect.x - dx, rect.y - dy, buf.data(), rect.w, rect.h, static_cast<std::size_t>(rect.w));
}

Mask MaskPlane::shift(const Mask &grid, int dx, int dy, int width, int height, ThreadPool &pool) const {
  return *shift_mask(grid, value, width, height, dx, dy, pool);
}

Mask MaskPlane::transform(const Mask &grid, const Projective &h, bool affine, Resample mode, ThreadPool &pool) const {
  if (affine) {
    const Affine m{h.m[0], h.m[3], h.m[1], h.m[4], h.m[2], h.m[5]};
    return *transform_mask(grid, value, m, mode, pool);
  }
  return *transform_mask_projective(grid, value, h, mode, pool);
}

Mask MaskPlane::resample(const Mask &grid, int width, int height, Resample mode, ThreadPool &pool) const {
  return *resample_mask(grid, value, width, height, mode, pool);
}

Mask MaskPlane::rotate(const Mask &grid, Rotation r, ThreadPool &pool) const {
  return *rotate_mask(grid, value, r, pool);
}

template <class P>
IRect plane_bounds(const P &plane, const typename P::Grid &grid, const OffCanvasPtr<typename P::Grid> &outside) {
  return unite(plane.content(grid), outside ? doc_rect(*outside, plane.content(outside->pixels)) : IRect{});
}

template <class P>
OffCanvasPtr<typename P::Grid> relayout_plane(const P &plane, const typename P::Grid &before,
                                              const OffCanvasPtr<typename P::Grid> &outside, typename P::Grid &after,
                                              int dx, int dy, ThreadPool &pool) {
  using G = typename P::Grid;
  const IRect all = plane_bounds(plane, before, outside);
  if (all.empty()) {
    return nullptr;
  }
  const IRect canvas = after.canvas();
  const IRect frame{all.x + dx, all.y + dy, all.w, all.h};
  auto out = std::make_shared<OffCanvas<G>>();
  out->frame = frame;
  bool used = false;
  auto spill = [&](const G &src, int sx, int sy, const IRect &moved) {
    for (const IRect &piece : subtract_rect(moved, canvas)) {
      if (!used) {
        out->pixels = plane.make(frame.w, frame.h);
        used = true;
      }
      plane.copy(src, sx + dx, sy + dy, out->pixels, frame.x, frame.y, piece, pool);
    }
  };
  const IRect b = intersect(plane.content(before), before.canvas());
  spill(before, 0, 0, {b.x + dx, b.y + dy, b.w, b.h});
  if (outside) {
    const IRect ob = doc_rect(*outside, plane.content(outside->pixels));
    for (const IRect &s : subtract_rect(ob, before.canvas())) {
      const IRect moved{s.x + dx, s.y + dy, s.w, s.h};
      plane.copy(outside->pixels, outside->frame.x + dx, outside->frame.y + dy, after, 0, 0, intersect(moved, canvas),
                 pool);
      spill(outside->pixels, outside->frame.x, outside->frame.y, moved);
    }
  }
  if (!used || plane.content(out->pixels).empty()) {
    return nullptr;
  }
  return out;
}

template <class P>
typename P::Grid gather_plane(const P &plane, const typename P::Grid &grid,
                              const OffCanvasPtr<typename P::Grid> &outside, const IRect &frame, ThreadPool &pool) {
  typename P::Grid full = plane.make(frame.w, frame.h);
  plane.copy(grid, 0, 0, full, frame.x, frame.y, intersect(intersect(plane.content(grid), grid.canvas()), frame), pool);
  if (outside) {
    for (const IRect &s : subtract_rect(doc_rect(*outside, plane.content(outside->pixels)), grid.canvas())) {
      plane.copy(outside->pixels, outside->frame.x, outside->frame.y, full, frame.x, frame.y, intersect(s, frame),
                 pool);
    }
  }
  return full;
}

template <class P>
OffCanvasPtr<typename P::Grid> scatter_plane(const P &plane, const typename P::Grid &full, const IRect &frame,
                                             typename P::Grid &canvas, ThreadPool &pool) {
  using G = typename P::Grid;
  const IRect b = plane.content(full);
  if (b.empty()) {
    return nullptr;
  }
  const IRect doc{b.x + frame.x, b.y + frame.y, b.w, b.h};
  plane.copy(full, frame.x, frame.y, canvas, 0, 0, intersect(doc, canvas.canvas()), pool);
  const std::vector<IRect> pieces = subtract_rect(doc, canvas.canvas());
  if (pieces.empty()) {
    return nullptr;
  }
  auto out = std::make_shared<OffCanvas<G>>();
  out->frame = doc;
  out->pixels = plane.make(doc.w, doc.h);
  for (const IRect &piece : pieces) {
    plane.copy(full, frame.x, frame.y, out->pixels, doc.x, doc.y, piece, pool);
  }
  if (plane.content(out->pixels).empty()) {
    return nullptr;
  }
  return out;
}

template <class P>
void transform_plane(const P &plane, typename P::Grid &grid, OffCanvasPtr<typename P::Grid> &outside,
                     const Projective &h, bool affine, Resample mode, ThreadPool &pool, int width, int height) {
  const int w = width > 0 ? width : grid.width();
  const int hgt = height > 0 ? height : grid.height();
  const IRect canvas{0, 0, w, hgt};
  const bool resized = w != grid.width() || hgt != grid.height();
  const IRect src = plane_bounds(plane, grid, outside);
  if (src.empty()) {
    if (resized) {
      grid = plane.make(w, hgt);
    }
    outside = nullptr;
    return;
  }
  double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
  const double cx[4] = {double(src.x), double(src.right()), double(src.x), double(src.right())};
  const double cy[4] = {double(src.y), double(src.y), double(src.bottom()), double(src.bottom())};
  bool finite = true;
  for (int i = 0; i < 4 && finite; ++i) {
    double ox = 0.0, oy = 0.0;
    finite = map_point(h, cx[i], cy[i], ox, oy);
    x0 = std::min(x0, ox);
    y0 = std::min(y0, oy);
    x1 = std::max(x1, ox);
    y1 = std::max(y1, oy);
  }
  if (!finite) {
    grid = plane.transform(grid, h, affine, mode, pool);
    outside = nullptr;
    return;
  }
  const IRect mapped{static_cast<int>(std::floor(x0)) - 1, static_cast<int>(std::floor(y0)) - 1,
                     static_cast<int>(std::ceil(x1) - std::floor(x0)) + 2,
                     static_cast<int>(std::ceil(y1) - std::floor(y0)) + 2};
  if (!outside && !resized && intersect(mapped, canvas) == mapped && intersect(src, canvas) == src) {
    grid = plane.transform(grid, h, affine, mode, pool);
    return;
  }
  const IRect frame = intersect(unite(unite(src, mapped), canvas), limits(w, hgt));
  const typename P::Grid full = gather_plane(plane, grid, outside, frame, pool);
  const Projective local = compose(shift_matrix(-frame.x, -frame.y), compose(h, shift_matrix(frame.x, frame.y)));
  const typename P::Grid moved = plane.transform(full, local, affine, mode, pool);
  typename P::Grid next = plane.make(w, hgt);
  outside = scatter_plane(plane, moved, frame, next, pool);
  grid = std::move(next);
}

template <class P>
OffCanvasPtr<typename P::Grid> resample_off_canvas(const P &plane, const OffCanvas<typename P::Grid> &outside,
                                                   double sx, double sy, Resample mode, ThreadPool &pool) {
  const int x0 = static_cast<int>(std::floor(outside.frame.x * sx));
  const int y0 = static_cast<int>(std::floor(outside.frame.y * sy));
  const int x1 = static_cast<int>(std::ceil(outside.frame.right() * sx));
  const int y1 = static_cast<int>(std::ceil(outside.frame.bottom() * sy));
  if (x1 <= x0 || y1 <= y0) {
    return nullptr;
  }
  auto out = std::make_shared<OffCanvas<typename P::Grid>>();
  out->frame = {x0, y0, x1 - x0, y1 - y0};
  out->pixels = plane.resample(outside.pixels, x1 - x0, y1 - y0, mode, pool);
  return plane.content(out->pixels).empty() ? nullptr : out;
}

template <class P>
OffCanvasPtr<typename P::Grid> rotate_off_canvas(const P &plane, const OffCanvas<typename P::Grid> &outside, Rotation r,
                                                 int width, int height, ThreadPool &pool) {
  double ax = 0, ay = 0, bx = 0, by = 0;
  rotate_point(r, width, height, outside.frame.x, outside.frame.y, ax, ay);
  rotate_point(r, width, height, outside.frame.right(), outside.frame.bottom(), bx, by);
  auto out = std::make_shared<OffCanvas<typename P::Grid>>();
  out->frame = {static_cast<int>(std::lround(std::min(ax, bx))), static_cast<int>(std::lround(std::min(ay, by))),
                static_cast<int>(std::lround(std::fabs(bx - ax))), static_cast<int>(std::lround(std::fabs(by - ay)))};
  out->pixels = plane.rotate(outside.pixels, r, pool);
  return out;
}

template <class P>
IRect plane_frame(const P &plane, const typename P::Grid &grid, const OffCanvasPtr<typename P::Grid> &outside,
                  const IRect &reach) {
  const IRect canvas{0, 0, grid.width(), grid.height()};
  return intersect(unite(unite(plane_bounds(plane, grid, outside), canvas), reach),
                   limits(grid.width(), grid.height()));
}

Raster mask_as_raster(const Mask &grid, std::uint8_t value, ThreadPool &pool) {
  const IRect all{0, 0, grid.width(), grid.height()};
  const std::size_t n = static_cast<std::size_t>(all.w) * static_cast<std::size_t>(all.h);
  std::vector<std::uint8_t> grey(n);
  read_selection(grid, all, grey.data(), static_cast<std::size_t>(all.w), pool, value);
  std::vector<std::uint8_t> rgba(n * 4);
  for (std::size_t i = 0; i < n; ++i) {
    rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = grey[i];
    rgba[i * 4 + 3] = 255;
  }
  Raster image(all.w, all.h);
  write_pixels(image, 0, 0, rgba.data(), all.w, all.h, static_cast<std::size_t>(all.w) * 4, pool);
  return image;
}

Mask raster_as_mask(const Raster &image, const Mask *base, std::uint8_t value, ThreadPool &pool) {
  const IRect all = {0, 0, image.width(), image.height()};
  const std::size_t n = static_cast<std::size_t>(all.w) * static_cast<std::size_t>(all.h);
  std::vector<std::uint8_t> grey(n, value);
  if (base) {
    read_selection(*base, all, grey.data(), static_cast<std::size_t>(all.w), pool, value);
  }
  std::vector<std::uint8_t> rgba(n * 4);
  read_pixels(image, all, rgba.data(), static_cast<std::size_t>(all.w) * 4, pool);
  for (std::size_t i = 0; i < n; ++i) {
    const std::uint8_t *px = rgba.data() + i * 4;
    const float a = px[3] / 255.0f;
    grey[i] =
        static_cast<std::uint8_t>(std::lround(mask_grey(px[0], px[1], px[2]) * a * 255.0f + grey[i] * (1.0f - a)));
  }
  return *mask_from_bytes(all.w, all.h, value, all, grey.data(), static_cast<std::size_t>(all.w), pool);
}

#define EDITOR_PLANE_INSTANCES(P)                                                                                      \
  template IRect plane_bounds<P>(const P &, const P::Grid &, const OffCanvasPtr<P::Grid> &);                           \
  template OffCanvasPtr<P::Grid> relayout_plane<P>(const P &, const P::Grid &, const OffCanvasPtr<P::Grid> &,          \
                                                   P::Grid &, int, int, ThreadPool &);                                 \
  template P::Grid gather_plane<P>(const P &, const P::Grid &, const OffCanvasPtr<P::Grid> &, const IRect &,           \
                                   ThreadPool &);                                                                      \
  template OffCanvasPtr<P::Grid> scatter_plane<P>(const P &, const P::Grid &, const IRect &, P::Grid &, ThreadPool &); \
  template void transform_plane<P>(const P &, P::Grid &, OffCanvasPtr<P::Grid> &, const Projective &, bool, Resample,  \
                                   ThreadPool &, int, int);                                                            \
  template OffCanvasPtr<P::Grid> resample_off_canvas<P>(const P &, const OffCanvas<P::Grid> &, double, double,         \
                                                        Resample, ThreadPool &);                                       \
  template OffCanvasPtr<P::Grid> rotate_off_canvas<P>(const P &, const OffCanvas<P::Grid> &, Rotation, int, int,       \
                                                      ThreadPool &);                                                   \
  template IRect plane_frame<P>(const P &, const P::Grid &, const OffCanvasPtr<P::Grid> &, const IRect &);

EDITOR_PLANE_INSTANCES(RasterPlane)
EDITOR_PLANE_INSTANCES(MaskPlane)

OverflowPtr masked_overflow(const OverflowPtr &outside, const LayerMask *mask, ThreadPool &pool) {
  if (!outside || !mask || !mask->enabled) {
    return outside;
  }
  const MaskPlane plane{mask->value};
  const Mask &canvas = *mask->grid;
  const IRect frame = intersect(unite({0, 0, canvas.width(), canvas.height()}, outside->frame),
                                limits(canvas.width(), canvas.height()));
  LayerMask full(std::make_shared<const Mask>(gather_plane(plane, canvas, mask->outside, frame, pool)), mask->value,
                 true, 0);
  full.density = mask->density;
  full.feather = mask->feather;
  refresh_mask_display(full, frame.w, frame.h, pool);
  const LayerMask view = display_view(full);
  const IRect local{outside->frame.x - frame.x, outside->frame.y - frame.y, outside->frame.w, outside->frame.h};
  auto grid = std::make_shared<const Mask>(gather_plane(MaskPlane{view.value}, *view.grid, nullptr, local, pool));
  auto out = std::make_shared<Overflow>(*outside);
  apply_mask_to_alpha(out->pixels, LayerMask(grid, view.value, true, 0), pool);
  return out;
}

IRect overflow_bounds(const Overflow &outside) { return doc_rect(outside, outside.pixels.bounds()); }

IRect content_bounds(const Raster &raster, const OverflowPtr &outside) {
  return plane_bounds(RasterPlane{}, raster, outside);
}

void copy_pixels(const Raster &src, int sx, int sy, Raster &dst, int dx, int dy, const IRect &rect, ThreadPool &pool) {
  RasterPlane{}.copy(src, sx, sy, dst, dx, dy, rect, pool);
}

Raster gather_content(const Raster &raster, const OverflowPtr &outside, const IRect &frame, ThreadPool &pool) {
  return gather_plane(RasterPlane{}, raster, outside, frame, pool);
}

OverflowPtr scatter_content(const Raster &full, const IRect &frame, Raster &canvas, ThreadPool &pool) {
  return scatter_plane(RasterPlane{}, full, frame, canvas, pool);
}

namespace {

// Copies every byte of `rect` (document coordinates) whatever the alpha: `src` sits at (sx, sy), `dst` at (dx, dy).
// With `high`, `src` is a low byte plane and a missing low tile reads the high one (read_low_plane).
void copy_plane_bytes(const Raster &src, const Raster *high, int sx, int sy, Raster &dst, int dx, int dy, IRect rect,
                      ThreadPool &pool) {
  rect = intersect(intersect(rect, IRect{sx, sy, src.width(), src.height()}), IRect{dx, dy, dst.width(), dst.height()});
  if (rect.empty()) {
    return;
  }
  const std::size_t stride = static_cast<std::size_t>(rect.w) * 4;
  std::vector<std::uint8_t> buf(stride * static_cast<std::size_t>(std::min(rect.h, kStrip)));
  for (int y = rect.y; y < rect.bottom(); y += kStrip) {
    const int n = std::min(kStrip, rect.bottom() - y);
    const IRect from{rect.x - sx, y - sy, rect.w, n};
    if (high) {
      read_low_plane(src, *high, from, buf.data(), stride, pool);
    } else {
      read_pixels(src, from, buf.data(), stride, pool);
    }
    write_plane(dst, rect.x - dx, y - dy, buf.data(), rect.w, n, stride, pool);
  }
}

}

void gather_content_deep(const Raster &hi, const OverflowPtr &hi_out, const Raster &lo, const OverflowPtr &lo_out,
                         const IRect &frame, Raster &hi_full, Raster &lo_full, ThreadPool &pool) {
  hi_full = Raster(frame.w, frame.h);
  lo_full = Raster(frame.w, frame.h);
  const IRect all = intersect(unite(content_bounds(hi, hi_out), content_bounds(lo, lo_out)), frame);
  const IRect inside = intersect(all, hi.canvas());
  copy_plane_bytes(hi, nullptr, 0, 0, hi_full, frame.x, frame.y, inside, pool);
  copy_plane_bytes(lo, &hi, 0, 0, lo_full, frame.x, frame.y, inside, pool);
  const bool paired = hi_out && lo_out && hi_out->frame == lo_out->frame;
  for (const IRect &piece : subtract_rect(all, hi.canvas())) {
    if (hi_out) {
      copy_plane_bytes(hi_out->pixels, nullptr, hi_out->frame.x, hi_out->frame.y, hi_full, frame.x, frame.y, piece,
                       pool);
    }
    if (lo_out) {
      copy_plane_bytes(lo_out->pixels, paired ? &hi_out->pixels : nullptr, lo_out->frame.x, lo_out->frame.y, lo_full,
                       frame.x, frame.y, piece, pool);
    }
  }
}

void scatter_content_deep(const Raster &hi_full, const Raster &lo_full, const IRect &frame, Raster &hi, Raster &lo,
                          OverflowPtr &hi_out, OverflowPtr &lo_out, ThreadPool &pool) {
  hi_out = nullptr;
  lo_out = nullptr;
  const IRect b = unite(hi_full.bounds(), lo_full.bounds());
  if (b.empty()) {
    return;
  }
  const IRect doc{b.x + frame.x, b.y + frame.y, b.w, b.h};
  copy_plane_bytes(hi_full, nullptr, frame.x, frame.y, hi, 0, 0, intersect(doc, hi.canvas()), pool);
  copy_plane_bytes(lo_full, nullptr, frame.x, frame.y, lo, 0, 0, intersect(doc, lo.canvas()), pool);
  const std::vector<IRect> pieces = subtract_rect(doc, hi.canvas());
  if (pieces.empty()) {
    return;
  }
  auto h = std::make_shared<Overflow>();
  auto l = std::make_shared<Overflow>();
  h->frame = l->frame = doc;
  h->pixels = Raster(doc.w, doc.h);
  l->pixels = Raster(doc.w, doc.h);
  for (const IRect &piece : pieces) {
    copy_plane_bytes(hi_full, nullptr, frame.x, frame.y, h->pixels, doc.x, doc.y, piece, pool);
    copy_plane_bytes(lo_full, nullptr, frame.x, frame.y, l->pixels, doc.x, doc.y, piece, pool);
  }
  if (h->pixels.bounds().empty() && l->pixels.bounds().empty()) {
    return;
  }
  hi_out = std::move(h);
  lo_out = std::move(l);
}

double overflow_fit_scale(const Overflow &outside, int width, int height) {
  return std::min({1.0, static_cast<double>(width) / outside.frame.w, static_cast<double>(height) / outside.frame.h});
}

Raster fit_overflow(const Overflow &outside, int width, int height, ThreadPool &pool) {
  const double s = overflow_fit_scale(outside, width, height);
  Raster out(width, height);
  if (s >= 1.0) {
    copy_pixels(outside.pixels, 0, 0, out, 0, 0, intersect(outside.pixels.bounds(), out.canvas()), pool);
    return out;
  }
  const int w = std::max(1, static_cast<int>(std::lround(outside.frame.w * s)));
  const int h = std::max(1, static_cast<int>(std::lround(outside.frame.h * s)));
  const Raster small = RasterPlane{}.resample(outside.pixels, w, h, Resample::Bilinear, pool);
  copy_pixels(small, 0, 0, out, 0, 0, intersect(small.bounds(), out.canvas()), pool);
  return out;
}

}
