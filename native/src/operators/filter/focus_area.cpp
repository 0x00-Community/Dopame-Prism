#include "editor/operators/filter/focus_area.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/kernels/box_blur.hpp"
#include "editor/operators/kernels/otsu.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace editor {

namespace {

void box_rows(std::vector<float> &plane, int w, int h, int r, ThreadPool &pool) {
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t y) {
    float *row = plane.data() + y * static_cast<std::size_t>(w);
    std::vector<float> copy(row, row + w);
    box_line<BoxClamp, BoxScale, double, 1>(copy.data(), 1, row, 1, w, r, r, nullptr);
  });
}

void box_columns(std::vector<float> &plane, int w, int h, int r, ThreadPool &pool) {
  pool.parallel_for(static_cast<std::size_t>(w), [&](std::size_t x) {
    std::vector<float> copy(static_cast<std::size_t>(h));
    for (int y = 0; y < h; ++y) {
      copy[static_cast<std::size_t>(y)] = plane[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x];
    }
    box_line<BoxClamp, BoxScale, double, 1>(copy.data(), 1, plane.data() + x, static_cast<std::size_t>(w), h, r, r,
                                            nullptr);
  });
}

void smooth(std::vector<float> &plane, int w, int h, int r, ThreadPool &pool) {
  for (int pass = 0; pass < 2; ++pass) {
    box_rows(plane, w, h, r, pool);
    box_columns(plane, w, h, r, pool);
  }
}


}

std::vector<std::uint8_t> focus_area_mask(const std::uint8_t *rgba, int width, int height, const FocusAreaSpec &spec,
                                          ThreadPool &pool) {
  const int w = width;
  const int h = height;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  std::vector<float> lum(n);
  for (std::size_t i = 0; i < n; ++i) {
    const std::uint8_t *p = rgba + i * 4;
    lum[i] = (luma601(p[0], p[1], p[2])) * p[3] / (255.0f * 255.0f);
  }
  const int denoise = static_cast<int>(std::lround(spec.noise / 100.0 * 3.0));
  if (denoise > 0) {
    smooth(lum, w, h, denoise, pool);
  }
  std::vector<float> energy(n);
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t yy) {
    const int y = static_cast<int>(yy);
    for (int x = 0; x < w; ++x) {
      auto at = [&](int ax, int ay) {
        return lum[static_cast<std::size_t>(std::clamp(ay, 0, h - 1)) * static_cast<std::size_t>(w) +
                   static_cast<std::size_t>(std::clamp(ax, 0, w - 1))];
      };
      energy[yy * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] =
          std::abs(4.0f * at(x, y) - at(x - 1, y) - at(x + 1, y) - at(x, y - 1) - at(x, y + 1));
    }
  });
  const int reach = std::max(3, static_cast<int>(std::lround(std::min(w, h) / 80.0)));
  smooth(energy, w, h, reach, pool);
  std::vector<float> sample;
  sample.reserve(n / 16 + 1);
  for (std::size_t i = 0; i < n; i += 16) {
    sample.push_back(energy[i]);
  }
  const std::size_t k = std::min(sample.size() - 1, sample.size() * 99 / 100);
  std::nth_element(sample.begin(), sample.begin() + static_cast<std::ptrdiff_t>(k), sample.end());
  const float scale = 1.0f / std::max(sample[k], 1e-4f);
  for (float &e : energy) {
    e = std::min(1.0f, e * scale);
  }
  float threshold = 0.0f;
  if (spec.range < 0.0) {
    std::vector<float> scaled;
    scaled.reserve(n / 16 + 1);
    for (std::size_t i = 0; i < n; i += 16) {
      scaled.push_back(energy[i]);
    }
    threshold = otsu_threshold(scaled, 1.0f);
  } else {
    threshold = 0.02f + 0.9f * static_cast<float>(1.0 - spec.range / 100.0);
  }
  for (float &e : energy) {
    e = std::clamp((e - threshold) / 0.1f + 0.5f, 0.0f, 1.0f);
  }
  smooth(energy, w, h, std::max(1, reach / 2), pool);
  std::vector<std::uint8_t> out(n);
  for (std::size_t i = 0; i < n; ++i) {
    const float v =
        spec.soften ? std::clamp((energy[i] - 0.5f) * 4.0f + 0.5f, 0.0f, 1.0f) : (energy[i] >= 0.5f ? 1.0f : 0.0f);
    out[i] = static_cast<std::uint8_t>(std::lround(v * 255.0f));
  }
  return out;
}

}
