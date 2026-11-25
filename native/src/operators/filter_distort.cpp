#include "editor/operators/filter.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/blend.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/operators/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>

#include "filter_internal.hpp"

namespace editor {

using namespace filter_internal;

namespace filter_internal {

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
  const int dx = params.distance;
  const int dy = params.threshold;
  const int mode = static_cast<int>(params.angle);
  auto wrap = [](int v, int n) { return ((v % n) + n) % n; };
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *, float *filtered) {
                            int sx = x - dx;
                            int sy = y - dy;
                            filtered[0] = filtered[1] = filtered[2] = filtered[3] = 0.0f;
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
                          });
}

IRect apply_lens_correction(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  IRect region = canvas;
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  const float cx = static_cast<float>(canvas.w) * 0.5f;
  const float cy = static_cast<float>(canvas.h) * 0.5f;
  const float norm = std::hypot(cx, cy);
  const float k = static_cast<float>(params.lens[0] / 100.0) * 0.3f;
  const float scales[3] = {1.0f + static_cast<float>(params.lens[1] / 100.0) * 0.01f, 1.0f,
                           1.0f + static_cast<float>(params.lens[2] / 100.0) * 0.01f};
  const float vignette = static_cast<float>(params.lens[3] / 100.0);
  const float mid = static_cast<float>(params.lens[4] / 100.0);
  const float zoom = static_cast<float>(params.lens[5] / 100.0);
  const float a = static_cast<float>(params.angle) * 3.14159265358979323846f / 180.0f;
  const float ca = std::cos(a);
  const float sa = std::sin(a);
  auto texel = [&](int x, int y, float *out) {
    const std::uint8_t *p = x >= 0 && y >= 0 && x < canvas.w && y < canvas.h ? source.pixel(x, y) : nullptr;
    if (!p) {
      out[0] = out[1] = out[2] = out[3] = 0.0f;
      return;
    }
    const float al = unorm8(p[3]);
    out[0] = unorm8(p[0]) * al;
    out[1] = unorm8(p[1]) * al;
    out[2] = unorm8(p[2]) * al;
    out[3] = al;
  };
  auto bilinear = [&](float sx, float sy, float *acc) {
    const float fx = sx - 0.5f;
    const float fy = sy - 0.5f;
    const float x0 = std::floor(fx);
    const float y0 = std::floor(fy);
    const float ax = fx - x0;
    const float ay = fy - y0;
    float t[4][4];
    texel(static_cast<int>(x0), static_cast<int>(y0), t[0]);
    texel(static_cast<int>(x0) + 1, static_cast<int>(y0), t[1]);
    texel(static_cast<int>(x0), static_cast<int>(y0) + 1, t[2]);
    texel(static_cast<int>(x0) + 1, static_cast<int>(y0) + 1, t[3]);
    for (int c = 0; c < 4; ++c) {
      const float top = t[0][c] + (t[1][c] - t[0][c]) * ax;
      const float bottom = t[2][c] + (t[3][c] - t[2][c]) * ax;
      acc[c] = top + (bottom - top) * ay;
    }
  };
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *, float *filtered) {
                            const float qx0 = (static_cast<float>(x) + 0.5f - cx) / norm;
                            const float qy0 = (static_cast<float>(y) + 0.5f - cy) / norm;
                            const float qx = (qx0 * ca + qy0 * sa) / zoom;
                            const float qy = (-qx0 * sa + qy0 * ca) / zoom;
                            const float d = 1.0f + k * (qx * qx + qy * qy);
                            float out[3] = {0, 0, 0};
                            float alpha = 0.0f;
                            for (int c = 0; c < 3; ++c) {
                              const float s = d * scales[c];
                              float acc[4];
                              bilinear(cx + qx * s * norm, cy + qy * s * norm, acc);
                              out[c] = acc[3] > 0.0f ? acc[c] / acc[3] : 0.0f;
                              if (c == 1) {
                                alpha = acc[3];
                              }
                            }
                            const float r = std::sqrt(qx0 * qx0 + qy0 * qy0);
                            const float t = std::clamp((r - mid) / std::max(1e-3f, 1.0f - mid), 0.0f, 1.0f);
                            const float v = 1.0f + vignette * t * t * (3.0f - 2.0f * t);
                            for (int c = 0; c < 3; ++c) {
                              filtered[c] = std::clamp(out[c] * v, 0.0f, 1.0f);
                            }
                            filtered[3] = alpha;
                          });
}

