#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace editor::stitch {

using Mat3 = std::array<double, 9>;

inline Mat3 identity3() { return {1, 0, 0, 0, 1, 0, 0, 0, 1}; }

inline Mat3 mul3(const Mat3 &a, const Mat3 &b) {
  Mat3 r{};
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) {
      double s = 0.0;
      for (int k = 0; k < 3; ++k) {
        s += a[static_cast<std::size_t>(i * 3 + k)] * b[static_cast<std::size_t>(k * 3 + j)];
      }
      r[static_cast<std::size_t>(i * 3 + j)] = s;
    }
  }
  return r;
}

inline Mat3 transpose3(const Mat3 &a) { return {a[0], a[3], a[6], a[1], a[4], a[7], a[2], a[5], a[8]}; }

inline double det3(const Mat3 &a) {
  return a[0] * (a[4] * a[8] - a[5] * a[7]) - a[1] * (a[3] * a[8] - a[5] * a[6]) + a[2] * (a[3] * a[7] - a[4] * a[6]);
}

inline bool invert3(const Mat3 &a, Mat3 &out) {
  const double d = det3(a);
  if (!(std::fabs(d) > 1e-300) || !std::isfinite(d)) {
    return false;
  }
  const double k = 1.0 / d;
  out = {(a[4] * a[8] - a[5] * a[7]) * k, (a[2] * a[7] - a[1] * a[8]) * k, (a[1] * a[5] - a[2] * a[4]) * k,
         (a[5] * a[6] - a[3] * a[8]) * k, (a[0] * a[8] - a[2] * a[6]) * k, (a[2] * a[3] - a[0] * a[5]) * k,
         (a[3] * a[7] - a[4] * a[6]) * k, (a[1] * a[6] - a[0] * a[7]) * k, (a[0] * a[4] - a[1] * a[3]) * k};
  return true;
}

inline Mat3 scaled3(const Mat3 &a, double s) {
  Mat3 r = a;
  for (double &v : r) {
    v *= s;
  }
  return r;
}

inline Mat3 normalize_h(const Mat3 &h) {
  const double s = h[8];
  return std::fabs(s) > 1e-12 ? scaled3(h, 1.0 / s) : h;
}

inline bool apply_h(const Mat3 &h, double x, double y, double &ox, double &oy) {
  const double w = h[6] * x + h[7] * y + h[8];
  if (!(std::fabs(w) > 1e-12)) {
    return false;
  }
  ox = (h[0] * x + h[1] * y + h[2]) / w;
  oy = (h[3] * x + h[4] * y + h[5]) / w;
  return true;
}

inline Mat3 rotation_from_vector(double wx, double wy, double wz) {
  const double t = std::sqrt(wx * wx + wy * wy + wz * wz);
  if (t < 1e-15) {
    return {1, -wz, wy, wz, 1, -wx, -wy, wx, 1};
  }
  const double x = wx / t;
  const double y = wy / t;
  const double z = wz / t;
  const double c = std::cos(t);
  const double s = std::sin(t);
  const double v = 1.0 - c;
  return {c + x * x * v,     x * y * v - z * s, x * z * v + y * s, y * x * v + z * s, c + y * y * v,
          y * z * v - x * s, z * x * v - y * s, z * y * v + x * s, c + z * z * v};
}

inline Mat3 nearest_rotation(Mat3 m) {
  for (int it = 0; it < 60; ++it) {
    Mat3 inv;
    if (!invert3(m, inv)) {
      return identity3();
    }
    const Mat3 it_t = transpose3(inv);
    Mat3 next{};
    double change = 0.0;
    for (std::size_t k = 0; k < 9; ++k) {
      next[k] = 0.5 * (m[k] + it_t[k]);
      change += std::fabs(next[k] - m[k]);
    }
    m = next;
    if (change < 1e-12) {
      break;
    }
  }
  if (det3(m) < 0) {
    m = scaled3(m, -1.0);
  }
  return m;
}

