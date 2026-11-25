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

const char *position_name(StrokePosition p) {
  return p == StrokePosition::Inside ? "inside" : p == StrokePosition::Center ? "center" : "outside";
}

LayerEffects::Source source_of(const Layer &layer, int width, int height) {
  LayerEffects::Source s;
  s.tiles.reserve(static_cast<std::size_t>(layer.raster.tiles_x()) * static_cast<std::size_t>(layer.raster.tiles_y()));
  for (int ty = 0; ty < layer.raster.tiles_y(); ++ty) {
    for (int tx = 0; tx < layer.raster.tiles_x(); ++tx) {
      s.tiles.push_back(layer.raster.tile_ptr(tx, ty));
    }
  }
  if (layer.vmask) {
    if (const std::optional<LayerMask> m = effective_mask(layer)) {
      s.mask = m->grid;
      s.mask_value = m->value;
      s.mask_enabled = true;
    }
  } else if (layer.mask) {
    s.mask = layer.mask->grid;
    s.mask_value = layer.mask->value;
    s.mask_enabled = layer.mask->enabled;
  }
  s.style_version = layer.style_version;
  s.width = width;
  s.height = height;
  return s;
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

  const Json &glow = effect(style, "outer_glow");
  out.glow.enabled = get_bool_or(glow, "enabled", has_field(style, "outer_glow"));
  out.glow.color = color_of(glow, "color", out.glow.color);
  out.glow.opacity = get_unit(glow, "opacity", out.glow.opacity, false);
  out.glow.mode = mode_of(glow, out.glow.mode);
  out.glow.spread = int_in(glow, "spread", 0, 100, out.glow.spread);
  out.glow.size = int_in(glow, "size", 0, 250, out.glow.size);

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
  out.gradient.from = color_of(grad, "from", out.gradient.from);
  out.gradient.to = color_of(grad, "to", out.gradient.to);
  out.gradient.from_alpha = get_unit(grad, "from_opacity", out.gradient.from_alpha, false);
  out.gradient.to_alpha = get_unit(grad, "to_opacity", out.gradient.to_alpha, false);
  out.gradient.opacity = get_unit(grad, "opacity", out.gradient.opacity, false);
  out.gradient.mode = mode_of(grad, out.gradient.mode);
  const std::string gstyle = get_string_or(grad, "style", "linear");
  if (gstyle == "linear" || gstyle == "radial") {
    out.gradient.style = gstyle == "linear" ? GradientStyle::Linear : GradientStyle::Radial;
  } else {
    fail(StatusCode::InvalidArgument, "gradient_overlay.style: must be linear or radial");
  }
  out.gradient.angle = has_field(grad, "angle") ? get_number(grad, "angle") : out.gradient.angle;
  if (out.gradient.angle < -180.0 || out.gradient.angle > 360.0) {
    fail(StatusCode::InvalidArgument, "gradient_overlay.angle: must be in [-180, 360]");
  }
  out.gradient.scale = int_in(grad, "scale", 10, 150, out.gradient.scale);
  out.gradient.reverse = get_bool_or(grad, "reverse", false);
  read_stop_fields(grad, out.gradient.stops, out.gradient.alpha_stops);
  sync_gradient_ends(out.gradient);

  const Json &overlay = effect(style, "color_overlay");
  out.overlay.enabled = get_bool_or(overlay, "enabled", has_field(style, "color_overlay"));
  out.overlay.color = color_of(overlay, "color", out.overlay.color);
  out.overlay.opacity = get_unit(overlay, "opacity", out.overlay.opacity, false);
  out.overlay.mode = mode_of(overlay, out.overlay.mode);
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
             {"size", s.shadow.size}}},
           {"stroke",
            {{"enabled", s.stroke.enabled},
             {"size", s.stroke.size},
             {"position", position_name(s.stroke.position)},
             {"color", color_json(s.stroke.color)},
             {"opacity", s.stroke.opacity},
             {"mode", blend_mode_name(s.stroke.mode)}}},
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
             {"size", s.glow.size}}},
           {"inner_shadow",
            {{"enabled", s.inner.enabled},
             {"color", color_json(s.inner.color)},
             {"opacity", s.inner.opacity},
             {"mode", blend_mode_name(s.inner.mode)},
             {"angle", s.inner.angle},
             {"use_global_light", s.inner.global},
             {"distance", s.inner.distance},
             {"choke", s.inner.choke},
             {"size", s.inner.size}}},
           {"satin",
            {{"enabled", s.satin.enabled},
             {"color", color_json(s.satin.color)},
             {"opacity", s.satin.opacity},
             {"mode", blend_mode_name(s.satin.mode)},
             {"angle", s.satin.angle},
             {"distance", s.satin.distance},
             {"size", s.satin.size},
             {"invert", s.satin.invert}}},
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
             {"size", s.inner_glow.size}}},
           {"gradient_overlay",
            {{"enabled", s.gradient.enabled},
             {"from", color_json(s.gradient.from)},
             {"to", color_json(s.gradient.to)},
             {"from_opacity", s.gradient.from_alpha},
             {"to_opacity", s.gradient.to_alpha},
             {"opacity", s.gradient.opacity},
             {"mode", blend_mode_name(s.gradient.mode)},
             {"style", s.gradient.style == GradientStyle::Linear ? "linear" : "radial"},
             {"angle", s.gradient.angle},
             {"scale", s.gradient.scale},
             {"reverse", s.gradient.reverse}}},
           {"bevel_emboss",
            {{"enabled", s.bevel.enabled},
             {"style", s.bevel.style == BevelStyle::Inner    ? "inner_bevel"
                       : s.bevel.style == BevelStyle::Outer  ? "outer_bevel"
                       : s.bevel.style == BevelStyle::Emboss ? "emboss"
                                                             : "pillow_emboss"},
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
             {"shadow_opacity", s.bevel.shadow_opacity}}}};
  write_stop_fields(out["gradient_overlay"], s.gradient.stops, s.gradient.alpha_stops);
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
    LayerEffects::Source source = source_of(layer, state.width, state.height);
    if (layer.effects && layer.effects->source == source) {
      continue;
    }
    const std::optional<LayerMask> vector_view = layer.vmask ? effective_mask(layer) : std::nullopt;
    const LayerMask *effect_mask = vector_view ? &*vector_view : layer.mask ? &*layer.mask : nullptr;
    layer.effects = render_effects(layer.raster, effect_mask, *layer.style, std::move(source), pool);
  }
}

}
