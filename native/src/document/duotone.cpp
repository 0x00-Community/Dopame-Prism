#include "editor/document/duotone.hpp"

#include "editor/document/args/args.hpp"
#include "editor/document/args/gradient_args.hpp"

#include <algorithm>
#include <cmath>

namespace editor {

std::vector<DuotoneInk> parse_duotone_inks(const Json &value, const char *key) {
  if (!value.is_array() || value.empty() || value.size() > 4) {
    fail(StatusCode::InvalidArgument, std::string(key) + " must be a list of 1 to 4 inks {color, name?, curve?}");
  }
  std::vector<DuotoneInk> out;
  for (const Json &v : value) {
    if (!v.is_object()) {
      fail(StatusCode::InvalidArgument, std::string(key) + " entries must be objects");
    }
    DuotoneInk ink;
    const Rgba8 c = parse_color(require_field(v, "color"), 3, "color");
    ink.color = {c[0], c[1], c[2]};
    ink.name = get_string_or(v, "name", "");
    if (has_field(v, "curve")) {
      const Json &curve = v["curve"];
      if (!curve.is_array() || curve.size() != kDuotoneTints.size()) {
        fail(StatusCode::InvalidArgument, "curve must list 13 ink percentages (at 0, 5, 10, 20 … 90, 95, 100 % tint)");
      }
      for (std::size_t i = 0; i < kDuotoneTints.size(); ++i) {
        const double p = as_number(curve[i], "curve");
        if (!(p >= 0.0 && p <= 100.0)) {
          fail(StatusCode::InvalidArgument, "curve values must be 0 to 100");
        }
        ink.curve[i] = static_cast<float>(p);
      }
    }
    out.push_back(std::move(ink));
  }
  return out;
}

Json duotone_inks_json(const std::vector<DuotoneInk> &inks) {
  Json out = Json::array();
  for (const DuotoneInk &ink : inks) {
    out.push_back(Json{{"name", ink.name},
                       {"color", Json::array({ink.color[0], ink.color[1], ink.color[2]})},
                       {"curve", ink.curve}});
  }
  return out;
}

namespace {

float coverage(const std::array<float, 13> &curve, float tint) {
  for (std::size_t i = 1; i < kDuotoneTints.size(); ++i) {
    if (tint <= kDuotoneTints[i]) {
      const float u = (tint - kDuotoneTints[i - 1]) / (kDuotoneTints[i] - kDuotoneTints[i - 1]);
      return (curve[i - 1] + (curve[i] - curve[i - 1]) * u) / 100.0f;
    }
  }
  return curve.back() / 100.0f;
}

}

std::array<float, 3> duotone_color(const std::vector<DuotoneInk> &inks, float gray) {
  const float tint = std::clamp((255.0f - gray) / 255.0f * 100.0f, 0.0f, 100.0f);
  std::array<float, 3> out{1.0f, 1.0f, 1.0f};
  for (const DuotoneInk &ink : inks) {
    const float k = coverage(ink.curve, tint);
    for (int c = 0; c < 3; ++c) {
      out[c] *= 1.0f - k * (1.0f - static_cast<float>(ink.color[c]) / 255.0f);
    }
  }
  for (float &v : out) {
    v *= 255.0f;
  }
  return out;
}

std::shared_ptr<const AdjustParams> duotone_map(const std::vector<DuotoneInk> &inks) {
  if (inks.empty()) {
    return nullptr;
  }
  auto p = std::make_shared<AdjustParams>();
  p->kind = AdjustKind::GradientMap;
  for (int i = 0; i < kDuotoneStops; ++i) {
    const float at = static_cast<float>(i) / static_cast<float>(kDuotoneStops - 1);
    const std::array<float, 3> c = duotone_color(inks, at * 255.0f);
    GradientColorStop s;
    s.at = at;
    s.color = {static_cast<std::uint8_t>(std::lround(c[0])), static_cast<std::uint8_t>(std::lround(c[1])),
               static_cast<std::uint8_t>(std::lround(c[2])), 255};
    p->gradient_stops.push_back(s);
  }
  return p;
}

}
