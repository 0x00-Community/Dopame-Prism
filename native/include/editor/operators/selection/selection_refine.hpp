#pragma once

#include "editor/base/geometry.hpp"
#include "editor/operators/selection/selection.hpp"

#include <cstdint>
#include <functional>
#include <vector>

namespace editor {

class ThreadPool;

enum class RefineStrokeKind : std::uint8_t { Refine, Add, Subtract };

struct RefineStroke {
  RefineStrokeKind kind = RefineStrokeKind::Refine;
  double size = 1.0;
  std::vector<double> points;
};

struct RefineParams {
  int radius = 0;
  bool smart_radius = false;
  double smooth = 0.0;
  double feather = 0.0;
  double contrast = 0.0;
  double shift = 0.0;
  double decontaminate = 0.0;
  std::vector<RefineStroke> strokes;
};

using GuideReader = std::function<void(const IRect &rect, std::uint8_t *rgba, std::size_t stride)>;

struct RefineColorTile {
  int tx = 0;
  int ty = 0;
  std::vector<std::uint8_t> rgba;
};

struct RefineOutput {
  MaskPtr alpha;
  MaskPtr band;
  std::vector<RefineColorTile> colors;
  std::size_t active_tiles = 0;
  std::size_t batch = 0;
};

int refine_margin(const RefineParams &params);
int refine_halo(const RefineParams &params);
std::vector<float> guided_filter(const std::vector<float> &guide_rgb, const std::vector<float> &input, int w, int h,
                                 int radius, float eps);
RefineOutput refine_selection_tiles(const Mask &selection, const RefineParams &params, const GuideReader &guide,
                                    const GuideReader *colors, int width, int height, ThreadPool &pool,
                                    std::size_t memory_budget = std::size_t{512} << 20);
MaskPtr refine_selection(const Mask &selection, const RefineParams &params, const GuideReader &guide, int width,
                         int height, ThreadPool &pool);

}
