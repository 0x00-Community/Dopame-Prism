#pragma once

#include "editor/blend.hpp"
#include "editor/filter.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>

namespace editor {
namespace filter_internal {

constexpr int kBandRows = 128;

struct Box {
  int left;
  int right;
};

IRect apply_noise(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_motion(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_local(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_extreme(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_mosaic_solarize(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_crystallize(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_small_kernel(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_median(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_diffuse_wind(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_hsb_hsl(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_trace_contour(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_tiles(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_custom(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_offset(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_average(Raster &raster, ThreadPool &pool, const Mask *selection);
IRect apply_clouds(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_distort(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);

namespace {

inline IRect expand(const IRect &r, int by) {
  if (r.empty()) {
    return {};
  }
  return {r.x - by, r.y - by, r.w + 2 * by, r.h + 2 * by};
}

inline std::uint8_t to8(float v) { return quantize8(v); }

inline void mix_straight(const std::uint8_t *orig, const float *filtered, float k, std::uint8_t *out) {
  if (k <= 0.0f) {
    std::copy(orig, orig + 4, out);
    return;
  }
  const float a0 = unorm8(orig[3]);
  const float a1 = filtered[3];
  const float a = a0 + (a1 - a0) * k;
  if (to8(a) == 0) {
    out[0] = out[1] = out[2] = out[3] = 0;
    return;
  }
  for (int c = 0; c < 3; ++c) {
    out[c] = to8((unorm8(orig[c]) * a0 * (1.0f - k) + filtered[c] * a1 * k) / a);
  }
  out[3] = to8(a);
}

inline std::uint32_t pcg_hash(std::uint32_t v) {
  const std::uint32_t state = v * 747796405u + 2891336453u;
  const std::uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
  return (word >> 22u) ^ word;
}

inline float unit_hash(std::uint32_t seed, int x, int y, int c, std::uint32_t k) {
  const std::uint32_t h =
      pcg_hash(static_cast<std::uint32_t>(x) +
               pcg_hash(static_cast<std::uint32_t>(y) + pcg_hash(seed * 16u + static_cast<std::uint32_t>(c) * 4u + k)));
  return static_cast<float>(h >> 8u) / 16777216.0f; // 24 bits: exact in float, as in WGSL
}

}

}
}
