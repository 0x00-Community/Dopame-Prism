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

// A projective map (Edit > Transform > Distort / Perspective), row-major:
// x' = (m0 x + m1 y + m2) / (m6 x + m7 y + m8), y' = (m3 x + m4 y + m5) / (same).
struct Projective {
  double m[9] = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
};

bool affine_singular(const Affine &m);
bool projective_singular(const Projective &h);
Projective invert_projective(const Projective &h);
InverseAffine invert_affine(const Affine &m);
Raster transform_raster(const Raster &src, const Affine &m, Resample mode, ThreadPool &pool);
Raster transform_raster_projective(const Raster &src, const Projective &h, Resample mode, ThreadPool &pool);

}
