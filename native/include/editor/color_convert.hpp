#pragma once

#include "editor/color_profile.hpp"
#include "editor/geometry.hpp"
#include "editor/tile_store.hpp"

namespace editor {

class ThreadPool;

IRect convert_raster(Raster &raster, const ColorTransform &transform, ThreadPool &pool);

}