IRect apply_radial_blur(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  IRect region = canvas;
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  const float amount = static_cast<float>(params.radial[0]);
  const bool zoom = params.radial[1] > 0.5;
  const int quality = static_cast<int>(params.radial[2]);
  const float cx = static_cast<float>(params.radial[3]) * static_cast<float>(canvas.w);
  const float cy = static_cast<float>(params.radial[4]) * static_cast<float>(canvas.h);
  const float span = zoom ? amount * 0.005f : amount * 0.6f * 3.14159265358979323846f / 180.0f;
  const float density = quality == 0 ? 0.25f : quality == 1 ? 0.5f : 1.0f;
  const int cap = quality == 0 ? 24 : quality == 1 ? 64 : 160;
  const std::size_t stride = static_cast<std::size_t>(canvas.w) * 4;
  std::vector<std::uint8_t> flat(stride * static_cast<std::size_t>(canvas.h));
  read_pixels(source, canvas, flat.data(), stride, pool);
  auto texel = [&](int x, int y, float *out) {
    const std::uint8_t *p = flat.data() + static_cast<std::size_t>(std::clamp(y, 0, canvas.h - 1)) * stride +
                            static_cast<std::size_t>(std::clamp(x, 0, canvas.w - 1)) * 4;
    const float al = static_cast<float>(p[3]) * (1.0f / 255.0f);
    const float k = al * (1.0f / 255.0f);
    out[0] = static_cast<float>(p[0]) * k;
    out[1] = static_cast<float>(p[1]) * k;
    out[2] = static_cast<float>(p[2]) * k;
    out[3] = al;
  };
  auto sample = [&](float sx, float sy, float *acc) {
    float t[4][4];
    if (quality == 0) {
      texel(static_cast<int>(std::floor(sx)), static_cast<int>(std::floor(sy)), t[0]);
      for (int c = 0; c < 4; ++c) {
        acc[c] += t[0][c];
      }
      return;
    }
    const float fx = sx - 0.5f;
    const float fy = sy - 0.5f;
    const float x0 = std::floor(fx);
    const float y0 = std::floor(fy);
    const float ax = fx - x0;
    const float ay = fy - y0;
    texel(static_cast<int>(x0), static_cast<int>(y0), t[0]);
    texel(static_cast<int>(x0) + 1, static_cast<int>(y0), t[1]);
    texel(static_cast<int>(x0), static_cast<int>(y0) + 1, t[2]);
    texel(static_cast<int>(x0) + 1, static_cast<int>(y0) + 1, t[3]);
    for (int c = 0; c < 4; ++c) {
      const float top = t[0][c] + (t[1][c] - t[0][c]) * ax;
      const float bottom = t[2][c] + (t[3][c] - t[2][c]) * ax;
      acc[c] += top + (bottom - top) * ay;
    }
  };
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *, float *filtered) {
                            const float dx = static_cast<float>(x) + 0.5f - cx;
                            const float dy = static_cast<float>(y) + 0.5f - cy;
                            const float r = std::hypot(dx, dy);
                            const int n = std::clamp(static_cast<int>(std::ceil(r * span * density)), 1, cap);
                            float acc[4] = {0, 0, 0, 0};
                            if (n == 1) {
                              sample(cx + dx, cy + dy, acc);
                            } else if (zoom) {
                              for (int i = 0; i < n; ++i) {
                                const float s = 1.0f - span * static_cast<float>(i) / static_cast<float>(n - 1);
                                sample(cx + dx * s, cy + dy * s, acc);
                              }
                            } else {
                              const float step = span / static_cast<float>(n - 1);
                              const float c0 = std::cos(-span * 0.5f);
                              const float s0 = std::sin(-span * 0.5f);
                              const float cs = std::cos(step);
                              const float ss = std::sin(step);
                              float vx = dx * c0 - dy * s0;
                              float vy = dx * s0 + dy * c0;
                              for (int i = 0; i < n; ++i) {
                                sample(cx + vx, cy + vy, acc);
                                const float nx = vx * cs - vy * ss;
                                vy = vx * ss + vy * cs;
                                vx = nx;
                              }
                            }
                            const float inv = 1.0f / static_cast<float>(n);
                            const float alpha = acc[3] * inv;
                            for (int c = 0; c < 3; ++c) {
                              filtered[c] = alpha > 0.0f ? std::clamp(acc[c] / acc[3], 0.0f, 1.0f) : 0.0f;
                            }
                            filtered[3] = alpha;
                          });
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
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *, float *filtered) {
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
                            if (acc[3] > 0.0f) {
                              filtered[0] = std::min(1.0f, acc[0] / acc[3]);
                              filtered[1] = std::min(1.0f, acc[1] / acc[3]);
                              filtered[2] = std::min(1.0f, acc[2] / acc[3]);
                            } else {
                              filtered[0] = filtered[1] = filtered[2] = 0.0f;
                            }
                            filtered[3] = acc[3];
                          });
}

}

