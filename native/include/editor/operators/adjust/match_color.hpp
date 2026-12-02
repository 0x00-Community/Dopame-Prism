#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"

namespace editor {

class Mask;
class ThreadPool;

struct MatchColorParams {
  double luminance = 1.0;
  double intensity = 1.0;
  double fade = 0.0;
  bool neutralize = false;
};

IRect match_color(Raster &target, const Raster &source, const MatchColorParams &params, ThreadPool &pool,
                  const Mask *selection = nullptr);

}
