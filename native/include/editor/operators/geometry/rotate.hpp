#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/operators/selection/selection.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;

enum class Rotation : std::uint8_t { Cw90, Ccw90, R180, FlipH, FlipV };

bool parse_rotation(const std::string &name, Rotation &out);

void rotated_size(Rotation r, int width, int height, int &out_width, int &out_height);

void rotate_point(Rotation r, int width, int height, double x, double y, double &ox, double &oy);

IRect rotate_rect(Rotation r, int width, int height, const IRect &rect);

Raster rotate_raster(const Raster &src, Rotation r, ThreadPool &pool);

MaskPtr rotate_mask(const Mask &src, std::uint8_t value, Rotation r, ThreadPool &pool);

std::vector<Rotation> orientation_rotations(int orientation);

Raster orient_raster(Raster src, int orientation, ThreadPool &pool);

}
