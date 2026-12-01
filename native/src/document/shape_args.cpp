#include "editor/document/shape_args.hpp"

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
  case ShapeLayerKind::Triangle:
    return "triangle";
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
  } else if (kind == "triangle") {
    s.kind = ShapeLayerKind::Triangle;
  } else {
    fail(StatusCode::InvalidArgument, "shape.kind must be rect, rounded_rect, ellipse, polygon, line or triangle");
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
  const auto found = shape.find("fill");
  if (found == shape.end()) {
    fail(StatusCode::InvalidArgument, "shape.fill is required (a color, or null for no fill)");
  }
  const Json &fill = *found;
  if (fill.is_null()) {
    s.fill_on = false;
  } else {
    const Rgba8 c = parse_color(fill, 3, "shape.fill");
    s.fill = {c[0], c[1], c[2]};
  }
  if (has_field(shape, "stroke") && !shape["stroke"].is_null()) {
    const Json &st = shape["stroke"];
    if (!st.is_object()) {
      fail(StatusCode::InvalidArgument, "shape.stroke must be an object or null");
    }
    s.stroke = coordinate(st, "width", 0.0, 1000.0);
    const Rgba8 sc = parse_color(require_field(st, "color"), 3, "shape.stroke.color");
    s.stroke_rgb = {sc[0], sc[1], sc[2]};
    const std::string align = get_string_or(st, "align", "inside");
    if (align == "inside") {
      s.align = StrokeAlign::Inside;
    } else if (align == "center") {
      s.align = StrokeAlign::Center;
    } else if (align == "outside") {
      s.align = StrokeAlign::Outside;
    } else {
      fail(StatusCode::InvalidArgument, "shape.stroke.align must be inside, center or outside");
    }
    if (has_field(st, "dash") && !st["dash"].is_null()) {
      const Json &dash = st["dash"];
      if (!dash.is_array() || dash.size() > 8) {
        fail(StatusCode::InvalidArgument, "shape.stroke.dash must be an array of at most 8 lengths (in stroke widths)");
      }
      double total = 0.0;
      for (const Json &d : dash) {
        const double v = as_number(d, "shape.stroke.dash");
        if (!(v >= 0.0) || v > 1000.0) {
          fail(StatusCode::InvalidArgument, "shape.stroke.dash lengths must be within 0..1000");
        }
        s.dash.push_back(v);
        total += v;
      }
      if (!s.dash.empty() && !(total > 0.0)) {
        fail(StatusCode::InvalidArgument, "shape.stroke.dash must not be all zero");
      }
    }
    const std::string cap = get_string_or(st, "cap", "butt");
    s.cap = cap == "round" ? StrokeCap::Round : cap == "square" ? StrokeCap::Square : StrokeCap::Butt;
    if (cap != "butt" && cap != "round" && cap != "square") {
      fail(StatusCode::InvalidArgument, "shape.stroke.cap must be butt, round or square");
    }
    const std::string join = get_string_or(st, "join", "miter");
    s.join = join == "round" ? StrokeJoin::Round : join == "bevel" ? StrokeJoin::Bevel : StrokeJoin::Miter;
    if (join != "miter" && join != "round" && join != "bevel") {
      fail(StatusCode::InvalidArgument, "shape.stroke.join must be miter, round or bevel");
    }
  }
  if (has_field(shape, "angle") && s.kind != ShapeLayerKind::Line) {
    s.angle = std::fmod(coordinate(shape, "angle", -360.0, 360.0) + 360.0, 360.0);
  }
  if (!s.fill_on && !(s.stroke > 0.0)) {
    fail(StatusCode::InvalidArgument, "a shape needs a fill or a stroke");
  }
  return s;
}

Json shape_json(const ShapeSpec &s) {
  Json out{{"kind", kind_name(s.kind)},
           {"x", s.x},
           {"y", s.y},
           {"w", s.w},
           {"h", s.h},
           {"fill", s.fill_on ? Json::array({s.fill[0], s.fill[1], s.fill[2]}) : Json(nullptr)}};
  if (s.stroke > 0.0) {
    out["stroke"] = Json{{"width", s.stroke},
                         {"color", Json::array({s.stroke_rgb[0], s.stroke_rgb[1], s.stroke_rgb[2]})},
                         {"align", s.align == StrokeAlign::Inside   ? "inside"
                                   : s.align == StrokeAlign::Center ? "center"
                                                                    : "outside"}};
    if (!s.dash.empty()) {
      out["stroke"]["dash"] = s.dash;
    }
    if (s.cap != StrokeCap::Butt) {
      out["stroke"]["cap"] = s.cap == StrokeCap::Round ? "round" : "square";
    }
    if (s.join != StrokeJoin::Miter) {
      out["stroke"]["join"] = s.join == StrokeJoin::Round ? "round" : "bevel";
    }
  }
  if (s.angle != 0.0) {
    out["angle"] = s.angle;
  }
  if (s.kind == ShapeLayerKind::RoundedRect || (s.kind == ShapeLayerKind::Triangle && s.radius > 0.0)) {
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
