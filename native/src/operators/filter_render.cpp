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

IRect apply_noise(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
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
            noise_offset(params, region.x + x, region.y + static_cast<int>(ry), params.monochromatic ? 0 : c);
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

// Clouds: the whole canvas (Difference Clouds: the layer's pixels) within the selection.
IRect apply_clouds(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const bool difference = params.kind == FilterKind::DifferenceClouds;
  IRect region = difference ? raster.bounds() : raster.canvas();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(raster, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> out(orig.size());
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      const float t = params.kind == FilterKind::Fibers
                          ? fibers_value(params.seed, params.distance, params.threshold, x, y)
                          : clouds_value(params.seed, x, y);
      const std::size_t o = ry * stride + static_cast<std::size_t>(x - region.x) * 4;
      float filtered[4];
      for (int c = 0; c < 3; ++c) {
        const float bg = static_cast<float>(params.background[c]);
        const float v = std::floor(bg + (static_cast<float>(params.foreground[c]) - bg) * t + 0.5f);
        filtered[c] = (difference ? std::fabs(static_cast<float>(orig[o + c]) - v) : v) / 255.0f;
      }
      filtered[3] = difference ? unorm8(orig[o + 3]) : 1.0f;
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

float noise_offset(const FilterParams &params, int x, int y, int c) {
  const float a = static_cast<float>(params.amount);
  if (!params.gaussian) {
    return (2.0f * unit_hash(params.seed, x, y, c, 0) - 1.0f) * a * 128.0f;
  }
  // Irwin-Hall: four uniforms make a near-Gaussian with only adds and multiplies, so
  // the WGSL preview computes the same value.
  const float s = unit_hash(params.seed, x, y, c, 0) + unit_hash(params.seed, x, y, c, 1) +
                  unit_hash(params.seed, x, y, c, 2) + unit_hash(params.seed, x, y, c, 3);
  return (s - 2.0f) * 1.7320508f * a * 64.0f;
}

float clouds_value(std::uint32_t seed, int x, int y) {
  const float v = fbm_value(seed, static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
  // fBm sits near 0.5; stretch it so the clouds reach both colours.
  return std::clamp((v - 0.5f) * 2.0f + 0.5f, 0.0f, 1.0f);
}

float fibers_value(std::uint32_t seed, int variance, int strength, int x, int y) {
  const float v = fbm_value(seed, (static_cast<float>(x) + 0.5f) * 8.0f,
                            (static_cast<float>(y) + 0.5f) * 2.0f / static_cast<float>(strength));
  return std::clamp((v - 0.5f) * static_cast<float>(variance) / 6.0f + 0.5f, 0.0f, 1.0f);
}

float fbm_value(std::uint32_t seed, float px, float py) {
  // Eight octaves of value noise on a hashed lattice, cells 256 px down to 2 px, each
  // half the weight of the last; smoothstep between lattice values.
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
