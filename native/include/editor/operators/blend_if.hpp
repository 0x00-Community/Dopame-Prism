#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace editor {

struct BlendRange {
  std::uint8_t black_lo = 0;
  std::uint8_t black_hi = 0;
  std::uint8_t white_lo = 255;
  std::uint8_t white_hi = 255;
};

inline bool operator==(const BlendRange &a, const BlendRange &b) {
  return a.black_lo == b.black_lo && a.black_hi == b.black_hi && a.white_lo == b.white_lo && a.white_hi == b.white_hi;
}
inline bool operator!=(const BlendRange &a, const BlendRange &b) { return !(a == b); }

enum BlendIfChannel : int { kBlendIfGray = 0, kBlendIfRed = 1, kBlendIfGreen = 2, kBlendIfBlue = 3 };

struct BlendIf {
  std::array<std::array<BlendRange, 2>, 4> ranges{};

  bool is_default() const {
    for (const auto &pair : ranges) {
      for (const BlendRange &r : pair) {
        if (r != BlendRange{}) {
          return false;
        }
      }
    }
    return true;
  }
};

inline bool operator==(const BlendIf &a, const BlendIf &b) { return a.ranges == b.ranges; }
inline bool operator!=(const BlendIf &a, const BlendIf &b) { return !(a == b); }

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
