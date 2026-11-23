#pragma once

#include <array>
#include <cmath>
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
  LinearDodge
};

bool parse_blend_mode(const std::string &name, BlendMode &mode);
const char *blend_mode_name(BlendMode mode);
const std::vector<std::string> &blend_mode_names();

constexpr std::array<float, 256> make_unorm8_table() {
  std::array<float, 256> t{};
  for (int i = 0; i < 256; ++i) {
    t[static_cast<std::size_t>(i)] = static_cast<float>(i) / 255.0f;
  }
  return t;
}

inline constexpr std::array<float, 256> kUnorm8 = make_unorm8_table();

inline float unorm8(std::uint8_t v) { return kUnorm8[v]; }

inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

inline std::uint8_t quantize8(float v) {
  float c = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
  return static_cast<std::uint8_t>(std::floor(c * 255.0f + 0.5f));
}

inline float blend_screen(float cb, float cs) { return cb + cs - cb * cs; }

inline float blend_hard_light(float cb, float cs) {
  return cs <= 0.5f ? cb * (2.0f * cs) : blend_screen(cb, 2.0f * cs - 1.0f);
}

template <BlendMode M> inline float blend_channel_t(float cb, float cs) {
  if constexpr (M == BlendMode::Normal) {
    (void)cb;
    return cs;
  } else if constexpr (M == BlendMode::Multiply) {
    return cb * cs;
  } else if constexpr (M == BlendMode::Screen) {
    return blend_screen(cb, cs);
  } else if constexpr (M == BlendMode::Overlay) {
    return blend_hard_light(cs, cb);
  } else if constexpr (M == BlendMode::Darken) {
    return cb < cs ? cb : cs;
  } else if constexpr (M == BlendMode::Lighten) {
    return cb > cs ? cb : cs;
  } else if constexpr (M == BlendMode::ColorDodge) {
    if (cb == 0.0f) {
      return 0.0f;
    }
    if (cs == 1.0f) {
      return 1.0f;
    }
    float v = cb / (1.0f - cs);
    return v < 1.0f ? v : 1.0f;
  } else if constexpr (M == BlendMode::ColorBurn) {
    if (cb == 1.0f) {
      return 1.0f;
    }
    if (cs == 0.0f) {
      return 0.0f;
    }
    float v = (1.0f - cb) / cs;
    return 1.0f - (v < 1.0f ? v : 1.0f);
  } else if constexpr (M == BlendMode::HardLight) {
    return blend_hard_light(cb, cs);
  } else if constexpr (M == BlendMode::SoftLight) {
    if (cs <= 0.5f) {
      return cb - (1.0f - 2.0f * cs) * cb * (1.0f - cb);
    }
    float d = cb <= 0.25f ? ((16.0f * cb - 12.0f) * cb + 4.0f) * cb : std::sqrt(cb);
    return cb + (2.0f * cs - 1.0f) * (d - cb);
  } else if constexpr (M == BlendMode::Difference) {
    return std::fabs(cb - cs);
  } else if constexpr (M == BlendMode::Exclusion) {
    return cb + cs - 2.0f * cb * cs;
  } else {
    float v = cb + cs;
    return v < 1.0f ? v : 1.0f;
  }
}

float blend_channel(BlendMode mode, float cb, float cs);

template <BlendMode M> inline float composite_channel_t(float cb, float cs, float ab, float as, float ao) {
  float cs_mixed = (1.0f - ab) * cs + ab * blend_channel_t<M>(cb, cs);
  return ao > 0.0f ? (as * cs_mixed + ab * cb * (1.0f - as)) / ao : 0.0f;
}

template <BlendMode M> inline void composite_pixel_t(float *dst_rgb, float &dst_a, const float *src_rgb, float src_a) {
  float ab = dst_a;
  float as = src_a;
  float ao = as + ab * (1.0f - as);
  for (int c = 0; c < 3; ++c) {
    dst_rgb[c] = composite_channel_t<M>(dst_rgb[c], src_rgb[c], ab, as, ao);
  }
  dst_a = ao;
}

void composite_pixel(BlendMode mode, float *dst_rgb, float &dst_a, const float *src_rgb, float src_a);

}
