#include "editor/operators/paint/gradient.hpp"

#include "editor/base/color_math.hpp"
#include "editor/base/scratch.hpp"
#include "editor/base/tile_grid.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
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

inline int lut_index(float t) { return static_cast<int>(t * static_cast<float>(kGradientLut - 1) + 0.5f); }

struct GradientJob {
  Geometry geo;
  const float *lut = nullptr;
  std::vector<float> grey_lut;
  GradientKind kind = GradientKind::Linear;
  float from[4] = {0, 0, 0, 0};
  float to[4] = {0, 0, 0, 0};
  float grey_from = 0.0f;
  float grey_to = 0.0f;
  float opacity = 1.0f;
  BlendMode blend = BlendMode::Normal;
  bool dither = false;
};

template <GradientKind K>
bool coverage_row(const GradientJob &job, int x0, int n, float py, float *__restrict t, float *__restrict s) {
  const Geometry g = job.geo;
  const float fa = job.from[3];
  const float ta = job.to[3];
  const float opacity = job.opacity;
  int any = 0;
  if (job.lut) {
    EDITOR_VECTORIZE_LOOP
    for (int i = 0; i < n; ++i) {
      t[i] = kind_t<K>(g, static_cast<float>(x0 + i) + 0.5f, py);
    }
    const float *lut = job.lut;
    for (int i = 0; i < n; ++i) {
      float si = lut[lut_index(t[i]) * 4 + 3] * opacity;
      s[i] = si;
      any |= si != 0.0f ? 1 : 0;
    }
    return any != 0;
  }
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

void blend_row(const GradientJob &job, std::uint8_t *__restrict px, std::uint8_t *__restrict lo,
               const float *__restrict t, const float *__restrict s, int n, int x0, int y) {
  float pr[kTileSize];
  float pg[kTileSize];
  float pb[kTileSize];
  float pa[kTileSize];
  if (lo) {
    for (int i = 0; i < n; ++i) {
      pr[i] = static_cast<float>((px[i * 4] << 8) | lo[i * 4]) / 65535.0f;
      pg[i] = static_cast<float>((px[i * 4 + 1] << 8) | lo[i * 4 + 1]) / 65535.0f;
      pb[i] = static_cast<float>((px[i * 4 + 2] << 8) | lo[i * 4 + 2]) / 65535.0f;
      pa[i] = static_cast<float>((px[i * 4 + 3] << 8) | lo[i * 4 + 3]) / 65535.0f;
    }
  } else {
    EDITOR_VECTORIZE_LOOP
    for (int i = 0; i < n; ++i) {
      pr[i] = static_cast<float>(px[i * 4]) / 255.0f;
      pg[i] = static_cast<float>(px[i * 4 + 1]) / 255.0f;
      pb[i] = static_cast<float>(px[i * 4 + 2]) / 255.0f;
      pa[i] = static_cast<float>(px[i * 4 + 3]) / 255.0f;
    }
  }
  float gr[kTileSize];
  float gg[kTileSize];
  float gb[kTileSize];
  if (job.lut) {
    for (int i = 0; i < n; ++i) {
      const float *e = job.lut + lut_index(t[i]) * 4;
      gr[i] = e[0];
      gg[i] = e[1];
      gb[i] = e[2];
    }
  } else {
    const float fr = job.from[0];
    const float fg = job.from[1];
    const float fb = job.from[2];
    const float tr = job.to[0];
    const float tg = job.to[1];
    const float tb = job.to[2];
    EDITOR_VECTORIZE_LOOP
    for (int i = 0; i < n; ++i) {
      gr[i] = mix(fr, tr, t[i]);
      gg[i] = mix(fg, tg, t[i]);
      gb[i] = mix(fb, tb, t[i]);
    }
  }
  if (job.blend != BlendMode::Normal) {
    for (int i = 0; i < n; ++i) {
      if (s[i] == 0.0f) {
        continue;
      }
      float rgb[3] = {pr[i], pg[i], pb[i]};
      const float src[3] = {gr[i], gg[i], gb[i]};
      float a = pa[i];
      composite_pixel(job.blend, rgb, a, src, s[i], 1.0f, x0 + i, y);
      pr[i] = rgb[0];
      pg[i] = rgb[1];
      pb[i] = rgb[2];
      pa[i] = a;
    }
  } else
  EDITOR_VECTORIZE_LOOP
  for (int i = 0; i < n; ++i) {
    float si = s[i];
    float al = pa[i];
    float a = si + al * (1.0f - si);
    float keep = 1.0f - si;
    float cr = a > 0.0f ? (gr[i] * si + pr[i] * al * keep) / a : 0.0f;
    float cg = a > 0.0f ? (gg[i] * si + pg[i] * al * keep) / a : 0.0f;
    float cb = a > 0.0f ? (gb[i] * si + pb[i] * al * keep) / a : 0.0f;
    bool skip = si == 0.0f;
    pr[i] = skip ? pr[i] : cr;
    pg[i] = skip ? pg[i] : cg;
    pb[i] = skip ? pb[i] : cb;
    pa[i] = skip ? al : a;
  }
  if (lo) {
    const float *planes[4] = {pr, pg, pb, pa};
    for (int c = 0; c < 4; ++c) {
      for (int i = 0; i < n; ++i) {
        const unsigned v = static_cast<unsigned>(std::lround(std::clamp(planes[c][i], 0.0f, 1.0f) * 65535.0f));
        px[i * 4 + c] = static_cast<std::uint8_t>(v >> 8);
        lo[i * 4 + c] = static_cast<std::uint8_t>(v & 255u);
      }
    }
    return;
  }
  if (job.dither) {
    for (int i = 0; i < n; ++i) {
      if (s[i] == 0.0f) {
        continue;
      }
      std::uint32_t h = static_cast<std::uint32_t>(x0 + i) * 0x8da6b343u ^ static_cast<std::uint32_t>(y) * 0xd8163841u;
      h ^= h >> 13;
      h *= 0x5bd1e995u;
      h ^= h >> 15;
      float *planes[3] = {pr, pg, pb};
      for (int c = 0; c < 3; ++c) {
        const float d = (static_cast<float>((h >> (c * 8)) & 255u) / 255.0f - 0.5f) / 255.0f;
        planes[c][i] = std::clamp(planes[c][i] + d, 0.0f, 1.0f);
      }
    }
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
  thread_local ScratchBuffer<float> tbuf_buffer;
  ScratchLease<float> tbuf(tbuf_buffer, kTilePixels);
  thread_local ScratchBuffer<float> sbuf_buffer;
  ScratchLease<float> sbuf(sbuf_buffer, kTilePixels);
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
      float g =
          job.lut ? job.grey_lut[static_cast<std::size_t>(lut_index(t[i]))] : mix(job.grey_from, job.grey_to, t[i]);
      px[i] = quantize8(mask_paint(unorm8(px[i]), g, si));
    }
  }
  IRect r = target.src->tile_rect(tx, ty);
  target.out->set_tile(tx, ty, finish_mask_tile(std::move(tile), {r.x - ox, r.y - oy, r.w, r.h}, target.value));
  return true;
}

