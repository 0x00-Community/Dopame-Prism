#include "editor/operators/filter/filter.hpp"

#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>

#include "filter_internal.hpp"

namespace editor {

using namespace filter_internal;

namespace filter_internal {

IRect apply_noise(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const AddNoiseParams &noise = params.as<AddNoiseParams>();
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> in(stride * static_cast<std::size_t>(region.h));
  read_pixels(raster, region, in.data(), stride, pool);
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  std::vector<std::uint8_t> out(in.size());
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    for (int x = 0; x < region.w; ++x) {
      const std::size_t i = ry * stride + static_cast<std::size_t>(x) * 4;
      const std::uint8_t *orig = in.data() + i;
      float noisy[4];
      for (int c = 0; c < 3; ++c) {
        const float n =
            noise_offset(noise, region.x + x, region.y + static_cast<int>(ry), noise.monochromatic ? 0 : c);
        noisy[c] = std::min(255.0f, std::max(0.0f, std::floor(static_cast<float>(orig[c]) + n + 0.5f))) / 255.0f;
      }
      noisy[3] = unorm8(orig[3]);
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x)]) : 1.0f;
      if (orig[3] == 0) {
        std::copy(orig, orig + 4, out.data() + i);
      } else {
        mix_straight(orig, noisy, k, out.data() + i);
      }
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

IRect apply_clouds(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const bool difference = params.kind == FilterKind::DifferenceClouds;
  const FibersParams *fibers = std::get_if<FibersParams>(&params.args);
  const CloudsParams *clouds = std::get_if<CloudsParams>(&params.args);
  const std::uint32_t seed = fibers ? fibers->seed : clouds->seed;
  const std::array<std::uint8_t, 3> &foreground = fibers ? fibers->foreground : clouds->foreground;
  const std::array<std::uint8_t, 3> &background = fibers ? fibers->background : clouds->background;
  IRect region = difference ? raster.bounds() : raster.canvas();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  return run_pixel_filter(
      raster, raster, region, pool, selection, [&](int x, int y, const std::uint8_t *orig, float *filtered) {
        const float t =
            fibers ? fibers_value(seed, fibers->variance, fibers->strength, x, y) : clouds_value(seed, x, y);
        for (int c = 0; c < 3; ++c) {
          const float bg = static_cast<float>(background[c]);
          const float v = std::floor(bg + (static_cast<float>(foreground[c]) - bg) * t + 0.5f);
          filtered[c] = (difference ? std::fabs(static_cast<float>(orig[c]) - v) : v) / 255.0f;
        }
        filtered[3] = difference ? unorm8(orig[3]) : 1.0f;
      });
}

}

void lens_flare_value(const LensFlareParams &flare, int width, int height, float px, float py, float *rgb) {
  struct Ghost {
    float t, r, cr, cg, cb, k;
  };
  static const Ghost kGhosts[4][5] = {{{0.35f, 0.06f, 0.6f, 1.0f, 0.6f, 0.25f},
                                       {0.7f, 0.12f, 0.5f, 0.7f, 1.0f, 0.18f},
                                       {1.2f, 0.05f, 1.0f, 0.6f, 0.4f, 0.3f},
                                       {1.6f, 0.2f, 0.6f, 0.6f, 1.0f, 0.12f},
                                       {2.0f, 0.09f, 1.0f, 0.9f, 0.5f, 0.2f}},
                                      {{0.5f, 0.08f, 1.0f, 0.7f, 0.5f, 0.2f},
                                       {1.1f, 0.15f, 0.6f, 0.8f, 1.0f, 0.15f},
                                       {1.8f, 0.06f, 0.8f, 1.0f, 0.6f, 0.25f},
                                       {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f},
                                       {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}},
                                      {{0.6f, 0.04f, 1.0f, 1.0f, 0.8f, 0.35f},
                                       {1.3f, 0.1f, 0.7f, 0.7f, 1.0f, 0.2f},
                                       {1.7f, 0.18f, 1.0f, 0.6f, 0.6f, 0.12f},
                                       {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f},
                                       {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}},
                                      {{0.8f, 0.07f, 0.5f, 0.7f, 1.0f, 0.2f},
                                       {1.5f, 0.12f, 0.5f, 0.7f, 1.0f, 0.15f},
                                       {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f},
                                       {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f},
                                       {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}}};
  const float s = std::sqrt(static_cast<float>(width) * width + static_cast<float>(height) * height) * 0.25f;
  const float cx = static_cast<float>(flare.x);
  const float cy = static_cast<float>(flare.y);
  const float b = static_cast<float>(flare.brightness);
  const float dx = px - cx;
  const float dy = py - cy;
  const float d = std::sqrt(dx * dx + dy * dy);
  const float kc = d / (0.06f * s);
  const float kg = d / (0.35f * s);
  const float core = std::exp(-kc * kc);
  const float glow = 0.45f * std::exp(-kg * kg);
  const float hd = (d - 0.75f * s) / (0.035f * s);
  const float halo = 0.22f * std::exp(-hd * hd);
  float r = core + glow + 0.55f * halo;
  float g = core + 0.78f * glow + 0.8f * halo;
  float bl = core + 0.55f * glow + halo;
  const int lens = std::clamp(flare.lens, 0, 3);
  if (lens == 3) {
    const float ks = dy / (0.01f * s);
    const float streak = 0.5f * std::exp(-ks * ks) * std::exp(-std::fabs(dx) / (1.5f * s));
    r += 0.5f * streak;
    g += 0.7f * streak;
    bl += streak;
  }
  const float vx = width * 0.5f - cx;
  const float vy = height * 0.5f - cy;
  for (const Ghost &gh : kGhosts[lens]) {
    if (gh.k <= 0.0f) {
      continue;
    }
    const float gx = px - (cx + vx * gh.t);
    const float gy = py - (cy + vy * gh.t);
    const float q = std::sqrt(gx * gx + gy * gy) / (gh.r * s);
    const float e = std::clamp((q - 0.75f) / 0.25f, 0.0f, 1.0f);
    const float v = gh.k * (1.0f - e * e * (3.0f - 2.0f * e));
    r += v * gh.cr;
    g += v * gh.cg;
    bl += v * gh.cb;
  }
  rgb[0] = b * r;
  rgb[1] = b * g;
  rgb[2] = b * bl;
}

