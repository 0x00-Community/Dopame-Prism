#pragma once

#include "editor/base/geometry.hpp"
#include "editor/operators/segment/quick_select.hpp"
#include "editor/operators/selection/selection.hpp"

#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;

struct WorkImage {
  int w = 0;
  int h = 0;
  std::vector<float> px;
};

WorkImage read_working(const RgbaReader &read, const IRect &win, int step, const Mask *existing,
                       std::vector<std::uint8_t> *selected, ThreadPool &pool);
void upsample(const std::vector<std::uint8_t> &low, int lw, int lh, int step, int w, int h,
              std::vector<std::uint8_t> &out, ThreadPool &pool);

}
