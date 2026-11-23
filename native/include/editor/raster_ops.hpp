#pragma once

#include "editor/blend.hpp"
#include "editor/geometry.hpp"
#include "editor/tile_store.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;
class Mask;

using Rgba8 = std::array<std::uint8_t, 4>;

struct AdjustParams;

// Layer composites a raster; Begin/End bracket a group (protocol §6); Adjust applies
// an adjustment layer to everything composited so far.
enum class CompositeOp : std::uint8_t { Layer, Begin, End, Adjust };

struct CompositeLayer {
  const Raster *raster = nullptr;
  float opacity = 1.0f;
  BlendMode mode = BlendMode::Normal;
  const Mask *mask = nullptr;
  std::uint8_t mask_value = 255;
  CompositeOp op = CompositeOp::Layer;
  bool isolated = false;
  // A clipped layer's entries: blended as if the group so far were opaque, keeping its
  // alpha (source-atop), so they show only where the clipping base has pixels.
  bool atop = false;
  std::size_t index = 0;
  const AdjustParams *adjust = nullptr;
};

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
IRect write_pixels(Raster &raster, int x, int y, const std::uint8_t *src, int width, int height, std::size_t stride,
                   ThreadPool &pool);
void fill_raw(Raster &raster, const Rgba8 &color);
IRect fill_over(Raster &raster, const IRect &rect, const Rgba8 &color, ThreadPool &pool, const Mask *mask = nullptr);
IRect clear_pixels(Raster &raster, const IRect &rect, ThreadPool &pool, const Mask *mask = nullptr);
Raster translate_raster(const Raster &raster, int dx, int dy, ThreadPool &pool);
IRect merge_onto(Raster &dst, const Raster &src, float opacity, BlendMode mode, ThreadPool &pool,
                 const Mask *mask = nullptr, std::uint8_t mask_value = 255);
void composite_region(const std::vector<CompositeLayer> &layers, const IRect &rect, std::uint8_t *dst,
                      std::size_t stride, ThreadPool &pool);
void composite_tile(const std::vector<CompositeLayer> &layers, int tx, int ty, const IRect &sub, std::uint8_t *dst,
                    std::size_t stride);
void thumbnail_size(int width, int height, int max, int &out_width, int &out_height);
std::vector<std::uint8_t> thumbnail(const Raster &raster, int max, int &out_width, int &out_height, ThreadPool &pool);

}
