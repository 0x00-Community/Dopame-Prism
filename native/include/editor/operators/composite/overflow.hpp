#pragma once

#include "editor/model/overflow.hpp"

namespace editor {

class ThreadPool;
struct LayerMask;

IRect overflow_bounds(const Overflow &outside);
OverflowPtr masked_overflow(const OverflowPtr &outside, const LayerMask *mask, ThreadPool &pool);
IRect content_bounds(const Raster &raster, const OverflowPtr &outside);
void copy_pixels(const Raster &src, int sx, int sy, Raster &dst, int dx, int dy, const IRect &rect, ThreadPool &pool);
Raster gather_content(const Raster &raster, const OverflowPtr &outside, const IRect &frame, ThreadPool &pool);
OverflowPtr scatter_content(const Raster &full, const IRect &frame, Raster &canvas, ThreadPool &pool);
// The two byte planes of a 16-bit layer: each plane's bounds follow its own alpha byte, so a sample with 16-bit alpha
// below 256 (or with a zero low alpha byte) lies outside one of them. These copy both planes over the union, every
// byte, so no colour byte is lost (native.md §6.119).
void gather_content_deep(const Raster &hi, const OverflowPtr &hi_out, const Raster &lo, const OverflowPtr &lo_out,
                         const IRect &frame, Raster &hi_full, Raster &lo_full, ThreadPool &pool);
void scatter_content_deep(const Raster &hi_full, const Raster &lo_full, const IRect &frame, Raster &hi, Raster &lo,
                          OverflowPtr &hi_out, OverflowPtr &lo_out, ThreadPool &pool);
double overflow_fit_scale(const Overflow &outside, int width, int height);
Raster fit_overflow(const Overflow &outside, int width, int height, ThreadPool &pool);

}
