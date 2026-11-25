#pragma once

#include "editor/base/color_profile.hpp"
#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"

namespace editor {

class ThreadPool;

IRect convert_raster(Raster &raster, const ColorTransform &transform, ThreadPool &pool);

}
