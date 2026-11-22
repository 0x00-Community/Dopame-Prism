#include "editor/gradient.hpp"

#include "editor/blend.hpp"
#include "editor/layer_mask.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#if defined(__clang__)
#define EDITOR_VECTORIZE_LOOP _Pragma("clang loop vectorize(enable) interleave(enable)")
#else
#define EDITOR_VECTORIZE_LOOP
#endif

namespace editor {

namespace {

constexpr std::size_t kTilePixels = static_cast<std::size_t>(kTileSize) * kTileSize;

struct Geometry {
  float ax = 0.0f;
  float ay = 0.0f;
  float dx = 0.0f;
  float dy = 0.0f;
  float len2 = 0.0f;
  float len = 0.0f;
  float base = 0.0f;
};

Geometry geometry_of(const GradientParams &p) {
  Geometry g;
  g.ax = p.x0;
  g.ay = p.y0;
  g.dx = p.x1 - p.x0;
  g.dy = p.y1 - p.y0;
  g.len2 = g.dx * g.dx + g.dy * g.dy;
  g.len = std::sqrt(g.len2);
  g.base = std::atan2(-g.dy, g.dx);
  return g;
}

inline float clamp01(float t) { return t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t); }

inline float linear_t(const Geometry &g, float px, float py) {
  float qx = px - g.ax;
  float qy = py - g.ay;
  return clamp01((qx * g.dx + qy * g.dy) / g.len2);
}

inline float radial_t(const Geometry &g, float px, float py) {
  float qx = px - g.ax;
  float qy = py - g.ay;
  return clamp01(std::sqrt(qx * qx + qy * qy) / g.len);
}

inline float reflected_t(const Geometry &g, float px, float py) {
  float qx = px - g.ax;
  float qy = py - g.ay;
  return clamp01(std::fabs(qx * g.dx + qy * g.dy) / g.len2);
}

// The angle is measured with y up, so the sweep runs counterclockwise on screen.
inline float angle_t(const Geometry &g, float px, float py) {
  constexpr float kTwoPi = 6.28318530717958647692f;
  float a = std::atan2(-(py - g.ay), px - g.ax) - g.base;
  a = a < 0.0f ? a + kTwoPi : a;
  a = a >= kTwoPi ? a - kTwoPi : a;
  return clamp01(a / kTwoPi);
}

inline float diamond_t(const Geometry &g, float px, float py) {
  float qx = px - g.ax;
  float qy = py - g.ay;
  float u = std::fabs(qx * g.dx + qy * g.dy);
  float v = std::fabs(qx * g.dy - qy * g.dx);
  return clamp01((u + v) / g.len2);
}

template <GradientKind K> inline float kind_t(const Geometry &g, float px, float py) {
  if constexpr (K == GradientKind::Radial) {
    return radial_t(g, px, py);
  } else if constexpr (K == GradientKind::Angle) {
    return angle_t(g, px, py);
  } else if constexpr (K == GradientKind::Reflected) {
    return reflected_t(g, px, py);
  } else if constexpr (K == GradientKind::Diamond) {
    return diamond_t(g, px, py);
  } else {
    return linear_t(g, px, py);
  }
}

inline float mix(float a, float b, float t) { return a * (1.0f - t) + b * t; }

struct GradientJob {
  Geometry geo;
  GradientKind kind = GradientKind::Linear;
  float from[4] = {0, 0, 0, 0};
  float to[4] = {0, 0, 0, 0};
  float grey_from = 0.0f;
  float grey_to = 0.0f;
  float opacity = 1.0f;
};

template <GradientKind K>
bool coverage_row(const GradientJob &job, int x0, int n, float py, float *__restrict t, float *__restrict s) {
  const Geometry g = job.geo;
  const float fa = job.from[3];
  const float ta = job.to[3];
  const float opacity = job.opacity;
  int any = 0;
  EDITOR_VECTORIZE_LOOP
  for (int i = 0; i < n; ++i) {
    float px = static_cast<float>(x0 + i) + 0.5f;
    float ti = kind_t<K>(g, px, py);
    float si = mix(fa, ta, ti) * opacity;
    t[i] = ti;
    s[i] = si;
    any |= si != 0.0f ? 1 : 0;
  }
  return any != 0;
}

bool coverage(const GradientJob &job, int x0, int n, float py, float *t, float *s) {
  switch (job.kind) {
  case GradientKind::Radial:
    return coverage_row<GradientKind::Radial>(job, x0, n, py, t, s);
  case GradientKind::Angle:
    return coverage_row<GradientKind::Angle>(job, x0, n, py, t, s);
  case GradientKind::Reflected:
    return coverage_row<GradientKind::Reflected>(job, x0, n, py, t, s);
  case GradientKind::Diamond:
    return coverage_row<GradientKind::Diamond>(job, x0, n, py, t, s);
  case GradientKind::Linear:
    break;
  }
  return coverage_row<GradientKind::Linear>(job, x0, n, py, t, s);
}

void blend_row(const GradientJob &job, std::uint8_t *__restrict px, const float *__restrict t,
               const float *__restrict s, int n) {
  float pr[kTileSize];
  float pg[kTileSize];
  float pb[kTileSize];
  float pa[kTileSize];
  EDITOR_VECTORIZE_LOOP
  for (int i = 0; i < n; ++i) {
    pr[i] = static_cast<float>(px[i * 4]) / 255.0f;
    pg[i] = static_cast<float>(px[i * 4 + 1]) / 255.0f;
    pb[i] = static_cast<float>(px[i * 4 + 2]) / 255.0f;
    pa[i] = static_cast<float>(px[i * 4 + 3]) / 255.0f;
  }
  const float fr = job.from[0];
  const float fg = job.from[1];
  const float fb = job.from[2];
  const float tr = job.to[0];
  const float tg = job.to[1];
  const float tb = job.to[2];
  EDITOR_VECTORIZE_LOOP
  for (int i = 0; i < n; ++i) {
    float si = s[i];
    float ti = t[i];
    float al = pa[i];
    float a = si + al * (1.0f - si);
    float keep = 1.0f - si;
    float cr = a > 0.0f ? (mix(fr, tr, ti) * si + pr[i] * al * keep) / a : 0.0f;
    float cg = a > 0.0f ? (mix(fg, tg, ti) * si + pg[i] * al * keep) / a : 0.0f;
    float cb = a > 0.0f ? (mix(fb, tb, ti) * si + pb[i] * al * keep) / a : 0.0f;
    bool skip = si == 0.0f;
    pr[i] = skip ? pr[i] : cr;
    pg[i] = skip ? pg[i] : cg;
    pb[i] = skip ? pb[i] : cb;
    pa[i] = skip ? al : a;
  }
  std::uint8_t q[4][kTileSize];
  for (int i = 0; i < n; ++i) {
    q[0][i] = quantize8(pr[i]);
  }
  for (int i = 0; i < n; ++i) {
    q[1][i] = quantize8(pg[i]);
  }
  for (int i = 0; i < n; ++i) {
    q[2][i] = quantize8(pb[i]);
  }
  for (int i = 0; i < n; ++i) {
    q[3][i] = quantize8(pa[i]);
  }
  for (int i = 0; i < n; ++i) {
    px[i * 4] = q[0][i];
    px[i * 4 + 1] = q[1][i];
    px[i * 4 + 2] = q[2][i];
    px[i * 4 + 3] = q[3][i];
  }
}

bool mask_row_coverage(float *__restrict s, const std::uint8_t *__restrict k, int n) {
  int any = 0;
  EDITOR_VECTORIZE_LOOP
  for (int i = 0; i < n; ++i) {
    float si = s[i] * (static_cast<float>(k[i]) / 255.0f);
    s[i] = si;
    any |= si != 0.0f ? 1 : 0;
  }
  return any != 0;
}

bool tile_coverage(const GradientJob &job, int tx, int ty, const IRect &sub, const MaskTile *mask, float *tbuf,
                   float *sbuf) {
  const int ox = tx * kTileSize;
  const int oy = ty * kTileSize;
  bool any = false;
  for (int y = sub.y; y < sub.bottom(); ++y) {
    std::size_t off = static_cast<std::size_t>(y - sub.y) * kTileSize;
    float py = static_cast<float>(y) + 0.5f;
    bool row_any = coverage(job, sub.x, sub.w, py, tbuf + off, sbuf + off);
    if (mask) {
      row_any = mask_row_coverage(sbuf + off, mask_row(*mask, sub.x - ox, y - oy), sub.w);
    }
    any = any || row_any;
  }
  return any;
}

struct MaskTarget {
  const Mask *src = nullptr;
  Mask *out = nullptr;
  std::uint8_t value = 255;
};

bool process_mask_tile(const GradientJob &job, const MaskTarget &target, int tx, int ty, const IRect &sub,
                       const MaskTile *mask) {
  thread_local std::vector<float> tbuf(kTilePixels);
  thread_local std::vector<float> sbuf(kTilePixels);
  if (!tile_coverage(job, tx, ty, sub, mask, tbuf.data(), sbuf.data())) {
    return false;
  }
  const int ox = tx * kTileSize;
  const int oy = ty * kTileSize;
  auto tile = editable_mask_tile(*target.src, target.value, tx, ty);
  for (int y = sub.y; y < sub.bottom(); ++y) {
    std::size_t off = static_cast<std::size_t>(y - sub.y) * kTileSize;
    const float *t = tbuf.data() + off;
    const float *sv = sbuf.data() + off;
    std::uint8_t *px = tile->px + static_cast<std::size_t>(y - oy) * kTileSize + static_cast<std::size_t>(sub.x - ox);
    for (int i = 0; i < sub.w; ++i) {
      float si = sv[i];
      if (si == 0.0f) {
        continue;
      }
      float g = mix(job.grey_from, job.grey_to, t[i]);
      px[i] = quantize8(mask_paint(unorm8(px[i]), g, si));
    }
  }
  IRect r = target.src->tile_rect(tx, ty);
  target.out->set_tile(tx, ty, finish_mask_tile(std::move(tile), {r.x - ox, r.y - oy, r.w, r.h}, target.value));
  return true;
}

bool process_tile(const GradientJob &job, Raster &raster, int tx, int ty, const IRect &sub, const MaskTile *mask) {
  thread_local std::vector<float> tbuf(kTilePixels);
  thread_local std::vector<float> sbuf(kTilePixels);
  if (!tile_coverage(job, tx, ty, sub, mask, tbuf.data(), sbuf.data())) {
    return false;
  }
  const int ox = tx * kTileSize;
  const int oy = ty * kTileSize;
  Tile &tile = raster.writable(tx, ty);
  for (int y = sub.y; y < sub.bottom(); ++y) {
    std::size_t off = static_cast<std::size_t>(y - sub.y) * kTileSize;
    std::uint8_t *px =
        tile.px + static_cast<std::size_t>(y - oy) * kTileStride + static_cast<std::size_t>(sub.x - ox) * 4;
    blend_row(job, px, tbuf.data() + off, sbuf.data() + off, sub.w);
  }
  raster.finish(tx, ty);
  return true;
}

}

