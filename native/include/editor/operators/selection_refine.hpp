#pragma once

#include "editor/base/geometry.hpp"
#include "editor/operators/selection.hpp"

#include <cstdint>
#include <functional>
#include <vector>

namespace editor {

class ThreadPool;

struct RefineParams {
  int radius = 0;
  double smooth = 0.0;
  double feather = 0.0;
  double contrast = 0.0;
  double shift = 0.0;
};

using GuideReader = std::function<void(const IRect &rect, std::uint8_t *rgba, std::size_t stride)>;

int refine_margin(const RefineParams &params);
std::vector<float> guided_filter(const std::vector<float> &guide_rgb, const std::vector<float> &input, int w, int h,
                                 int radius, float eps);
MaskPtr refine_selection(const Mask &selection, const RefineParams &params, const GuideReader &guide, int width,
                         int height, ThreadPool &pool);

}
