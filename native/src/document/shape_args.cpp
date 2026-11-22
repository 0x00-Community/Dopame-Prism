#include "editor/shape_args.hpp"

#include <cmath>

namespace editor {

namespace {

const char *kind_name(ShapeLayerKind k) {
  return k == ShapeLayerKind::Ellipse ? "ellipse" : k == ShapeLayerKind::RoundedRect ? "rounded_rect" : "rect";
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
  } else {
    fail(StatusCode::InvalidArgument, "shape.kind must be rect, rounded_rect or ellipse");
  }
  const double lim = 1.0e6;
  s.x = coordinate(shape, "x", -lim, lim);
  s.y = coordinate(shape, "y", -lim, lim);
  s.w = coordinate(shape, "w", 0.0, lim);
  s.h = coordinate(shape, "h", 0.0, lim);
  s.radius = has_field(shape, "radius") ? coordinate(shape, "radius", 0.0, lim) : 0.0;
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
  return out;
}

}