bool gradient_degenerate(const GradientParams &params) {
  Geometry g = geometry_of(params);
  return !(g.len2 > 0.0f) || !std::isfinite(g.len2) || !(g.len > 0.0f);
}

float gradient_t(const GradientParams &params, float px, float py) {
  Geometry g = geometry_of(params);
  switch (params.kind) {
  case GradientKind::Radial:
    return kind_t<GradientKind::Radial>(g, px, py);
  case GradientKind::Angle:
    return kind_t<GradientKind::Angle>(g, px, py);
  case GradientKind::Reflected:
    return kind_t<GradientKind::Reflected>(g, px, py);
  case GradientKind::Diamond:
    return kind_t<GradientKind::Diamond>(g, px, py);
  case GradientKind::Linear:
    break;
  }
  return kind_t<GradientKind::Linear>(g, px, py);
}

bool parse_gradient_kind(const std::string &name, GradientKind &kind) {
  static const std::pair<const char *, GradientKind> kNames[] = {{"linear", GradientKind::Linear},
                                                                 {"radial", GradientKind::Radial},
                                                                 {"angle", GradientKind::Angle},
                                                                 {"reflected", GradientKind::Reflected},
                                                                 {"diamond", GradientKind::Diamond}};
  for (const auto &[n, k] : kNames) {
    if (name == n) {
      kind = k;
      return true;
    }
  }
  return false;
}

