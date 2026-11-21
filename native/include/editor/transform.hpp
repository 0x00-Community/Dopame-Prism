#pragma once

#include "editor/resize.hpp"
#include "editor/tile_store.hpp"

namespace editor {

class ThreadPool;

struct Affine {
  double a = 1.0;
  double b = 0.0;
  double c = 0.0;
  double d = 1.0;
  double e = 0.0;
  double f = 0.0;
};

struct InverseAffine {
  double xx = 1.0;
  double xy = 0.0;
  double yx = 0.0;
  double yy = 1.0;
  double tx = 0.0;
  double ty = 0.0;
  double widen_x = 1.0;
  double widen_y = 1.0;
};

bool affine_singular(const Affine &m);
InverseAffine invert_affine(const Affine &m);
Raster transform_raster(const Raster &src, const Affine &m, Resample mode, ThreadPool &pool);

}
