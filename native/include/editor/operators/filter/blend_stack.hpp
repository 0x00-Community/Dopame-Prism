#pragma once

#include "editor/base/tile_store.hpp"

#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;

std::vector<std::vector<std::uint8_t>> stack_masks(const std::vector<const Raster *> &layers, ThreadPool &pool);

}