bool process_tile(const GradientJob &job, Raster &raster, Raster *low, int tx, int ty, const IRect &sub,
                  const MaskTile *mask) {
  thread_local ScratchBuffer<float> tbuf_buffer;
  ScratchLease<float> tbuf(tbuf_buffer, kTilePixels);
  thread_local ScratchBuffer<float> sbuf_buffer;
  ScratchLease<float> sbuf(sbuf_buffer, kTilePixels);
  if (!tile_coverage(job, tx, ty, sub, mask, tbuf.data(), sbuf.data())) {
    return false;
  }
  const int ox = tx * kTileSize;
  const int oy = ty * kTileSize;
  if (low && !low->tile(tx, ty) && raster.tile(tx, ty)) {
    low->set_tile(tx, ty, clone_tile(*raster.tile(tx, ty)));
  }
  Tile &tile = raster.writable(tx, ty);
  Tile *lo = low ? &low->writable(tx, ty) : nullptr;
  for (int y = sub.y; y < sub.bottom(); ++y) {
    std::size_t off = static_cast<std::size_t>(y - sub.y) * kTileSize;
    const std::size_t at = static_cast<std::size_t>(y - oy) * kTileStride + static_cast<std::size_t>(sub.x - ox) * 4;
    blend_row(job, tile.px + at, lo ? lo->px + at : nullptr, tbuf.data() + off, sbuf.data() + off, sub.w, sub.x, y);
  }
  if (lo) {
    update_tile_bounds(*lo);
  }
  raster.finish(tx, ty);
  return true;
}

}

