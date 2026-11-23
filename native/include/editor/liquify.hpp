#pragma once

#include "editor/tile_store.hpp"

namespace editor {

class ThreadPool;

Raster liquify_raster(const Raster &src, const float *field, int gw, int gh, ThreadPool &pool);

}
