#include "editor/operators/filter/stack_mode.hpp"

#include "editor/operators/composite/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace editor {

bool parse_stack_mode(const std::string &name, StackMode &mode) {
  static const std::pair<const char *, StackMode> kNames[] = {
      {"mean", StackMode::Mean},       {"median", StackMode::Median},   {"minimum", StackMode::Minimum},
      {"maximum", StackMode::Maximum}, {"range", StackMode::Range},     {"sum", StackMode::Sum},
      {"std_dev", StackMode::StdDev},  {"variance", StackMode::Variance}, {"entropy", StackMode::Entropy},
      {"skewness", StackMode::Skewness}};
  for (const auto &[n, m] : kNames) {
    if (name == n) {
      mode = m;
      return true;
    }
  }
  return false;
}

namespace {

float reduce(std::vector<float> &v, StackMode mode) {
  const float n = static_cast<float>(v.size());
  switch (mode) {
  case StackMode::Median: {
    const std::size_t mid = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(mid), v.end());
    if (v.size() % 2) {
      return v[mid];
    }
    const float hi = v[mid];
    const float lo = *std::max_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(mid));
    return (lo + hi) * 0.5f;
  }
  case StackMode::Minimum:
    return *std::min_element(v.begin(), v.end());
  case StackMode::Maximum:
    return *std::max_element(v.begin(), v.end());
  case StackMode::Range:
    return *std::max_element(v.begin(), v.end()) - *std::min_element(v.begin(), v.end());
  case StackMode::Sum: {
    float s = 0;
    for (float x : v) s += x;
    return s;
  }
  case StackMode::Entropy: {
    std::array<int, 256> hist{};
    for (float x : v) ++hist[static_cast<std::size_t>(std::clamp(std::lround(x), 0L, 255L))];
    double e = 0;
    for (int c : hist) {
      if (c) {
        const double p = c / static_cast<double>(n);
        e -= p * std::log2(p);
      }
    }
    return static_cast<float>(e / 8.0 * 255.0);
  }
  default: {
    double mean = 0;
    for (float x : v) mean += x;
    mean /= n;
    if (mode == StackMode::Mean) {
      return static_cast<float>(mean);
    }
    double m2 = 0;
    double m3 = 0;
    for (float x : v) {
      const double d = x - mean;
      m2 += d * d;
      m3 += d * d * d;
    }
    m2 /= n;
    m3 /= n;
    if (mode == StackMode::Variance) {
      return static_cast<float>(m2 / 255.0);
    }
    if (mode == StackMode::StdDev) {
      return static_cast<float>(std::sqrt(m2));
    }
    const double skew = m2 > 1e-9 ? m3 / std::pow(m2, 1.5) : 0.0;
    return static_cast<float>(127.5 + skew * 63.75);
  }
  }
}

}

Raster stack_rasters(const std::vector<const Raster *> &layers, StackMode mode, ThreadPool &pool) {
  const int w = layers.front()->width();
  const int h = layers.front()->height();
  const std::size_t stride = static_cast<std::size_t>(w) * 4;
  std::vector<std::vector<std::uint8_t>> px(layers.size(), std::vector<std::uint8_t>(stride * static_cast<std::size_t>(h)));
  for (std::size_t k = 0; k < layers.size(); ++k) {
    read_pixels(*layers[k], IRect{0, 0, w, h}, px[k].data(), stride, pool);
  }
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(h));
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t row) {
    std::vector<float> v;
    v.reserve(layers.size());
    for (int x = 0; x < w; ++x) {
      const std::size_t o = row * stride + static_cast<std::size_t>(x) * 4;
      for (int c = 0; c < 4; ++c) {
        v.clear();
        for (const auto &p : px) {
          if (c < 3 && p[o + 3] == 0) {
            continue;
          }
          v.push_back(static_cast<float>(p[o + static_cast<std::size_t>(c)]));
        }
        if (v.empty()) {
          out[o + static_cast<std::size_t>(c)] = 0;
          continue;
        }
        const StackMode m = c == 3 && mode != StackMode::Minimum ? StackMode::Maximum : mode;
        out[o + static_cast<std::size_t>(c)] = static_cast<std::uint8_t>(std::clamp(std::lround(reduce(v, m)), 0L, 255L));
      }
    }
  });
  Raster r(w, h);
  write_pixels(r, 0, 0, out.data(), w, h, stride, pool);
  return r;
}

}