namespace {

float midpoint_u(float u, float mid) {
  const float m = std::clamp(mid, 0.05f, 0.95f);
  return u < m ? 0.5f * u / m : 0.5f + 0.5f * (u - m) / (1.0f - m);
}

template <typename Stop, typename Value>
void sample_stops(const std::vector<Stop> &stops, float t, Value &&value, float *out, int n) {
  if (stops.empty()) {
    return;
  }
  if (t <= stops.front().at || stops.size() == 1) {
    value(stops.front(), out);
    return;
  }
  if (t >= stops.back().at) {
    value(stops.back(), out);
    return;
  }
  std::size_t i = 0;
  while (i + 2 < stops.size() && t >= stops[i + 1].at) {
    ++i;
  }
  const Stop &a = stops[i];
  const Stop &b = stops[i + 1];
  const float span = b.at - a.at;
  const float u = span > 0.0f ? midpoint_u((t - a.at) / span, a.mid) : 1.0f;
  float va[4];
  float vb[4];
  value(a, va);
  value(b, vb);
  for (int c = 0; c < n; ++c) {
    out[c] = va[c] + (vb[c] - va[c]) * u;
  }
}

}

void gradient_to_space(GradientInterpolation method, const float *rgb, float *out) {
  if (method == GradientInterpolation::Classic) {
    std::copy(rgb, rgb + 3, out);
    return;
  }
  const float r = srgb_to_linear(rgb[0]);
  const float g = srgb_to_linear(rgb[1]);
  const float b = srgb_to_linear(rgb[2]);
  if (method == GradientInterpolation::Linear) {
    out[0] = r;
    out[1] = g;
    out[2] = b;
    return;
  }
  const float l = std::cbrt(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
  const float m = std::cbrt(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
  const float s = std::cbrt(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
  out[0] = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
  out[1] = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
  out[2] = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;
}

void gradient_from_space(GradientInterpolation method, const float *in, float *rgb) {
  if (method == GradientInterpolation::Classic) {
    for (int c = 0; c < 3; ++c) {
      rgb[c] = std::clamp(in[c], 0.0f, 1.0f);
    }
    return;
  }
  float lin[3] = {in[0], in[1], in[2]};
  if (method == GradientInterpolation::Perceptual) {
    const float l = in[0] + 0.3963377774f * in[1] + 0.2158037573f * in[2];
    const float m = in[0] - 0.1055613458f * in[1] - 0.0638541728f * in[2];
    const float s = in[0] - 0.0894841775f * in[1] - 1.2914855480f * in[2];
    const float l3 = l * l * l;
    const float m3 = m * m * m;
    const float s3 = s * s * s;
    lin[0] = 4.0767416621f * l3 - 3.3077115913f * m3 + 0.2309699292f * s3;
    lin[1] = -1.2684380046f * l3 + 2.6097574011f * m3 - 0.3413193965f * s3;
    lin[2] = -0.0041960863f * l3 - 0.7034186147f * m3 + 1.7076147010f * s3;
  }
  for (int c = 0; c < 3; ++c) {
    rgb[c] = linear_to_srgb_clamped(lin[c]);
  }
}

bool parse_gradient_interpolation(const std::string &name, GradientInterpolation &method) {
  static const std::pair<const char *, GradientInterpolation> kNames[] = {
      {"classic", GradientInterpolation::Classic},
      {"linear", GradientInterpolation::Linear},
      {"perceptual", GradientInterpolation::Perceptual}};
  for (const auto &[n, m] : kNames) {
    if (name == n) {
      method = m;
      return true;
    }
  }
  return false;
}

const char *gradient_interpolation_name(GradientInterpolation method) {
  switch (method) {
  case GradientInterpolation::Linear:
    return "linear";
  case GradientInterpolation::Perceptual:
    return "perceptual";
  case GradientInterpolation::Classic:
    break;
  }
  return "classic";
}

std::vector<GradientColorStop> two_color_stops(const Rgba8 &from, const Rgba8 &to) {
  return {{0.0f, 0.5f, {{from[0], from[1], from[2], 255}}}, {1.0f, 0.5f, {{to[0], to[1], to[2], 255}}}};
}

std::vector<GradientAlphaStop> two_alpha_stops(float from, float to) { return {{0.0f, 0.5f, from}, {1.0f, 0.5f, to}}; }

std::vector<float> gradient_lut(const std::vector<GradientColorStop> &colors,
                                const std::vector<GradientAlphaStop> &alphas, GradientInterpolation method) {
  std::vector<float> lut(static_cast<std::size_t>(kGradientLut) * 4, 1.0f);
  std::vector<std::array<float, 3>> spaced(colors.size());
  for (std::size_t k = 0; k < colors.size(); ++k) {
    const float rgb[3] = {unorm8(colors[k].color[0]), unorm8(colors[k].color[1]), unorm8(colors[k].color[2])};
    gradient_to_space(method, rgb, spaced[k].data());
  }
  const GradientColorStop *base = colors.data();
  for (int i = 0; i < kGradientLut; ++i) {
    const float t = static_cast<float>(i) / static_cast<float>(kGradientLut - 1);
    float *o = lut.data() + static_cast<std::size_t>(i) * 4;
    float v[3] = {0.0f, 0.0f, 0.0f};
    sample_stops(
        colors, t,
        [&](const GradientColorStop &s, float *out) {
          const std::array<float, 3> &c = spaced[static_cast<std::size_t>(&s - base)];
          std::copy(c.begin(), c.end(), out);
        },
        v, 3);
    if (!colors.empty()) {
      gradient_from_space(method, v, o);
    }
    sample_stops(alphas, t, [](const GradientAlphaStop &s, float *out) { out[0] = s.opacity; }, o + 3, 1);
  }
  return lut;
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
                   Raster *raster, const MaskTarget *target, Raster *low = nullptr) {
  const bool stops = !params.color_stops.empty() || params.interpolation != GradientInterpolation::Classic;
  std::vector<float> lut;
  if (!params.color_stops.empty()) {
    lut = gradient_lut(params.color_stops, params.alpha_stops, params.interpolation);
  } else if (stops) {
    lut = gradient_lut(two_color_stops(params.from, params.to),
                       two_alpha_stops(unorm8(params.from[3]), unorm8(params.to[3])), params.interpolation);
  }
  bool clear = !stops && params.from[3] == 0 && params.to[3] == 0;
  if (stops) {
    clear = true;
    for (int i = 0; i < kGradientLut; ++i) {
      clear = clear && lut[static_cast<std::size_t>(i) * 4 + 3] == 0.0f;
    }
  }
  if (gradient_degenerate(params) || params.opacity == 0.0f || clear) {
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
  job.blend = params.blend;
  job.dither = params.dither;
  if (stops) {
    job.lut = lut.data();
    job.grey_lut.resize(static_cast<std::size_t>(kGradientLut));
    for (int i = 0; i < kGradientLut; ++i) {
      const float *o = lut.data() + static_cast<std::size_t>(i) * 4;
      job.grey_lut[static_cast<std::size_t>(i)] = (299.0f * o[0] + 587.0f * o[1] + 114.0f * o[2]) / 1000.0f;
    }
  }
  const TileRange tiles = tile_range(region);
  std::vector<IRect> boxes(tiles.count());
  parallel_tiles(pool, tiles, [&](int tx, int ty, std::size_t i) {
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
    bool done =
        target ? process_mask_tile(job, *target, tx, ty, sub, m) : process_tile(job, *raster, low, tx, ty, sub, m);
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

IRect apply_gradient_deep(Raster &raster, Raster &low, const GradientParams &params, ThreadPool &pool,
                          const Mask *mask) {
  return run_gradient(params, raster.canvas(), pool, mask, &raster, nullptr, &low);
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
