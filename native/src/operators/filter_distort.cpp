#include "editor/filter.hpp"

#include "editor/blend.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>

#include "filter_internal.hpp"

namespace editor {

using namespace filter_internal;

namespace filter_internal {

// Offset: each pixel of the canvas (within the selection) takes the pixel (dx, dy)
// behind it; outside the canvas it is transparent, the nearest edge pixel, or wrapped.
IRect apply_offset(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  IRect region = canvas;
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(source, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> out(orig.size());
  const int dx = params.distance;
  const int dy = params.threshold;
  const int mode = static_cast<int>(params.angle);
  auto wrap = [](int v, int n) { return ((v % n) + n) % n; };
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      int sx = x - dx;
      int sy = y - dy;
      float filtered[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      const bool inside = sx >= 0 && sy >= 0 && sx < canvas.w && sy < canvas.h;
      if (!inside && mode == 1) {
        sx = std::clamp(sx, 0, canvas.w - 1);
        sy = std::clamp(sy, 0, canvas.h - 1);
      } else if (!inside && mode == 2) {
        sx = wrap(sx, canvas.w);
        sy = wrap(sy, canvas.h);
      }
      if (inside || mode != 0) {
        const std::uint8_t *p = source.pixel(sx, sy);
        for (int c = 0; c < 4; ++c) {
          filtered[c] = p ? unorm8(p[c]) : 0.0f;
        }
      }
      const std::size_t o = ry * stride + static_cast<std::size_t>(x - region.x) * 4;
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig.data() + o, filtered, k, out.data() + o);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

IRect apply_distort(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  IRect region = intersect(params.box, canvas);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  auto texel = [&](int x, int y, float *out) {
    const std::uint8_t *p = source.pixel(std::clamp(x, 0, canvas.w - 1), std::clamp(y, 0, canvas.h - 1));
    if (!p) {
      out[0] = out[1] = out[2] = out[3] = 0.0f;
      return;
    }
    const float a = unorm8(p[3]);
    out[0] = unorm8(p[0]) * a;
    out[1] = unorm8(p[1]) * a;
    out[2] = unorm8(p[2]) * a;
    out[3] = a;
  };
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(source, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> out(orig.size());
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      float sx;
      float sy;
      distort_source(params, static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, sx, sy);
      const float fx = sx - 0.5f;
      const float fy = sy - 0.5f;
      const float x0 = std::floor(fx);
      const float y0 = std::floor(fy);
      const float ax = fx - x0;
      const float ay = fy - y0;
      float t00[4];
      float t10[4];
      float t01[4];
      float t11[4];
      texel(static_cast<int>(x0), static_cast<int>(y0), t00);
      texel(static_cast<int>(x0) + 1, static_cast<int>(y0), t10);
      texel(static_cast<int>(x0), static_cast<int>(y0) + 1, t01);
      texel(static_cast<int>(x0) + 1, static_cast<int>(y0) + 1, t11);
      float acc[4];
      for (int c = 0; c < 4; ++c) {
        const float top = t00[c] + (t10[c] - t00[c]) * ax;
        const float bottom = t01[c] + (t11[c] - t01[c]) * ax;
        acc[c] = top + (bottom - top) * ay;
      }
      float filtered[4];
      if (acc[3] > 0.0f) {
        filtered[0] = std::min(1.0f, acc[0] / acc[3]);
        filtered[1] = std::min(1.0f, acc[1] / acc[3]);
        filtered[2] = std::min(1.0f, acc[2] / acc[3]);
      } else {
        filtered[0] = filtered[1] = filtered[2] = 0.0f;
      }
      filtered[3] = acc[3];
      const std::size_t o = ry * stride + static_cast<std::size_t>(x - region.x) * 4;
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig.data() + o, filtered, k, out.data() + o);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

}

void distort_source(const FilterParams &params, float px, float py, float &sx, float &sy) {
  constexpr float kPi = 3.14159265358979323846f;
  const IRect &b = params.box;
  const float hw = static_cast<float>(b.w) * 0.5f;
  const float hh = static_cast<float>(b.h) * 0.5f;
  const float cx = static_cast<float>(b.x) + hw;
  const float cy = static_cast<float>(b.y) + hh;
  const float u = (px - cx) / hw;
  const float v = (py - cy) / hh;
  const float d = std::sqrt(u * u + v * v);
  sx = px;
  sy = py;
  switch (params.kind) {
  case FilterKind::Twirl: {
    if (d < 1.0f) {
      const float t = static_cast<float>(params.angle) * kPi / 180.0f * (1.0f - d) * (1.0f - d);
      const float su = u * std::cos(t) - v * std::sin(t);
      const float sv = u * std::sin(t) + v * std::cos(t);
      sx = cx + su * hw;
      sy = cy + sv * hh;
    }
    break;
  }
  case FilterKind::Pinch: {
    if (d < 1.0f && d > 0.0f) {
      const float f = std::pow(std::sin(kPi * 0.5f * d), -static_cast<float>(params.amount));
      sx = cx + u * f * hw;
      sy = cy + v * f * hh;
    }
    break;
  }
  case FilterKind::Spherize: {
    if (d < 1.0f && d > 0.0f) {
      const float a = static_cast<float>(params.amount);
      const float e = a >= 0.0f ? 1.0f + a : 1.0f / (1.0f - a);
      const float f = std::pow(d, e) / d;
      sx = cx + u * f * hw;
      sy = cy + v * f * hh;
    }
    break;
  }
  case FilterKind::Polar: {
    if (params.distance == 0) {
      // Rectangular to Polar: the source's top row becomes the centre, its width the circle.
      float t = std::atan2(u, -v) / (2.0f * kPi);
      t = t < 0.0f ? t + 1.0f : t;
      sx = static_cast<float>(b.x) + t * static_cast<float>(b.w);
      sy = static_cast<float>(b.y) + d * static_cast<float>(b.h);
    } else {
      const float t = (px - static_cast<float>(b.x)) / static_cast<float>(b.w);
      const float r = (py - static_cast<float>(b.y)) / static_cast<float>(b.h);
      const float a = t * 2.0f * kPi;
      sx = cx + r * std::sin(a) * hw;
      sy = cy - r * std::cos(a) * hh;
    }
    break;
  }
  case FilterKind::Ripple: {
    const float lambda = static_cast<float>(std::max(1, params.distance));
    const float amp = static_cast<float>(params.amount) * lambda * 0.25f;
    sx = px + amp * std::sin(2.0f * kPi * py / lambda);
    sy = py + amp * std::sin(2.0f * kPi * px / lambda);
    break;
  }
  case FilterKind::Wave: {
    const float lambda = static_cast<float>(std::max(1, params.distance));
    const float amp = static_cast<float>(params.amount);
    const int type = static_cast<int>(params.angle);
    auto wave = [&](float t) {
      if (type == 1) {
        const float f = t + 0.25f - std::floor(t + 0.25f);
        return 1.0f - 4.0f * std::fabs(f - 0.5f);
      }
      const float s = std::sin(2.0f * kPi * t);
      return type == 2 ? (s >= 0.0f ? 1.0f : -1.0f) : s;
    };
    sx = px + amp * wave(py / lambda);
    sy = py + amp * wave(px / lambda);
    break;
  }
  case FilterKind::ZigZag: {
    if (d < 1.0f && d > 0.0f) {
      const float a = static_cast<float>(params.amount);
      const float w = std::sin(2.0f * kPi * static_cast<float>(params.distance) * d) * (1.0f - d);
      const int style = static_cast<int>(params.angle);
      float su = u;
      float sv = v;
      if (style != 0) {
        const float f = (d + a * 0.1f * w) / d;
        su *= f;
        sv *= f;
      }
      if (style != 1) {
        const float t = a * kPi * 0.25f * w;
        const float ru = su * std::cos(t) - sv * std::sin(t);
        const float rv = su * std::sin(t) + sv * std::cos(t);
        su = ru;
        sv = rv;
      }
      sx = cx + su * hw;
      sy = cy + sv * hh;
    }
    break;
  }
  default:
    break;
  }
}

}
