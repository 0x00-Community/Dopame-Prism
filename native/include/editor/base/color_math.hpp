#pragma once

#include <algorithm>
#include <cmath>

namespace editor {

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr float kPiF = 3.14159265358979323846f;

inline float luma601(float r, float g, float b) { return 0.299f * r + 0.587f * g + 0.114f * b; }

inline double luma601_double(double r, double g, double b) { return 0.299 * r + 0.587 * g + 0.114 * b; }

inline int luma601_milli(int r, int g, int b) { return 299 * r + 587 * g + 114 * b; }

inline float srgb_to_linear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

inline float linear_to_srgb(float c) {
  return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

inline float linear_to_srgb_clamped(float c) { return linear_to_srgb(std::clamp(c, 0.0f, 1.0f)); }

}