namespace filter_internal {

IRect apply_lens_flare(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const int width = raster.canvas().w;
  const int height = raster.canvas().h;
  const LensFlareParams &flare = params.as<LensFlareParams>();
  const Raster source = raster;
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *orig, float *filtered) {
                            float f[3];
                            lens_flare_value(flare, width, height, x + 0.5f, y + 0.5f, f);
                            for (int c = 0; c < 3; ++c) {
                              const float v = unorm8(orig[c]);
                              filtered[c] = 1.0f - (1.0f - v) * (1.0f - std::clamp(f[c], 0.0f, 1.0f));
                            }
                            filtered[3] = unorm8(orig[3]);
                          });
}

}

float noise_offset(const AddNoiseParams &noise, int x, int y, int c) {
  const float a = static_cast<float>(noise.amount);
  if (!noise.gaussian) {
    return (2.0f * unit_hash(noise.seed, x, y, c, 0) - 1.0f) * a * 128.0f;
  }
  const float s = unit_hash(noise.seed, x, y, c, 0) + unit_hash(noise.seed, x, y, c, 1) +
                  unit_hash(noise.seed, x, y, c, 2) + unit_hash(noise.seed, x, y, c, 3);
  return (s - 2.0f) * 1.7320508f * a * 64.0f;
}

float clouds_value(std::uint32_t seed, int x, int y) {
  const float v = fbm_value(seed, static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
  return std::clamp((v - 0.5f) * 2.0f + 0.5f, 0.0f, 1.0f);
}

float fibers_value(std::uint32_t seed, int variance, int strength, int x, int y) {
  const float v = fbm_value(seed, (static_cast<float>(x) + 0.5f) * 8.0f,
                            (static_cast<float>(y) + 0.5f) * 2.0f / static_cast<float>(strength));
  return std::clamp((v - 0.5f) * static_cast<float>(variance) / 6.0f + 0.5f, 0.0f, 1.0f);
}

float fbm_value(std::uint32_t seed, float px, float py) {
  float total = 0.0f;
  float amp = 1.0f;
  float norm = 0.0f;
  float cell = 256.0f;
  for (std::uint32_t o = 0; o < 8; ++o) {
    const float fx = px / cell;
    const float fy = py / cell;
    const float x0 = std::floor(fx);
    const float y0 = std::floor(fy);
    float u = fx - x0;
    float v = fy - y0;
    u = u * u * (3.0f - 2.0f * u);
    v = v * v * (3.0f - 2.0f * v);
    const std::uint32_t ix = static_cast<std::uint32_t>(static_cast<int>(x0));
    const std::uint32_t iy = static_cast<std::uint32_t>(static_cast<int>(y0));
    const std::uint32_t k = pcg_hash(seed * 8u + o);
    auto at = [&](std::uint32_t a, std::uint32_t b) {
      return static_cast<float>(pcg_hash(a + pcg_hash(b + k)) >> 8u) / 16777216.0f;
    };
    const float a00 = at(ix, iy);
    const float a10 = at(ix + 1u, iy);
    const float a01 = at(ix, iy + 1u);
    const float a11 = at(ix + 1u, iy + 1u);
    const float top = a00 + (a10 - a00) * u;
    const float bottom = a01 + (a11 - a01) * u;
    total += (top + (bottom - top) * v) * amp;
    norm += amp;
    amp *= 0.5f;
    cell *= 0.5f;
  }
  return total / norm;
}

void crystal_seed(int cell, int x, int y, float &sx, float &sy, float &d2) {
  const float c = static_cast<float>(cell);
  const float px = static_cast<float>(x) + 0.5f;
  const float py = static_cast<float>(y) + 0.5f;
  const int gx = static_cast<int>(std::floor(px / c));
  const int gy = static_cast<int>(std::floor(py / c));
  d2 = 1e30f;
  for (int j = gy - 1; j <= gy + 1; ++j) {
    for (int i = gx - 1; i <= gx + 1; ++i) {
      const std::uint32_t h =
          pcg_hash(static_cast<std::uint32_t>(i) + pcg_hash(static_cast<std::uint32_t>(j) + 0x9e3779b9u));
      const float jx = static_cast<float>(h >> 8u) / 16777216.0f;
      const float jy = static_cast<float>(pcg_hash(h) >> 8u) / 16777216.0f;
      const float qx = (static_cast<float>(i) + jx) * c;
      const float qy = (static_cast<float>(j) + jy) * c;
      const float dx = qx - px;
      const float dy = qy - py;
      const float dd = dx * dx + dy * dy;
      if (dd < d2) {
        d2 = dd;
        sx = qx;
        sy = qy;
      }
    }
  }
}

}
