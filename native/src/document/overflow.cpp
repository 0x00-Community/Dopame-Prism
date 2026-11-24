#include "editor/overflow.hpp"

#include "editor/raster_ops.hpp"
#include "editor/resize.hpp"
#include "editor/smart_object.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>

namespace editor {

namespace {

constexpr int kStrip = 256;

Projective shift(double tx, double ty) {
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

}

IRect overflow_bounds(const Overflow &outside) {
  IRect b = outside.pixels.bounds();
  if (b.empty()) {
    return {};
  }
  return {b.x + outside.frame.x, b.y + outside.frame.y, b.w, b.h};
}

IRect content_bounds(const Raster &raster, const OverflowPtr &outside) {
  return unite(raster.bounds(), outside ? overflow_bounds(*outside) : IRect{});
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

void copy_pixels(const Raster &src, int sx, int sy, Raster &dst, int dx, int dy, const IRect &rect, ThreadPool &pool) {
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

OverflowPtr relayout(const Raster &before, const OverflowPtr &outside, Raster &after, int dx, int dy,
                     ThreadPool &pool) {
  const IRect all = content_bounds(before, outside);
  if (all.empty()) {
    return nullptr;
  }
  const IRect canvas = after.canvas();
  const IRect frame{all.x + dx, all.y + dy, all.w, all.h};
  auto out = std::make_shared<Overflow>();
  out->frame = frame;
  bool used = false;
  auto spill = [&](const Raster &src, int sx, int sy, const IRect &moved) {
    for (const IRect &piece : subtract_rect(moved, canvas)) {
      if (!used) {
        out->pixels = Raster(frame.w, frame.h);
        used = true;
      }
      copy_pixels(src, sx + dx, sy + dy, out->pixels, frame.x, frame.y, piece, pool);
    }
  };
  const IRect b = before.bounds();
  spill(before, 0, 0, {b.x + dx, b.y + dy, b.w, b.h});
  if (outside) {
    for (const IRect &s : subtract_rect(overflow_bounds(*outside), before.canvas())) {
      const IRect moved{s.x + dx, s.y + dy, s.w, s.h};
      copy_pixels(outside->pixels, outside->frame.x + dx, outside->frame.y + dy, after, 0, 0, intersect(moved, canvas),
                  pool);
      spill(outside->pixels, outside->frame.x, outside->frame.y, moved);
    }
  }
  if (!used || out->pixels.bounds().empty()) {
    return nullptr;
  }
  return out;
}

Raster gather_content(const Raster &raster, const OverflowPtr &outside, const IRect &frame, ThreadPool &pool) {
  Raster full(frame.w, frame.h);
  copy_pixels(raster, 0, 0, full, frame.x, frame.y, intersect(raster.bounds(), frame), pool);
  if (outside) {
    for (const IRect &s : subtract_rect(overflow_bounds(*outside), raster.canvas())) {
      copy_pixels(outside->pixels, outside->frame.x, outside->frame.y, full, frame.x, frame.y, intersect(s, frame),
                  pool);
    }
  }
  return full;
}

OverflowPtr scatter_content(const Raster &full, const IRect &frame, Raster &canvas, ThreadPool &pool) {
  const IRect b = full.bounds();
  if (b.empty()) {
    return nullptr;
  }
  const IRect doc{b.x + frame.x, b.y + frame.y, b.w, b.h};
  copy_pixels(full, frame.x, frame.y, canvas, 0, 0, intersect(doc, canvas.canvas()), pool);
  const std::vector<IRect> pieces = subtract_rect(doc, canvas.canvas());
  if (pieces.empty()) {
    return nullptr;
  }
  auto out = std::make_shared<Overflow>();
  out->frame = doc;
  out->pixels = Raster(doc.w, doc.h);
  for (const IRect &piece : pieces) {
    copy_pixels(full, frame.x, frame.y, out->pixels, doc.x, doc.y, piece, pool);
  }
  if (out->pixels.bounds().empty()) {
    return nullptr;
  }
  return out;
}

bool transform_with_overflow(Raster &raster, OverflowPtr &outside, const Projective &h, bool affine, Resample mode,
                             ThreadPool &pool, int width, int height) {
  const IRect src = content_bounds(raster, outside);
  if (src.empty()) {
    return false;
  }
  double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
  const double cx[4] = {static_cast<double>(src.x), static_cast<double>(src.right()), static_cast<double>(src.x),
                        static_cast<double>(src.right())};
  const double cy[4] = {static_cast<double>(src.y), static_cast<double>(src.y), static_cast<double>(src.bottom()),
                        static_cast<double>(src.bottom())};
  for (int i = 0; i < 4; ++i) {
    double ox = 0.0, oy = 0.0;
    if (!map_point(h, cx[i], cy[i], ox, oy)) {
      return false;
    }
    x0 = std::min(x0, ox);
    y0 = std::min(y0, oy);
    x1 = std::max(x1, ox);
    y1 = std::max(y1, oy);
  }
  const IRect canvas{0, 0, width > 0 ? width : raster.width(), height > 0 ? height : raster.height()};
  const IRect mapped{static_cast<int>(std::floor(x0)) - 1, static_cast<int>(std::floor(y0)) - 1,
                     static_cast<int>(std::ceil(x1) - std::floor(x0)) + 2,
                     static_cast<int>(std::ceil(y1) - std::floor(y0)) + 2};
  if (!outside && intersect(mapped, canvas) == mapped) {
    return false;
  }
  const IRect dst = intersect(unite(canvas, mapped), {-kMaxOffCanvas, -kMaxOffCanvas, canvas.w + 2 * kMaxOffCanvas,
                                                      canvas.h + 2 * kMaxOffCanvas});
  const Raster full = gather_content(raster, outside, src, pool);
  const Projective local = compose(shift(-dst.x, -dst.y), compose(h, shift(src.x, src.y)));
  Raster moved;
  if (affine) {
    const Affine m{local.m[0], local.m[3], local.m[1], local.m[4], local.m[2], local.m[5]};
    moved = transform_raster(full, m, mode, pool, dst.w, dst.h);
  } else {
    moved = transform_raster_projective(full, local, mode, pool, dst.w, dst.h);
  }
  Raster next(canvas.w, canvas.h);
  outside = scatter_content(moved, dst, next, pool);
  raster = std::move(next);
  return true;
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
  const Raster small = std::move(resample_layers({&outside.pixels}, w, h, Resample::Bilinear, pool)[0]);
  copy_pixels(small, 0, 0, out, 0, 0, intersect(small.bounds(), out.canvas()), pool);
  return out;
}

OverflowPtr resample_overflow(const Overflow &outside, double sx, double sy, Resample mode, ThreadPool &pool) {
  const int x0 = static_cast<int>(std::floor(outside.frame.x * sx));
  const int y0 = static_cast<int>(std::floor(outside.frame.y * sy));
  const int x1 = static_cast<int>(std::ceil(outside.frame.right() * sx));
  const int y1 = static_cast<int>(std::ceil(outside.frame.bottom() * sy));
  if (x1 <= x0 || y1 <= y0) {
    return nullptr;
  }
  auto out = std::make_shared<Overflow>();
  out->frame = {x0, y0, x1 - x0, y1 - y0};
  out->pixels = std::move(resample_layers({&outside.pixels}, x1 - x0, y1 - y0, mode, pool)[0]);
  return out->pixels.bounds().empty() ? nullptr : out;
}

}
