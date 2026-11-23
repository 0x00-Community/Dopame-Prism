#include "editor/liquify.hpp"

#include "editor/raster_ops.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace editor {

namespace {

constexpr int kBand = 64;

void sample(const Raster &src, double x, double y, float *out) {
  const double fx = x - 0.5;
  const double fy = y - 0.5;
  const int x0 = static_cast<int>(std::floor(fx));
  const int y0 = static_cast<int>(std::floor(fy));
  const double tx = fx - x0;
  const double ty = fy - y0;
  double acc[4] = {0, 0, 0, 0};
  const double w[4] = {(1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty};
  const int xs[4] = {x0, x0 + 1, x0, x0 + 1};
  const int ys[4] = {y0, y0, y0 + 1, y0 + 1};
  for (int k = 0; k < 4; ++k) {
    if (xs[k] < 0 || ys[k] < 0 || xs[k] >= src.width() || ys[k] >= src.height()) {
      continue;
    }
    const std::uint8_t *p = src.pixel(xs[k], ys[k]);
    if (!p) {
      continue;
    }
    const double a = p[3] * w[k];
    acc[0] += p[0] * a;
    acc[1] += p[1] * a;
    acc[2] += p[2] * a;
    acc[3] += a;
  }
  if (acc[3] <= 1e-9) {
    out[0] = out[1] = out[2] = out[3] = 0.0f;
    return;
  }
  out[0] = static_cast<float>(acc[0] / acc[3]);
  out[1] = static_cast<float>(acc[1] / acc[3]);
  out[2] = static_cast<float>(acc[2] / acc[3]);
  out[3] = static_cast<float>(acc[3]);
}

}

Raster liquify_raster(const Raster &src, const float *field, int gw, int gh, ThreadPool &pool) {
  const int width = src.width();
  const int height = src.height();
  Raster out(width, height);
  const double sx = static_cast<double>(gw - 1) / std::max(1, width);
  const double sy = static_cast<double>(gh - 1) / std::max(1, height);
  auto displacement = [&](double x, double y, double &dx, double &dy) {
    const double gx = std::clamp(x * sx, 0.0, static_cast<double>(gw - 1));
    const double gy = std::clamp(y * sy, 0.0, static_cast<double>(gh - 1));
    const int i0 = std::min(static_cast<int>(gx), gw - 1);
    const int j0 = std::min(static_cast<int>(gy), gh - 1);
    const int i1 = std::min(i0 + 1, gw - 1);
    const int j1 = std::min(j0 + 1, gh - 1);
    const double tx = gx - i0;
    const double ty = gy - j0;
    auto at = [&](int i, int j, int c) {
      return static_cast<double>(field[(static_cast<std::size_t>(j) * gw + i) * 2 + c]);
    };
    for (int c = 0; c < 2; ++c) {
      const double v = at(i0, j0, c) * (1 - tx) * (1 - ty) + at(i1, j0, c) * tx * (1 - ty) +
                       at(i0, j1, c) * (1 - tx) * ty + at(i1, j1, c) * tx * ty;
      (c == 0 ? dx : dy) = v;
    }
  };
  const int bands = (height + kBand - 1) / kBand;
  std::vector<std::vector<std::uint8_t>> rows(static_cast<std::size_t>(bands));
  pool.parallel_for(static_cast<std::size_t>(bands), [&](std::size_t b) {
    const int y0 = static_cast<int>(b) * kBand;
    const int y1 = std::min(height, y0 + kBand);
    std::vector<std::uint8_t> &buf = rows[b];
    buf.assign(static_cast<std::size_t>(width) * (y1 - y0) * 4, 0);
    for (int y = y0; y < y1; ++y) {
      for (int x = 0; x < width; ++x) {
        double dx = 0;
        double dy = 0;
        displacement(x + 0.5, y + 0.5, dx, dy);
        std::uint8_t *o = buf.data() + (static_cast<std::size_t>(y - y0) * width + x) * 4;
        if (std::fabs(dx) < 1e-4 && std::fabs(dy) < 1e-4) {
          if (const std::uint8_t *p = src.pixel(x, y)) {
            std::memcpy(o, p, 4);
          }
          continue;
        }
        float px[4];
        sample(src, x + 0.5 + dx, y + 0.5 + dy, px);
        for (int k = 0; k < 4; ++k) {
          o[k] = static_cast<std::uint8_t>(std::clamp(std::lround(px[k]), 0L, 255L));
        }
      }
    }
  });
  for (int b = 0; b < bands; ++b) {
    const int y0 = b * kBand;
    const int y1 = std::min(height, y0 + kBand);
    write_pixels(out, 0, y0, rows[static_cast<std::size_t>(b)].data(), width, y1 - y0,
                 static_cast<std::size_t>(width) * 4, pool);
  }
  return out;
}

}
