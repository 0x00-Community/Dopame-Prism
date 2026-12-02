#include "editor/document/args/shape_args.hpp"

#include <cmath>

namespace editor {

namespace {

constexpr NameEntry<ShapeLayerKind> kShapeKinds[] = {
    {"rect", ShapeLayerKind::Rect},       {"rounded_rect", ShapeLayerKind::RoundedRect},
    {"ellipse", ShapeLayerKind::Ellipse}, {"polygon", ShapeLayerKind::Polygon},
    {"line", ShapeLayerKind::Line},       {"triangle", ShapeLayerKind::Triangle}};

constexpr NameEntry<StrokeAlign> kStrokeAligns[] = {
    {"inside", StrokeAlign::Inside}, {"center", StrokeAlign::Center}, {"outside", StrokeAlign::Outside}};

constexpr NameEntry<StrokeCap> kStrokeCaps[] = {
    {"butt", StrokeCap::Butt}, {"round", StrokeCap::Round}, {"square", StrokeCap::Square}};

constexpr NameEntry<StrokeJoin> kStrokeJoins[] = {
    {"miter", StrokeJoin::Miter}, {"round", StrokeJoin::Round}, {"bevel", StrokeJoin::Bevel}};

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
  s.kind = name_to_enum(get_string(shape, "kind"), kShapeKinds, "shape.kind");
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
    s.align = name_to_enum(get_string_or(st, "align", "inside"), kStrokeAligns, "shape.stroke.align");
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
    s.cap = name_to_enum(get_string_or(st, "cap", "butt"), kStrokeCaps, "shape.stroke.cap");
    s.join = name_to_enum(get_string_or(st, "join", "miter"), kStrokeJoins, "shape.stroke.join");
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
  Json out{{"kind", name_of(kShapeKinds, s.kind)},
           {"x", s.x},
           {"y", s.y},
           {"w", s.w},
           {"h", s.h},
           {"fill", s.fill_on ? Json::array({s.fill[0], s.fill[1], s.fill[2]}) : Json(nullptr)}};
  if (s.stroke > 0.0) {
    out["stroke"] = Json{{"width", s.stroke},
                         {"color", Json::array({s.stroke_rgb[0], s.stroke_rgb[1], s.stroke_rgb[2]})},
                         {"align", name_of(kStrokeAligns, s.align)}};
    if (!s.dash.empty()) {
      out["stroke"]["dash"] = s.dash;
    }
    if (s.cap != StrokeCap::Butt) {
      out["stroke"]["cap"] = name_of(kStrokeCaps, s.cap);
    }
    if (s.join != StrokeJoin::Miter) {
      out["stroke"]["join"] = name_of(kStrokeJoins, s.join);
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
