#include "editor/document/args/fill_layer_args.hpp"

#include "editor/document/args/gradient_args.hpp"
#include "editor/operators/style/layer_style.hpp"

namespace editor {

namespace {

constexpr NameEntry<FillLayerKind> kFillKinds[] = {
    {"solid", FillLayerKind::Solid}, {"gradient", FillLayerKind::Gradient}, {"pattern", FillLayerKind::Pattern}};

constexpr NameEntry<GradientStyle> kFillStyles[] = {{"linear", GradientStyle::Linear},
                                                    {"radial", GradientStyle::Radial},
                                                    {"angle", GradientStyle::Angle},
                                                    {"reflected", GradientStyle::Reflected},
                                                    {"diamond", GradientStyle::Diamond}};

std::array<std::uint8_t, 3> rgb_of(const Json &spec, const char *key, std::array<std::uint8_t, 3> fallback) {
  if (!has_field(spec, key)) {
    return fallback;
  }
  const Rgba8 c = parse_color(spec[key], 3, key);
  return {c[0], c[1], c[2]};
}

Json rgb_json(const std::array<std::uint8_t, 3> &c) { return Json::array({c[0], c[1], c[2]}); }

}

FillLayerSpec parse_fill_layer(const Json &spec) {
  if (!spec.is_object()) {
    fail(StatusCode::InvalidArgument, "fill: must be an object");
  }
  FillLayerSpec out;
  out.kind = name_to_enum(get_string(spec, "kind"), kFillKinds, "fill.kind:");
  if (out.kind == FillLayerKind::Solid) {
    out.color = rgb_of(spec, "color", out.color);
    return out;
  }
  if (out.kind == FillLayerKind::Pattern) {
    out.pattern_w = static_cast<int>(get_int_in(spec, "w", 1, 4096));
    out.pattern_h = static_cast<int>(get_int_in(spec, "h", 1, 4096));
    out.pattern_scale = static_cast<int>(has_field(spec, "scale") ? get_int_in(spec, "scale", 1, 1000) : 100);
    return out;
  }
  GradientOverlay &g = out.gradient;
  g.from = rgb_of(spec, "from", g.from);
  g.to = rgb_of(spec, "to", g.to);
  for (const auto &[key, slot] :
       {std::pair<const char *, double *>{"from_opacity", &g.from_alpha}, {"to_opacity", &g.to_alpha}}) {
    if (has_field(spec, key)) {
      const double v = get_number(spec, key);
      if (!(v >= 0.0 && v <= 1.0)) {
        fail(StatusCode::InvalidArgument, std::string("fill.") + key + ": must be in [0, 1]");
      }
      *slot = v;
    }
  }
  g.style = name_to_enum(get_string_or(spec, "style", "linear"), kFillStyles, "fill.style:");
  g.angle = has_field(spec, "angle") ? get_number(spec, "angle") : g.angle;
  if (g.angle < -180.0 || g.angle > 360.0) {
    fail(StatusCode::InvalidArgument, "fill.angle: must be in [-180, 360]");
  }
  g.scale = static_cast<int>(has_field(spec, "scale") ? get_int_in(spec, "scale", 10, 150) : g.scale);
  g.reverse = get_bool_or(spec, "reverse", false);
  read_stop_fields(spec, g.stops, g.alpha_stops);
  g.interpolation = read_interpolation(spec, "fill");
  sync_gradient_ends(g);
  return out;
}

Json fill_layer_json(const FillLayerSpec &spec) {
  if (spec.kind == FillLayerKind::Solid) {
    return Json{{"kind", "solid"}, {"color", rgb_json(spec.color)}};
  }
  if (spec.kind == FillLayerKind::Pattern) {
    return Json{{"kind", "pattern"}, {"w", spec.pattern_w}, {"h", spec.pattern_h}, {"scale", spec.pattern_scale}};
  }
  const GradientOverlay &g = spec.gradient;
  Json out{{"kind", "gradient"},       {"from", rgb_json(g.from)},
           {"to", rgb_json(g.to)},     {"from_opacity", g.from_alpha},
           {"to_opacity", g.to_alpha}, {"style", name_of(kFillStyles, g.style)},
           {"angle", g.angle},         {"scale", g.scale},
           {"reverse", g.reverse}};
  write_stop_fields(out, g.stops, g.alpha_stops);
  write_interpolation(out, g.interpolation);
  return out;
}

}
