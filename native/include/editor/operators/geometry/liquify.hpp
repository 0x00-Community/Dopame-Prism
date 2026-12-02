#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"

namespace editor {

class ThreadPool;

Raster liquify_raster(const Raster &src, const float *field, int gw, int gh, ThreadPool &pool);

struct WarpPatch {
  double points[32] = {};
};

bool warp_solve(const WarpPatch &patch, double x, double y, double eu, double ev, double &u, double &v);
Raster warp_raster(const Raster &src, const WarpPatch &patch, const IRect &box, ThreadPool &pool);

}
