#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <type_traits>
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

inline constexpr float kBlendEdge = 1e-4f;
inline constexpr float kLumTie = 1e-5f;

constexpr bool blend_separable(BlendMode m) {
  return m != BlendMode::DarkerColor && m != BlendMode::LighterColor && m != BlendMode::Hue &&
         m != BlendMode::Saturation && m != BlendMode::Color && m != BlendMode::Luminosity;
}

constexpr bool fill_special(BlendMode m) {
  return m == BlendMode::ColorBurn || m == BlendMode::LinearBurn || m == BlendMode::ColorDodge ||
         m == BlendMode::LinearDodge || m == BlendMode::VividLight || m == BlendMode::LinearLight ||
         m == BlendMode::HardMix || m == BlendMode::Difference;
}

constexpr float fill_neutral(BlendMode m) {
  if (m == BlendMode::ColorBurn || m == BlendMode::LinearBurn) {
    return 1.0f;
  }
  if (m == BlendMode::VividLight || m == BlendMode::LinearLight) {
    return 0.5f;
  }
  return 0.0f;
}

inline std::uint32_t coord_hash(int x, int y) {
  std::uint32_t h = (static_cast<std::uint32_t>(x) * 0x8da6b343u) ^ (static_cast<std::uint32_t>(y) * 0xd8163841u);
  h ^= h >> 13;
  h *= 0x5bd1e995u;
  h ^= h >> 15;
  return h;
}

inline float dissolve_noise(int x, int y) {
  return (static_cast<float>(coord_hash(x, y) & 0xffffu) + 0.5f) / 65536.0f;
}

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

inline float blend_color_dodge(float cb, float cs) {
  if (cb <= kBlendEdge) {
    return 0.0f;
  }
  if (cs >= 1.0f) {
    return 1.0f;
  }
  float v = cb / (1.0f - cs);
  return v < 1.0f ? v : 1.0f;
}

inline float blend_color_burn(float cb, float cs) {
  if (cb >= 1.0f - kBlendEdge) {
    return 1.0f;
  }
  if (cs <= 0.0f) {
    return 0.0f;
  }
  float v = (1.0f - cb) / cs;
  return 1.0f - (v < 1.0f ? v : 1.0f);
}

inline float blend_vivid_light(float cb, float cs) {
  if (cs <= 0.5f) {
    if (cs <= 0.0f) {
      return 0.0f;
    }
    float v = (1.0f - cb) / (2.0f * cs);
    return 1.0f - (v < 1.0f ? v : 1.0f);
  }
  if (cs >= 1.0f) {
    return 1.0f;
  }
  float v = cb / (2.0f * (1.0f - cs));
  return v < 1.0f ? v : 1.0f;
}

inline float blend_hard_mix(float cb, float cs) {
  if (cb <= kBlendEdge) {
    return 0.0f;
  }
  if (cb >= 1.0f - kBlendEdge) {
    return 1.0f;
  }
  return cb + cs >= 1.0f - 1e-5f ? 1.0f : 0.0f;
}

template <BlendMode M> inline float blend_channel_t(float cb, float cs) {
  if constexpr (M == BlendMode::Multiply) {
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
    return blend_color_dodge(cb, cs);
  } else if constexpr (M == BlendMode::ColorBurn) {
    return blend_color_burn(cb, cs);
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
  } else if constexpr (M == BlendMode::LinearDodge) {
    float v = cb + cs;
    return v < 1.0f ? v : 1.0f;
  } else if constexpr (M == BlendMode::LinearBurn) {
    float v = cb + cs - 1.0f;
    return v > 0.0f ? v : 0.0f;
  } else if constexpr (M == BlendMode::VividLight) {
    return blend_vivid_light(cb, cs);
  } else if constexpr (M == BlendMode::LinearLight) {
    return clamp01(cb + 2.0f * cs - 1.0f);
  } else if constexpr (M == BlendMode::PinLight) {
    if (cs <= 0.5f) {
      float d = 2.0f * cs;
      return cb < d ? cb : d;
    }
    float l = 2.0f * cs - 1.0f;
    return cb > l ? cb : l;
  } else if constexpr (M == BlendMode::HardMix) {
    return blend_hard_mix(cb, cs);
  } else if constexpr (M == BlendMode::Subtract) {
    float v = cb - cs;
    return v > 0.0f ? v : 0.0f;
  } else if constexpr (M == BlendMode::Divide) {
    if (cs <= 0.0f) {
      return cb <= 0.0f ? 0.0f : 1.0f;
    }
    float v = cb / cs;
    return v < 1.0f ? v : 1.0f;
  } else {
    (void)cb;
    return cs;
  }
}

