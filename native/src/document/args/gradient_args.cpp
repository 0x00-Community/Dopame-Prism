#include "editor/document/args/gradient_args.hpp"

#include <algorithm>
#include <string>

namespace editor {

namespace {

void require_list(const Json &value, const char *key, const char *shape) {
  if (!value.is_array() || value.empty() || value.size() > 64) {
    fail(StatusCode::InvalidArgument, std::string(key) + " must be an array of 1..64 " + shape);
  }
}

float stop_mid(const Json &s) {
  return has_field(s, "mid") ? static_cast<float>(get_number_in(s, "mid", 0.05, 0.95)) : 0.5f;
}

}

std::vector<GradientColorStop> parse_color_stops(const Json &value, const char *key) {
  require_list(value, key, "{at, color, mid?}");
  std::vector<GradientColorStop> out;
  for (const Json &s : value) {
    GradientColorStop stop;
    stop.at = static_cast<float>(get_number_in(s, "at", 0.0, 1.0));
    stop.mid = stop_mid(s);
    stop.color = parse_color(require_field(s, "color"), 3, "color");
    out.push_back(stop);
  }
  std::stable_sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return a.at < b.at; });
  return out;
}

std::vector<GradientAlphaStop> parse_alpha_stops(const Json &value, const char *key) {
  require_list(value, key, "{at, opacity, mid?}");
  std::vector<GradientAlphaStop> out;
  for (const Json &s : value) {
    GradientAlphaStop stop;
    stop.at = static_cast<float>(get_number_in(s, "at", 0.0, 1.0));
    stop.mid = stop_mid(s);
    stop.opacity = static_cast<float>(get_unit(s, "opacity", 1.0, true));
    out.push_back(stop);
  }
  std::stable_sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return a.at < b.at; });
  return out;
}

Json color_stops_json(const std::vector<GradientColorStop> &stops) {
  Json out = Json::array();
  for (const GradientColorStop &s : stops) {
    out.push_back(Json{{"at", s.at}, {"mid", s.mid}, {"color", {s.color[0], s.color[1], s.color[2]}}});
  }
  return out;
}

void read_stop_fields(const Json &obj, std::vector<GradientColorStop> &colors, std::vector<GradientAlphaStop> &alphas) {
  colors.clear();
  alphas.clear();
  if (!has_field(obj, "stops")) {
    return;
  }
  colors = parse_color_stops(obj["stops"], "stops");
  if (has_field(obj, "opacity_stops")) {
    alphas = parse_alpha_stops(obj["opacity_stops"], "opacity_stops");
  } else {
    alphas.push_back({});
  }
}

void write_stop_fields(Json &obj, const std::vector<GradientColorStop> &colors,
                       const std::vector<GradientAlphaStop> &alphas) {
  if (colors.empty()) {
    return;
  }
  obj["stops"] = color_stops_json(colors);
  obj["opacity_stops"] = alpha_stops_json(alphas);
}

Json alpha_stops_json(const std::vector<GradientAlphaStop> &stops) {
  Json out = Json::array();
  for (const GradientAlphaStop &s : stops) {
    out.push_back(Json{{"at", s.at}, {"mid", s.mid}, {"opacity", s.opacity}});
  }
  return out;
}

GradientInterpolation read_interpolation(const Json &obj, const char *label) {
  GradientInterpolation method = GradientInterpolation::Classic;
  if (has_field(obj, "interpolation") && !parse_gradient_interpolation(get_string(obj, "interpolation"), method)) {
    fail(StatusCode::InvalidArgument, std::string(label) + ".interpolation must be perceptual, linear or classic");
  }
  return method;
}

void write_interpolation(Json &obj, GradientInterpolation method) {
  if (method != GradientInterpolation::Classic) {
    obj["interpolation"] = gradient_interpolation_name(method);
  }
}

}
