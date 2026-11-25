#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"

#include <string>

namespace editor {

class ThreadPool;

enum class BitmapMethod { Threshold, Pattern, Diffusion, Halftone };
enum class HalftoneShape { Round, Ellipse, Line, Square, Cross, Diamond };

struct BitmapParams {
  BitmapMethod method = BitmapMethod::Diffusion;
  double frequency = 12.0;
  double angle = 45.0;
  HalftoneShape shape = HalftoneShape::Round;
  double resolution = 72.0;
};

IRect bitmap_raster(Raster &raster, const IRect &rect, const BitmapParams &params, ThreadPool &pool);

}
