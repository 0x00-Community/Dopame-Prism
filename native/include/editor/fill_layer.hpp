#pragma once

#include "editor/layer_style.hpp"
#include "editor/tile_store.hpp"

#include <array>
#include <cstdint>

namespace editor {

class ThreadPool;

enum class FillLayerKind : std::uint8_t { Solid, Gradient };

struct FillLayerSpec {
  FillLayerKind kind = FillLayerKind::Solid;
  std::array<std::uint8_t, 3> color{0, 0, 0};
  GradientOverlay gradient;
};

Raster render_fill_layer(const FillLayerSpec &spec, int width, int height, ThreadPool &pool);

}
