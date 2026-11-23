#include "editor/shape_args.hpp"

#include <cmath>

namespace editor {

namespace {

const char *kind_name(ShapeLayerKind k) {
  switch (k) {
  case ShapeLayerKind::Ellipse:
    return "ellipse";
  case ShapeLayerKind::RoundedRect:
    return "rounded_rect";
  case ShapeLayerKind::Polygon:
    return "polygon";
  case ShapeLayerKind::Line:
    return "line";
  case ShapeLayerKind::Rect:
    break;
  }
  return "rect";
}

double coordinate(const Json &obj, const char *key, double lo, double hi) {
  const double v = get_number(obj, key);
  if (!std::isfinite(v) || v < lo || v > hi) {
    fail(StatusCode::InvalidArgument, std::string("shape.") + key + " is out of range");
  }
  return v;
}

}

ShapeSpec parse_shape(const Json &shape) {
  if (!shape.is_object()) {
    fail(StatusCode::InvalidArgument, "shape: must be an object");
  }
  ShapeSpec s;
  const std::string kind = get_string(shape, "kind");
  if (kind == "rect") {
    s.kind = ShapeLayerKind::Rect;
  } else if (kind == "rounded_rect") {
    s.kind = ShapeLayerKind::RoundedRect;
  } else if (kind == "ellipse") {
    s.kind = ShapeLayerKind::Ellipse;
  } else if (kind == "polygon") {
    s.kind = ShapeLayerKind::Polygon;
  } else if (kind == "line") {
    s.kind = ShapeLayerKind::Line;
  } else {
    fail(StatusCode::InvalidArgument, "shape.kind must be rect, rounded_rect, ellipse, polygon or line");
  }
  const double lim = 1.0e6;
  s.x = coordinate(shape, "x", -lim, lim);
  s.y = coordinate(shape, "y", -lim, lim);
  const double lo = s.kind == ShapeLayerKind::Line ? -lim : 0.0;
  s.w = coordinate(shape, "w", lo, lim);
  s.h = coordinate(shape, "h", lo, lim);
  s.radius = has_field(shape, "radius") ? coordinate(shape, "radius", 0.0, lim) : 0.0;
  if (s.kind == ShapeLayerKind::Polygon) {
    s.sides = static_cast<int>(has_field(shape, "sides") ? get_int_in(shape, "sides", 3, 100) : 5);
    s.star = has_field(shape, "star") ? coordinate(shape, "star", 0.0, 0.99) : 0.0;
  }
  if (s.kind == ShapeLayerKind::Line) {
    s.weight = has_field(shape, "weight") ? coordinate(shape, "weight", 0.1, 10000.0) : 1.0;
  }
  const Rgba8 c = parse_color(require_field(shape, "fill"), 3, "shape.fill");
  s.fill = {c[0], c[1], c[2]};
  return s;
}

Json shape_json(const ShapeSpec &s) {
  Json out{{"kind", kind_name(s.kind)},
           {"x", s.x},
           {"y", s.y},
           {"w", s.w},
           {"h", s.h},
           {"fill", Json::array({s.fill[0], s.fill[1], s.fill[2]})}};
  if (s.kind == ShapeLayerKind::RoundedRect) {
    out["radius"] = s.radius;
  }
  if (s.kind == ShapeLayerKind::Polygon) {
    out["sides"] = s.sides;
    out["star"] = s.star;
  }
  if (s.kind == ShapeLayerKind::Line) {
    out["weight"] = s.weight;
  }
  return out;
}

}
