#pragma once

namespace editor {

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr float kPiF = 3.14159265358979323846f;

inline float luma601(float r, float g, float b) { return 0.299f * r + 0.587f * g + 0.114f * b; }

inline double luma601_double(double r, double g, double b) { return 0.299 * r + 0.587 * g + 0.114 * b; }

inline int luma601_milli(int r, int g, int b) { return 299 * r + 587 * g + 114 * b; }

}
