#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/color/color_profile.hpp"

namespace editor {

class ThreadPool;

IRect convert_raster(Raster &raster, const ColorTransform &transform, ThreadPool &pool);

}
