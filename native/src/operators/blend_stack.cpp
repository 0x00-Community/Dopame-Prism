#include "editor/operators/blend_stack.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/kernels/box_blur.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>

namespace editor {

namespace {

void box_blur(std::vector<float> &v, int w, int h, int r, ThreadPool &pool) {
  if (r <= 0) {
    return;
  }
  std::vector<float> tmp(v.size());
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t y) {
    double sum;
    box_line<BoxClamp, BoxDivide, double, 1>(v.data() + y * static_cast<std::size_t>(w), 1,
                                             tmp.data() + y * static_cast<std::size_t>(w), 1, w, r, r, &sum);
  });
  pool.parallel_for(static_cast<std::size_t>(w), [&](std::size_t x) {
    double sum;
    box_line<BoxClamp, BoxDivide, double, 1>(tmp.data() + x, static_cast<std::size_t>(w), v.data() + x,
                                             static_cast<std::size_t>(w), h, r, r, &sum);
  });
}

std::vector<float> sharpness(const Raster &r, int radius, ThreadPool &pool) {
  const int w = r.width();
  const int h = r.height();
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  read_pixels(r, IRect{0, 0, w, h}, px.data(), static_cast<std::size_t>(w) * 4, pool);
  std::vector<float> luma(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
  for (std::size_t i = 0; i < luma.size(); ++i) {
    const std::uint8_t *p = px.data() + i * 4;
    luma[i] = (luma601(p[0], p[1], p[2])) * (p[3] / 255.0f);
  }
  std::vector<float> e(luma.size());
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t row) {
    const int y = static_cast<int>(row);
    for (int x = 0; x < w; ++x) {
      auto at = [&](int xx, int yy) { return luma[static_cast<std::size_t>(std::clamp(yy, 0, h - 1)) * static_cast<std::size_t>(w) + static_cast<std::size_t>(std::clamp(xx, 0, w - 1))]; };
      const float lap = 4.0f * at(x, y) - at(x - 1, y) - at(x + 1, y) - at(x, y - 1) - at(x, y + 1);
      e[row * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] = lap * lap;
    }
  });
  box_blur(e, w, h, radius, pool);
  box_blur(e, w, h, radius, pool);
  return e;
}

}

std::vector<std::vector<std::uint8_t>> stack_masks(const std::vector<const Raster *> &layers, ThreadPool &pool) {
  std::vector<std::vector<std::uint8_t>> out;
  if (layers.empty()) {
    return out;
  }
  const int w = layers.front()->width();
  const int h = layers.front()->height();
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  const int radius = std::max(2, std::min(w, h) / 200);
  std::vector<std::vector<float>> energy;
  for (const Raster *r : layers) {
    energy.push_back(sharpness(*r, radius, pool));
  }
  std::vector<std::vector<float>> weight(layers.size(), std::vector<float>(n, 0.0f));
  for (std::size_t i = 0; i < n; ++i) {
    std::size_t best = 0;
    for (std::size_t k = 1; k < layers.size(); ++k) {
      if (energy[k][i] > energy[best][i]) {
        best = k;
      }
    }
    weight[best][i] = 1.0f;
  }
  for (std::vector<float> &wv : weight) {
    box_blur(wv, w, h, radius, pool);
  }
  out.assign(layers.size(), std::vector<std::uint8_t>(n, 0));
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t row) {
    for (int x = 0; x < w; ++x) {
      const std::size_t i = row * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
      float above = 0.0f;
      for (std::size_t k = layers.size(); k-- > 0;) {
        const float rest = 1.0f - above;
        const float a = k == 0 ? 1.0f : (rest > 1e-6f ? std::clamp(weight[k][i] / rest, 0.0f, 1.0f) : 0.0f);
        out[k][i] = static_cast<std::uint8_t>(std::lround(a * 255.0f));
        above += weight[k][i];
      }
    }
  });
  return out;
}

}