void distort_source(const FilterParams &params, float px, float py, float &sx, float &sy) {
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
      const float t = static_cast<float>(params.angle) * kPiF / 180.0f * (1.0f - d) * (1.0f - d);
      const float su = u * std::cos(t) - v * std::sin(t);
      const float sv = u * std::sin(t) + v * std::cos(t);
      sx = cx + su * hw;
      sy = cy + sv * hh;
    }
    break;
  }
  case FilterKind::Pinch: {
    if (d < 1.0f && d > 0.0f) {
      const float f = std::pow(std::sin(kPiF * 0.5f * d), -static_cast<float>(params.amount));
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
      float t = std::atan2(u, -v) / (2.0f * kPiF);
      t = t < 0.0f ? t + 1.0f : t;
      sx = static_cast<float>(b.x) + t * static_cast<float>(b.w);
      sy = static_cast<float>(b.y) + d * static_cast<float>(b.h);
    } else {
      const float t = (px - static_cast<float>(b.x)) / static_cast<float>(b.w);
      const float r = (py - static_cast<float>(b.y)) / static_cast<float>(b.h);
      const float a = t * 2.0f * kPiF;
      sx = cx + r * std::sin(a) * hw;
      sy = cy - r * std::cos(a) * hh;
    }
    break;
  }
  case FilterKind::Ripple: {
    const float lambda = static_cast<float>(std::max(1, params.distance));
    const float amp = static_cast<float>(params.amount) * lambda * 0.25f;
    sx = px + amp * std::sin(2.0f * kPiF * py / lambda);
    sy = py + amp * std::sin(2.0f * kPiF * px / lambda);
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
      const float s = std::sin(2.0f * kPiF * t);
      return type == 2 ? (s >= 0.0f ? 1.0f : -1.0f) : s;
    };
    sx = px + amp * wave(py / lambda);
    sy = py + amp * wave(px / lambda);
    break;
  }
  case FilterKind::ZigZag: {
    if (d < 1.0f && d > 0.0f) {
      const float a = static_cast<float>(params.amount);
      const float w = std::sin(2.0f * kPiF * static_cast<float>(params.distance) * d) * (1.0f - d);
      const int style = static_cast<int>(params.angle);
      float su = u;
      float sv = v;
      if (style != 0) {
        const float f = (d + a * 0.1f * w) / d;
        su *= f;
        sv *= f;
      }
      if (style != 1) {
        const float t = a * kPiF * 0.25f * w;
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
