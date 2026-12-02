#include "editor/operators/geometry/perspective_warp.hpp"

#include "editor/operators/composite/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace editor {

namespace {

struct Plane {
  std::array<double, 8> quad;
  Projective back;
};

bool inside(const std::array<double, 8> &q, double x, double y) {
  bool in = false;
  for (int i = 0, j = 3; i < 4; j = i++) {
    const double xi = q[2 * i];
    const double yi = q[2 * i + 1];
    const double xj = q[2 * j];
    const double yj = q[2 * j + 1];
    if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) {
      in = !in;
    }
  }
  return in;
}

double edge_distance(const std::array<double, 8> &q, double x, double y) {
  double best = std::numeric_limits<double>::max();
  for (int i = 0; i < 4; ++i) {
    const double ax = q[2 * i];
    const double ay = q[2 * i + 1];
    const double bx = q[2 * ((i + 1) % 4)];
    const double by = q[2 * ((i + 1) % 4) + 1];
    const double dx = bx - ax;
    const double dy = by - ay;
    const double len = dx * dx + dy * dy;
    const double t = len > 0 ? std::clamp(((x - ax) * dx + (y - ay) * dy) / len, 0.0, 1.0) : 0.0;
    const double px = ax + dx * t - x;
    const double py = ay + dy * t - y;
    best = std::min(best, px * px + py * py);
  }
  return best;
}

}

std::optional<Projective> quad_homography(const std::array<double, 8> &from, const std::array<double, 8> &to) {
  double a[8][9];
  for (int i = 0; i < 4; ++i) {
    const double x = from[2 * i];
    const double y = from[2 * i + 1];
    const double u = to[2 * i];
    const double v = to[2 * i + 1];
    const double r0[9] = {x, y, 1, 0, 0, 0, -u * x, -u * y, u};
    const double r1[9] = {0, 0, 0, x, y, 1, -v * x, -v * y, v};
    std::copy(r0, r0 + 9, a[2 * i]);
    std::copy(r1, r1 + 9, a[2 * i + 1]);
  }
  for (int c = 0; c < 8; ++c) {
    int p = c;
    for (int r = c + 1; r < 8; ++r) {
      if (std::fabs(a[r][c]) > std::fabs(a[p][c])) {
        p = r;
      }
    }
    if (std::fabs(a[p][c]) < 1e-12) {
      return std::nullopt;
    }
    std::swap(a[c], a[p]);
    for (int r = 0; r < 8; ++r) {
      if (r == c) {
        continue;
      }
      const double f = a[r][c] / a[c][c];
      for (int k = c; k < 9; ++k) {
        a[r][k] -= f * a[c][k];
      }
    }
  }
  Projective h;
  for (int i = 0; i < 8; ++i) {
    h.m[i] = a[i][8] / a[i][i];
  }
  h.m[8] = 1.0;
  return h;
}

Raster perspective_warp_raster(const Raster &src, const std::vector<WarpPlane> &planes, int offset_x, int offset_y,
                               ThreadPool &pool) {
  std::vector<Plane> warp;
  for (const WarpPlane &p : planes) {
    const std::optional<Projective> back = quad_homography(p.dst, p.src);
    if (back) {
      warp.push_back({p.dst, *back});
    }
  }
  const int w = src.width();
  const int h = src.height();
  Raster out(w, h);
  if (warp.empty()) {
    return src;
  }
  const std::size_t stride = static_cast<std::size_t>(w) * 4;
  std::vector<std::uint8_t> px(stride * static_cast<std::size_t>(h));
  auto texel = [&](int x, int y, float *o) {
    const std::uint8_t *p = (x >= 0 && y >= 0 && x < w && y < h) ? src.pixel(x, y) : nullptr;
    if (!p) {
      o[0] = o[1] = o[2] = o[3] = 0.0f;
      return;
    }
    const float a = p[3] / 255.0f;
    o[0] = p[0] * a;
    o[1] = p[1] * a;
    o[2] = p[2] * a;
    o[3] = a;
  };
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t row) {
    const int y = static_cast<int>(row);
    for (int x = 0; x < w; ++x) {
      const double dx = x + 0.5 + offset_x;
      const double dy = y + 0.5 + offset_y;
      const Plane *use = nullptr;
      double near = std::numeric_limits<double>::max();
      for (const Plane &p : warp) {
        if (inside(p.quad, dx, dy)) {
          use = &p;
          break;
        }
        const double d = edge_distance(p.quad, dx, dy);
        if (d < near) {
          near = d;
          use = &p;
        }
      }
      const double *m = use->back.m;
      const double z = m[6] * dx + m[7] * dy + m[8];
      std::uint8_t *o = px.data() + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4;
      if (std::fabs(z) < 1e-12) {
        o[0] = o[1] = o[2] = o[3] = 0;
        continue;
      }
      const double sx = (m[0] * dx + m[1] * dy + m[2]) / z - offset_x - 0.5;
      const double sy = (m[3] * dx + m[4] * dy + m[5]) / z - offset_y - 0.5;
      if (!(std::fabs(sx) < 1e7 && std::fabs(sy) < 1e7)) {
        o[0] = o[1] = o[2] = o[3] = 0;
        continue;
      }
      const double fx = std::floor(sx);
      const double fy = std::floor(sy);
      const float ax = static_cast<float>(sx - fx);
      const float ay = static_cast<float>(sy - fy);
      const int ix = static_cast<int>(fx);
      const int iy = static_cast<int>(fy);
      float t00[4], t10[4], t01[4], t11[4];
      texel(ix, iy, t00);
      texel(ix + 1, iy, t10);
      texel(ix, iy + 1, t01);
      texel(ix + 1, iy + 1, t11);
      float acc[4];
      for (int c = 0; c < 4; ++c) {
        const float top = t00[c] + (t10[c] - t00[c]) * ax;
        const float bottom = t01[c] + (t11[c] - t01[c]) * ax;
        acc[c] = top + (bottom - top) * ay;
      }
      if (acc[3] <= 0.0f) {
        o[0] = o[1] = o[2] = o[3] = 0;
        continue;
      }
      for (int c = 0; c < 3; ++c) {
        o[c] = static_cast<std::uint8_t>(std::clamp(std::lround(acc[c] / acc[3]), 0L, 255L));
      }
      o[3] = static_cast<std::uint8_t>(std::clamp(std::lround(acc[3] * 255.0f), 0L, 255L));
    }
  });
  write_pixels(out, 0, 0, px.data(), w, h, stride, pool);
  return out;
}

}