inline float blend_lum(const float *c) { return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2]; }

inline float blend_sat(const float *c) {
  float hi = std::fmax(c[0], std::fmax(c[1], c[2]));
  float lo = std::fmin(c[0], std::fmin(c[1], c[2]));
  return hi - lo;
}

inline void blend_clip_color(float *c) {
  float l = blend_lum(c);
  float n = std::fmin(c[0], std::fmin(c[1], c[2]));
  float x = std::fmax(c[0], std::fmax(c[1], c[2]));
  if (n < 0.0f) {
    float d = l - n;
    for (int i = 0; i < 3; ++i) {
      c[i] = l > 0.0f && d > 0.0f ? l + (c[i] - l) * l / d : l;
    }
  }
  if (x > 1.0f) {
    float d = x - l;
    for (int i = 0; i < 3; ++i) {
      c[i] = l < 1.0f && d > 0.0f ? l + (c[i] - l) * (1.0f - l) / d : l;
    }
  }
}

inline void blend_set_lum(const float *c, float l, float *out) {
  float d = l - blend_lum(c);
  for (int i = 0; i < 3; ++i) {
    out[i] = c[i] + d;
  }
  blend_clip_color(out);
}

inline void blend_set_sat(const float *c, float s, float *out) {
  float hi = std::fmax(c[0], std::fmax(c[1], c[2]));
  float lo = std::fmin(c[0], std::fmin(c[1], c[2]));
  for (int i = 0; i < 3; ++i) {
    out[i] = hi > lo ? (c[i] - lo) * s / (hi - lo) : 0.0f;
  }
}

template <BlendMode M> inline void blend_pixel_t(const float *cb, const float *cs, float *out) {
  if constexpr (M == BlendMode::DarkerColor || M == BlendMode::LighterColor) {
    float d = 0.3f * (cs[0] - cb[0]) + 0.59f * (cs[1] - cb[1]) + 0.11f * (cs[2] - cb[2]);
    bool take = M == BlendMode::DarkerColor ? d < -kLumTie : d > kLumTie;
    for (int i = 0; i < 3; ++i) {
      out[i] = take ? cs[i] : cb[i];
    }
  } else if constexpr (M == BlendMode::Hue) {
    float t[3];
    blend_set_sat(cs, blend_sat(cb), t);
    blend_set_lum(t, blend_lum(cb), out);
  } else if constexpr (M == BlendMode::Saturation) {
    float t[3];
    blend_set_sat(cb, blend_sat(cs), t);
    blend_set_lum(t, blend_lum(cb), out);
  } else if constexpr (M == BlendMode::Color) {
    blend_set_lum(cs, blend_lum(cb), out);
  } else if constexpr (M == BlendMode::Luminosity) {
    blend_set_lum(cb, blend_lum(cs), out);
  } else {
    for (int i = 0; i < 3; ++i) {
      out[i] = blend_channel_t<M>(cb[i], cs[i]);
    }
  }
}

template <BlendMode M> inline float blend_fill_channel_t(float cb, float cs, float fill) {
  if constexpr (M == BlendMode::HardMix) {
    return clamp01((cb - fill * (1.0f - cs)) / (1.0f - fill));
  } else {
    constexpr float n = fill_neutral(M);
    return blend_channel_t<M>(cb, n + (cs - n) * fill);
  }
}

float blend_channel(BlendMode mode, float cb, float cs);
void blend_pixel(BlendMode mode, const float *cb, const float *cs, float *out);

template <BlendMode M> inline float composite_channel_t(float cb, float cs, float ab, float as, float ao) {
  float cs_mixed = (1.0f - ab) * cs + ab * blend_channel_t<M>(cb, cs);
  return ao > 0.0f ? (as * cs_mixed + ab * cb * (1.0f - as)) / ao : 0.0f;
}

template <BlendMode M>
inline void composite_fill_pixel_t(float *dst_rgb, float &dst_a, const float *src_rgb, float over, float fill) {
  float ab = dst_a;
  float alone = over * fill;
  float ao = ab + (1.0f - ab) * alone;
  for (int c = 0; c < 3; ++c) {
    float cb = dst_rgb[c];
    float b = blend_fill_channel_t<M>(cb, src_rgb[c], fill);
    dst_rgb[c] =
        ao > 0.0f ? (ab * (1.0f - over) * cb + ab * over * b + (1.0f - ab) * alone * src_rgb[c]) / ao : 0.0f;
  }
  dst_a = ao;
}

