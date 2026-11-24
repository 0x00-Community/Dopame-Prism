#pragma once

#include "editor/geometry.hpp"
#include "editor/tile_store.hpp"

#include <array>
#include <cstdint>

namespace editor {

class ThreadPool;

enum class ShapeLayerKind : std::uint8_t { Rect, RoundedRect, Ellipse, Polygon, Line };

struct ShapeSpec {
  ShapeLayerKind kind = ShapeLayerKind::Rect;
  double x = 0.0;
  double y = 0.0;
  double w = 0.0;
  double h = 0.0;
  double radius = 0.0;
  int sides = 5;
  double star = 0.0;
  double weight = 1.0;
  std::array<std::uint8_t, 3> fill{0, 0, 0};
};

Raster render_shape(const ShapeSpec &shape, int width, int height, ThreadPool &pool);
IRect shape_bounds(const ShapeSpec &shape);

}
