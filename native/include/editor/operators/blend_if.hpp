#pragma once

#include "editor/model/blend_if.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace editor {

inline int blend_if_level(float v) {
  return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

inline int blend_if_gray(int r, int g, int b) { return (30 * r + 59 * g + 11 * b + 49) / 100; }

inline float blend_range_weight(const BlendRange &r, int v) {
  if (v < r.black_lo || v > r.white_hi) {
    return 0.0f;
  }
  float k = 1.0f;
  if (v < r.black_hi) {
    k = static_cast<float>(v - r.black_lo + 1) / static_cast<float>(r.black_hi - r.black_lo + 1);
  }
  if (v > r.white_lo) {
    k *= static_cast<float>(r.white_hi - v + 1) / static_cast<float>(r.white_hi - r.white_lo + 1);
  }
  return k;
}

inline float blend_if_side(const BlendIf &bi, int side, int r, int g, int b) {
  float k = blend_range_weight(bi.ranges[kBlendIfGray][side], blend_if_gray(r, g, b));
  k *= blend_range_weight(bi.ranges[kBlendIfRed][side], r);
  k *= blend_range_weight(bi.ranges[kBlendIfGreen][side], g);
  k *= blend_range_weight(bi.ranges[kBlendIfBlue][side], b);
  return k;
}

inline float blend_if_weight(const BlendIf &bi, const float *own, float own_alpha, const float *under,
                             float under_alpha) {
  float k = 1.0f;
  if (own_alpha > 0.0f) {
    k = blend_if_side(bi, 0, blend_if_level(own[0]), blend_if_level(own[1]), blend_if_level(own[2]));
  }
  if (under_alpha > 0.0f) {
    k *= blend_if_side(bi, 1, blend_if_level(under[0]), blend_if_level(under[1]), blend_if_level(under[2]));
  }
  return k;
}

}
