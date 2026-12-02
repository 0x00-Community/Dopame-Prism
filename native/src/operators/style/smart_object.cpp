#include "editor/operators/style/smart_object.hpp"

#include "editor/operators/geometry/transform.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <cmath>

namespace editor {

Projective compose(const Projective &outer, const Projective &inner) {
  Projective out;
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) {
      double s = 0.0;
      for (int k = 0; k < 3; ++k) {
        s += outer.m[i * 3 + k] * inner.m[k * 3 + j];
      }
      out.m[i * 3 + j] = s;
    }
  }
  if (out.m[8] != 0.0 && out.m[8] != 1.0) {
    for (double &v : out.m) {
      v /= out.m[8];
    }
  }
  return out;
}

Projective from_affine(const Affine &m) {
  Projective h;
  h.m[0] = m.a;
  h.m[1] = m.c;
  h.m[2] = m.e;
  h.m[3] = m.b;
  h.m[4] = m.d;
  h.m[5] = m.f;
  return h;
}

bool is_affine(const Projective &h) { return h.m[6] == 0.0 && h.m[7] == 0.0 && h.m[8] == 1.0; }

bool is_identity(const Projective &h) {
  static const double kId[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
  for (int i = 0; i < 9; ++i) {
    if (std::fabs(h.m[i] - kId[i]) > 1e-12) {
      return false;
    }
  }
  return true;
}

Raster render_smart(const SmartObject &smart, int width, int height, ThreadPool &pool) {
  const Projective &h = smart.matrix;
  if (is_identity(h) && smart.source.width() == width && smart.source.height() == height) {
    return smart.source;
  }
  if (is_affine(h)) {
    Affine a;
    a.a = h.m[0];
    a.c = h.m[1];
    a.e = h.m[2];
    a.b = h.m[3];
    a.d = h.m[4];
    a.f = h.m[5];
    return transform_raster(smart.source, a, Resample::Bicubic, pool, width, height);
  }
  return transform_raster_projective(smart.source, h, Resample::Bicubic, pool, width, height);
}

}
