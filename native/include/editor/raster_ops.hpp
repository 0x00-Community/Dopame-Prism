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

using Rgba8 = std::array<std::uint8_t, 4>;

struct CompositeLayer {
  const Raster *raster = nullptr;
  float opacity = 1.0f;
  BlendMode mode = BlendMode::Normal;
};

void read_pixels(const Raster &raster, const IRect &rect, std::uint8_t *dst, std::size_t stride, ThreadPool &pool);
IRect write_pixels(Raster &raster, int x, int y, const std::uint8_t *src, int width, int height, std::size_t stride,
                   ThreadPool &pool);
void fill_raw(Raster &raster, const Rgba8 &color);
IRect fill_over(Raster &raster, const IRect &rect, const Rgba8 &color, ThreadPool &pool);
IRect clear_pixels(Raster &raster, const IRect &rect, ThreadPool &pool);
Raster translate_raster(const Raster &raster, int dx, int dy, ThreadPool &pool);
IRect merge_onto(Raster &dst, const Raster &src, float opacity, BlendMode mode, ThreadPool &pool);
void composite_region(const std::vector<CompositeLayer> &layers, const IRect &rect, std::uint8_t *dst,
                      std::size_t stride, ThreadPool &pool);
void thumbnail_size(int width, int height, int max, int &out_width, int &out_height);
std::vector<std::uint8_t> thumbnail(const Raster &raster, int max, int &out_width, int &out_height, ThreadPool &pool);

}
