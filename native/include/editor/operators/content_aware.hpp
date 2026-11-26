#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace editor {

class Mask;
class ThreadPool;

struct ContentAwareParams {
  int patch = 7;
  std::uint32_t seed = 1;
  int context = 0;
  const Mask *sample = nullptr;
  bool texture = true;
  bool adapt = true;
};

struct ContentAwareStats {
  int levels = 0;
  int hole_pixels = 0;
  IRect area;
  double ms = 0;
  double search_ms = 0;
  double vote_ms = 0;
  double adapt_ms = 0;
};

IRect content_aware_fill(Raster &raster, const Mask &selection, const ContentAwareParams &params, ThreadPool &pool,
                         ContentAwareStats *stats, std::string &error);

constexpr int kRemovePatch = 9;

struct RemoveStroke {
  float size = 1.0f;
  std::vector<float> dabs;
};

int remove_dilation(float size);
std::vector<std::uint8_t> remove_hole(const std::vector<RemoveStroke> &strokes, const IRect &canvas, IRect &box);

}
