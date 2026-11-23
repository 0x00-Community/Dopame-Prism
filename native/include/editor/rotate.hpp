#pragma once

#include "editor/geometry.hpp"
#include "editor/selection.hpp"
#include "editor/tile_store.hpp"

#include <cstdint>
#include <string>

namespace editor {

class ThreadPool;

// Image > Image Rotation (protocol §5.19): lossless quarter turns and flips of the
// whole canvas.
enum class Rotation : std::uint8_t { Cw90, Ccw90, R180, FlipH, FlipV };

bool parse_rotation(const std::string &name, Rotation &out);

// The canvas size after the rotation.
void rotated_size(Rotation r, int width, int height, int &out_width, int &out_height);

// Where a point (document coordinates, pixel edges at integers) of a width x height
// canvas lands.
void rotate_point(Rotation r, int width, int height, double x, double y, double &ox, double &oy);

// The rectangle `rect` lands on.
IRect rotate_rect(Rotation r, int width, int height, const IRect &rect);

Raster rotate_raster(const Raster &src, Rotation r, ThreadPool &pool);

// A mask grid whose missing tiles read as `value`.
MaskPtr rotate_mask(const Mask &src, std::uint8_t value, Rotation r, ThreadPool &pool);

}