inline bool jacobi_eigen(std::vector<double> a, int n, std::vector<double> &values, std::vector<double> &vectors) {
  vectors.assign(static_cast<std::size_t>(n * n), 0.0);
  for (int i = 0; i < n; ++i) {
    vectors[static_cast<std::size_t>(i * n + i)] = 1.0;
  }
  auto at = [&](int r, int c) -> double & { return a[static_cast<std::size_t>(r * n + c)]; };
  for (int sweep = 0; sweep < 100; ++sweep) {
    double off = 0.0;
    for (int p = 0; p < n; ++p) {
      for (int q = p + 1; q < n; ++q) {
        off += at(p, q) * at(p, q);
      }
    }
    if (off < 1e-30) {
      break;
    }
    for (int p = 0; p < n; ++p) {
      for (int q = p + 1; q < n; ++q) {
        const double apq = at(p, q);
        if (std::fabs(apq) < 1e-300) {
          continue;
        }
        const double theta = (at(q, q) - at(p, p)) / (2.0 * apq);
        const double t = (theta >= 0 ? 1.0 : -1.0) / (std::fabs(theta) + std::sqrt(theta * theta + 1.0));
        const double c = 1.0 / std::sqrt(t * t + 1.0);
        const double s = t * c;
        for (int k = 0; k < n; ++k) {
          const double akp = at(k, p);
          const double akq = at(k, q);
          at(k, p) = c * akp - s * akq;
          at(k, q) = s * akp + c * akq;
        }
        for (int k = 0; k < n; ++k) {
          const double apk = at(p, k);
          const double aqk = at(q, k);
          at(p, k) = c * apk - s * aqk;
          at(q, k) = s * apk + c * aqk;
        }
        for (int k = 0; k < n; ++k) {
          double &vkp = vectors[static_cast<std::size_t>(k * n + p)];
          double &vkq = vectors[static_cast<std::size_t>(k * n + q)];
          const double a0 = vkp;
          const double b0 = vkq;
          vkp = c * a0 - s * b0;
          vkq = s * a0 + c * b0;
        }
      }
    }
  }
  values.resize(static_cast<std::size_t>(n));
  for (int i = 0; i < n; ++i) {
    values[static_cast<std::size_t>(i)] = at(i, i);
  }
  return true;
}

inline bool solve_dense(std::vector<double> a, std::vector<double> b, int n, std::vector<double> &x) {
  for (int col = 0; col < n; ++col) {
    int pivot = col;
    double best = std::fabs(a[static_cast<std::size_t>(col * n + col)]);
    for (int r = col + 1; r < n; ++r) {
      const double v = std::fabs(a[static_cast<std::size_t>(r * n + col)]);
      if (v > best) {
        best = v;
        pivot = r;
      }
    }
    if (!(best > 1e-300)) {
      return false;
    }
    if (pivot != col) {
      for (int k = 0; k < n; ++k) {
        std::swap(a[static_cast<std::size_t>(col * n + k)], a[static_cast<std::size_t>(pivot * n + k)]);
      }
      std::swap(b[static_cast<std::size_t>(col)], b[static_cast<std::size_t>(pivot)]);
    }
    const double d = a[static_cast<std::size_t>(col * n + col)];
    for (int r = col + 1; r < n; ++r) {
      const double f = a[static_cast<std::size_t>(r * n + col)] / d;
      if (f == 0.0) {
        continue;
      }
      for (int k = col; k < n; ++k) {
        a[static_cast<std::size_t>(r * n + k)] -= f * a[static_cast<std::size_t>(col * n + k)];
      }
      b[static_cast<std::size_t>(r)] -= f * b[static_cast<std::size_t>(col)];
    }
  }
  x.assign(static_cast<std::size_t>(n), 0.0);
  for (int r = n - 1; r >= 0; --r) {
    double s = b[static_cast<std::size_t>(r)];
    for (int k = r + 1; k < n; ++k) {
      s -= a[static_cast<std::size_t>(r * n + k)] * x[static_cast<std::size_t>(k)];
    }
    x[static_cast<std::size_t>(r)] = s / a[static_cast<std::size_t>(r * n + r)];
  }
  for (double v : x) {
    if (!std::isfinite(v)) {
      return false;
    }
  }
  return true;
}

class Rng {
public:
  explicit Rng(std::uint64_t seed) : s_(seed ? seed : 0x9E3779B97F4A7C15ull) {
    for (int i = 0; i < 4; ++i) {
      next();
    }
  }
  std::uint64_t next() {
    s_ ^= s_ << 13;
    s_ ^= s_ >> 7;
    s_ ^= s_ << 17;
    return s_;
  }
  int below(int n) { return static_cast<int>(next() % static_cast<std::uint64_t>(n)); }
  double uniform() { return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0); }
  double normal() {
    const double u = std::max(uniform(), 1e-300);
    const double v = uniform();
    return std::sqrt(-2.0 * std::log(u)) * std::cos(6.283185307179586 * v);
  }

private:
  std::uint64_t s_;
};

}
