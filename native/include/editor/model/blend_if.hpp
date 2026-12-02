#pragma once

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

}
