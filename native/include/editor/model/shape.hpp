#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace editor {

enum class ShapeLayerKind : std::uint8_t { Rect, RoundedRect, Ellipse, Polygon, Line, Triangle };
enum class StrokeAlign : std::uint8_t { Inside, Center, Outside };
enum class StrokeCap : std::uint8_t { Butt, Round, Square };
enum class StrokeJoin : std::uint8_t { Miter, Round, Bevel };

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
  bool fill_on = true;
  double stroke = 0.0;
  std::array<std::uint8_t, 3> stroke_rgb{0, 0, 0};
  StrokeAlign align = StrokeAlign::Inside;
  std::vector<double> dash;
  StrokeCap cap = StrokeCap::Butt;
  StrokeJoin join = StrokeJoin::Miter;
  double angle = 0.0;
};

}
