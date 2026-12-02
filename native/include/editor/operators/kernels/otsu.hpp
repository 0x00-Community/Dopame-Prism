#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

namespace editor {

inline int otsu_bin(const std::vector<float> &values, float hi) {
  constexpr int kBins = 256;
  std::array<double, kBins> hist{};
  for (const float v : values) {
    hist[static_cast<std::size_t>(std::clamp(static_cast<int>(v / hi * (kBins - 1)), 0, kBins - 1))] += 1.0;
  }
  double total = 0.0;
  double weighted = 0.0;
  for (int b = 0; b < kBins; ++b) {
    total += hist[static_cast<std::size_t>(b)];
    weighted += b * hist[static_cast<std::size_t>(b)];
  }
  double below = 0.0;
  double below_sum = 0.0;
  double best = -1.0;
  int cut = kBins / 2;
  for (int b = 0; b < kBins - 1; ++b) {
    below += hist[static_cast<std::size_t>(b)];
    below_sum += b * hist[static_cast<std::size_t>(b)];
    const double above = total - below;
    if (below <= 0.0 || above <= 0.0) {
      continue;
    }
    const double m0 = below_sum / below;
    const double m1 = (weighted - below_sum) / above;
    const double between = below * above * (m0 - m1) * (m0 - m1);
    if (between > best) {
      best = between;
      cut = b;
    }
  }
  return cut;
}

inline float otsu_threshold(const std::vector<float> &values, float hi) {
  return (static_cast<float>(otsu_bin(values, hi)) + 0.5f) / 255 * hi;
}

}
