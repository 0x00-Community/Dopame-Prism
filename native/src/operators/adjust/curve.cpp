#include "editor/operators/adjust/curve.hpp"

#include <algorithm>
#include <cmath>

namespace editor {

namespace {

struct Spline {
  std::vector<double> xs;
  std::vector<double> ys;
  std::vector<double> m;

  explicit Spline(const std::vector<std::array<int, 2>> &input) {
    std::vector<std::array<int, 2>> pts = input;
    std::sort(pts.begin(), pts.end(), [](const auto &a, const auto &b) { return a[0] < b[0]; });
    const std::size_t n = pts.size();
    xs.resize(n);
    ys.resize(n);
    m.assign(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
      xs[i] = pts[i][0];
      ys[i] = pts[i][1];
    }
    if (n > 2) {
      std::vector<double> a(n, 0.0), b(n, 1.0), c(n, 0.0), d(n, 0.0);
      for (std::size_t i = 1; i + 1 < n; ++i) {
        const double h0 = xs[i] - xs[i - 1];
        const double h1 = xs[i + 1] - xs[i];
        a[i] = h0;
        b[i] = 2 * (h0 + h1);
        c[i] = h1;
        d[i] = 6 * ((ys[i + 1] - ys[i]) / h1 - (ys[i] - ys[i - 1]) / h0);
      }
      for (std::size_t i = 1; i < n; ++i) {
        const double w = a[i] / b[i - 1];
        b[i] -= w * c[i - 1];
        d[i] -= w * d[i - 1];
      }
      m[n - 1] = d[n - 1] / b[n - 1];
      for (std::size_t k = n - 1; k-- > 0;) {
        m[k] = (d[k] - c[k] * m[k + 1]) / b[k];
      }
    }
  }

  double at(double x) const {
    const std::size_t n = xs.size();
    if (n == 0) {
      return x;
    }
    if (x <= xs[0]) {
      return ys[0];
    }
    if (x >= xs[n - 1]) {
      return ys[n - 1];
    }
    std::size_t i = 0;
    while (x > xs[i + 1]) {
      ++i;
    }
    const double h = xs[i + 1] - xs[i];
    const double t0 = xs[i + 1] - x;
    const double t1 = x - xs[i];
    return (m[i] * t0 * t0 * t0 + m[i + 1] * t1 * t1 * t1) / (6 * h) + (ys[i] / h - m[i] * h / 6) * t0 +
           (ys[i + 1] / h - m[i + 1] * h / 6) * t1;
  }
};

}

std::array<std::uint8_t, 256> curve_lut(const std::vector<std::array<int, 2>> &input) {
  const Spline spline(input);
  std::array<std::uint8_t, 256> lut{};
  for (int x = 0; x < 256; ++x) {
    lut[static_cast<std::size_t>(x)] = static_cast<std::uint8_t>(std::clamp(std::floor(spline.at(x) + 0.5), 0.0, 255.0));
  }
  return lut;
}

std::vector<float> curve_values(const std::vector<std::array<int, 2>> &input, int count) {
  const Spline spline(input);
  std::vector<float> out(static_cast<std::size_t>(count));
  for (int i = 0; i < count; ++i) {
    const double x = 255.0 * static_cast<double>(i) / static_cast<double>(count - 1);
    out[static_cast<std::size_t>(i)] = static_cast<float>(std::clamp(spline.at(x), 0.0, 255.0) / 255.0);
  }
  return out;
}

}
