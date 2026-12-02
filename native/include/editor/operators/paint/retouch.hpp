#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"

namespace editor {

class Mask;
class ThreadPool;

IRect apply_patch(Raster &raster, const Mask &selection, int dx, int dy, bool destination, ThreadPool &pool);
IRect apply_red_eye(Raster &raster, int x, int y, double pupil, double darken, ThreadPool &pool,
                    const Mask *selection = nullptr);

}
