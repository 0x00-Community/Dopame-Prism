#pragma once

#include "editor/geometry.hpp"
#include "editor/resize.hpp"
#include "editor/rotate.hpp"
#include "editor/selection.hpp"
#include "editor/tile_store.hpp"
#include "editor/transform.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace editor {

class ThreadPool;

constexpr int kMaxOffCanvas = 32768;

template <class Grid> struct OffCanvas {
  IRect frame;
  Grid pixels;
};

struct RasterPlane {
  using Grid = Raster;
  Raster make(int width, int height) const { return Raster(width, height); }
  IRect content(const Raster &grid) const { return grid.bounds(); }
  void copy(const Raster &src, int sx, int sy, Raster &dst, int dx, int dy, const IRect &rect, ThreadPool &pool) const;
  Raster shift(const Raster &grid, int dx, int dy, int width, int height, ThreadPool &pool) const;
  Raster transform(const Raster &grid, const Projective &h, bool affine, Resample mode, ThreadPool &pool) const;
  Raster resample(const Raster &grid, int width, int height, Resample mode, ThreadPool &pool) const;
  Raster rotate(const Raster &grid, Rotation r, ThreadPool &pool) const;
};

struct MaskPlane {
  std::uint8_t value = 255;
  using Grid = Mask;
  Mask make(int width, int height) const { return Mask(width, height); }
  IRect content(const Mask &grid) const;
  void copy(const Mask &src, int sx, int sy, Mask &dst, int dx, int dy, const IRect &rect, ThreadPool &pool) const;
  Mask shift(const Mask &grid, int dx, int dy, int width, int height, ThreadPool &pool) const;
  Mask transform(const Mask &grid, const Projective &h, bool affine, Resample mode, ThreadPool &pool) const;
  Mask resample(const Mask &grid, int width, int height, Resample mode, ThreadPool &pool) const;
  Mask rotate(const Mask &grid, Rotation r, ThreadPool &pool) const;
};

template <class Grid> using OffCanvasPtr = std::shared_ptr<const OffCanvas<Grid>>;

std::vector<IRect> subtract_rect(const IRect &a, const IRect &cut);

template <class P>
IRect plane_bounds(const P &plane, const typename P::Grid &grid, const OffCanvasPtr<typename P::Grid> &outside);

template <class P>
OffCanvasPtr<typename P::Grid> relayout_plane(const P &plane, const typename P::Grid &before,
                                              const OffCanvasPtr<typename P::Grid> &outside, typename P::Grid &after,
                                              int dx, int dy, ThreadPool &pool);

template <class P>
typename P::Grid gather_plane(const P &plane, const typename P::Grid &grid,
                              const OffCanvasPtr<typename P::Grid> &outside, const IRect &frame, ThreadPool &pool);

template <class P>
OffCanvasPtr<typename P::Grid> scatter_plane(const P &plane, const typename P::Grid &full, const IRect &frame,
                                             typename P::Grid &canvas, ThreadPool &pool);

template <class P>
IRect plane_frame(const P &plane, const typename P::Grid &grid, const OffCanvasPtr<typename P::Grid> &outside,
                  const IRect &reach);

Raster mask_as_raster(const Mask &grid, std::uint8_t value, ThreadPool &pool);
Mask raster_as_mask(const Raster &image, const Mask *base, std::uint8_t value, ThreadPool &pool);

template <class P>
void transform_plane(const P &plane, typename P::Grid &grid, OffCanvasPtr<typename P::Grid> &outside,
                     const Projective &h, bool affine, Resample mode, ThreadPool &pool, int width = 0, int height = 0);

template <class P>
OffCanvasPtr<typename P::Grid> resample_off_canvas(const P &plane, const OffCanvas<typename P::Grid> &outside,
                                                   double sx, double sy, Resample mode, ThreadPool &pool);

template <class P>
OffCanvasPtr<typename P::Grid> rotate_off_canvas(const P &plane, const OffCanvas<typename P::Grid> &outside, Rotation r,
                                                 int width, int height, ThreadPool &pool);

}
