#pragma once

#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/paint/brush.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace editor {
namespace brush_internal {

struct TipShape {
  bool round = true;
  float cs = 1.0f;
  float sn = 0.0f;
  float inv_round = 1.0f;
};

struct StrokeJob {
  const StrokeParams *params = nullptr;
  Raster *raster = nullptr;
  const Raster *source = nullptr;
  const Mask *target_src = nullptr;
  Mask *target_out = nullptr;
  std::uint8_t target_value = 255;
  float grey = 0.0f;
  int tiles_x = 0;
  IRect canvas;
  const Mask *mask = nullptr;
  IRect region;
  float r = 0.5f;
  float inner = 0.0f;
  float den = 1.0f;
  float color[3] = {0, 0, 0};
  std::vector<IRect> boxes;
  std::vector<std::vector<std::uint32_t>> bins;
  std::vector<std::uint32_t> touched;
  StrokeParams dual_tip;
  float dual_r = 0.5f;
  float dual_inner = 0.0f;
  float dual_den = 1.0f;
  std::vector<IRect> dual_boxes;
};

IRect apply_heal(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask);
std::vector<float> heal_coverage(const StrokeParams &params, const IRect &canvas, const Mask *mask, IRect &box,
                                 IRect &work);
IRect apply_color_replace(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask);
IRect heal_region(Raster &raster, const IRect &box, const IRect &work, const std::vector<float> &s, int clone_dx,
                  int clone_dy, ThreadPool &pool, const StrokeParams *xf = nullptr);
IRect heal_from_source(Raster &raster, const IRect &box, const IRect &work, const std::vector<float> &s,
                       const std::vector<std::uint8_t> &tgt, const std::vector<std::uint8_t> &src, ThreadPool &pool);
std::pair<int, int> spot_source(const Raster &raster, const StrokeParams &params);
IRect apply_spot(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask);
IRect apply_smudge(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask);

inline IRect stroke_region(const StrokeParams &params, const IRect &canvas) {
  return params.has_clip ? intersect(canvas, params.clip) : canvas;
}

inline IRect dab_box(double cx, double cy, double r, const IRect &region) {
  double lo = -2.0;
  double hi_x = static_cast<double>(region.right()) + 2.0;
  double hi_y = static_cast<double>(region.bottom()) + 2.0;
  double x0 = std::clamp(std::floor(cx - r - 0.5), lo, hi_x);
  double y0 = std::clamp(std::floor(cy - r - 0.5), lo, hi_y);
  double x1 = std::clamp(std::ceil(cx + r - 0.5) + 1.0, lo, hi_x);
  double y1 = std::clamp(std::ceil(cy + r - 0.5) + 1.0, lo, hi_y);
  IRect box{static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(x1 - x0), static_cast<int>(y1 - y0)};
  return intersect(box, region);
}

inline TipShape tip_with(float angle, float roundness) {
  TipShape t;
  t.round = !(roundness < 1.0f);
  const float a = angle * 3.14159265358979323846f / 180.0f;
  t.cs = std::cos(a);
  t.sn = std::sin(a);
  t.inv_round = 1.0f / roundness;
  return t;
}

inline TipShape tip_of(const StrokeParams &p) { return tip_with(p.angle, p.roundness); }

inline float dual_combine(DualMode mode, float a, float b) {
  switch (mode) {
  case DualMode::Multiply:
    return a * b;
  case DualMode::Darken:
    return std::min(a, b);
  case DualMode::Overlay:
    return a < 0.5f ? 2.0f * a * b : 1.0f - 2.0f * (1.0f - a) * (1.0f - b);
  case DualMode::ColorDodge:
    return b >= 1.0f ? (a > 0.0f ? 1.0f : 0.0f) : std::min(1.0f, a / (1.0f - b));
  case DualMode::ColorBurn:
    return b <= 0.0f ? 0.0f : std::max(0.0f, 1.0f - (1.0f - a) / b);
  case DualMode::LinearBurn:
    return std::max(0.0f, a + b - 1.0f);
  }
  return a;
}

inline float noised(float a, int x, int y) {
  const std::uint32_t h = coord_hash(x, y);
  const float t = static_cast<float>(h & 0xffffu) / 65535.0f;
  return std::min(1.0f, std::max(0.0f, a + (t - 0.5f) * 3.6f * a * (1.0f - a)));
}

inline float texture_at(const StrokeParams &p, float a, int x, int y);

inline float textured(const StrokeParams &p, float a, int x, int y) {
  if (p.texture.empty() || !p.tex_each) {
    return a;
  }
  return texture_at(p, a, x, y);
}

inline float texture_at(const StrokeParams &p, float a, int x, int y) {
  const int sx = static_cast<int>(std::floor((static_cast<float>(x) + 0.5f) / p.tex_scale));
  const int sy = static_cast<int>(std::floor((static_cast<float>(y) + 0.5f) / p.tex_scale));
  const int tx = ((sx % p.tex_w) + p.tex_w) % p.tex_w;
  const int ty = ((sy % p.tex_h) + p.tex_h) % p.tex_h;
  const float t =
      static_cast<float>(p.texture[static_cast<std::size_t>(ty) * static_cast<std::size_t>(p.tex_w) + static_cast<std::size_t>(tx)]) /
      255.0f;
  if (p.tex_subtract) {
    return std::max(0.0f, a - p.tex_depth * (1.0f - t));
  }
  return a * (1.0f - p.tex_depth * (1.0f - t));
}

inline float dab_keep(float keep, float flow_a, float lo) {
  if (lo == 0.0f) {
    return keep * (1.0f - flow_a);
  }
  return keep > lo ? keep - (keep - lo) * flow_a : keep;
}

inline void dab_row(float *__restrict row, int x0, int n, float cx, float dy, float r, float inner, float den,
                    float flow, const TipShape &tip, float lo = 0.0f, const StrokeParams *tex = nullptr, int py = 0) {
  if (tip.round) {
    const float dy2 = dy * dy;
    for (int k = 0; k < n; ++k) {
      float dx = (static_cast<float>(x0 + k) + 0.5f) - cx;
      float d = std::sqrt(dx * dx + dy2) / r;
      float t = (d - inner) / den;
      float a = d >= 1.0f ? 0.0f : (d <= inner ? 1.0f : 1.0f - t * t * (3.0f - 2.0f * t));
      if (tex && a > 0.0f) {
        if (tex->noise) {
          a = noised(a, x0 + k, py);
        }
        a = textured(*tex, a, x0 + k, py);
      }
      row[k] = dab_keep(row[k], flow * a, lo);
    }
    return;
  }
  for (int k = 0; k < n; ++k) {
    float dx = (static_cast<float>(x0 + k) + 0.5f) - cx;
    float u = dx * tip.cs - dy * tip.sn;
    float v = (dx * tip.sn + dy * tip.cs) * tip.inv_round;
    float d = std::sqrt(u * u + v * v) / r;
    float t = (d - inner) / den;
    float a = d >= 1.0f ? 0.0f : (d <= inner ? 1.0f : 1.0f - t * t * (3.0f - 2.0f * t));
    if (tex && a > 0.0f) {
      if (tex->noise) {
        a = noised(a, x0 + k, py);
      }
      a = textured(*tex, a, x0 + k, py);
    }
    row[k] = dab_keep(row[k], flow * a, lo);
  }
}

inline constexpr float kTipReach = 1.4143f;

inline float tip_texel(const StrokeParams &p, int x, int y) {
  if (x < 0 || y < 0 || x >= p.tip_w || y >= p.tip_h) {
    return 0.0f;
  }
  return static_cast<float>(p.tip[static_cast<std::size_t>(y) * static_cast<std::size_t>(p.tip_w) + static_cast<std::size_t>(x)]) /
         255.0f;
}

inline float tip_sample(const StrokeParams &p, float x, float y) {
  const float fx = x - 0.5f;
  const float fy = y - 0.5f;
  const float x0 = std::floor(fx);
  const float y0 = std::floor(fy);
  const float ax = fx - x0;
  const float ay = fy - y0;
  const int ix = static_cast<int>(x0);
  const int iy = static_cast<int>(y0);
  const float a = tip_texel(p, ix, iy);
  const float b = tip_texel(p, ix + 1, iy);
  const float c = tip_texel(p, ix, iy + 1);
  const float d = tip_texel(p, ix + 1, iy + 1);
  const float top = a + (b - a) * ax;
  const float bottom = c + (d - c) * ax;
  return top + (bottom - top) * ay;
}

inline void dab_row_tip(float *__restrict row, int x0, int n, float cx, float dy, float r, float flow,
                        const TipShape &tip, const StrokeParams &p, float lo, int py) {
  const float side = static_cast<float>(std::max(p.tip_w, p.tip_h));
  const float k = side / (2.0f * r);
  const float hw = 0.5f * static_cast<float>(p.tip_w);
  const float hh = 0.5f * static_cast<float>(p.tip_h);
  for (int i = 0; i < n; ++i) {
    const float dx = (static_cast<float>(x0 + i) + 0.5f) - cx;
    const float u = dx * tip.cs - dy * tip.sn;
    const float v = (dx * tip.sn + dy * tip.cs) * tip.inv_round;
    float a = tip_sample(p, u * k + hw, v * k + hh);
    if (a > 0.0f) {
      if (p.noise) {
        a = noised(a, x0 + i, py);
      }
      a = textured(p, a, x0 + i, py);
      row[i] = dab_keep(row[i], flow * a, lo);
    }
  }
}

inline void source_row(const Raster &source, int x, int y, int n, std::uint8_t *dst);

inline void clone_texel(const Raster &source, int x, int y, float *out) {
  out[0] = out[1] = out[2] = out[3] = 0.0f;
  if (x < 0 || y < 0 || x >= source.width() || y >= source.height()) {
    return;
  }
  const Tile *t = source.tile(x / kTileSize, y / kTileSize);
  if (!t) {
    return;
  }
  const std::uint8_t *px =
      t->px + static_cast<std::size_t>(y % kTileSize) * kTileStride + static_cast<std::size_t>(x % kTileSize) * 4;
  const float a = static_cast<float>(px[3]) / 255.0f;
  out[0] = static_cast<float>(px[0]) / 255.0f * a;
  out[1] = static_cast<float>(px[1]) / 255.0f * a;
  out[2] = static_cast<float>(px[2]) / 255.0f * a;
  out[3] = a;
}

inline void clone_row(const Raster &source, const StrokeParams &p, int x, int y, int n, std::uint8_t *dst) {
  if (!p.clone_xf) {
    source_row(source, x - p.clone_dx, y - p.clone_dy, n, dst);
    return;
  }
  const std::array<float, 6> &m = p.clone_m;
  const float cy = static_cast<float>(y) + 0.5f;
  for (int i = 0; i < n; ++i) {
    const float cx = static_cast<float>(x + i) + 0.5f;
    const float sx = m[0] * cx + m[2] * cy + m[4] - 0.5f;
    const float sy = m[1] * cx + m[3] * cy + m[5] - 0.5f;
    const float fx = std::floor(sx);
    const float fy = std::floor(sy);
    const float wx = sx - fx;
    const float wy = sy - fy;
    const int qx = static_cast<int>(fx);
    const int qy = static_cast<int>(fy);
    float t00[4], t10[4], t01[4], t11[4];
    clone_texel(source, qx, qy, t00);
    clone_texel(source, qx + 1, qy, t10);
    clone_texel(source, qx, qy + 1, t01);
    clone_texel(source, qx + 1, qy + 1, t11);
    float v[4];
    for (int c = 0; c < 4; ++c) {
      const float a = t00[c] + (t10[c] - t00[c]) * wx;
      const float b = t01[c] + (t11[c] - t01[c]) * wx;
      v[c] = a + (b - a) * wy;
    }
    std::uint8_t *o = dst + static_cast<std::size_t>(i) * 4;
    if (v[3] <= 0.0f) {
      o[0] = o[1] = o[2] = o[3] = 0;
      continue;
    }
    for (int c = 0; c < 3; ++c) {
      o[c] = static_cast<std::uint8_t>(std::lround(std::clamp(v[c] / v[3], 0.0f, 1.0f) * 255.0f));
    }
    o[3] = static_cast<std::uint8_t>(std::lround(std::clamp(v[3], 0.0f, 1.0f) * 255.0f));
  }
}

inline void source_row(const Raster &source, int x, int y, int n, std::uint8_t *dst) {
  std::memset(dst, 0, static_cast<std::size_t>(n) * 4);
  if (y < 0 || y >= source.height()) {
    return;
  }
  for (int i = 0; i < n;) {
    const int sx = x + i;
    if (sx < 0) {
      const int skip = std::min(n - i, -sx);
      i += skip;
      continue;
    }
    if (sx >= source.width()) {
      break;
    }
    const int tx = sx / kTileSize;
    const int run = std::min(n - i, (tx + 1) * kTileSize - sx);
    if (const Tile *t = source.tile(tx, y / kTileSize)) {
      std::memcpy(dst + static_cast<std::size_t>(i) * 4,
                  t->px + static_cast<std::size_t>(y % kTileSize) * kTileStride +
                      static_cast<std::size_t>(sx - tx * kTileSize) * 4,
                  static_cast<std::size_t>(run) * 4);
    }
    i += run;
  }
}

}
}
