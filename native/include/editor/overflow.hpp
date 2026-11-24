#pragma once

#include "editor/geometry.hpp"
#include "editor/tile_store.hpp"
#include "editor/transform.hpp"

#include <memory>
#include <vector>

namespace editor {

class ThreadPool;

struct Overflow {
  IRect frame;
  Raster pixels;
};

using OverflowPtr = std::shared_ptr<const Overflow>;

constexpr int kMaxOffCanvas = 32768;

IRect overflow_bounds(const Overflow &outside);
IRect content_bounds(const Raster &raster, const OverflowPtr &outside);
std::vector<IRect> subtract_rect(const IRect &a, const IRect &cut);
void copy_pixels(const Raster &src, int sx, int sy, Raster &dst, int dx, int dy, const IRect &rect, ThreadPool &pool);

OverflowPtr relayout(const Raster &before, const OverflowPtr &outside, Raster &after, int dx, int dy, ThreadPool &pool);
Raster gather_content(const Raster &raster, const OverflowPtr &outside, const IRect &frame, ThreadPool &pool);
OverflowPtr scatter_content(const Raster &full, const IRect &frame, Raster &canvas, ThreadPool &pool);

bool transform_with_overflow(Raster &raster, OverflowPtr &outside, const Projective &h, bool affine, Resample mode,
                             ThreadPool &pool, int width = 0, int height = 0);
double overflow_fit_scale(const Overflow &outside, int width, int height);
Raster fit_overflow(const Overflow &outside, int width, int height, ThreadPool &pool);
OverflowPtr resample_overflow(const Overflow &outside, double sx, double sy, Resample mode, ThreadPool &pool);

}
