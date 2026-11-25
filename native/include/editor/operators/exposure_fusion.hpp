#pragma once

#include "editor/base/tile_store.hpp"

#include <vector>

namespace editor {

class ThreadPool;

Raster fuse_exposures(const std::vector<const Raster *> &layers, ThreadPool &pool);

}
