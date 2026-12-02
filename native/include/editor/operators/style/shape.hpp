#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/model/shape.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;

Raster render_shape(const ShapeSpec &shape, int width, int height, ThreadPool &pool);
IRect shape_bounds(const ShapeSpec &shape);
bool transform_spec(ShapeSpec &shape, const double m[6]);
void triangle_outline(std::vector<double> &pts, double x, double y, double w, double h, double radius, double d);

}
