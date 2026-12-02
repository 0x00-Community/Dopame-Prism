#pragma once

#include "editor/base/geometry.hpp"
#include "editor/operators/selection/selection.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace editor {

class ThreadPool;

struct QuickTuning {
  float area = 0.004079f;
  float dist = 0.002651f;
  float pow = 0.98885f;
  float floor = 0.018847f;
  float sigma = 0.048450f;
  float k = 1.98549f;
  float grow = 1.69371f;
  float grow_frac = 0.103003f;
  std::size_t direct_px = 100000;
};

enum class QuickBias : std::uint8_t { None, Add, Subtract };

struct QuickRegion {
  IRect rect;
  std::vector<std::uint8_t> cover;
  int step = 1;
  int windows = 0;
  std::size_t nodes = 0;
};

struct QuickStats {
  double read_ms = 0.0;
  double cut_ms = 0.0;
  double upsample_ms = 0.0;
};

using RgbaReader = std::function<void(const IRect &rect, std::uint8_t *rgba, std::size_t stride)>;

int quick_working_step(int width, int height);
std::vector<float> distance_to(const std::vector<std::uint8_t> &on, int w, int h, ThreadPool *pool = nullptr);
bool quick_select(const RgbaReader &read, int width, int height, const std::vector<double> &points, double size,
                  const Mask *existing, QuickBias bias, ThreadPool &pool, QuickRegion &out,
                  QuickStats *stats = nullptr, const QuickTuning &tuning = {});
void enhance_rim(std::vector<std::uint8_t> &cover, int w, int h, float sigma, float depth);

}
