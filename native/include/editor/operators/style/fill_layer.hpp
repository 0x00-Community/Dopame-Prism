#pragma once

#include "editor/base/tile_store.hpp"
#include "editor/model/fill_layer.hpp"
#include "editor/operators/style/layer_style.hpp"

#include <array>
#include <cstdint>
#include <memory>

namespace editor {

class ThreadPool;

Raster render_pattern(const Raster &pattern, int scale, int width, int height, ThreadPool &pool);
Raster render_pattern(const Raster &pattern, int scale, int width, int height, const IRect &range, ThreadPool &pool);
Raster render_fill_layer(const FillLayerSpec &spec, int width, int height, ThreadPool &pool);

}
