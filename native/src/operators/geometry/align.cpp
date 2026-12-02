#include "editor/operators/geometry/align.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <vector>

namespace editor {

namespace {

using Cx = std::complex<float>;

int pow2_at_least(int n) {
  int p = 1;
  while (p < n) {
    p <<= 1;
  }
  return p;
}

void fft(Cx *a, int n, int stride, bool inverse) {
  std::vector<Cx> buf(static_cast<std::size_t>(n));
  for (int i = 0; i < n; ++i) {
    buf[static_cast<std::size_t>(i)] = a[static_cast<std::size_t>(i) * static_cast<std::size_t>(stride)];
  }
  for (int i = 1, j = 0; i < n; ++i) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) {
      j ^= bit;
    }
    j ^= bit;
    if (i < j) {
      std::swap(buf[static_cast<std::size_t>(i)], buf[static_cast<std::size_t>(j)]);
    }
  }
  for (int len = 2; len <= n; len <<= 1) {
    const float ang = 2.0f * kPiF / static_cast<float>(len) * (inverse ? 1.0f : -1.0f);
    const Cx wl(std::cos(ang), std::sin(ang));
    for (int i = 0; i < n; i += len) {
      Cx w(1.0f, 0.0f);
      for (int k = 0; k < len / 2; ++k) {
        const Cx u = buf[static_cast<std::size_t>(i + k)];
        const Cx v = buf[static_cast<std::size_t>(i + k + len / 2)] * w;
        buf[static_cast<std::size_t>(i + k)] = u + v;
        buf[static_cast<std::size_t>(i + k + len / 2)] = u - v;
        w *= wl;
      }
    }
  }
  for (int i = 0; i < n; ++i) {
    a[static_cast<std::size_t>(i) * static_cast<std::size_t>(stride)] = buf[static_cast<std::size_t>(i)];
  }
}

void fft2(std::vector<Cx> &a, int nx, int ny, bool inverse, ThreadPool &pool) {
  pool.parallel_for(static_cast<std::size_t>(ny), [&](std::size_t y) { fft(a.data() + y * static_cast<std::size_t>(nx), nx, 1, inverse); });
  pool.parallel_for(static_cast<std::size_t>(nx), [&](std::size_t x) { fft(a.data() + x, ny, nx, inverse); });
}

float tukey(int i, int n) {
  const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(n);
  constexpr float kTaper = 0.125f;
  const float e = std::min(t, 1.0f - t);
  return e >= kTaper ? 1.0f : 0.5f - 0.5f * std::cos(kPiF * e / kTaper);
}

std::vector<float> luma_small(const Raster &r, int scale, int sw, int sh, ThreadPool &pool) {
  const int w = r.width();
  const int h = r.height();
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  read_pixels(r, IRect{0, 0, w, h}, px.data(), static_cast<std::size_t>(w) * 4, pool);
  std::vector<float> out(static_cast<std::size_t>(sw) * static_cast<std::size_t>(sh), 0.0f);
  pool.parallel_for(static_cast<std::size_t>(sh), [&](std::size_t row) {
    const int y0 = static_cast<int>(row) * scale;
    for (int sx = 0; sx < sw; ++sx) {
      const int x0 = sx * scale;
      float sum = 0.0f;
      int n = 0;
      for (int y = y0; y < std::min(h, y0 + scale); ++y) {
        for (int x = x0; x < std::min(w, x0 + scale); ++x) {
          const std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
          sum += (luma601(p[0], p[1], p[2])) * (p[3] / 255.0f);
          ++n;
        }
      }
      out[row * static_cast<std::size_t>(sw) + static_cast<std::size_t>(sx)] = n ? sum / static_cast<float>(n) / 255.0f : 0.0f;
    }
  });
  return out;
}

}

