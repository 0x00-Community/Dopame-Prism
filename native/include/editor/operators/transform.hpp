#pragma once

#include "editor/base/tile_store.hpp"
#include "editor/operators/resize.hpp"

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

struct Projective {
  double m[9] = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
};

bool affine_singular(const Affine &m);
bool projective_singular(const Projective &h);
Projective invert_projective(const Projective &h);
InverseAffine invert_affine(const Affine &m);
Raster transform_raster(const Raster &src, const Affine &m, Resample mode, ThreadPool &pool, int width = 0,
                        int height = 0);
Raster transform_raster_projective(const Raster &src, const Projective &h, Resample mode, ThreadPool &pool,
                                   int width = 0, int height = 0);

}
