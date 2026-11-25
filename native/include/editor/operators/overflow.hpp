#pragma once

#include "editor/operators/plane.hpp"

namespace editor {

using Overflow = OffCanvas<Raster>;
using OverflowPtr = OffCanvasPtr<Raster>;
using MaskOverflow = OffCanvas<Mask>;
using MaskOverflowPtr = OffCanvasPtr<Mask>;

struct LayerMask;

IRect overflow_bounds(const Overflow &outside);
OverflowPtr masked_overflow(const OverflowPtr &outside, const LayerMask *mask, ThreadPool &pool);
IRect content_bounds(const Raster &raster, const OverflowPtr &outside);
void copy_pixels(const Raster &src, int sx, int sy, Raster &dst, int dx, int dy, const IRect &rect, ThreadPool &pool);
Raster gather_content(const Raster &raster, const OverflowPtr &outside, const IRect &frame, ThreadPool &pool);
OverflowPtr scatter_content(const Raster &full, const IRect &frame, Raster &canvas, ThreadPool &pool);
double overflow_fit_scale(const Overflow &outside, int width, int height);
Raster fit_overflow(const Overflow &outside, int width, int height, ThreadPool &pool);

}