std::pair<int, int> estimate_shift(const Raster &reference, const Raster &moving, ThreadPool &pool) {
  const int w = reference.width();
  const int h = reference.height();
  const int scale = std::max(1, static_cast<int>(std::ceil(std::max(w, h) / 512.0)));
  const int sw = (w + scale - 1) / scale;
  const int sh = (h + scale - 1) / scale;
  const int nx = pow2_at_least(sw * 2);
  const int ny = pow2_at_least(sh * 2);
  const std::vector<float> a = luma_small(reference, scale, sw, sh, pool);
  const std::vector<float> b = luma_small(moving, scale, sw, sh, pool);
  auto mean = [](const std::vector<float> &v) {
    double s = 0;
    for (float f : v) {
      s += f;
    }
    return static_cast<float>(v.empty() ? 0.0 : s / static_cast<double>(v.size()));
  };
  const float ma = mean(a);
  const float mb = mean(b);
  std::vector<Cx> fa(static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny));
  std::vector<Cx> fb(fa.size());
  for (int y = 0; y < sh; ++y) {
    const float wy = tukey(y, sh);
    for (int x = 0; x < sw; ++x) {
      const float wx = tukey(x, sw);
      const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(sw) + static_cast<std::size_t>(x);
      const std::size_t o = static_cast<std::size_t>(y) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(x);
      fa[o] = Cx((a[i] - ma) * wx * wy, 0.0f);
      fb[o] = Cx((b[i] - mb) * wx * wy, 0.0f);
    }
  }
  fft2(fa, nx, ny, false, pool);
  fft2(fb, nx, ny, false, pool);
  for (std::size_t i = 0; i < fa.size(); ++i) {
    const Cx r = fb[i] * std::conj(fa[i]);
    const float m = std::abs(r);
    fa[i] = m > 1e-12f ? r / m : Cx(0.0f, 0.0f);
  }
  fft2(fa, nx, ny, true, pool);
  float best = -std::numeric_limits<float>::max();
  int bx = 0;
  int by = 0;
  for (int y = 0; y < ny; ++y) {
    for (int x = 0; x < nx; ++x) {
      const float v = fa[static_cast<std::size_t>(y) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(x)].real();
      if (v > best) {
        best = v;
        bx = x;
        by = y;
      }
    }
  }
  const int dx = (bx > nx / 2 ? bx - nx : bx) * scale;
  const int dy = (by > ny / 2 ? by - ny : by) * scale;
  if (scale == 1) {
    return {dx, dy};
  }
  std::vector<std::uint8_t> ra(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  std::vector<std::uint8_t> rb(ra.size());
  read_pixels(reference, IRect{0, 0, w, h}, ra.data(), static_cast<std::size_t>(w) * 4, pool);
  read_pixels(moving, IRect{0, 0, w, h}, rb.data(), static_cast<std::size_t>(w) * 4, pool);
  const int step = std::max(1, std::min(w, h) / 256);
  double best_err = std::numeric_limits<double>::max();
  std::pair<int, int> out{dx, dy};
  for (int oy = -scale; oy <= scale; ++oy) {
    for (int ox = -scale; ox <= scale; ++ox) {
      const int tx = dx + ox;
      const int ty = dy + oy;
      double err = 0;
      long n = 0;
      for (int y = 0; y < h; y += step) {
        const int my = y + ty;
        if (my < 0 || my >= h) {
          continue;
        }
        for (int x = 0; x < w; x += step) {
          const int mx = x + tx;
          if (mx < 0 || mx >= w) {
            continue;
          }
          const std::uint8_t *p = ra.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
          const std::uint8_t *q = rb.data() + (static_cast<std::size_t>(my) * static_cast<std::size_t>(w) + static_cast<std::size_t>(mx)) * 4;
          for (int k = 0; k < 3; ++k) {
            const double d = static_cast<double>(p[k]) - q[k];
            err += d * d;
          }
          ++n;
        }
      }
      if (n > 0 && err / static_cast<double>(n) < best_err) {
        best_err = err / static_cast<double>(n);
        out = {tx, ty};
      }
    }
  }
  return out;
}

}
