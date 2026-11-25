#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"

#include <vector>

namespace editor {

class Mask;
class ThreadPool;

struct BackgroundEraseParams {
  double size = 0.0;
  float hardness = 1.0f;
  int tolerance = 128;
  bool once = false;
  bool contiguous = true;
  bool protect = false;
  Rgba8 keep{};
  std::vector<double> dabs;
};

struct MagicEraseParams {
  bool antialias = true;
  float opacity = 1.0f;
};

IRect background_erase(Raster &raster, const BackgroundEraseParams &params, ThreadPool &pool, const Mask *selection);
IRect magic_erase(Raster &raster, const Mask &region, const MagicEraseParams &params, ThreadPool &pool,
                  const Mask *selection);

}
