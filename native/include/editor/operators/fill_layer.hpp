#pragma once

#include "editor/base/tile_store.hpp"
#include "editor/operators/layer_style.hpp"

#include <array>
#include <cstdint>
#include <memory>

namespace editor {

class ThreadPool;

enum class FillLayerKind : std::uint8_t { Solid, Gradient, Pattern };

struct FillLayerSpec {
  FillLayerKind kind = FillLayerKind::Solid;
  std::array<std::uint8_t, 3> color{0, 0, 0};
  GradientOverlay gradient;
  std::shared_ptr<const Raster> pattern;
  int pattern_w = 0;
  int pattern_h = 0;
  int pattern_scale = 100;
};

Raster render_pattern(const Raster &pattern, int scale, int width, int height, ThreadPool &pool);
Raster render_pattern(const Raster &pattern, int scale, int width, int height, const IRect &range, ThreadPool &pool);
Raster render_fill_layer(const FillLayerSpec &spec, int width, int height, ThreadPool &pool);

}
