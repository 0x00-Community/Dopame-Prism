#include "editor/model/blend_mode.hpp"

namespace editor {

namespace {

struct ModeName {
  BlendMode mode;
  const char *name;
};

constexpr ModeName kModes[] = {{BlendMode::Normal, "normal"},
                               {BlendMode::Multiply, "multiply"},
                               {BlendMode::Screen, "screen"},
                               {BlendMode::Overlay, "overlay"},
                               {BlendMode::Darken, "darken"},
                               {BlendMode::Lighten, "lighten"},
                               {BlendMode::ColorDodge, "color-dodge"},
                               {BlendMode::ColorBurn, "color-burn"},
                               {BlendMode::HardLight, "hard-light"},
                               {BlendMode::SoftLight, "soft-light"},
                               {BlendMode::Difference, "difference"},
                               {BlendMode::Exclusion, "exclusion"},
                               {BlendMode::LinearDodge, "linear-dodge"},
                               {BlendMode::Dissolve, "dissolve"},
                               {BlendMode::LinearBurn, "linear-burn"},
                               {BlendMode::DarkerColor, "darker-color"},
                               {BlendMode::LighterColor, "lighter-color"},
                               {BlendMode::VividLight, "vivid-light"},
                               {BlendMode::LinearLight, "linear-light"},
                               {BlendMode::PinLight, "pin-light"},
                               {BlendMode::HardMix, "hard-mix"},
                               {BlendMode::Subtract, "subtract"},
                               {BlendMode::Divide, "divide"},
                               {BlendMode::Hue, "hue"},
                               {BlendMode::Saturation, "saturation"},
                               {BlendMode::Color, "color"},
                               {BlendMode::Luminosity, "luminosity"}};

}

bool parse_blend_mode(const std::string &name, BlendMode &mode) {
  for (const auto &m : kModes) {
    if (name == m.name) {
      mode = m.mode;
      return true;
    }
  }
  return false;
}

const char *blend_mode_name(BlendMode mode) {
  for (const auto &m : kModes) {
    if (m.mode == mode) {
      return m.name;
    }
  }
  return "normal";
}

const std::vector<std::string> &blend_mode_names() {
  static const std::vector<std::string> names = [] {
    std::vector<std::string> out;
    for (const auto &m : kModes) {
      out.emplace_back(m.name);
    }
    return out;
  }();
  return names;
}

}
