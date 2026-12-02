#include "editor/operators/filter/exposure_fusion.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace editor {

namespace {

struct Plane {
  int w = 0;
  int h = 0;
  int c = 1;
  std::vector<float> v;
  Plane() = default;
  Plane(int w_, int h_, int c_) : w(w_), h(h_), c(c_), v(static_cast<std::size_t>(w_) * static_cast<std::size_t>(h_) * static_cast<std::size_t>(c_), 0.0f) {}
  float *row(int y) { return v.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * static_cast<std::size_t>(c); }
  const float *row(int y) const { return v.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * static_cast<std::size_t>(c); }
};

constexpr float kTap[5] = {1.0f / 16, 4.0f / 16, 6.0f / 16, 4.0f / 16, 1.0f / 16};

int reflect(int i, int n) {
  if (n == 1) {
    return 0;
  }
  while (i < 0 || i >= n) {
    i = i < 0 ? -i : 2 * (n - 1) - i;
  }
  return i;
}

Plane blur(const Plane &p, ThreadPool &pool) {
  Plane tmp(p.w, p.h, p.c);
  pool.parallel_for(static_cast<std::size_t>(p.h), [&](std::size_t yy) {
    const int y = static_cast<int>(yy);
    const float *src = p.row(y);
    float *dst = tmp.row(y);
    for (int x = 0; x < p.w; ++x) {
      for (int k = 0; k < p.c; ++k) {
        float s = 0;
        for (int t = -2; t <= 2; ++t) {
          s += kTap[t + 2] * src[reflect(x + t, p.w) * p.c + k];
        }
        dst[x * p.c + k] = s;
      }
    }
  });
  Plane out(p.w, p.h, p.c);
  pool.parallel_for(static_cast<std::size_t>(p.h), [&](std::size_t yy) {
    const int y = static_cast<int>(yy);
    float *dst = out.row(y);
    for (int t = -2; t <= 2; ++t) {
      const float *src = tmp.row(reflect(y + t, p.h));
      const float f = kTap[t + 2];
      for (int i = 0; i < p.w * p.c; ++i) {
        dst[i] += f * src[i];
      }
    }
  });
  return out;
}

Plane down(const Plane &p, ThreadPool &pool) {
  const Plane b = blur(p, pool);
  Plane out((p.w + 1) / 2, (p.h + 1) / 2, p.c);
  pool.parallel_for(static_cast<std::size_t>(out.h), [&](std::size_t yy) {
    const int y = static_cast<int>(yy);
    const float *src = b.row(std::min(p.h - 1, y * 2));
    float *dst = out.row(y);
    for (int x = 0; x < out.w; ++x) {
      for (int k = 0; k < p.c; ++k) {
        dst[x * p.c + k] = src[std::min(p.w - 1, x * 2) * p.c + k];
      }
    }
  });
  return out;
}

Plane up(const Plane &p, int w, int h, ThreadPool &pool) {
  Plane z(w, h, p.c);
  pool.parallel_for(static_cast<std::size_t>(p.h), [&](std::size_t yy) {
    const int y = static_cast<int>(yy);
    if (y * 2 >= h) {
      return;
    }
    const float *src = p.row(y);
    float *dst = z.row(y * 2);
    for (int x = 0; x < p.w && x * 2 < w; ++x) {
      for (int k = 0; k < p.c; ++k) {
        dst[x * 2 * p.c + k] = src[x * p.c + k] * 4.0f;
      }
    }
  });
  return blur(z, pool);
}

}

