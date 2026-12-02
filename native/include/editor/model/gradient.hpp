#pragma once

#include "editor/base/geometry.hpp"

#include <cstdint>
#include <string>

namespace editor {

enum class GradientInterpolation : std::uint8_t { Classic, Linear, Perceptual };

bool parse_gradient_interpolation(const std::string &name, GradientInterpolation &method);
const char *gradient_interpolation_name(GradientInterpolation method);

struct GradientColorStop {
  float at = 0.0f;
  float mid = 0.5f;
  Rgba8 color{{0, 0, 0, 255}};
};

struct GradientAlphaStop {
  float at = 0.0f;
  float mid = 0.5f;
  float opacity = 1.0f;
};

}
