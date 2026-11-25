#pragma once

#include "editor/base/tile_store.hpp"

#include <string>
#include <vector>

namespace editor {

class ThreadPool;

enum class StackMode { Mean, Median, Minimum, Maximum, Range, Sum, StdDev, Variance, Entropy, Skewness };

bool parse_stack_mode(const std::string &name, StackMode &mode);
Raster stack_rasters(const std::vector<const Raster *> &layers, StackMode mode, ThreadPool &pool);

}
