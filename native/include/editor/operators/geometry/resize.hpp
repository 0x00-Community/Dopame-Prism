#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"

#include <vector>

namespace editor {

class ThreadPool;

enum class Resample { Nearest, Bilinear, Bicubic };

struct ResampleAxis {
  std::vector<int> first;
  std::vector<int> count;
  std::vector<std::size_t> offset;
  std::vector<float> weight;
};

struct ResampleTaps {
  std::vector<int> first;
  std::vector<int> count;
  std::vector<std::size_t> offset;
  std::vector<double> weight;
};

int anchor_offset(int new_size, int old_size, double anchor);
double resample_kernel(Resample mode, double t);
ResampleTaps resample_taps(int src, int dst, Resample mode);
ResampleAxis resample_axis(int src, int dst, Resample mode);
int nearest_index(int x, int src, int dst);
std::vector<Raster> resize_canvas(const std::vector<const Raster *> &layers, int width, int height, int dx, int dy,
                                  const Rgba8 *bottom_fill, ThreadPool &pool);
std::vector<Raster> resample_layers(const std::vector<const Raster *> &layers, int width, int height, Resample mode,
                                    ThreadPool &pool);

}
