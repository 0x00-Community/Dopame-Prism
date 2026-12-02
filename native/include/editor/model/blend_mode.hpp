#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace editor {

enum class BlendMode : std::uint8_t {
  Normal,
  Multiply,
  Screen,
  Overlay,
  Darken,
  Lighten,
  ColorDodge,
  ColorBurn,
  HardLight,
  SoftLight,
  Difference,
  Exclusion,
  LinearDodge,
  Dissolve,
  LinearBurn,
  DarkerColor,
  LighterColor,
  VividLight,
  LinearLight,
  PinLight,
  HardMix,
  Subtract,
  Divide,
  Hue,
  Saturation,
  Color,
  Luminosity
};

bool parse_blend_mode(const std::string &name, BlendMode &mode);
const char *blend_mode_name(BlendMode mode);
const std::vector<std::string> &blend_mode_names();

}
