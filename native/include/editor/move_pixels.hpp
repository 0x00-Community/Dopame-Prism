#pragma once

#include "editor/geometry.hpp"
#include "editor/raster_ops.hpp"
#include "editor/tile_store.hpp"

namespace editor {

class ThreadPool;
class Mask;

IRect move_pixels(Raster &raster, const Mask &selection, int dx, int dy, const Rgba8 *fill, ThreadPool &pool);

}
