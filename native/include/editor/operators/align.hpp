#pragma once

#include "editor/base/tile_store.hpp"

#include <utility>

namespace editor {

class ThreadPool;

std::pair<int, int> estimate_shift(const Raster &reference, const Raster &moving, ThreadPool &pool);

}
