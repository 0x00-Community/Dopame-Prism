#pragma once

#include "editor/tile_store.hpp"

#include <array>
#include <cstdint>

namespace editor {

class ThreadPool;

// A shape layer's geometry (protocol §5.13): a rectangle, a rounded rectangle or an
// ellipse in document pixels, filled with one colour.
enum class ShapeLayerKind : std::uint8_t { Rect, RoundedRect, Ellipse };

struct ShapeSpec {
  ShapeLayerKind kind = ShapeLayerKind::Rect;
  double x = 0.0;
  double y = 0.0;
  double w = 0.0;
  double h = 0.0;
  double radius = 0.0; // rounded rectangles: the corner radius, clamped to half the shorter side
  std::array<std::uint8_t, 3> fill{0, 0, 0};
};

// The shape's pixels: its fill colour with anti-aliased coverage as alpha (rectangles
// snap to whole pixels, like Photoshop's default).
Raster render_shape(const ShapeSpec &shape, int width, int height, ThreadPool &pool);

}