Raster fuse_exposures(const std::vector<const Raster *> &layers, ThreadPool &pool) {
  const int w = layers.front()->width();
  const int h = layers.front()->height();
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  int levels = 1;
  while (levels < 10 && (std::min(w, h) >> levels) >= 8) {
    ++levels;
  }
  std::vector<Plane> images;
  std::vector<Plane> weights;
  std::vector<std::uint8_t> px(n * 4);
  for (const Raster *r : layers) {
    read_pixels(*r, IRect{0, 0, w, h}, px.data(), static_cast<std::size_t>(w) * 4, pool);
    Plane img(w, h, 3);
    Plane gray(w, h, 1);
    Plane wt(w, h, 1);
    pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t y) {
      for (int x = 0; x < w; ++x) {
        const std::size_t i = y * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
        float *o = img.v.data() + i * 3;
        for (int k = 0; k < 3; ++k) {
          o[k] = px[i * 4 + static_cast<std::size_t>(k)] / 255.0f;
        }
        gray.v[i] = luma601(o[0], o[1], o[2]);
      }
    });
    pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t yy) {
      const int y = static_cast<int>(yy);
      for (int x = 0; x < w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
        if (px[i * 4 + 3] == 0) {
          wt.v[i] = 0.0f;
          continue;
        }
        const float g = gray.v[i];
        const float lap = std::abs(gray.row(reflect(y - 1, h))[x] + gray.row(reflect(y + 1, h))[x] + gray.row(y)[reflect(x - 1, w)] +
                                   gray.row(y)[reflect(x + 1, w)] - 4.0f * g);
        const float *o = img.v.data() + i * 3;
        const float mu = (o[0] + o[1] + o[2]) / 3.0f;
        const float sat = std::sqrt(((o[0] - mu) * (o[0] - mu) + (o[1] - mu) * (o[1] - mu) + (o[2] - mu) * (o[2] - mu)) / 3.0f);
        float well = 1.0f;
        for (int k = 0; k < 3; ++k) {
          well *= std::exp(-(o[k] - 0.5f) * (o[k] - 0.5f) / (2.0f * 0.2f * 0.2f));
        }
        wt.v[i] = (lap + 1e-3f) * (sat + 1e-3f) * well + 1e-12f;
      }
    });
    images.push_back(std::move(img));
    weights.push_back(std::move(wt));
  }
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t i = y * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
      float sum = 0;
      for (const Plane &wt : weights) {
        sum += wt.v[i];
      }
      for (Plane &wt : weights) {
        wt.v[i] = sum > 0 ? wt.v[i] / sum : 1.0f / static_cast<float>(weights.size());
      }
    }
  });
  std::vector<Plane> result;
  for (std::size_t k = 0; k < images.size(); ++k) {
    std::vector<Plane> gw{std::move(weights[k])};
    std::vector<Plane> gi{std::move(images[k])};
    for (int l = 1; l < levels; ++l) {
      gw.push_back(down(gw.back(), pool));
      gi.push_back(down(gi.back(), pool));
    }
    for (int l = 0; l < levels; ++l) {
      Plane lap = std::move(gi[static_cast<std::size_t>(l)]);
      if (l + 1 < levels) {
        const Plane e = up(gi[static_cast<std::size_t>(l) + 1], lap.w, lap.h, pool);
        for (std::size_t i = 0; i < lap.v.size(); ++i) {
          lap.v[i] -= e.v[i];
        }
      }
      if (result.size() <= static_cast<std::size_t>(l)) {
        result.emplace_back(lap.w, lap.h, 3);
      }
      Plane &r = result[static_cast<std::size_t>(l)];
      const Plane &g = gw[static_cast<std::size_t>(l)];
      pool.parallel_for(static_cast<std::size_t>(lap.h), [&](std::size_t y) {
        for (int x = 0; x < lap.w; ++x) {
          const std::size_t i = y * static_cast<std::size_t>(lap.w) + static_cast<std::size_t>(x);
          for (int c = 0; c < 3; ++c) {
            r.v[i * 3 + static_cast<std::size_t>(c)] += g.v[i] * lap.v[i * 3 + static_cast<std::size_t>(c)];
          }
        }
      });
      if (l + 1 < levels) {
        gi[static_cast<std::size_t>(l)] = Plane();
      }
    }
  }
  Plane out = std::move(result.back());
  for (int l = levels - 2; l >= 0; --l) {
    Plane e = up(out, result[static_cast<std::size_t>(l)].w, result[static_cast<std::size_t>(l)].h, pool);
    for (std::size_t i = 0; i < e.v.size(); ++i) {
      e.v[i] += result[static_cast<std::size_t>(l)].v[i];
    }
    out = std::move(e);
  }
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t i = y * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
      for (int k = 0; k < 3; ++k) {
        px[i * 4 + static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(std::clamp(std::lround(out.v[i * 3 + static_cast<std::size_t>(k)] * 255.0f), 0L, 255L));
      }
      px[i * 4 + 3] = 255;
    }
  });
  Raster fused(w, h);
  write_pixels(fused, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  return fused;
}

}