template <BlendMode M>
inline void composite_pixel_t(float *dst_rgb, float &dst_a, const float *src_rgb, float src_a, float fill = 1.0f,
                              int x = 0, int y = 0) {
  if constexpr (M == BlendMode::Dissolve) {
    if (dissolve_noise(x, y) < src_a * fill) {
      composite_pixel_t<BlendMode::Normal>(dst_rgb, dst_a, src_rgb, 1.0f);
    }
  } else {
    (void)x;
    (void)y;
    if constexpr (fill_special(M)) {
      if (fill < 1.0f) {
        composite_fill_pixel_t<M>(dst_rgb, dst_a, src_rgb, src_a, fill);
        return;
      }
    }
    float ab = dst_a;
    float as = src_a * fill;
    float ao = as + ab * (1.0f - as);
    if constexpr (blend_separable(M)) {
      for (int c = 0; c < 3; ++c) {
        dst_rgb[c] = composite_channel_t<M>(dst_rgb[c], src_rgb[c], ab, as, ao);
      }
    } else {
      float b[3];
      blend_pixel_t<M>(dst_rgb, src_rgb, b);
      for (int c = 0; c < 3; ++c) {
        float cs_mixed = (1.0f - ab) * src_rgb[c] + ab * b[c];
        dst_rgb[c] = ao > 0.0f ? (as * cs_mixed + ab * dst_rgb[c] * (1.0f - as)) / ao : 0.0f;
      }
    }
    dst_a = ao;
  }
}

void composite_pixel(BlendMode mode, float *dst_rgb, float &dst_a, const float *src_rgb, float src_a,
                     float fill = 1.0f, int x = 0, int y = 0);

template <BlendMode M> using BlendTag = std::integral_constant<BlendMode, M>;

template <typename F> decltype(auto) dispatch_blend(BlendMode mode, F &&f) {
  switch (mode) {
  case BlendMode::Multiply:
    return f(BlendTag<BlendMode::Multiply>{});
  case BlendMode::Screen:
    return f(BlendTag<BlendMode::Screen>{});
  case BlendMode::Overlay:
    return f(BlendTag<BlendMode::Overlay>{});
  case BlendMode::Darken:
    return f(BlendTag<BlendMode::Darken>{});
  case BlendMode::Lighten:
    return f(BlendTag<BlendMode::Lighten>{});
  case BlendMode::ColorDodge:
    return f(BlendTag<BlendMode::ColorDodge>{});
  case BlendMode::ColorBurn:
    return f(BlendTag<BlendMode::ColorBurn>{});
  case BlendMode::HardLight:
    return f(BlendTag<BlendMode::HardLight>{});
  case BlendMode::SoftLight:
    return f(BlendTag<BlendMode::SoftLight>{});
  case BlendMode::Difference:
    return f(BlendTag<BlendMode::Difference>{});
  case BlendMode::Exclusion:
    return f(BlendTag<BlendMode::Exclusion>{});
  case BlendMode::LinearDodge:
    return f(BlendTag<BlendMode::LinearDodge>{});
  case BlendMode::Dissolve:
    return f(BlendTag<BlendMode::Dissolve>{});
  case BlendMode::LinearBurn:
    return f(BlendTag<BlendMode::LinearBurn>{});
  case BlendMode::DarkerColor:
    return f(BlendTag<BlendMode::DarkerColor>{});
  case BlendMode::LighterColor:
    return f(BlendTag<BlendMode::LighterColor>{});
  case BlendMode::VividLight:
    return f(BlendTag<BlendMode::VividLight>{});
  case BlendMode::LinearLight:
    return f(BlendTag<BlendMode::LinearLight>{});
  case BlendMode::PinLight:
    return f(BlendTag<BlendMode::PinLight>{});
  case BlendMode::HardMix:
    return f(BlendTag<BlendMode::HardMix>{});
  case BlendMode::Subtract:
    return f(BlendTag<BlendMode::Subtract>{});
  case BlendMode::Divide:
    return f(BlendTag<BlendMode::Divide>{});
  case BlendMode::Hue:
    return f(BlendTag<BlendMode::Hue>{});
  case BlendMode::Saturation:
    return f(BlendTag<BlendMode::Saturation>{});
  case BlendMode::Color:
    return f(BlendTag<BlendMode::Color>{});
  case BlendMode::Luminosity:
    return f(BlendTag<BlendMode::Luminosity>{});
  case BlendMode::Normal:
    break;
  }
  return f(BlendTag<BlendMode::Normal>{});
}

}
