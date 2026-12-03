#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"

#include <vector>

namespace editor {

class ThreadPool;

Raster liquify_raster(const Raster &src, const float *field, int gw, int gh, ThreadPool &pool);

struct WarpPatch {
  double points[32] = {};
};

bool warp_solve(const WarpPatch &patch, double x, double y, double eu, double ev, double &u, double &v);
Raster warp_raster(const Raster &src, const WarpPatch &patch, const IRect &box, ThreadPool &pool);

struct WarpGrid {
  int cols = 1;
  int rows = 1;
  std::vector<double> us;
  std::vector<double> vs;
  std::vector<double> points;
};

WarpPatch warp_grid_patch(const WarpGrid &grid, int i, int j);
Raster warp_grid_raster(const Raster &src, const WarpGrid &grid, const IRect &box, ThreadPool &pool);

}
