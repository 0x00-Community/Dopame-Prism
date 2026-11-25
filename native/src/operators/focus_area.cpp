#include "editor/operators/focus_area.hpp"

#include "editor/base/color_math.hpp"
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
    double sum = 0.0;
    for (int i = -r; i <= r; ++i) {
      sum += copy[static_cast<std::size_t>(std::clamp(i, 0, w - 1))];
    }
    const float inv = 1.0f / static_cast<float>(2 * r + 1);
    auto edge = [&](int x) {
      row[x] = static_cast<float>(sum) * inv;
      sum += copy[static_cast<std::size_t>(std::clamp(x + r + 1, 0, w - 1))] -
             copy[static_cast<std::size_t>(std::clamp(x - r, 0, w - 1))];
    };
    const int head = std::min(r, w);
    const int tail = std::max(head, w - r - 1);
    int x = 0;
    for (; x < head; ++x) {
      edge(x);
    }
    const float *flat = copy.data();
    for (; x < tail; ++x) {
      row[x] = static_cast<float>(sum) * inv;
      sum += flat[x + r + 1] - flat[x - r];
    }
    for (; x < w; ++x) {
      edge(x);
    }
  });
}

void box_columns(std::vector<float> &plane, int w, int h, int r, ThreadPool &pool) {
  pool.parallel_for(static_cast<std::size_t>(w), [&](std::size_t x) {
    std::vector<float> copy(static_cast<std::size_t>(h));
    for (int y = 0; y < h; ++y) {
      copy[static_cast<std::size_t>(y)] = plane[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x];
    }
    double sum = 0.0;
    for (int i = -r; i <= r; ++i) {
      sum += copy[static_cast<std::size_t>(std::clamp(i, 0, h - 1))];
    }
    const float inv = 1.0f / static_cast<float>(2 * r + 1);
    for (int y = 0; y < h; ++y) {
      plane[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x] = static_cast<float>(sum) * inv;
      sum += copy[static_cast<std::size_t>(std::clamp(y + r + 1, 0, h - 1))] -
             copy[static_cast<std::size_t>(std::clamp(y - r, 0, h - 1))];
    }
  });
}

void smooth(std::vector<float> &plane, int w, int h, int r, ThreadPool &pool) {
  for (int pass = 0; pass < 2; ++pass) {
    box_rows(plane, w, h, r, pool);
    box_columns(plane, w, h, r, pool);
  }
}

float otsu(const std::vector<float> &values) {
  std::array<double, 256> hist{};
  for (const float v : values) {
    hist[static_cast<std::size_t>(std::clamp(static_cast<int>(v * 255.0f), 0, 255))] += 1.0;
  }
  double total = 0.0;
  double weighted = 0.0;
  for (std::size_t i = 0; i < 256; ++i) {
    total += hist[i];
    weighted += static_cast<double>(i) * hist[i];
  }
  double below = 0.0;
  double below_sum = 0.0;
  double best = -1.0;
  std::size_t split = 128;
  for (std::size_t i = 0; i < 255; ++i) {
    below += hist[i];
    below_sum += static_cast<double>(i) * hist[i];
    const double above = total - below;
    if (below == 0.0 || above == 0.0) {
      continue;
    }
    const double m0 = below_sum / below;
    const double m1 = (weighted - below_sum) / above;
    const double between = below * above * (m0 - m1) * (m0 - m1);
    if (between > best) {
      best = between;
      split = i;
    }
  }
  return (static_cast<float>(split) + 0.5f) / 255.0f;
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
    threshold = otsu(scaled);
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
