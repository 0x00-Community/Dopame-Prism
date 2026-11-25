#pragma once

#include "editor/blend.hpp"
#include "editor/geometry.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/tile_store.hpp"

#include <vector>

namespace editor {

class ThreadPool;

struct FloodParams {
  int x = 0;
  int y = 0;
  Rgba8 color{{0, 0, 0, 255}};
  int tolerance = 0;
  bool contiguous = true;
  bool has_clip = false;
  IRect clip;
  BlendMode blend = BlendMode::Normal;
  bool antialias = false;
};

Rgba8 flood_reference(const Raster &raster, const std::vector<CompositeLayer> *composite, int x, int y,
                      ThreadPool &pool);
IRect flood_fill(Raster &raster, const FloodParams &params, const std::vector<CompositeLayer> *composite,
                 ThreadPool &pool, const Mask *mask = nullptr);
Mask flood_select(const Raster &raster, const FloodParams &params, const std::vector<CompositeLayer> *composite,
                  ThreadPool &pool);

}
