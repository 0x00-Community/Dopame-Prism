#pragma once

#include "editor/tile_store.hpp"

#include <vector>

namespace editor {

class ThreadPool;

Raster fuse_exposures(const std::vector<const Raster *> &layers, ThreadPool &pool);

}
