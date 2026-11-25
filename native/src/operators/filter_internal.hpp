#pragma once

#include "editor/blend.hpp"
#include "editor/filter.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace editor {
namespace filter_internal {

constexpr int kBandRows = 128;

struct Box {
  int left = 0;
  int right = 0;
};

IRect apply_noise(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_motion(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_local(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_extreme(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_mosaic_solarize(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_crystallize(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_small_kernel(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_median(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_surface_blur(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_tilt_shift(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_lens_flare(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_smart_sharpen(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_color_halftone(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_gallery(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_lens_correction(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_color_lookup(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_pixelate(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_lens_blur(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_radial_blur(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_hdr_toning(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_oil_paint(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_reduce_noise(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_camera_raw(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_shadows_highlights(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_diffuse_wind(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_hsb_hsl(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_trace_contour(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_tiles(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_custom(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_offset(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_average(Raster &raster, ThreadPool &pool, const Mask *selection);
IRect apply_clouds(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_distort(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_video(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_lighting(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_extra(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_tree(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_frame(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);
IRect apply_flame(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection);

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
  return static_cast<float>(h >> 8u) / 16777216.0f;
}

class PixelWindow {
public:
  PixelWindow(const Raster &source, const IRect &src, const IRect &canvas, ThreadPool &pool)
      : src_(src), canvas_(canvas), stride_(static_cast<std::size_t>(src.w) * 4),
        data_(stride_ * static_cast<std::size_t>(src.h)) {
    read_pixels(source, src, data_.data(), stride_, pool);
  }

  const std::uint8_t *at(int x, int y) const {
    const int sx = std::min(std::max(x, 0), canvas_.w - 1) - src_.x;
    const int sy = std::min(std::max(y, 0), canvas_.h - 1) - src_.y;
    return data_.data() + static_cast<std::size_t>(sy) * stride_ + static_cast<std::size_t>(sx) * 4;
  }

private:
  IRect src_;
  IRect canvas_;
  std::size_t stride_;
  std::vector<std::uint8_t> data_;
};

inline std::vector<std::uint8_t> selection_bytes(const Mask *selection, const IRect &region, ThreadPool &pool) {
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  return sel;
}

template <typename Pixel>
IRect run_pixel_filter(Raster &raster, const Raster &source, const IRect &region, ThreadPool &pool,
                       const Mask *selection, Pixel &&pixel) {
  const std::vector<std::uint8_t> sel = selection_bytes(selection, region, pool);
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(source, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> out(orig.size());
  pool.parallel_for(static_cast<std::size_t>(region.h), [&, pixel](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      const std::size_t o = ry * stride + static_cast<std::size_t>(x - region.x) * 4;
      float filtered[4];
      pixel(x, y, orig.data() + o, filtered);
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig.data() + o, filtered, k, out.data() + o);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

template <typename Pixel>
IRect run_window_filter(Raster &raster, const IRect &region, int reach, ThreadPool &pool, const Mask *selection,
                        Pixel &&pixel) {
  const IRect canvas = raster.canvas();
  const PixelWindow window(raster, intersect(expand(region, reach), canvas), canvas, pool);
  const std::vector<std::uint8_t> sel = selection_bytes(selection, region, pool);
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  pool.parallel_for(static_cast<std::size_t>(region.h), [&, pixel](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      const std::uint8_t *orig = window.at(x, y);
      float filtered[4];
      pixel(x, y, orig, window, filtered);
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig, filtered, k, out.data() + ry * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

}

}
}
