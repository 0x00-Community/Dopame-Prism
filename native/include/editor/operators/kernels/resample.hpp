#pragma once

#include "editor/operators/composite/blend.hpp"
#include "editor/operators/geometry/resize.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace editor {

template <class W> struct AxisTaps {
  int first = 0;
  int n = 0;
  W sum = 0;
  std::vector<W> w;
};

template <class W> void resample_taps(Resample mode, double s, double widen, double radius, AxisTaps<W> &t) {
  const double lo = std::ceil(s - radius);
  const double hi = std::floor(s + radius);
  t.first = static_cast<int>(lo);
  t.n = static_cast<int>(hi - lo) + 1;
  const std::size_t need = static_cast<std::size_t>(std::max(t.n, 1));
  if (t.w.size() < need) {
    t.w.resize(need);
  }
  double sum = 0.0;
  for (int k = 0; k < t.n; ++k) {
    const double v = resample_kernel(mode, (lo + k - s) / widen);
    t.w[static_cast<std::size_t>(k)] = static_cast<W>(v);
    sum += v;
  }
  t.sum = static_cast<W>(sum);
}

inline void premul_texel(const std::uint8_t *p, float *out) {
  if (!p) {
    out[0] = out[1] = out[2] = out[3] = 0.0f;
    return;
  }
  const float a = unorm8(p[3]);
  out[0] = unorm8(p[0]) * a;
  out[1] = unorm8(p[1]) * a;
  out[2] = unorm8(p[2]) * a;
  out[3] = a;
}

template <class Texel> void bilinear_premul(const Texel &texel, float fx, float fy, float *acc) {
  const float x0 = std::floor(fx);
  const float y0 = std::floor(fy);
  const float ax = fx - x0;
  const float ay = fy - y0;
  float t00[4];
  float t10[4];
  float t01[4];
  float t11[4];
  texel(static_cast<int>(x0), static_cast<int>(y0), t00);
  texel(static_cast<int>(x0) + 1, static_cast<int>(y0), t10);
  texel(static_cast<int>(x0), static_cast<int>(y0) + 1, t01);
  texel(static_cast<int>(x0) + 1, static_cast<int>(y0) + 1, t11);
  for (int c = 0; c < 4; ++c) {
    const float top = t00[c] + (t10[c] - t00[c]) * ax;
    const float bottom = t01[c] + (t11[c] - t01[c]) * ax;
    acc[c] = top + (bottom - top) * ay;
  }
}

}
