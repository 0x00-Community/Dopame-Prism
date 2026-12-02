#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/operators/composite/raster_ops.hpp"

namespace editor {

class ThreadPool;
class Mask;

IRect move_pixels(Raster &raster, const Mask &selection, int dx, int dy, const Rgba8 *fill, ThreadPool &pool);

}
