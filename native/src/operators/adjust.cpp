#include "editor/adjust.hpp"

#include "editor/blend.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <vector>

#if defined(__clang__)
#define EDITOR_VECTORIZE_LOOP _Pragma("clang loop vectorize(enable) interleave(enable)")
#else
#define EDITOR_VECTORIZE_LOOP
#endif

namespace editor {

namespace {

constexpr std::size_t kLutRow = 256;
constexpr std::size_t kLutPlane = kLutRow * 256;

struct Consts {
  float ib = 0.0f;
  float iw = 1.0f;
  float ob = 0.0f;
  float ow = 1.0f;
  float inv_gamma = 1.0f;
  float hue = 0.0f;
  float sat = 0.0f;
  float light = 0.0f;
  int threshold = 128000;
  float brightness = 0.0f;
  float contrast = 1.0f;
  int levels_minus_one = 254;
  const std::uint8_t *lut = nullptr;
  float exposure_scale = 1.0f;
  float offset = 0.0f;
  float exposure_inv_gamma = 1.0f;
  float vibrance = 0.0f;
  float bw[6] = {};
  float gradient_from[3] = {};
  float gradient_to[3] = {};
  bool preserve = true;
  std::array<std::array<float, 256>, 3> balance{};
  float photo[3] = {};
  float density = 0.0f;
  float mixer[12] = {};
  bool monochrome = false;
  std::array<float, 36> selective{};
  bool relative = true;
  float replace[3] = {};
  float fuzziness = 40.0f;
};

Consts consts_of(const AdjustParams &p) {
  Consts c;
  c.ib = unorm8(static_cast<std::uint8_t>(p.in_black));
  c.iw = unorm8(static_cast<std::uint8_t>(p.in_white));
  c.ob = unorm8(static_cast<std::uint8_t>(p.out_black));
  c.ow = unorm8(static_cast<std::uint8_t>(p.out_white));
  c.inv_gamma = 1.0f / p.gamma;
  c.hue = static_cast<float>(p.hue);
  c.sat = static_cast<float>(p.saturation) / 100.0f;
  c.light = static_cast<float>(p.lightness) / 100.0f;
  c.threshold = 1000 * p.level;
  c.brightness = static_cast<float>(p.brightness) / 255.0f;
  float ct = static_cast<float>(p.contrast);
  c.contrast = p.contrast >= 0 ? 1.0f / (1.0f - ct / 101.0f) : 1.0f + ct / 100.0f;
  c.levels_minus_one = p.posterize - 1;
  c.lut = p.lut.data();
  c.exposure_scale = std::exp2(p.exposure);
  c.offset = p.offset;
  c.exposure_inv_gamma = 1.0f / p.exposure_gamma;
  c.vibrance = static_cast<float>(p.vibrance) / 100.0f;
  for (int i = 0; i < 6; ++i) {
    c.bw[i] = static_cast<float>(p.bw[static_cast<std::size_t>(i)]) / 100.0f;
  }
  for (int i = 0; i < 3; ++i) {
    c.gradient_from[i] = unorm8(static_cast<std::uint8_t>(p.gradient_from[static_cast<std::size_t>(i)]));
    c.gradient_to[i] = unorm8(static_cast<std::uint8_t>(p.gradient_to[static_cast<std::size_t>(i)]));
  }
  c.preserve = p.preserve_luminosity;
  for (int i = 0; i < 3; ++i) {
    c.photo[i] = unorm8(static_cast<std::uint8_t>(p.photo[static_cast<std::size_t>(i)]));
  }
  c.density = static_cast<float>(p.density) / 100.0f;
  for (int i = 0; i < 12; ++i) {
    c.mixer[i] = static_cast<float>(p.mixer[static_cast<std::size_t>(i)]) / 100.0f;
  }
  c.monochrome = p.monochrome;
  for (std::size_t i = 0; i < 36; ++i) {
    c.selective[i] = static_cast<float>(p.selective[i]) / 100.0f;
  }
  c.relative = p.relative;
  for (std::size_t i = 0; i < 3; ++i) {
    c.replace[i] = static_cast<float>(p.replace[i]);
  }
  c.fuzziness = static_cast<float>(p.fuzziness);
  if (p.kind == AdjustKind::ColorBalance) {
    for (int l8 = 0; l8 < 256; ++l8) {
      float shift[3];
      color_balance_shift(p, l8, shift);
      for (std::size_t ch = 0; ch < 3; ++ch) {
        c.balance[ch][static_cast<std::size_t>(l8)] = shift[ch];
      }
    }
  }
  return c;
}

inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

inline float fmin2(float a, float b) { return b < a ? b : a; }

inline float fmax2(float a, float b) { return a < b ? b : a; }

inline float store_value(float c, float t, float k) { return c + (t - c) * k; }

inline float levels_channel(const Consts &k, float c) {
  float t = clamp01((c - k.ib) / (k.iw - k.ib));
  t = t > 0.0f ? std::pow(t, k.inv_gamma) : 0.0f;
  return k.ob + (k.ow - k.ob) * t;
}

inline float desaturate_l(float r, float g, float b) {
  float mx = fmax2(fmax2(r, g), b);
  float mn = fmin2(fmin2(r, g), b);
  return (mx + mn) / 2.0f;
}

inline float hsl_channel(float n, float q, float l, float a) {
  float k = n + q;
  k = k >= 12.0f ? k - 12.0f : k;
  float f = fmax2(fmin2(fmin2(k - 3.0f, 9.0f - k), 1.0f), -1.0f);
  return l - a * f;
}

inline float lighten(float c, float lightness) {
  return lightness >= 0.0f ? c * (1.0f - lightness) + lightness : c * (1.0f + lightness);
}

[[gnu::always_inline]] inline void hue_saturation(const Consts &k, float r, float g, float b, float &out_r,
                                                  float &out_g, float &out_b) {
  float mx = fmax2(fmax2(r, g), b);
  float mn = fmin2(fmin2(r, g), b);
  float l = (mx + mn) / 2.0f;
  float d = mx - mn;
  bool grey = d == 0.0f;
  float safe_d = grey ? 1.0f : d;
  bool rmax = mx == r;
  bool gmax = mx == g;
  float num = rmax ? g - b : (gmax ? b - r : r - g);
  float off = rmax ? 0.0f : (gmax ? 2.0f : 4.0f);
  float h = 60.0f * (num / safe_d + off);
  h = h < 0.0f ? h + 360.0f : h;
  h = grey ? 0.0f : h;
  float denom = 1.0f - std::fabs(2.0f * l - 1.0f);
  float s = grey ? 0.0f : d / (grey ? 1.0f : denom);
  float h2 = h + k.hue;
  h2 = h2 < 0.0f ? h2 + 360.0f : h2;
  h2 = h2 >= 360.0f ? h2 - 360.0f : h2;
  float s2 = clamp01(s * (1.0f + k.sat));
  float a = s2 * fmin2(l, 1.0f - l);
  float q = h2 / 30.0f;
  out_r = lighten(hsl_channel(0.0f, q, l, a), k.light);
  out_g = lighten(hsl_channel(8.0f, q, l, a), k.light);
  out_b = lighten(hsl_channel(4.0f, q, l, a), k.light);
}

// HSL of straight 8-bit-derived colour, as in hue_saturation (h in degrees).
[[gnu::always_inline]] inline void hsl_of(float r, float g, float b, float &h, float &s, float &l) {
  float mx = fmax2(fmax2(r, g), b);
  float mn = fmin2(fmin2(r, g), b);
  l = (mx + mn) / 2.0f;
  float d = mx - mn;
  bool grey = d == 0.0f;
  float safe_d = grey ? 1.0f : d;
  bool rmax = mx == r;
  bool gmax = mx == g;
  float num = rmax ? g - b : (gmax ? b - r : r - g);
  float off = rmax ? 0.0f : (gmax ? 2.0f : 4.0f);
  h = 60.0f * (num / safe_d + off);
  h = h < 0.0f ? h + 360.0f : h;
  h = grey ? 0.0f : h;
  float denom = 1.0f - std::fabs(2.0f * l - 1.0f);
  s = grey ? 0.0f : d / (grey ? 1.0f : denom);
}

[[gnu::always_inline]] inline void rgb_of(float h, float s, float l, float &r, float &g, float &b) {
  float a = s * fmin2(l, 1.0f - l);
  float q = h / 30.0f;
  r = hsl_channel(0.0f, q, l, a);
  g = hsl_channel(8.0f, q, l, a);
  b = hsl_channel(4.0f, q, l, a);
}

inline float srgb_to_linear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

inline float linear_to_srgb(float c) {
  return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

// Exposure: in linear light, scale by 2^exposure, add the offset, then the gamma.
inline float exposure(const Consts &k, float c) {
  float v = srgb_to_linear(c) * k.exposure_scale + k.offset;
  v = v <= 0.0f ? 0.0f : std::pow(v, k.exposure_inv_gamma);
  return linear_to_srgb(clamp01(v));
}

// Vibrance: saturation first (as Hue/Saturation), then vibrance, which moves dull
// colours most (s * (1 + v * (1 - s))) and leaves greys alone.
inline void vibrance(const Consts &k, float r, float g, float b, float &out_r, float &out_g, float &out_b) {
  float h;
  float s;
  float l;
  hsl_of(r, g, b, h, s, l);
  float s1 = clamp01(s * (1.0f + k.sat));
  float s2 = clamp01(s1 * (1.0f + k.vibrance * (1.0f - s1)));
  rgb_of(h, s2, l, out_r, out_g, out_b);
}

// Black & White: grey = min + (mid - min) * weight of the secondary hue (the max and
// mid channels: yellow, cyan or magenta) + (max - mid) * weight of the primary (the
// max channel). Ties pick red over green over blue.
inline float black_white(const Consts &k, float r, float g, float b) {
  int top;
  int second;
  if (r >= g && r >= b) {
    top = 0;
    second = g >= b ? 1 : 2;
  } else if (g >= b) {
    top = 1;
    second = r >= b ? 0 : 2;
  } else {
    top = 2;
    second = r >= g ? 0 : 1;
  }
  const float c[3] = {r, g, b};
  const float mx = c[top];
  const float mid = c[second];
  const float mn = c[3 - top - second];
  static constexpr int kPrimary[3] = {0, 2, 4};                                 // reds, greens, blues
  static constexpr int kSecondary[3][3] = {{-1, 1, 5}, {1, -1, 3}, {5, 3, -1}}; // yellows, cyans, magentas
  const float wp = k.bw[kPrimary[top]];
  const float ws = k.bw[kSecondary[top][second]];
  return clamp01(mn + (mid - mn) * ws + (mx - mid) * wp);
}

inline void color_balance(const Consts &k, const std::uint8_t *q, float r, float g, float b, float &out_r, float &out_g,
                          float &out_b) {
  const int mx = std::max({q[0], q[1], q[2]});
  const int mn = std::min({q[0], q[1], q[2]});
  const std::size_t l8 = static_cast<std::size_t>((mx + mn + 1) / 2);
  float nr = clamp01(r + k.balance[0][l8]);
  float ng = clamp01(g + k.balance[1][l8]);
  float nb = clamp01(b + k.balance[2][l8]);
  if (k.preserve) {
    float h;
    float s;
    float l;
    hsl_of(nr, ng, nb, h, s, l);
    rgb_of(h, s, (static_cast<float>(mx) + static_cast<float>(mn)) / 510.0f, nr, ng, nb);
  }
  out_r = nr;
  out_g = ng;
  out_b = nb;
}

inline float brightness_contrast(const Consts &k, float c) {
  float t = (c - 0.5f) * k.contrast + 0.5f + k.brightness;
  return clamp01(t);
}

inline float posterize(const Consts &k, std::uint8_t v) {
  int l1 = k.levels_minus_one;
  int t = (2 * v * l1 + 255) / 510;
  int q = (2 * t * 255 + l1) / (2 * l1);
  return unorm8(static_cast<std::uint8_t>(q));
}

float channel_target(AdjustKind kind, const Consts &k, std::uint8_t v) {
  float c = unorm8(v);
  switch (kind) {
  case AdjustKind::Invert:
    return 1.0f - c;
  case AdjustKind::Levels:
    return levels_channel(k, c);
  case AdjustKind::Curves:
    return unorm8(k.lut[v]);
  case AdjustKind::BrightnessContrast:
    return brightness_contrast(k, c);
  case AdjustKind::Posterize:
    return posterize(k, v);
  case AdjustKind::Exposure:
    return exposure(k, c);
  default:
    return c;
  }
}

// The cross-channel kinds computed per pixel (besides Desaturate and Hue/Saturation).
[[gnu::always_inline]] inline void pixel_target(AdjustKind kind, const Consts &k, const std::uint8_t *q, float r,
                                                float g, float b, float &tr, float &tg, float &tb) {
  switch (kind) {
  case AdjustKind::Vibrance:
    vibrance(k, r, g, b, tr, tg, tb);
    break;
  case AdjustKind::ColorBalance:
    color_balance(k, q, r, g, b, tr, tg, tb);
    break;
  case AdjustKind::BlackWhite: {
    const float v = black_white(k, r, g, b);
    tr = v;
    tg = v;
    tb = v;
    break;
  }
  case AdjustKind::PhotoFilter: {
    // A coloured filter: the colour multiplied by the filter, mixed in by Density;
    // Preserve Luminosity restores the HSL lightness (as Color Balance does).
    float nr = r + (r * k.photo[0] - r) * k.density;
    float ng = g + (g * k.photo[1] - g) * k.density;
    float nb = b + (b * k.photo[2] - b) * k.density;
    if (k.preserve) {
      const int mx = std::max({q[0], q[1], q[2]});
      const int mn = std::min({q[0], q[1], q[2]});
      float h;
      float s;
      float l;
      hsl_of(nr, ng, nb, h, s, l);
      rgb_of(h, s, (static_cast<float>(mx) + static_cast<float>(mn)) / 510.0f, nr, ng, nb);
    }
    tr = nr;
    tg = ng;
    tb = nb;
    break;
  }
  case AdjustKind::SelectiveColor:
    tr = r;
    tg = g;
    tb = b;
    selective_color(k.selective, k.relative, tr, tg, tb);
    break;
  case AdjustKind::ReplaceColor: {
    // Color Range's weight for one sampled colour, on the 8-bit pixel q.
    const float dr = static_cast<float>(q[0]) - k.replace[0];
    const float dg = static_cast<float>(q[1]) - k.replace[1];
    const float db = static_cast<float>(q[2]) - k.replace[2];
    const float d = std::sqrt(dr * dr + dg * dg + db * db);
    const float w = k.fuzziness <= 0.0f ? (d == 0.0f ? 1.0f : 0.0f)
                                        : std::clamp((k.fuzziness - d) / (k.fuzziness / 2.0f), 0.0f, 1.0f);
    float t[3];
    hue_saturation(k, r, g, b, t[0], t[1], t[2]);
    tr = r + (t[0] - r) * w;
    tg = g + (t[1] - g) * w;
    tb = b + (t[2] - b) * w;
    break;
  }
  case AdjustKind::ChannelMixer: {
    float o[3];
    for (int c = 0; c < 3; ++c) {
      const float *m = k.mixer + (k.monochrome ? 0 : c * 4);
      o[c] = clamp01(r * m[0] + g * m[1] + b * m[2] + m[3]);
    }
    tr = o[0];
    tg = o[1];
    tb = o[2];
    break;
  }
  case AdjustKind::GradientMap: {
    const float y = static_cast<float>(299 * q[0] + 587 * q[1] + 114 * q[2]) / 255000.0f;
    tr = k.gradient_from[0] + (k.gradient_to[0] - k.gradient_from[0]) * y;
    tg = k.gradient_from[1] + (k.gradient_to[1] - k.gradient_from[1]) * y;
    tb = k.gradient_from[2] + (k.gradient_to[2] - k.gradient_from[2]) * y;
    break;
  }
  default:
    tr = r;
    tg = g;
    tb = b;
    break;
  }
}

void target_of(const AdjustParams &p, const Consts &k, const std::uint8_t *rgb, float *out) {
  float r = unorm8(rgb[0]);
  float g = unorm8(rgb[1]);
  float b = unorm8(rgb[2]);
  switch (p.kind) {
  case AdjustKind::Invert:
  case AdjustKind::Levels:
  case AdjustKind::Curves:
  case AdjustKind::BrightnessContrast:
  case AdjustKind::Posterize:
  case AdjustKind::Exposure:
    out[0] = channel_target(p.kind, k, rgb[0]);
    out[1] = channel_target(p.kind, k, rgb[1]);
    out[2] = channel_target(p.kind, k, rgb[2]);
    break;
  case AdjustKind::Desaturate: {
    float l = desaturate_l(r, g, b);
    out[0] = l;
    out[1] = l;
    out[2] = l;
    break;
  }
  case AdjustKind::Threshold: {
    int y = 299 * rgb[0] + 587 * rgb[1] + 114 * rgb[2];
    float v = y >= k.threshold ? 1.0f : 0.0f;
    out[0] = v;
    out[1] = v;
    out[2] = v;
    break;
  }
  case AdjustKind::HueSaturation:
    hue_saturation(k, r, g, b, out[0], out[1], out[2]);
    break;
  case AdjustKind::Vibrance:
  case AdjustKind::ColorBalance:
  case AdjustKind::BlackWhite:
  case AdjustKind::GradientMap:
  case AdjustKind::PhotoFilter:
  case AdjustKind::ChannelMixer:
  case AdjustKind::SelectiveColor:
  case AdjustKind::ReplaceColor:
    pixel_target(p.kind, k, rgb, r, g, b, out[0], out[1], out[2]);
    break;
  }
}

struct Job {
  AdjustParams params;
  Consts k;
  std::vector<std::uint8_t> lut;
};

bool uses_lut(AdjustKind kind) {
  switch (kind) {
  case AdjustKind::Invert:
  case AdjustKind::Threshold:
  case AdjustKind::Levels:
  case AdjustKind::Curves:
  case AdjustKind::BrightnessContrast:
  case AdjustKind::Posterize:
  case AdjustKind::Exposure:
    return true;
  default:
    return false;
  }
}

void build_lut(Job &job, bool all_rows, ThreadPool &pool) {
  AdjustKind kind = job.params.kind;
  std::size_t planes = kind == AdjustKind::Threshold ? 2 : 1;
  job.lut.assign(planes * kLutPlane, 0);
  float targets[2][256];
  for (int c = 0; c < 256; ++c) {
    targets[0][c] = kind == AdjustKind::Threshold ? 0.0f : channel_target(kind, job.k, static_cast<std::uint8_t>(c));
    targets[1][c] = 1.0f;
  }
  auto row = [&](std::size_t k) {
    for (std::size_t plane = 0; plane < planes; ++plane) {
      std::uint8_t *dst = job.lut.data() + plane * kLutPlane + k * kLutRow;
      for (int c = 0; c < 256; ++c) {
        dst[c] = adjust_store(static_cast<std::uint8_t>(c), targets[plane][c], static_cast<std::uint8_t>(k));
      }
    }
  };
  if (all_rows) {
    pool.parallel_for(256, [&](std::size_t k) { row(k); });
  } else {
    row(255);
  }
}

void lut_row(const Job &job, std::uint8_t *px, const std::uint8_t *km, int n) {
  const std::uint8_t *lut = job.lut.data();
  for (int i = 0; i < n; ++i, px += 4) {
    std::size_t k = km ? km[i] : 255;
    if (px[3] == 0 || k == 0) {
      continue;
    }
    const std::uint8_t *row = lut + k * kLutRow;
    px[0] = row[px[0]];
    px[1] = row[px[1]];
    px[2] = row[px[2]];
  }
}

void threshold_row(const Job &job, std::uint8_t *px, const std::uint8_t *km, int n) {
  const std::uint8_t *lut = job.lut.data();
  const int threshold = job.k.threshold;
  for (int i = 0; i < n; ++i, px += 4) {
    std::size_t k = km ? km[i] : 255;
    if (px[3] == 0 || k == 0) {
      continue;
    }
    int y = 299 * px[0] + 587 * px[1] + 114 * px[2];
    const std::uint8_t *row = lut + (y >= threshold ? kLutPlane : 0) + k * kLutRow;
    px[0] = row[px[0]];
    px[1] = row[px[1]];
    px[2] = row[px[2]];
  }
}

template <AdjustKind Kind, bool Masked>
void float_row(const Consts &cs, std::uint8_t *__restrict px, const std::uint8_t *__restrict km, int n) {
  float r[kTileSize];
  float g[kTileSize];
  float b[kTileSize];
  float kf[kTileSize];
  EDITOR_VECTORIZE_LOOP
  for (int i = 0; i < n; ++i) {
    r[i] = static_cast<float>(px[i * 4]) / 255.0f;
    g[i] = static_cast<float>(px[i * 4 + 1]) / 255.0f;
    b[i] = static_cast<float>(px[i * 4 + 2]) / 255.0f;
    kf[i] = Masked ? static_cast<float>(km[i]) / 255.0f : 1.0f;
  }
  const Consts k = cs;
  for (int i = 0; i < n; ++i) {
    float tr;
    float tg;
    float tb;
    if constexpr (Kind == AdjustKind::Desaturate) {
      float l = desaturate_l(r[i], g[i], b[i]);
      tr = l;
      tg = l;
      tb = l;
    } else if constexpr (Kind == AdjustKind::HueSaturation) {
      hue_saturation(k, r[i], g[i], b[i], tr, tg, tb);
    } else {
      pixel_target(Kind, k, px + i * 4, r[i], g[i], b[i], tr, tg, tb);
    }
    float ki = kf[i];
    r[i] = store_value(r[i], tr, ki);
    g[i] = store_value(g[i], tg, ki);
    b[i] = store_value(b[i], tb, ki);
  }
  std::uint8_t q[3][kTileSize];
  for (int i = 0; i < n; ++i) {
    q[0][i] = quantize8(r[i]);
  }
  for (int i = 0; i < n; ++i) {
    q[1][i] = quantize8(g[i]);
  }
  for (int i = 0; i < n; ++i) {
    q[2][i] = quantize8(b[i]);
  }
  for (int i = 0; i < n; ++i) {
    bool keep = px[i * 4 + 3] == 0 || (Masked && km[i] == 0);
    if (!keep) {
      px[i * 4] = q[0][i];
      px[i * 4 + 1] = q[1][i];
      px[i * 4 + 2] = q[2][i];
    }
  }
}

template <AdjustKind Kind> void float_row_any(const Consts &k, std::uint8_t *px, const std::uint8_t *km, int n) {
  if (km) {
    float_row<Kind, true>(k, px, km, n);
  } else {
    float_row<Kind, false>(k, px, km, n);
  }
}

void process_row(const Job &job, std::uint8_t *px, const std::uint8_t *km, int n) {
  switch (job.params.kind) {
  case AdjustKind::Invert:
  case AdjustKind::Levels:
  case AdjustKind::Curves:
  case AdjustKind::BrightnessContrast:
  case AdjustKind::Posterize:
  case AdjustKind::Exposure:
    lut_row(job, px, km, n);
    break;
  case AdjustKind::Threshold:
    threshold_row(job, px, km, n);
    break;
  case AdjustKind::Desaturate:
    float_row_any<AdjustKind::Desaturate>(job.k, px, km, n);
    break;
  case AdjustKind::HueSaturation:
    float_row_any<AdjustKind::HueSaturation>(job.k, px, km, n);
    break;
  case AdjustKind::Vibrance:
    float_row_any<AdjustKind::Vibrance>(job.k, px, km, n);
    break;
  case AdjustKind::ColorBalance:
    float_row_any<AdjustKind::ColorBalance>(job.k, px, km, n);
    break;
  case AdjustKind::BlackWhite:
    float_row_any<AdjustKind::BlackWhite>(job.k, px, km, n);
    break;
  case AdjustKind::GradientMap:
    float_row_any<AdjustKind::GradientMap>(job.k, px, km, n);
    break;
  case AdjustKind::PhotoFilter:
    float_row_any<AdjustKind::PhotoFilter>(job.k, px, km, n);
    break;
  case AdjustKind::ChannelMixer:
    float_row_any<AdjustKind::ChannelMixer>(job.k, px, km, n);
    break;
  case AdjustKind::SelectiveColor:
    float_row_any<AdjustKind::SelectiveColor>(job.k, px, km, n);
    break;
  case AdjustKind::ReplaceColor:
    float_row_any<AdjustKind::ReplaceColor>(job.k, px, km, n);
    break;
  }
}

inline std::uint8_t *tile_px(Tile &tile, int lx, int ly) {
  return tile.px + static_cast<std::size_t>(ly) * kTileStride + static_cast<std::size_t>(lx) * 4;
}

void process_tile(const Job &job, Tile &tile, const IRect &local, const MaskTile *m, int from_row) {
  for (int y = from_row; y < local.bottom(); ++y) {
    const std::uint8_t *km = m ? mask_row(*m, local.x, y) : nullptr;
    process_row(job, tile_px(tile, local.x, y), km, local.w);
  }
}

int first_eligible_row(const Tile &tile, const IRect &local, const MaskTile &m) {
  for (int y = local.y; y < local.bottom(); ++y) {
    const std::uint8_t *px =
        tile.px + static_cast<std::size_t>(y) * kTileStride + static_cast<std::size_t>(local.x) * 4;
    const std::uint8_t *km = mask_row(m, local.x, y);
    for (int x = 0; x < local.w; ++x) {
      if (px[x * 4 + 3] != 0 && km[x] != 0) {
        return y;
      }
    }
  }
  return -1;
}

IRect local_of(const IRect &abs, int tx, int ty) {
  return {abs.x - tx * kTileSize, abs.y - ty * kTileSize, abs.w, abs.h};
}

struct Group {
  IRect local;
  std::vector<std::pair<int, int>> slots;
};

struct Partial {
  int tx = 0;
  int ty = 0;
  IRect local;
  const MaskTile *mask = nullptr;
};

}

namespace {

constexpr std::pair<AdjustKind, const char *> kKindNames[] = {
    {AdjustKind::Invert, "invert"},
    {AdjustKind::Desaturate, "desaturate"},
    {AdjustKind::Threshold, "threshold"},
    {AdjustKind::Levels, "levels"},
    {AdjustKind::HueSaturation, "hue_saturation"},
    {AdjustKind::Curves, "curves"},
    {AdjustKind::BrightnessContrast, "brightness_contrast"},
    {AdjustKind::Posterize, "posterize"},
    {AdjustKind::Exposure, "exposure"},
    {AdjustKind::Vibrance, "vibrance"},
    {AdjustKind::ColorBalance, "color_balance"},
    {AdjustKind::BlackWhite, "black_white"},
    {AdjustKind::GradientMap, "gradient_map"},
    {AdjustKind::PhotoFilter, "photo_filter"},
    {AdjustKind::ChannelMixer, "channel_mixer"},
    {AdjustKind::SelectiveColor, "selective_color"},
    {AdjustKind::ReplaceColor, "replace_color"},
};

}

void selective_color(const std::array<float, 36> &adjust, bool relative, float &r, float &g, float &b) {
  // How much the colour belongs to each range: the hue ranges by the gap between the
  // dominant channel and the next (reds / greens / blues) or between the middle one
  // and the weakest (cyans / magentas / yellows); whites, blacks and neutrals by
  // brightness. Ties go to red, then green.
  const float c[3] = {r, g, b};
  const int hi = r >= g && r >= b ? 0 : g >= b ? 1 : 2;
  const int lo = r <= g && r <= b ? 0 : g <= b ? 1 : 2;
  const float mx = c[hi];
  const float mn = c[lo];
  const float mid = r + g + b - mx - mn;
  float w[9] = {};
  w[0] = hi == 0 ? mx - mid : 0.0f;                                            // reds
  w[1] = lo == 2 ? mid - mn : 0.0f;                                            // yellows
  w[2] = hi == 1 ? mx - mid : 0.0f;                                            // greens
  w[3] = lo == 0 ? mid - mn : 0.0f;                                            // cyans
  w[4] = hi == 2 ? mx - mid : 0.0f;                                            // blues
  w[5] = lo == 1 ? mid - mn : 0.0f;                                            // magentas
  w[6] = mn > 0.5f ? (mn - 0.5f) * 2.0f : 0.0f;                                // whites
  w[7] = std::max(0.0f, 1.0f - (std::fabs(mx - 0.5f) + std::fabs(mn - 0.5f))); // neutrals
  w[8] = mx < 0.5f ? (0.5f - mx) * 2.0f : 0.0f;                                // blacks
  float out[3];
  for (int ch = 0; ch < 3; ++ch) {
    const float ink = 1.0f - c[ch];
    float delta = 0.0f;
    for (int i = 0; i < 9; ++i) {
      if (w[i] > 0.0f) {
        delta += w[i] * (adjust[static_cast<std::size_t>(i * 4 + ch)] + adjust[static_cast<std::size_t>(i * 4 + 3)]);
      }
    }
    out[ch] = 1.0f - std::clamp(ink + delta * (relative ? ink : 1.0f), 0.0f, 1.0f);
  }
  r = out[0];
  g = out[1];
  b = out[2];
}

bool parse_adjust_kind(const std::string &name, AdjustKind &kind) {
  for (const auto &entry : kKindNames) {
    if (name == entry.second) {
      kind = entry.first;
      return true;
    }
  }
  return false;
}

const char *adjust_kind_name(AdjustKind kind) {
  for (const auto &entry : kKindNames) {
    if (kind == entry.first) {
      return entry.second;
    }
  }
  return "invert";
}

AdjustMap::AdjustMap(const AdjustParams &params)
    : params_(params), table_(uses_lut(params.kind) && params.kind != AdjustKind::Threshold) {
  if (table_) {
    const Consts k = consts_of(params_);
    for (int v = 0; v < 256; ++v) {
      values_[static_cast<std::size_t>(v)] = channel_target(params_.kind, k, static_cast<std::uint8_t>(v));
    }
  }
}

void AdjustMap::apply(const std::uint8_t *rgb, float *out) const {
  if (table_) {
    out[0] = values_[rgb[0]];
    out[1] = values_[rgb[1]];
    out[2] = values_[rgb[2]];
    return;
  }
  adjust_target(params_, rgb, out);
}

void adjust_target(const AdjustParams &params, const std::uint8_t *rgb, float *out) {
  target_of(params, consts_of(params), rgb, out);
}

void color_balance_shift(const AdjustParams &params, int l8, float *out) {
  constexpr float a = 0.25f;
  constexpr float b = 0.333f;
  constexpr float scale = 0.7f;
  const float l = static_cast<float>(l8) / 255.0f;
  const float shadows = std::clamp((l - b) / -a + 0.5f, 0.0f, 1.0f) * scale;
  const float midtones =
      std::clamp((l - b) / a + 0.5f, 0.0f, 1.0f) * std::clamp((l + b - 1.0f) / -a + 0.5f, 0.0f, 1.0f) * scale;
  const float highlights = std::clamp((l + b - 1.0f) / a + 0.5f, 0.0f, 1.0f) * scale;
  for (std::size_t ch = 0; ch < 3; ++ch) {
    out[ch] =
        (static_cast<float>(params.balance[ch]) * shadows + static_cast<float>(params.balance[3 + ch]) * midtones +
         static_cast<float>(params.balance[6 + ch]) * highlights) /
        100.0f;
  }
}

std::uint8_t adjust_store(std::uint8_t c, float target, std::uint8_t k) {
  return quantize8(store_value(unorm8(c), target, unorm8(k)));
}

IRect apply_adjustment(Raster &raster, const AdjustParams &params, ThreadPool &pool, const Mask *mask) {
  IRect region = intersect(raster.bounds(), raster.canvas());
  if (mask) {
    region = intersect(region, mask->bounds());
  }
  if (region.empty()) {
    return {};
  }
  std::map<std::tuple<const Tile *, int, int, int, int>, std::size_t> group_index;
  std::vector<Group> groups;
  std::vector<Partial> partials;
  bool any_partial_mask = false;
  int tx0 = region.x / kTileSize;
  int ty0 = region.y / kTileSize;
  int tx1 = (region.right() - 1) / kTileSize;
  int ty1 = (region.bottom() - 1) / kTileSize;
  for (int ty = ty0; ty <= ty1; ++ty) {
    for (int tx = tx0; tx <= tx1; ++tx) {
      const Tile *t = raster.tile(tx, ty);
      if (!t || t->bounds.empty()) {
        continue;
      }
      IRect tb = t->bounds;
      tb.x += tx * kTileSize;
      tb.y += ty * kTileSize;
      IRect sub = intersect(intersect(raster.tile_rect(tx, ty), region), tb);
      const MaskTile *m = nullptr;
      if (mask && !sub.empty()) {
        m = mask->tile(tx, ty);
        sub = m ? intersect(sub, mask_tile_bounds(*m, tx, ty)) : IRect{};
        if (m && m->uniform == 255) {
          m = nullptr;
        }
      }
      if (sub.empty()) {
        continue;
      }
      IRect local = local_of(sub, tx, ty);
      if (m) {
        partials.push_back({tx, ty, local, m});
        any_partial_mask = true;
        continue;
      }
      auto key = std::make_tuple(t, local.x, local.y, local.w, local.h);
      auto it = group_index.find(key);
      if (it == group_index.end()) {
        group_index.emplace(key, groups.size());
        groups.push_back({local, {{tx, ty}}});
      } else {
        groups[it->second].slots.emplace_back(tx, ty);
      }
    }
  }
  if (groups.empty() && partials.empty()) {
    return {};
  }
  Job job;
  job.params = params;
  job.k = consts_of(job.params);
  if (uses_lut(params.kind)) {
    build_lut(job, any_partial_mask, pool);
  }
  std::vector<std::uint8_t> touched(groups.size() + partials.size(), 0);
  pool.parallel_for(groups.size() + partials.size(), [&](std::size_t i) {
    if (i < groups.size()) {
      const Group &g = groups[i];
      if (g.slots.size() == 1) {
        Tile &tile = raster.writable(g.slots[0].first, g.slots[0].second);
        process_tile(job, tile, g.local, nullptr, g.local.y);
      } else {
        TilePtr src = raster.tile_ptr(g.slots[0].first, g.slots[0].second);
        TilePtr out = clone_tile(*src);
        process_tile(job, *out, g.local, nullptr, g.local.y);
        for (const auto &slot : g.slots) {
          raster.set_tile(slot.first, slot.second, out);
        }
      }
      touched[i] = 1;
      return;
    }
    const Partial &p = partials[i - groups.size()];
    int from = first_eligible_row(*raster.tile(p.tx, p.ty), p.local, *p.mask);
    if (from < 0) {
      return;
    }
    Tile &tile = raster.writable(p.tx, p.ty);
    process_tile(job, tile, p.local, p.mask, from);
    touched[i] = 1;
  });
  for (std::uint8_t t : touched) {
    if (t) {
      return region;
    }
  }
  return {};
}

bool parse_auto_mode(const std::string &name, AutoMode &mode) {
  static const std::pair<const char *, AutoMode> kModes[] = {{"tone", AutoMode::Tone},
                                                             {"contrast", AutoMode::Contrast},
                                                             {"color", AutoMode::Color},
                                                             {"equalize", AutoMode::Equalize}};
  for (const auto &[n, m] : kModes) {
    if (name == n) {
      mode = m;
      return true;
    }
  }
  return false;
}

namespace {

// The values below / above which `clip` of the count lies (Photoshop's 0.1 % default).
std::pair<int, int> clip_points(const std::array<std::uint64_t, 256> &h, double clip) {
  std::uint64_t total = 0;
  for (std::uint64_t v : h) {
    total += v;
  }
  if (total == 0) {
    return {0, 255};
  }
  const double cut = static_cast<double>(total) * clip;
  int lo = 0;
  double acc = 0.0;
  for (; lo < 255; ++lo) {
    acc += static_cast<double>(h[static_cast<std::size_t>(lo)]);
    if (acc > cut) {
      break;
    }
  }
  int hi = 255;
  acc = 0.0;
  for (; hi > 0; --hi) {
    acc += static_cast<double>(h[static_cast<std::size_t>(hi)]);
    if (acc > cut) {
      break;
    }
  }
  return {lo, std::max(hi, lo)};
}

std::array<std::uint8_t, 256> stretch(int lo, int hi, double gamma = 1.0) {
  std::array<std::uint8_t, 256> t{};
  for (int v = 0; v < 256; ++v) {
    double x = hi > lo ? std::clamp((v - lo) / static_cast<double>(hi - lo), 0.0, 1.0) : (v >= hi ? 1.0 : 0.0);
    if (gamma != 1.0) {
      x = std::pow(x, gamma);
    }
    t[static_cast<std::size_t>(v)] = static_cast<std::uint8_t>(std::lround(x * 255.0));
  }
  return t;
}

}

std::array<std::array<std::uint8_t, 256>, 3> auto_tables(AutoMode mode,
                                                         const std::array<std::array<std::uint64_t, 256>, 3> &hist) {
  constexpr double kClip = 0.001;
  std::array<std::array<std::uint8_t, 256>, 3> out{};
  std::array<std::uint64_t, 256> all{};
  for (int v = 0; v < 256; ++v) {
    for (int c = 0; c < 3; ++c) {
      all[static_cast<std::size_t>(v)] += hist[static_cast<std::size_t>(c)][static_cast<std::size_t>(v)];
    }
  }
  if (mode == AutoMode::Contrast) {
    // One black and white point for all channels (keeps the colours' balance).
    const auto [lo, hi] = clip_points(all, kClip);
    out[0] = out[1] = out[2] = stretch(lo, hi);
    return out;
  }
  if (mode == AutoMode::Equalize) {
    // Brightness spread evenly: the cumulative histogram of all channels as the table.
    std::uint64_t total = 0;
    std::uint64_t first = 0;
    for (std::uint64_t v : all) {
      if (first == 0) {
        first = v;
      }
      total += v;
    }
    std::uint64_t acc = 0;
    for (int v = 0; v < 256; ++v) {
      acc += all[static_cast<std::size_t>(v)];
      const double x = total > first ? static_cast<double>(acc - first) / static_cast<double>(total - first) : 0.0;
      out[0][static_cast<std::size_t>(v)] = static_cast<std::uint8_t>(std::lround(std::clamp(x, 0.0, 1.0) * 255.0));
    }
    out[1] = out[2] = out[0];
    return out;
  }
  // Auto Tone: each channel stretched on its own. Auto Color also neutralises the
  // midtones: a gamma per channel takes its stretched mean to the three channels'
  // average mean.
  double means[3] = {};
  for (int c = 0; c < 3; ++c) {
    const auto [lo, hi] = clip_points(hist[static_cast<std::size_t>(c)], kClip);
    out[static_cast<std::size_t>(c)] = stretch(lo, hi);
    double sum = 0.0;
    double n = 0.0;
    for (int v = 0; v < 256; ++v) {
      const double k = static_cast<double>(hist[static_cast<std::size_t>(c)][static_cast<std::size_t>(v)]);
      sum += k * out[static_cast<std::size_t>(c)][static_cast<std::size_t>(v)];
      n += k;
    }
    means[c] = n > 0.0 ? sum / n / 255.0 : 0.5;
  }
  if (mode == AutoMode::Color) {
    const double target = (means[0] + means[1] + means[2]) / 3.0;
    for (int c = 0; c < 3; ++c) {
      if (means[c] > 0.01 && means[c] < 0.99 && target > 0.01 && target < 0.99) {
        const double gamma = std::clamp(std::log(target) / std::log(means[c]), 0.25, 4.0);
        const auto [lo, hi] = clip_points(hist[static_cast<std::size_t>(c)], kClip);
        out[static_cast<std::size_t>(c)] = stretch(lo, hi, gamma);
      }
    }
  }
  return out;
}

IRect apply_auto(Raster &raster, AutoMode mode, ThreadPool &pool, const Mask *selection) {
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  constexpr int kBand = 256;
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::array<std::array<std::uint64_t, 256>, 3> hist{};
  std::vector<std::uint8_t> px;
  std::vector<std::uint8_t> sel;
  auto band = [&](int y0, int rows) {
    px.resize(stride * static_cast<std::size_t>(rows));
    read_pixels(raster, {region.x, y0, region.w, rows}, px.data(), stride, pool);
    if (selection) {
      sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(rows), 0);
      read_selection(*selection, {region.x, y0, region.w, rows}, sel.data(), static_cast<std::size_t>(region.w), pool);
    }
  };
  for (int y0 = region.y; y0 < region.bottom(); y0 += kBand) {
    const int rows = std::min(kBand, region.bottom() - y0);
    band(y0, rows);
    // One histogram per 16-row chunk, summed after.
    const std::size_t chunks = static_cast<std::size_t>((rows + 15) / 16);
    std::vector<std::array<std::array<std::uint32_t, 256>, 3>> part(chunks);
    pool.parallel_for(chunks, [&](std::size_t k) {
      auto &h = part[k];
      for (auto &ch : h) {
        ch.fill(0);
      }
      const std::size_t from = k * 16 * static_cast<std::size_t>(region.w);
      const std::size_t to =
          std::min(static_cast<std::size_t>(rows), (k + 1) * 16) * static_cast<std::size_t>(region.w);
      for (std::size_t i = from; i < to; ++i) {
        const std::uint8_t *p = px.data() + i * 4;
        if (p[3] == 0 || (selection && sel[i] == 0)) {
          continue;
        }
        ++h[0][p[0]];
        ++h[1][p[1]];
        ++h[2][p[2]];
      }
    });
    for (const auto &h : part) {
      for (std::size_t c = 0; c < 3; ++c) {
        for (std::size_t v = 0; v < 256; ++v) {
          hist[c][v] += h[c][v];
        }
      }
    }
  }
  const auto tables = auto_tables(mode, hist);
  for (int y0 = region.y; y0 < region.bottom(); y0 += kBand) {
    const int rows = std::min(kBand, region.bottom() - y0);
    band(y0, rows);
    pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
      for (int x = 0; x < region.w; ++x) {
        const std::size_t i = r * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x);
        std::uint8_t *p = px.data() + i * 4;
        if (p[3] == 0) {
          continue;
        }
        const float k = selection ? unorm8(sel[i]) : 1.0f;
        for (int c = 0; c < 3; ++c) {
          const float t = tables[static_cast<std::size_t>(c)][p[c]];
          p[c] = static_cast<std::uint8_t>(std::lround(p[c] + (t - p[c]) * k));
        }
      }
    });
    write_pixels(raster, region.x, y0, px.data(), region.w, rows, stride, pool);
  }
  return region;
}

}