namespace {

IRect run_gradient(const GradientParams &params, const IRect &canvas, ThreadPool &pool, const Mask *mask,
                   Raster *raster, const MaskTarget *target) {
  if (gradient_degenerate(params) || params.opacity == 0.0f || (params.from[3] == 0 && params.to[3] == 0)) {
    return {};
  }
  IRect region = params.has_clip ? intersect(canvas, params.clip) : canvas;
  if (mask) {
    region = intersect(region, mask->bounds());
  }
  if (region.empty()) {
    return {};
  }
  GradientJob job;
  job.geo = geometry_of(params);
  job.kind = params.kind;
  for (int c = 0; c < 4; ++c) {
    job.from[c] = unorm8(params.from[static_cast<std::size_t>(c)]);
    job.to[c] = unorm8(params.to[static_cast<std::size_t>(c)]);
  }
  job.grey_from = mask_grey(params.from[0], params.from[1], params.from[2]);
  job.grey_to = mask_grey(params.to[0], params.to[1], params.to[2]);
  job.opacity = params.opacity;
  int tx0 = region.x / kTileSize;
  int ty0 = region.y / kTileSize;
  int tx1 = (region.right() - 1) / kTileSize;
  int ty1 = (region.bottom() - 1) / kTileSize;
  std::vector<std::pair<int, int>> list;
  for (int ty = ty0; ty <= ty1; ++ty) {
    for (int tx = tx0; tx <= tx1; ++tx) {
      list.emplace_back(tx, ty);
    }
  }
  std::vector<IRect> boxes(list.size());
  pool.parallel_for(list.size(), [&](std::size_t i) {
    int tx = list[i].first;
    int ty = list[i].second;
    IRect sub = intersect(intersect({tx * kTileSize, ty * kTileSize, kTileSize, kTileSize}, canvas), region);
    const MaskTile *m = nullptr;
    if (mask) {
      m = mask->tile(tx, ty);
      if (!m) {
        return;
      }
      sub = intersect(sub, mask_tile_bounds(*m, tx, ty));
      if (sub.empty()) {
        return;
      }
      if (m->uniform == 255) {
        m = nullptr;
      }
    }
    bool done = target ? process_mask_tile(job, *target, tx, ty, sub, m) : process_tile(job, *raster, tx, ty, sub, m);
    if (done) {
      boxes[i] = sub;
    }
  });
  IRect out;
  for (const IRect &b : boxes) {
    out = unite(out, b);
  }
  return out;
}

}

IRect apply_gradient(Raster &raster, const GradientParams &params, ThreadPool &pool, const Mask *mask) {
  return run_gradient(params, raster.canvas(), pool, mask, &raster, nullptr);
}

IRect apply_gradient_mask(LayerMask &target, const GradientParams &params, ThreadPool &pool, const Mask *mask) {
  const Mask &src = *target.grid;
  Mask next = src;
  MaskTarget t{&src, &next, target.value};
  IRect out = run_gradient(params, src.canvas(), pool, mask, nullptr, &t);
  target.grid = std::make_shared<const Mask>(std::move(next));
  return out;
}

}
