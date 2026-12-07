#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/composite.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;
class Mask;

inline void over_pixel(std::uint8_t *d, const float *src, float as) {
  float rgb[3] = {unorm8(d[0]), unorm8(d[1]), unorm8(d[2])};
  float ab = unorm8(d[3]);
  composite_pixel_t<BlendMode::Normal>(rgb, ab, src, as);
  d[0] = quantize8(rgb[0]);
  d[1] = quantize8(rgb[1]);
  d[2] = quantize8(rgb[2]);
  d[3] = quantize8(ab);
}

void read_pixels(const Raster &raster, const IRect &rect, std::uint8_t *dst, std::size_t stride, ThreadPool &pool);
// The low byte plane of a 16-bit layer over `rect`, where a missing low tile means the low bytes equal the high
// ones (as the deep compositor reads them).
void read_low_plane(const Raster &low, const Raster &high, const IRect &rect, std::uint8_t *dst, std::size_t stride,
                    ThreadPool &pool);
IRect write_plane(Raster &raster, int x, int y, const std::uint8_t *src, int width, int height, std::size_t stride,
                  ThreadPool &pool);
IRect write_pixels(Raster &raster, int x, int y, const std::uint8_t *src, int width, int height, std::size_t stride,
                   ThreadPool &pool);
void fade_raster(Raster &dst, const Raster &before, const Raster &after, const IRect &rect, float opacity, BlendMode mode,
                 ThreadPool &pool);
void fade_raster_deep(Raster &dst, Raster &dst_low, const Raster &before, const Raster *before_low, const Raster &after,
                      const Raster *after_low, const IRect &rect, float opacity, BlendMode mode, ThreadPool &pool);
void fill_raw(Raster &raster, const Rgba8 &color);
IRect fill_over(Raster &raster, const IRect &rect, const Rgba8 &color, ThreadPool &pool, const Mask *mask = nullptr);
IRect clear_pixels(Raster &raster, const IRect &rect, ThreadPool &pool, const Mask *mask = nullptr);
IRect fill_over_deep(Raster &raster, Raster &low, const IRect &rect, const Rgba8 &color, ThreadPool &pool,
                     const Mask *mask = nullptr);
IRect clear_pixels_deep(Raster &raster, Raster &low, const IRect &rect, ThreadPool &pool, const Mask *mask = nullptr);
void copy_masked_deep(const Raster &src, const Raster &src_low, const Mask *mask, Raster &out, Raster &out_low,
                      ThreadPool &pool);
Raster translate_raster(const Raster &raster, int dx, int dy, ThreadPool &pool);
Raster tile_pattern(const std::uint8_t *tile, int w, int h, int width, int height, const IRect &region,
                    ThreadPool &pool);
void read_level_rgba(const Raster &raster, const IRect &rect, int level, std::uint8_t *dst, std::size_t stride,
                     ThreadPool &pool);
bool raster_uniform(const Raster &raster, const IRect &rect, int level, Rgba8 &out);
void thumbnail_size(int width, int height, int max, int &out_width, int &out_height);
std::vector<std::uint8_t> thumbnail(const Raster &raster, int max, int &out_width, int &out_height, ThreadPool &pool);

}
