#include "editor/document/style_args.hpp"

#include "editor/document/document.hpp"
#include "editor/document/gradient_args.hpp"
#include "editor/scheduler/thread_pool.hpp"

namespace editor {

namespace {

std::array<std::uint8_t, 3> color_of(const Json &obj, const char *key, std::array<std::uint8_t, 3> fallback) {
  if (!has_field(obj, key)) {
    return fallback;
  }
  const Rgba8 c = parse_color(obj[key], 3, key);
  return {c[0], c[1], c[2]};
}

BlendMode mode_of(const Json &obj, BlendMode fallback) {
  if (!has_field(obj, "mode")) {
    return fallback;
  }
  BlendMode mode = fallback;
  const std::string name = get_string(obj, "mode");
  if (!parse_blend_mode(name, mode)) {
    fail(StatusCode::InvalidArgument, "mode: unknown blend mode " + name);
  }
  return mode;
}

int int_in(const Json &obj, const char *key, int lo, int hi, int fallback) {
  return static_cast<int>(has_field(obj, key) ? get_int_in(obj, key, lo, hi) : fallback);
}

const Json &effect(const Json &style, const char *key) {
  static const Json empty = Json::object();
  if (!has_field(style, key)) {
    return empty;
  }
  const Json &e = style[key];
  if (!e.is_object()) {
    fail(StatusCode::InvalidArgument, std::string(key) + ": must be an object");
  }
  return e;
}

Json color_json(const std::array<std::uint8_t, 3> &c) { return Json::array({c[0], c[1], c[2]}); }

Contour contour_of(const Json &obj, const char *key, const char *label) {
  if (!has_field(obj, key)) {
    return Contour{};
  }
  const Json &c = obj[key];
  const std::string where = std::string(label) + "." + key;
  if (!c.is_object()) {
    fail(StatusCode::InvalidArgument, where + ": must be an object");
  }
  Contour out;
  out.name = get_string_or(c, "name", "Custom");
  if (!has_field(c, "points")) {
    if (out.name != "Linear") {
      fail(StatusCode::InvalidArgument, where + ".points: required");
    }
    return out;
  }
  const Json &pts = c["points"];
  if (!pts.is_array() || pts.size() < 2 || pts.size() > 32) {
    fail(StatusCode::InvalidArgument, where + ".points: must be 2 to 32 points");
  }
  out.points.clear();
  for (const Json &p : pts) {
    if (!p.is_array() || p.size() < 2 || p.size() > 3 || !p[0].is_number() || !p[1].is_number() ||
        (p.size() == 3 && !p[2].is_boolean())) {
      fail(StatusCode::InvalidArgument, where + ".points: each point is [x, y] or [x, y, corner]");
    }
    ContourPoint q{p[0].get<double>(), p[1].get<double>(), p.size() == 3 && p[2].get<bool>()};
    if (q.x < 0.0 || q.x > 255.0 || q.y < 0.0 || q.y > 255.0) {
      fail(StatusCode::InvalidArgument, where + ".points: coordinates must be in [0, 255]");
    }
    if (!out.points.empty() && q.x <= out.points.back().x) {
      fail(StatusCode::InvalidArgument, where + ".points: x must increase");
    }
    out.points.push_back(q);
  }
  return out;
}

Json contour_json(const Contour &c) {
  Json pts = Json::array();
  for (const ContourPoint &p : c.points) {
    pts.push_back(p.corner ? Json::array({p.x, p.y, true}) : Json::array({p.x, p.y}));
  }
  return Json{{"name", c.name}, {"points", pts}};
}

template <class E> void read_contour(const Json &obj, E &e, const char *label) {
  e.contour = contour_of(obj, "contour", label);
  e.anti_aliased = get_bool_or(obj, "anti_aliased", e.anti_aliased);
}

template <class E> void read_shape(const Json &obj, E &e, const char *label) {
  read_contour(obj, e, label);
  e.noise = get_unit(obj, "noise", 0.0, false);
}

GradientStyle gradient_style_of(const Json &obj, const char *label) {
  const std::string name = get_string_or(obj, "style", "linear");
  if (name == "linear") {
    return GradientStyle::Linear;
  }
  if (name == "radial") {
    return GradientStyle::Radial;
  }
  if (name == "angle") {
    return GradientStyle::Angle;
  }
  if (name == "reflected") {
    return GradientStyle::Reflected;
  }
  if (name == "diamond") {
    return GradientStyle::Diamond;
  }
  fail(StatusCode::InvalidArgument, std::string(label) + ".style: must be linear, radial, angle, reflected or diamond");
  return GradientStyle::Linear;
}

const char *gradient_style_name(GradientStyle s) {
  switch (s) {
  case GradientStyle::Radial:
    return "radial";
  case GradientStyle::Angle:
    return "angle";
  case GradientStyle::Reflected:
    return "reflected";
  case GradientStyle::Diamond:
    return "diamond";
  default:
    return "linear";
  }
}

void read_gradient_fields(const Json &grad, GradientOverlay &g, const char *label) {
  g.from = color_of(grad, "from", g.from);
  g.to = color_of(grad, "to", g.to);
  g.from_alpha = get_unit(grad, "from_opacity", g.from_alpha, false);
  g.to_alpha = get_unit(grad, "to_opacity", g.to_alpha, false);
  g.style = gradient_style_of(grad, label);
  g.angle = has_field(grad, "angle") ? get_number(grad, "angle") : g.angle;
  if (g.angle < -180.0 || g.angle > 360.0) {
    fail(StatusCode::InvalidArgument, std::string(label) + ".angle: must be in [-180, 360]");
  }
  g.scale = int_in(grad, "scale", 10, 150, g.scale);
  g.reverse = get_bool_or(grad, "reverse", false);
  read_stop_fields(grad, g.stops, g.alpha_stops);
  g.interpolation = read_interpolation(grad, label);
  sync_gradient_ends(g);
}

Json gradient_fields(const GradientOverlay &g) {
  Json out{{"from", color_json(g.from)},
           {"to", color_json(g.to)},
           {"from_opacity", g.from_alpha},
           {"to_opacity", g.to_alpha},
           {"style", gradient_style_name(g.style)},
           {"angle", g.angle},
           {"scale", g.scale},
           {"reverse", g.reverse}};
  write_stop_fields(out, g.stops, g.alpha_stops);
  write_interpolation(out, g.interpolation);
  return out;
}

template <class G> void read_glow_fill(const Json &obj, G &g, const char *label) {
  g.range = int_in(obj, "range", 1, 100, g.range);
  g.jitter = get_unit(obj, "jitter", 0.0, false);
  const std::string fill = get_string_or(obj, "fill_type", "color");
  if (fill != "color" && fill != "gradient") {
    fail(StatusCode::InvalidArgument, std::string(label) + ".fill_type: must be color or gradient");
  }
  g.gradient_fill = fill == "gradient";
  g.gradient.from = g.color;
  g.gradient.to = g.color;
  g.gradient.to_alpha = 0.0;
  if (has_field(obj, "gradient")) {
    const Json &grad = obj["gradient"];
    if (!grad.is_object()) {
      fail(StatusCode::InvalidArgument, std::string(label) + ".gradient: must be an object");
    }
    read_gradient_fields(grad, g.gradient, (std::string(label) + ".gradient").c_str());
  }
}

template <class G> void put_glow_fill(Json &out, const G &g) {
  out["range"] = g.range;
  out["jitter"] = g.jitter;
  out["fill_type"] = g.gradient_fill ? "gradient" : "color";
  out["gradient"] = gradient_fields(g.gradient);
}

const char *position_name(StrokePosition p) {
  return p == StrokePosition::Inside ? "inside" : p == StrokePosition::Center ? "center" : "outside";
}

}

LayerStyle parse_style(const Json &style) {
  if (!style.is_object()) {
    fail(StatusCode::InvalidArgument, "style: must be an object");
  }
  LayerStyle out;
  const Json &shadow = effect(style, "drop_shadow");
  out.shadow.enabled = get_bool_or(shadow, "enabled", has_field(style, "drop_shadow"));
  out.shadow.color = color_of(shadow, "color", out.shadow.color);
  out.shadow.opacity = get_unit(shadow, "opacity", out.shadow.opacity, false);
  out.shadow.mode = mode_of(shadow, out.shadow.mode);
  out.shadow.global = get_bool_or(shadow, "use_global_light", out.shadow.global);
  out.shadow.angle = has_field(shadow, "angle") ? get_number(shadow, "angle") : out.shadow.angle;
  if (out.shadow.angle < -180.0 || out.shadow.angle > 360.0) {
    fail(StatusCode::InvalidArgument, "drop_shadow.angle: must be in [-180, 360]");
  }
  out.shadow.distance = int_in(shadow, "distance", 0, 1000, out.shadow.distance);
  out.shadow.spread = int_in(shadow, "spread", 0, 100, out.shadow.spread);
  out.shadow.size = int_in(shadow, "size", 0, 250, out.shadow.size);
  read_shape(shadow, out.shadow, "drop_shadow");

  const Json &stroke = effect(style, "stroke");
  out.stroke.enabled = get_bool_or(stroke, "enabled", has_field(style, "stroke"));
  out.stroke.size = int_in(stroke, "size", 1, 250, out.stroke.size);
  const std::string position = get_string_or(stroke, "position", "outside");
  if (position == "outside") {
    out.stroke.position = StrokePosition::Outside;
  } else if (position == "inside") {
    out.stroke.position = StrokePosition::Inside;
  } else if (position == "center") {
    out.stroke.position = StrokePosition::Center;
  } else {
    fail(StatusCode::InvalidArgument, "stroke.position: must be outside, inside or center");
  }
  out.stroke.color = color_of(stroke, "color", out.stroke.color);
  out.stroke.opacity = get_unit(stroke, "opacity", out.stroke.opacity, false);
  out.stroke.mode = mode_of(stroke, out.stroke.mode);
  const std::string fill_type = get_string_or(stroke, "fill_type", "color");
  if (fill_type != "color" && fill_type != "gradient" && fill_type != "pattern") {
    fail(StatusCode::InvalidArgument, "stroke.fill_type: must be color, gradient or pattern");
  }
  out.stroke.fill = fill_type == "gradient"  ? StrokeFill::Gradient
                    : fill_type == "pattern" ? StrokeFill::Pattern
                                             : StrokeFill::Color;
  if (has_field(stroke, "pattern")) {
    const Json &sp = stroke["pattern"];
    if (!sp.is_object()) {
      fail(StatusCode::InvalidArgument, "stroke.pattern: must be an object");
    }
    PatternOverlay &p = out.stroke.pattern;
    p.pattern_id = get_string_or(sp, "pattern_id", "");
    p.w = int_in(sp, "w", 0, 4096, 0);
    p.h = int_in(sp, "h", 0, 4096, 0);
    p.scale = int_in(sp, "scale", 1, 1000, p.scale);
  }
  if (out.stroke.enabled && out.stroke.fill == StrokeFill::Pattern &&
      (out.stroke.pattern.w <= 0 || out.stroke.pattern.h <= 0)) {
    fail(StatusCode::InvalidArgument, "stroke.pattern: w and h are required for a pattern stroke");
  }
  if (has_field(stroke, "gradient")) {
    if (!stroke["gradient"].is_object()) {
      fail(StatusCode::InvalidArgument, "stroke.gradient: must be an object");
    }
    read_gradient_fields(stroke["gradient"], out.stroke.gradient, "stroke.gradient");
  }

  const Json &glow = effect(style, "outer_glow");
  out.glow.enabled = get_bool_or(glow, "enabled", has_field(style, "outer_glow"));
  out.glow.color = color_of(glow, "color", out.glow.color);
  out.glow.opacity = get_unit(glow, "opacity", out.glow.opacity, false);
  out.glow.mode = mode_of(glow, out.glow.mode);
  out.glow.spread = int_in(glow, "spread", 0, 100, out.glow.spread);
  out.glow.size = int_in(glow, "size", 0, 250, out.glow.size);
  read_shape(glow, out.glow, "outer_glow");
  read_glow_fill(glow, out.glow, "outer_glow");

  const Json &inner = effect(style, "inner_shadow");
  out.inner.enabled = get_bool_or(inner, "enabled", has_field(style, "inner_shadow"));
  out.inner.color = color_of(inner, "color", out.inner.color);
  out.inner.opacity = get_unit(inner, "opacity", out.inner.opacity, false);
  out.inner.mode = mode_of(inner, out.inner.mode);
  out.inner.global = get_bool_or(inner, "use_global_light", out.inner.global);
  out.inner.angle = has_field(inner, "angle") ? get_number(inner, "angle") : out.inner.angle;
  if (out.inner.angle < -180.0 || out.inner.angle > 360.0) {
    fail(StatusCode::InvalidArgument, "inner_shadow.angle: must be in [-180, 360]");
  }
  out.inner.distance = int_in(inner, "distance", 0, 1000, out.inner.distance);
  out.inner.choke = int_in(inner, "choke", 0, 100, out.inner.choke);
  out.inner.size = int_in(inner, "size", 0, 250, out.inner.size);
  read_shape(inner, out.inner, "inner_shadow");

  const Json &iglow = effect(style, "inner_glow");
  out.inner_glow.enabled = get_bool_or(iglow, "enabled", has_field(style, "inner_glow"));
  out.inner_glow.color = color_of(iglow, "color", out.inner_glow.color);
  out.inner_glow.opacity = get_unit(iglow, "opacity", out.inner_glow.opacity, false);
  out.inner_glow.mode = mode_of(iglow, out.inner_glow.mode);
  const std::string source = get_string_or(iglow, "source", "edge");
  if (source == "edge" || source == "center") {
    out.inner_glow.source = source == "edge" ? GlowSource::Edge : GlowSource::Center;
  } else {
    fail(StatusCode::InvalidArgument, "inner_glow.source: must be edge or center");
  }
  out.inner_glow.choke = int_in(iglow, "choke", 0, 100, out.inner_glow.choke);
  out.inner_glow.size = int_in(iglow, "size", 0, 250, out.inner_glow.size);
  read_shape(iglow, out.inner_glow, "inner_glow");
  read_glow_fill(iglow, out.inner_glow, "inner_glow");

  const Json &satin = effect(style, "satin");
  out.satin.enabled = get_bool_or(satin, "enabled", has_field(style, "satin"));
  out.satin.color = color_of(satin, "color", out.satin.color);
  out.satin.opacity = get_unit(satin, "opacity", out.satin.opacity, false);
  out.satin.mode = mode_of(satin, out.satin.mode);
  out.satin.angle = has_field(satin, "angle") ? get_number(satin, "angle") : out.satin.angle;
  if (out.satin.angle < -180.0 || out.satin.angle > 360.0) {
    fail(StatusCode::InvalidArgument, "satin.angle: must be in [-180, 360]");
  }
  out.satin.distance = int_in(satin, "distance", 1, 250, out.satin.distance);
  out.satin.size = int_in(satin, "size", 0, 250, out.satin.size);
  out.satin.invert = get_bool_or(satin, "invert", out.satin.invert);
  read_contour(satin, out.satin, "satin");

  const Json &pat = effect(style, "pattern_overlay");
  PatternOverlay &po = out.pattern_overlay;
  po.enabled = get_bool_or(pat, "enabled", has_field(style, "pattern_overlay"));
  po.pattern_id = get_string_or(pat, "pattern_id", "");
  po.w = int_in(pat, "w", 0, 4096, 0);
  po.h = int_in(pat, "h", 0, 4096, 0);
  po.scale = int_in(pat, "scale", 1, 1000, po.scale);
  po.opacity = get_unit(pat, "opacity", po.opacity, false);
  po.mode = mode_of(pat, po.mode);
  if (po.enabled && (po.w <= 0 || po.h <= 0)) {
    fail(StatusCode::InvalidArgument, "pattern_overlay: w and h are required when enabled");
  }

  const Json &bevel = effect(style, "bevel_emboss");
  out.bevel.enabled = get_bool_or(bevel, "enabled", has_field(style, "bevel_emboss"));
  const std::string bstyle = get_string_or(bevel, "style", "inner_bevel");
  if (bstyle == "inner_bevel") {
    out.bevel.style = BevelStyle::Inner;
  } else if (bstyle == "outer_bevel") {
    out.bevel.style = BevelStyle::Outer;
  } else if (bstyle == "emboss") {
    out.bevel.style = BevelStyle::Emboss;
  } else if (bstyle == "pillow_emboss") {
    out.bevel.style = BevelStyle::Pillow;
  } else {
    fail(StatusCode::InvalidArgument, "bevel_emboss.style: must be inner_bevel, outer_bevel, emboss or pillow_emboss");
  }
  const std::string technique = get_string_or(bevel, "technique", "smooth");
  if (technique == "smooth") {
    out.bevel.technique = BevelTechnique::Smooth;
  } else if (technique == "chisel_hard") {
    out.bevel.technique = BevelTechnique::ChiselHard;
  } else if (technique == "chisel_soft") {
    out.bevel.technique = BevelTechnique::ChiselSoft;
  } else {
    fail(StatusCode::InvalidArgument, "bevel_emboss.technique: must be smooth, chisel_hard or chisel_soft");
  }
  out.bevel.depth = int_in(bevel, "depth", 1, 1000, out.bevel.depth);
  const std::string direction = get_string_or(bevel, "direction", "up");
  if (direction != "up" && direction != "down") {
    fail(StatusCode::InvalidArgument, "bevel_emboss.direction: must be up or down");
  }
  out.bevel.up = direction == "up";
  out.bevel.size = int_in(bevel, "size", 0, 250, out.bevel.size);
  out.bevel.soften = int_in(bevel, "soften", 0, 16, out.bevel.soften);
  out.bevel.global = get_bool_or(bevel, "use_global_light", out.bevel.global);
  out.bevel.angle = has_field(bevel, "angle") ? get_number(bevel, "angle") : out.bevel.angle;
  if (out.bevel.angle < -180.0 || out.bevel.angle > 360.0) {
    fail(StatusCode::InvalidArgument, "bevel_emboss.angle: must be in [-180, 360]");
  }
  out.bevel.altitude = has_field(bevel, "altitude") ? get_number(bevel, "altitude") : out.bevel.altitude;
  if (out.bevel.altitude < 0.0 || out.bevel.altitude > 90.0) {
    fail(StatusCode::InvalidArgument, "bevel_emboss.altitude: must be in [0, 90]");
  }
  out.bevel.gloss = contour_of(bevel, "gloss_contour", "bevel_emboss");
  out.bevel.gloss_anti_aliased = get_bool_or(bevel, "gloss_anti_aliased", false);
  out.bevel.contour_enabled = get_bool_or(bevel, "contour_enabled", false);
  out.bevel.contour = contour_of(bevel, "contour", "bevel_emboss");
  out.bevel.contour_anti_aliased = get_bool_or(bevel, "contour_anti_aliased", false);
  if (has_field(bevel, "texture")) {
    const Json &tx = bevel["texture"];
    if (!tx.is_object()) {
      fail(StatusCode::InvalidArgument, "bevel_emboss.texture: must be an object");
    }
    out.bevel.texture_enabled = get_bool_or(tx, "enabled", true);
    PatternOverlay &p = out.bevel.texture;
    p.pattern_id = get_string_or(tx, "pattern_id", "");
    p.w = int_in(tx, "w", 0, 4096, 0);
    p.h = int_in(tx, "h", 0, 4096, 0);
    p.scale = int_in(tx, "scale", 1, 1000, p.scale);
    out.bevel.texture_depth = int_in(tx, "depth", -1000, 1000, out.bevel.texture_depth);
    out.bevel.texture_invert = get_bool_or(tx, "invert", false);
    out.bevel.texture_link = get_bool_or(tx, "link", true);
    if (out.bevel.texture_enabled && (p.w <= 0 || p.h <= 0)) {
      fail(StatusCode::InvalidArgument, "bevel_emboss.texture: w and h are required for a texture");
    }
  }
  out.bevel.highlight_color = color_of(bevel, "highlight_color", out.bevel.highlight_color);
  out.bevel.highlight_opacity = get_unit(bevel, "highlight_opacity", out.bevel.highlight_opacity, false);
  if (has_field(bevel, "highlight_mode")) {
    const std::string name = get_string(bevel, "highlight_mode");
    if (!parse_blend_mode(name, out.bevel.highlight_mode)) {
      fail(StatusCode::InvalidArgument, "highlight_mode: unknown blend mode " + name);
    }
  }
  out.bevel.shadow_color = color_of(bevel, "shadow_color", out.bevel.shadow_color);
  out.bevel.shadow_opacity = get_unit(bevel, "shadow_opacity", out.bevel.shadow_opacity, false);
  if (has_field(bevel, "shadow_mode")) {
    const std::string name = get_string(bevel, "shadow_mode");
    if (!parse_blend_mode(name, out.bevel.shadow_mode)) {
      fail(StatusCode::InvalidArgument, "shadow_mode: unknown blend mode " + name);
    }
  }

  const Json &grad = effect(style, "gradient_overlay");
  out.gradient.enabled = get_bool_or(grad, "enabled", has_field(style, "gradient_overlay"));
  out.gradient.opacity = get_unit(grad, "opacity", out.gradient.opacity, false);
  out.gradient.mode = mode_of(grad, out.gradient.mode);
  read_gradient_fields(grad, out.gradient, "gradient_overlay");

  const Json &overlay = effect(style, "color_overlay");
  out.overlay.enabled = get_bool_or(overlay, "enabled", has_field(style, "color_overlay"));
  out.overlay.color = color_of(overlay, "color", out.overlay.color);
  out.overlay.opacity = get_unit(overlay, "opacity", out.overlay.opacity, false);
  out.overlay.mode = mode_of(overlay, out.overlay.mode);
  auto more = [&](const char *key, const char *single, auto &list, auto pick) {
    if (!has_field(style, key)) {
      return;
    }
    const Json &items = style[key];
    if (!items.is_array() || items.size() >= kMaxEffectInstances) {
      fail(StatusCode::InvalidArgument,
           std::string(key) + ": must be an array of at most " + std::to_string(kMaxEffectInstances - 1) + " effects");
    }
    for (const Json &item : items) {
      if (!item.is_object()) {
        fail(StatusCode::InvalidArgument, std::string(key) + ": each instance must be an object");
      }
      list.push_back(pick(parse_style(Json{{single, item}})));
    }
  };
  more("drop_shadow_more", "drop_shadow", out.more_shadows, [](const LayerStyle &s) { return s.shadow; });
  more("inner_shadow_more", "inner_shadow", out.more_inner, [](const LayerStyle &s) { return s.inner; });
  more("stroke_more", "stroke", out.more_strokes, [](const LayerStyle &s) { return s.stroke; });
  more("color_overlay_more", "color_overlay", out.more_overlays, [](const LayerStyle &s) { return s.overlay; });
  more("gradient_overlay_more", "gradient_overlay", out.more_gradients, [](const LayerStyle &s) { return s.gradient; });
  for (const StrokeEffect &s : out.more_strokes) {
    if (s.fill == StrokeFill::Pattern) {
      fail(StatusCode::InvalidArgument, "stroke_more: pattern strokes are only supported on the first stroke");
    }
  }
  return out;
}

Json style_json(const LayerStyle &s) {
  Json out{{"drop_shadow",
            {{"enabled", s.shadow.enabled},
             {"color", color_json(s.shadow.color)},
             {"opacity", s.shadow.opacity},
             {"mode", blend_mode_name(s.shadow.mode)},
             {"angle", s.shadow.angle},
             {"use_global_light", s.shadow.global},
             {"distance", s.shadow.distance},
             {"spread", s.shadow.spread},
             {"size", s.shadow.size},
             {"contour", contour_json(s.shadow.contour)},
             {"anti_aliased", s.shadow.anti_aliased},
             {"noise", s.shadow.noise}}},
           {"stroke",
            {{"enabled", s.stroke.enabled},
             {"size", s.stroke.size},
             {"position", position_name(s.stroke.position)},
             {"color", color_json(s.stroke.color)},
             {"opacity", s.stroke.opacity},
             {"mode", blend_mode_name(s.stroke.mode)},
             {"fill_type", s.stroke.fill == StrokeFill::Gradient  ? "gradient"
                           : s.stroke.fill == StrokeFill::Pattern ? "pattern"
                                                                  : "color"},
             {"gradient", gradient_fields(s.stroke.gradient)},
             {"pattern",
              {{"pattern_id", s.stroke.pattern.pattern_id},
               {"w", s.stroke.pattern.w},
               {"h", s.stroke.pattern.h},
               {"scale", s.stroke.pattern.scale}}}}},
           {"color_overlay",
            {{"enabled", s.overlay.enabled},
             {"color", color_json(s.overlay.color)},
             {"opacity", s.overlay.opacity},
             {"mode", blend_mode_name(s.overlay.mode)}}},
           {"outer_glow",
            {{"enabled", s.glow.enabled},
             {"color", color_json(s.glow.color)},
             {"opacity", s.glow.opacity},
             {"mode", blend_mode_name(s.glow.mode)},
             {"spread", s.glow.spread},
             {"size", s.glow.size},
             {"contour", contour_json(s.glow.contour)},
             {"anti_aliased", s.glow.anti_aliased},
             {"noise", s.glow.noise}}},
           {"inner_shadow",
            {{"enabled", s.inner.enabled},
             {"color", color_json(s.inner.color)},
             {"opacity", s.inner.opacity},
             {"mode", blend_mode_name(s.inner.mode)},
             {"angle", s.inner.angle},
             {"use_global_light", s.inner.global},
             {"distance", s.inner.distance},
             {"choke", s.inner.choke},
             {"size", s.inner.size},
             {"contour", contour_json(s.inner.contour)},
             {"anti_aliased", s.inner.anti_aliased},
             {"noise", s.inner.noise}}},
           {"satin",
            {{"enabled", s.satin.enabled},
             {"color", color_json(s.satin.color)},
             {"opacity", s.satin.opacity},
             {"mode", blend_mode_name(s.satin.mode)},
             {"angle", s.satin.angle},
             {"distance", s.satin.distance},
             {"size", s.satin.size},
             {"invert", s.satin.invert},
             {"contour", contour_json(s.satin.contour)},
             {"anti_aliased", s.satin.anti_aliased}}},
           {"pattern_overlay",
            {{"enabled", s.pattern_overlay.enabled},
             {"pattern_id", s.pattern_overlay.pattern_id},
             {"w", s.pattern_overlay.w},
             {"h", s.pattern_overlay.h},
             {"scale", s.pattern_overlay.scale},
             {"opacity", s.pattern_overlay.opacity},
             {"mode", blend_mode_name(s.pattern_overlay.mode)}}},
           {"inner_glow",
            {{"enabled", s.inner_glow.enabled},
             {"color", color_json(s.inner_glow.color)},
             {"opacity", s.inner_glow.opacity},
             {"mode", blend_mode_name(s.inner_glow.mode)},
             {"source", s.inner_glow.source == GlowSource::Edge ? "edge" : "center"},
             {"choke", s.inner_glow.choke},
             {"size", s.inner_glow.size},
             {"contour", contour_json(s.inner_glow.contour)},
             {"anti_aliased", s.inner_glow.anti_aliased},
             {"noise", s.inner_glow.noise}}},
           {"gradient_overlay", gradient_fields(s.gradient)},
           {"bevel_emboss",
            {{"enabled", s.bevel.enabled},
             {"style", s.bevel.style == BevelStyle::Inner    ? "inner_bevel"
                       : s.bevel.style == BevelStyle::Outer  ? "outer_bevel"
                       : s.bevel.style == BevelStyle::Emboss ? "emboss"
                                                             : "pillow_emboss"},
             {"technique", s.bevel.technique == BevelTechnique::ChiselHard   ? "chisel_hard"
                           : s.bevel.technique == BevelTechnique::ChiselSoft ? "chisel_soft"
                                                                              : "smooth"},
             {"depth", s.bevel.depth},
             {"direction", s.bevel.up ? "up" : "down"},
             {"size", s.bevel.size},
             {"soften", s.bevel.soften},
             {"angle", s.bevel.angle},
             {"altitude", s.bevel.altitude},
             {"use_global_light", s.bevel.global},
             {"highlight_color", color_json(s.bevel.highlight_color)},
             {"highlight_mode", blend_mode_name(s.bevel.highlight_mode)},
             {"highlight_opacity", s.bevel.highlight_opacity},
             {"shadow_color", color_json(s.bevel.shadow_color)},
             {"shadow_mode", blend_mode_name(s.bevel.shadow_mode)},
             {"shadow_opacity", s.bevel.shadow_opacity},
             {"gloss_contour", contour_json(s.bevel.gloss)},
             {"gloss_anti_aliased", s.bevel.gloss_anti_aliased},
             {"contour_enabled", s.bevel.contour_enabled},
             {"contour", contour_json(s.bevel.contour)},
             {"contour_anti_aliased", s.bevel.contour_anti_aliased},
             {"texture",
              {{"enabled", s.bevel.texture_enabled},
               {"pattern_id", s.bevel.texture.pattern_id},
               {"w", s.bevel.texture.w},
               {"h", s.bevel.texture.h},
               {"scale", s.bevel.texture.scale},
               {"depth", s.bevel.texture_depth},
               {"invert", s.bevel.texture_invert},
               {"link", s.bevel.texture_link}}}}}};
  put_glow_fill(out["outer_glow"], s.glow);
  put_glow_fill(out["inner_glow"], s.inner_glow);
  auto more = [&](const char *key, const char *single, const auto &list, auto put) {
    if (list.empty()) {
      return;
    }
    Json items = Json::array();
    for (const auto &e : list) {
      LayerStyle one;
      put(one, e);
      items.push_back(style_json(one)[single]);
    }
    out[key] = items;
  };
  more("drop_shadow_more", "drop_shadow", s.more_shadows, [](LayerStyle &o, const DropShadow &e) { o.shadow = e; });
  more("inner_shadow_more", "inner_shadow", s.more_inner, [](LayerStyle &o, const InnerShadow &e) { o.inner = e; });
  more("stroke_more", "stroke", s.more_strokes, [](LayerStyle &o, const StrokeEffect &e) { o.stroke = e; });
  more("color_overlay_more", "color_overlay", s.more_overlays, [](LayerStyle &o, const ColorOverlay &e) { o.overlay = e; });
  more("gradient_overlay_more", "gradient_overlay", s.more_gradients,
       [](LayerStyle &o, const GradientOverlay &e) { o.gradient = e; });
  out["gradient_overlay"]["enabled"] = s.gradient.enabled;
  out["gradient_overlay"]["opacity"] = s.gradient.opacity;
  out["gradient_overlay"]["mode"] = blend_mode_name(s.gradient.mode);
  return out;
}

void refresh_effects(DocState &state, ThreadPool &pool) {
  for (Layer &layer : state.layers) {
    if (layer.mask) {
      refresh_mask_display(*layer.mask, state.width, state.height, pool);
    }
    refresh_vector_mask(layer, state.width, state.height, pool);
  }
  for (Layer &layer : state.layers) {
    if (!layer.style || !layer.style->any_enabled() || layer.fx_hidden || layer.group || layer.adjust) {
      layer.effects.reset();
      continue;
    }
    const std::optional<LayerMask> vector_view = layer.vmask ? effective_mask(layer) : std::nullopt;
    const LayerMask *effect_mask = vector_view ? &*vector_view : layer.mask ? &*layer.mask : nullptr;
    LayerEffects::Source source = effects_source(layer.raster, effect_mask, layer.style_version);
    if (layer.effects && layer.effects->source == source) {
      continue;
    }
    layer.effects = update_effects(layer.effects, layer.raster, effect_mask, *layer.style, std::move(source), pool);
  }
}

}
