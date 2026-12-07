#include "editor/operators/adjust/adjust.hpp"

#include "editor/operators/adjust/curve.hpp"

#include "editor/base/color_math.hpp"
#include "editor/base/tile_grid.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/paint/gradient.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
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

constexpr int kCurveSteps = 4096;

struct DeepTables {
  std::vector<GradientColorStop> stops;
  std::array<std::vector<float>, 4> curves;
};

struct LevelsK {
  float ib = 0.0f;
  float iw = 1.0f;
  float ob = 0.0f;
  float ow = 1.0f;
  int in_black = 0;
  int in_white = 255;
  int out_black = 0;
  int out_white = 255;
  double inv_gamma_exact = 1.0;
  // The toe of the gamma stage (levels_gamma): on when the gamma in hundredths (the precision of PSD, the
  // snapshot and the page) is above 1.45, so the Worker and the page take the same branch for any input.
  bool toe = false;
  double toe_s0 = 0.0;
  double toe_c = 0.0;
};

LevelsK levels_k(int in_black, int in_white, float gamma, int out_black, int out_white) {
  LevelsK l;
  l.ib = unorm8(static_cast<std::uint8_t>(in_black));
  l.iw = unorm8(static_cast<std::uint8_t>(in_white));
  l.ob = unorm8(static_cast<std::uint8_t>(out_black));
  l.ow = unorm8(static_cast<std::uint8_t>(out_white));
  l.in_black = in_black;
  l.in_white = in_white;
  l.out_black = out_black;
  l.out_white = out_white;
  l.inv_gamma_exact = 1.0 / static_cast<double>(gamma);
  l.toe = std::lround(static_cast<double>(gamma) * 100.0) > 145;
  if (l.toe) {
    constexpr double kToeEnd = 32.0 / 255.0;
    const double p = std::pow(kToeEnd, l.inv_gamma_exact);
    l.toe_c = p * (1.0 - l.inv_gamma_exact) / (kToeEnd * kToeEnd);
    l.toe_s0 = p * (2.0 - l.inv_gamma_exact) / kToeEnd;
  }
  return l;
}

struct Consts {
  LevelsK master;
  LevelsK channel_levels[3];
  bool levels_on[3] = {false, false, false};
  const std::uint8_t *curves[3] = {nullptr, nullptr, nullptr};
  bool colorize = false;
  float colorize_hue = 0.0f;
  float colorize_sat = 0.0f;
  bool ranges_on = false;
  float ranges[6][7] = {};
  bool tint = false;
  float tint_rgb[3] = {};
  float hue = 0.0f;
  float sat = 0.0f;
  float light = 0.0f;
  int threshold = 128000;
  int threshold15 = 1644800;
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
  std::shared_ptr<const std::vector<float>> gradient_table;
  std::shared_ptr<const DeepTables> deep;
  std::array<int, 9> balance_params{};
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

int wrap360(int v) {
  const int m = v % 360;
  return m < 0 ? m + 360 : m;
}

void hue_range_consts(const std::array<int, 4> &b, float *out) {
  const int a = wrap360(b[0]);
  const float lo = static_cast<float>(wrap360(b[1] - a));
  const float mid = std::max(static_cast<float>(wrap360(b[2] - a)), lo);
  out[0] = static_cast<float>(a);
  out[1] = lo;
  out[2] = mid;
  out[3] = std::max(static_cast<float>(wrap360(b[3] - a)), mid);
}

inline float range_weight(const float *r, float h) {
  float t = h - r[0];
  t = t < 0.0f ? t + 360.0f : t;
  if (t <= r[1]) {
    return r[1] <= 0.0f ? 1.0f : t / r[1];
  }
  if (t <= r[2]) {
    return 1.0f;
  }
  if (t <= r[3]) {
    return r[3] <= r[2] ? 1.0f : (r[3] - t) / (r[3] - r[2]);
  }
  return 0.0f;
}

std::vector<float> curve_table(const std::vector<std::array<int, 2>> &points, const std::array<std::uint8_t, 256> &lut) {
  if (points.size() < 2 || curve_lut(points) != lut) {
    return {};
  }
  return curve_values(points, kCurveSteps);
}

std::shared_ptr<const DeepTables> deep_tables(const AdjustParams &p) {
  if (p.kind == AdjustKind::GradientMap && !p.gradient_stops.empty()) {
    auto t = std::make_shared<DeepTables>();
    t->stops = p.gradient_stops;
    return t;
  }
  if (p.kind != AdjustKind::Curves) {
    return nullptr;
  }
  auto t = std::make_shared<DeepTables>();
  t->curves[0] = curve_table(p.points, p.lut);
  for (std::size_t ch = 0; ch < 3; ++ch) {
    if (p.curves[ch].on) {
      t->curves[ch + 1] = curve_table(p.curves[ch].points, p.curves[ch].lut);
    }
  }
  return t;
}

Consts consts_of(const AdjustParams &p) {
  Consts c;
  c.master = levels_k(p.in_black, p.in_white, p.gamma, p.out_black, p.out_white);
  for (std::size_t ch = 0; ch < 3; ++ch) {
    const LevelsRecord &l = p.channel_levels[ch];
    c.levels_on[ch] = !l.identity();
    c.channel_levels[ch] = levels_k(l.in_black, l.in_white, l.gamma, l.out_black, l.out_white);
    c.curves[ch] = p.curves[ch].on ? p.curves[ch].lut.data() : nullptr;
  }
  c.colorize = p.colorize;
  c.colorize_hue = static_cast<float>(wrap360(p.hue));
  c.colorize_sat = std::min(1.0f, static_cast<float>(std::abs(p.saturation)) / 100.0f);
  for (std::size_t i = 0; i < 6; ++i) {
    const HueRange &r = p.ranges[i];
    hue_range_consts(r.bounds, c.ranges[i]);
    c.ranges[i][4] = static_cast<float>(r.hue);
    c.ranges[i][5] = static_cast<float>(r.saturation) / 100.0f;
    c.ranges[i][6] = static_cast<float>(r.lightness) / 100.0f;
    c.ranges_on = c.ranges_on || !r.neutral();
  }
  c.tint = p.tint;
  for (std::size_t i = 0; i < 3; ++i) {
    c.tint_rgb[i] = unorm8(static_cast<std::uint8_t>(p.tint_color[i]));
  }
  c.hue = static_cast<float>(p.hue);
  c.sat = static_cast<float>(p.saturation) / 100.0f;
  c.light = static_cast<float>(p.lightness) / 100.0f;
  c.threshold = 1000 * p.level - 500;
  c.threshold15 = 100 * (p.level * 32768 / 255);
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
  if (!p.gradient_stops.empty()) {
    c.gradient_table = std::make_shared<const std::vector<float>>(gradient_lut(p.gradient_stops, {}));
  }
  c.deep = deep_tables(p);
  c.balance_params = p.balance;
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

inline float fmin2(float a, float b) { return b < a ? b : a; }

inline float fmax2(float a, float b) { return a < b ? b : a; }

inline float store_value(float c, float t, float k) { return c + (t - c) * k; }

// The gamma stage of Levels on [0, 1]. For gamma above about 1.45 Photoshop bends the curve below level 32 away
// from the power law's infinite slope: a quadratic that meets the power curve at 32/255 with the same value and
// slope (native.md §6.117). Gammas up to 1.38 in the corpus follow the plain power law exactly; 1.52, 1.78 and 2.12
// follow the toe. The 8-bit rule and the Float32 path share this curve and differ only in rounding.
inline double levels_gamma(double t, const LevelsK &k) {
  if (t <= 0.0) { return 0.0; }
  constexpr double kToeEnd = 32.0 / 255.0;
  if (k.toe && t < kToeEnd) {
    return k.toe_s0 * t - k.toe_c * t * t;
  }
  return std::pow(t, k.inv_gamma_exact);
}

inline float levels_value(const LevelsK &k, float c) {
  const float t = static_cast<float>(levels_gamma(clamp01((c - k.ib) / (k.iw - k.ib)), k));
  return k.ob + (k.ow - k.ob) * t;
}

inline float levels_channel(const Consts &k, int ch, float c) {
  return levels_value(k.master, k.levels_on[ch] ? levels_value(k.channel_levels[ch], c) : c);
}

// Photoshop's 8-bit Levels rounds to a whole level after each of its three stages: the input range, the gamma and
// the output range (native.md §6.117). The channel record runs before the master record, each with its own three
// roundings.
inline int levels_byte(const LevelsK &k, int v) {
  const int span = k.in_white - k.in_black;
  int a = 0;
  if (span <= 0) {
    a = v >= k.in_white ? 255 : 0;
  } else if (v >= k.in_white) {
    a = 255;
  } else if (v > k.in_black) {
    a = ((v - k.in_black) * 510 + span) / (2 * span);
  }
  const int b = static_cast<int>(std::floor(255.0 * levels_gamma(a / 255.0, k) + 0.5));
  const double out = k.out_black + (k.out_white - k.out_black) * (b / 255.0);
  return std::clamp(static_cast<int>(std::floor(out + 0.5)), 0, 255);
}

inline float levels_channel8(const Consts &k, int ch, std::uint8_t v) {
  const int c = k.levels_on[ch] ? levels_byte(k.channel_levels[ch], v) : v;
  return unorm8(static_cast<std::uint8_t>(levels_byte(k.master, c)));
}

inline float lut_lerp(const std::uint8_t *lut, float v) {
  const float at = std::clamp(v, 0.0f, 1.0f) * 255.0f;
  const int i0 = std::min(254, static_cast<int>(at));
  const float f = at - static_cast<float>(i0);
  return unorm8(lut[i0]) + (unorm8(lut[i0 + 1]) - unorm8(lut[i0])) * f;
}

inline float curves_channel(const Consts &k, int ch, std::uint8_t v) {
  return unorm8(k.lut[k.curves[ch] ? k.curves[ch][v] : v]);
}

inline float table_lerp(const std::vector<float> &t, float v) {
  const float at = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(kCurveSteps - 1);
  const int i0 = std::min(kCurveSteps - 2, static_cast<int>(at));
  const float f = at - static_cast<float>(i0);
  return t[static_cast<std::size_t>(i0)] + (t[static_cast<std::size_t>(i0) + 1] - t[static_cast<std::size_t>(i0)]) * f;
}

inline float curves_deep(const Consts &k, int ch, float v) {
  const std::vector<float> *own = k.deep ? &k.deep->curves[static_cast<std::size_t>(ch) + 1] : nullptr;
  const std::vector<float> *master = k.deep ? &k.deep->curves[0] : nullptr;
  const float x = own && !own->empty() ? table_lerp(*own, v) : k.curves[ch] ? lut_lerp(k.curves[ch], v) : v;
  return master && !master->empty() ? table_lerp(*master, x) : lut_lerp(k.lut, x);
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

[[gnu::always_inline]] inline void hsl_of(float r, float g, float b, float &h, float &s, float &l);
[[gnu::always_inline]] inline void rgb_of(float h, float s, float l, float &r, float &g, float &b);

[[gnu::always_inline]] inline void hue_sat_full(const Consts &k, float r, float g, float b, float &out_r, float &out_g,
                                                float &out_b) {
  if (k.colorize) {
    float h;
    float s;
    float l;
    hsl_of(r, g, b, h, s, l);
    rgb_of(k.colorize_hue, k.colorize_sat, lighten(l, k.light), out_r, out_g, out_b);
    return;
  }
  if (!k.ranges_on) {
    hue_saturation(k, r, g, b, out_r, out_g, out_b);
    return;
  }
  float h;
  float s;
  float l;
  hsl_of(r, g, b, h, s, l);
  float dh = 0.0f;
  float ds = 0.0f;
  float dl = 0.0f;
  for (int i = 0; i < 6; ++i) {
    const float w = range_weight(k.ranges[i], h);
    dh += w * k.ranges[i][4];
    ds += w * k.ranges[i][5];
    dl += w * k.ranges[i][6];
  }
  float h2 = h + k.hue + dh;
  h2 = h2 - 360.0f * std::floor(h2 / 360.0f);
  const float s2 = clamp01(s * (1.0f + std::clamp(k.sat + ds, -1.0f, 1.0f)));
  const float a = s2 * fmin2(l, 1.0f - l);
  const float q = h2 / 30.0f;
  float c[3] = {lighten(hsl_channel(0.0f, q, l, a), k.light), lighten(hsl_channel(8.0f, q, l, a), k.light),
                lighten(hsl_channel(4.0f, q, l, a), k.light)};
  const float m = std::min(std::fabs(dl), 1.0f);
  if (m > 0.0f) {
    const float target = dl > 0.0f ? fmax2(fmax2(c[0], c[1]), c[2]) : fmin2(fmin2(c[0], c[1]), c[2]);
    for (float &v : c) {
      v = v + (target - v) * m;
    }
  }
  out_r = c[0];
  out_g = c[1];
  out_b = c[2];
}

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

constexpr float kExposureGamma = 2.2f;

inline float exposure(const Consts &k, float c) {
  float v = std::pow(c, kExposureGamma) * k.exposure_scale + k.offset;
  v = v <= 0.0f ? 0.0f : std::pow(v, k.exposure_inv_gamma);
  return std::pow(clamp01(v), 1.0f / kExposureGamma);
}

inline void vibrance(const Consts &k, float r, float g, float b, float &out_r, float &out_g, float &out_b) {
  float h;
  float s;
  float l;
  hsl_of(r, g, b, h, s, l);
  float s1 = clamp01(s * (1.0f + k.sat));
  float s2 = clamp01(s1 * (1.0f + k.vibrance * (1.0f - s1)));
  rgb_of(h, s2, l, out_r, out_g, out_b);
}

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
  static constexpr int kPrimary[3] = {0, 2, 4};
  static constexpr int kSecondary[3][3] = {{-1, 1, 5}, {1, -1, 3}, {5, 3, -1}};
  const float wp = k.bw[kPrimary[top]];
  const float ws = k.bw[kSecondary[top][second]];
  return clamp01(mn + (mid - mn) * ws + (mx - mid) * wp);
}

inline float tint_lum(const float *c) { return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2]; }

inline void tint_grey(const Consts &k, float grey, float &out_r, float &out_g, float &out_b) {
  const float d = grey - tint_lum(k.tint_rgb);
  float c[3] = {k.tint_rgb[0] + d, k.tint_rgb[1] + d, k.tint_rgb[2] + d};
  const float l = tint_lum(c);
  const float n = fmin2(fmin2(c[0], c[1]), c[2]);
  const float x = fmax2(fmax2(c[0], c[1]), c[2]);
  if (n < 0.0f && l - n > 0.0f) {
    for (float &v : c) {
      v = l + (v - l) * l / (l - n);
    }
  }
  if (x > 1.0f && x - l > 0.0f) {
    for (float &v : c) {
      v = l + (v - l) * (1.0f - l) / (x - l);
    }
  }
  out_r = clamp01(c[0]);
  out_g = clamp01(c[1]);
  out_b = clamp01(c[2]);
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

inline int threshold_luma(int r, int g, int b) { return 300 * r + 590 * g + 110 * b; }

inline float posterize(const Consts &k, std::uint8_t v) {
  const int l1 = k.levels_minus_one;
  const int t = v * (l1 + 1) / 256;
  return unorm8(static_cast<std::uint8_t>(t * 255 / l1));
}

inline float posterize_deep(const Consts &k, float c) {
  const int n = k.levels_minus_one + 1;
  const int v = static_cast<int>(std::lround(c * 65535.0f));
  return static_cast<float>(std::min(v * n / 65536, n - 1)) / static_cast<float>(n - 1);
}

float channel_target(AdjustKind kind, const Consts &k, std::uint8_t v, int ch) {
  float c = unorm8(v);
  switch (kind) {
  case AdjustKind::Invert:
    return 1.0f - c;
  case AdjustKind::Levels:
    return levels_channel8(k, ch, v);
  case AdjustKind::Curves:
    return curves_channel(k, ch, v);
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
    if (k.tint) {
      tint_grey(k, v, tr, tg, tb);
      break;
    }
    tr = v;
    tg = v;
    tb = v;
    break;
  }
  case AdjustKind::PhotoFilter: {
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
    const float y = static_cast<float>(luma601_milli(q[0], q[1], q[2])) / 255000.0f;
    if (k.gradient_table) {
      const int i = static_cast<int>(y * static_cast<float>(kGradientLut - 1) + 0.5f);
      const float *e = k.gradient_table->data() + static_cast<std::size_t>(i) * 4;
      tr = e[0];
      tg = e[1];
      tb = e[2];
      break;
    }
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
    out[0] = channel_target(p.kind, k, rgb[0], 0);
    out[1] = channel_target(p.kind, k, rgb[1], 1);
    out[2] = channel_target(p.kind, k, rgb[2], 2);
    break;
  case AdjustKind::Desaturate: {
    float l = desaturate_l(r, g, b);
    out[0] = l;
    out[1] = l;
    out[2] = l;
    break;
  }
  case AdjustKind::Threshold: {
    float v = threshold_luma(rgb[0], rgb[1], rgb[2]) > k.threshold ? 1.0f : 0.0f;
    out[0] = v;
    out[1] = v;
    out[2] = v;
    break;
  }
  case AdjustKind::HueSaturation:
    hue_sat_full(k, r, g, b, out[0], out[1], out[2]);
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

void balance_shift_at(const std::array<int, 9> &balance, float l, float *out) {
  constexpr float a = 0.25f;
  constexpr float b = 0.333f;
  constexpr float scale = 0.7f;
  const float shadows = std::clamp((l - b) / -a + 0.5f, 0.0f, 1.0f) * scale;
  const float midtones =
      std::clamp((l - b) / a + 0.5f, 0.0f, 1.0f) * std::clamp((l + b - 1.0f) / -a + 0.5f, 0.0f, 1.0f) * scale;
  const float highlights = std::clamp((l + b - 1.0f) / a + 0.5f, 0.0f, 1.0f) * scale;
  for (std::size_t ch = 0; ch < 3; ++ch) {
    out[ch] = (static_cast<float>(balance[ch]) * shadows + static_cast<float>(balance[3 + ch]) * midtones +
               static_cast<float>(balance[6 + ch]) * highlights) /
              100.0f;
  }
}

inline float hsl_lightness(const float *c) { return (fmax2(fmax2(c[0], c[1]), c[2]) + fmin2(fmin2(c[0], c[1]), c[2])) / 2.0f; }

inline void keep_lightness(float l, float *c) {
  float h;
  float s;
  float ignored;
  hsl_of(c[0], c[1], c[2], h, s, ignored);
  rgb_of(h, s, l, c[0], c[1], c[2]);
}

void pixel_target_deep(AdjustKind kind, const Consts &k, const float *c, float *out) {
  switch (kind) {
  case AdjustKind::GradientMap: {
    const float y = std::clamp((0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]), 0.0f, 1.0f);
    if (k.deep && !k.deep->stops.empty()) {
      gradient_classic_color(k.deep->stops, y, out);
      return;
    }
    for (int i = 0; i < 3; ++i) {
      out[i] = k.gradient_from[i] + (k.gradient_to[i] - k.gradient_from[i]) * y;
    }
    return;
  }
  case AdjustKind::ColorBalance: {
    const float l = hsl_lightness(c);
    float shift[3];
    balance_shift_at(k.balance_params, l, shift);
    for (int i = 0; i < 3; ++i) {
      out[i] = clamp01(c[i] + shift[i]);
    }
    if (k.preserve) {
      keep_lightness(l, out);
    }
    return;
  }
  case AdjustKind::PhotoFilter:
    for (int i = 0; i < 3; ++i) {
      out[i] = c[i] + (c[i] * k.photo[i] - c[i]) * k.density;
    }
    if (k.preserve) {
      keep_lightness(hsl_lightness(c), out);
    }
    return;
  case AdjustKind::ReplaceColor: {
    const float dr = c[0] * 255.0f - k.replace[0];
    const float dg = c[1] * 255.0f - k.replace[1];
    const float db = c[2] * 255.0f - k.replace[2];
    const float d = std::sqrt(dr * dr + dg * dg + db * db);
    const float w = k.fuzziness <= 0.0f ? (d == 0.0f ? 1.0f : 0.0f)
                                        : std::clamp((k.fuzziness - d) / (k.fuzziness / 2.0f), 0.0f, 1.0f);
    float t[3];
    hue_saturation(k, c[0], c[1], c[2], t[0], t[1], t[2]);
    for (int i = 0; i < 3; ++i) {
      out[i] = c[i] + (t[i] - c[i]) * w;
    }
    return;
  }
  default:
    return;
  }
}

void target_of_deep(const AdjustParams &p, const Consts &k, const float *c, float *out) {
  std::uint8_t q[3];
  for (int i = 0; i < 3; ++i) {
    q[i] = quantize8(c[i]);
  }
  switch (p.kind) {
  case AdjustKind::Invert:
  case AdjustKind::Levels:
  case AdjustKind::BrightnessContrast:
  case AdjustKind::Exposure:
  case AdjustKind::Curves:
    for (int i = 0; i < 3; ++i) {
      const float v = c[i];
      if (p.kind == AdjustKind::Invert) {
        out[i] = 1.0f - v;
      } else if (p.kind == AdjustKind::Levels) {
        out[i] = levels_channel(k, i, v);
      } else if (p.kind == AdjustKind::BrightnessContrast) {
        out[i] = brightness_contrast(k, v);
      } else if (p.kind == AdjustKind::Exposure) {
        out[i] = exposure(k, v);
      } else {
        out[i] = curves_deep(k, i, v);
      }
    }
    break;
  case AdjustKind::Threshold: {
    const int y = threshold_luma(static_cast<int>(std::lround(c[0] * 32768.0f)), static_cast<int>(std::lround(c[1] * 32768.0f)),
                                 static_cast<int>(std::lround(c[2] * 32768.0f)));
    const float t = y >= 10 * k.threshold15 ? 1.0f : 0.0f;
    out[0] = out[1] = out[2] = t;
    break;
  }
  case AdjustKind::Posterize:
    for (int i = 0; i < 3; ++i) {
      out[i] = posterize_deep(k, c[i]);
    }
    break;
  case AdjustKind::Desaturate: {
    const float l = desaturate_l(c[0], c[1], c[2]);
    out[0] = out[1] = out[2] = l;
    break;
  }
  case AdjustKind::HueSaturation:
    hue_sat_full(k, c[0], c[1], c[2], out[0], out[1], out[2]);
    break;
  case AdjustKind::GradientMap:
  case AdjustKind::ColorBalance:
  case AdjustKind::PhotoFilter:
  case AdjustKind::ReplaceColor:
    pixel_target_deep(p.kind, k, c, out);
    break;
  default:
    pixel_target(p.kind, k, q, c[0], c[1], c[2], out[0], out[1], out[2]);
    break;
  }
}

struct Job {
  AdjustParams params;
  Consts k;
  std::vector<std::uint8_t> lut;
  std::size_t channel_step = 0;
};

bool per_channel(AdjustKind kind) { return kind == AdjustKind::Levels || kind == AdjustKind::Curves; }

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
  std::size_t planes = kind == AdjustKind::Threshold ? 2 : per_channel(kind) ? 3 : 1;
  job.channel_step = per_channel(kind) ? kLutPlane : 0;
  job.lut.assign(planes * kLutPlane, 0);
  float targets[3][256];
  for (int c = 0; c < 256; ++c) {
    for (std::size_t plane = 0; plane < planes; ++plane) {
      targets[plane][c] = kind == AdjustKind::Threshold
                              ? static_cast<float>(plane)
                              : channel_target(kind, job.k, static_cast<std::uint8_t>(c), static_cast<int>(plane));
    }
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
  const std::size_t step = job.channel_step;
  for (int i = 0; i < n; ++i, px += 4) {
    std::size_t k = km ? km[i] : 255;
    if (px[3] == 0 || k == 0) {
      continue;
    }
    const std::uint8_t *row = lut + k * kLutRow;
    px[0] = row[px[0]];
    px[1] = row[step + px[1]];
    px[2] = row[2 * step + px[2]];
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
    const std::uint8_t *row = lut + (threshold_luma(px[0], px[1], px[2]) > threshold ? kLutPlane : 0) + k * kLutRow;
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
      hue_sat_full(k, r[i], g[i], b[i], tr, tg, tb);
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

void selective_color(const std::array<float, 36> &adjust, bool relative, float &r, float &g, float &b) {
  const float c[3] = {r, g, b};
  const int hi = r >= g && r >= b ? 0 : g >= b ? 1 : 2;
  const int lo = r <= g && r <= b ? 0 : g <= b ? 1 : 2;
  const float mx = c[hi];
  const float mn = c[lo];
  const float mid = r + g + b - mx - mn;
  float w[9] = {};
  w[0] = hi == 0 ? mx - mid : 0.0f;
  w[1] = lo == 2 ? mid - mn : 0.0f;
  w[2] = hi == 1 ? mx - mid : 0.0f;
  w[3] = lo == 0 ? mid - mn : 0.0f;
  w[4] = hi == 2 ? mx - mid : 0.0f;
  w[5] = lo == 1 ? mid - mn : 0.0f;
  w[6] = mn > 0.5f ? (mn - 0.5f) * 2.0f : 0.0f;
  w[7] = std::max(0.0f, 1.0f - (std::fabs(mx - 0.5f) + std::fabs(mn - 0.5f)));
  w[8] = mx < 0.5f ? (0.5f - mx) * 2.0f : 0.0f;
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

struct AdjustConsts {
  Consts k;
};

AdjustMap::AdjustMap(const AdjustParams &params)
    : params_(params), table_(uses_lut(params.kind) && params.kind != AdjustKind::Threshold),
      consts_(std::make_shared<const AdjustConsts>(AdjustConsts{consts_of(params_)})) {
  if (table_) {
    const Consts &k = consts_->k;
    for (int ch = 0; ch < 3; ++ch) {
      for (int v = 0; v < 256; ++v) {
        values_[static_cast<std::size_t>(ch * 256 + v)] =
            channel_target(params_.kind, k, static_cast<std::uint8_t>(v), ch);
      }
    }
  }
}

void AdjustMap::apply(const std::uint8_t *rgb, float *out) const {
  if (table_) {
    out[0] = values_[rgb[0]];
    out[1] = values_[256 + std::size_t{rgb[1]}];
    out[2] = values_[512 + std::size_t{rgb[2]}];
    return;
  }
  adjust_target(params_, rgb, out);
}

void AdjustMap::apply_deep(const float *rgb, float *out) const {
  const float c[3] = {std::clamp(rgb[0], 0.0f, 1.0f), std::clamp(rgb[1], 0.0f, 1.0f), std::clamp(rgb[2], 0.0f, 1.0f)};
  target_of_deep(params_, consts_->k, c, out);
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

IRect apply_adjustment_deep(Raster &raster, Raster &low, const AdjustParams &params, ThreadPool &pool,
                            const Mask *mask) {
  // A sample with 16-bit alpha below 256 is only in the low plane's bounds, or only in a low tile (native.md §6.119).
  IRect region = intersect(unite(raster.bounds(), low.bounds()), raster.canvas());
  if (mask) {
    region = intersect(region, mask->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Consts k = consts_of(params);
  std::vector<std::pair<int, int>> slots;
  const TileRange tiles = tile_range(region);
  for (int ty = tiles.ty0; ty <= tiles.ty1; ++ty) {
    for (int tx = tiles.tx0; tx <= tiles.tx1; ++tx) {
      if ((raster.tile(tx, ty) || low.tile(tx, ty)) && (!mask || mask->tile(tx, ty))) {
        slots.emplace_back(tx, ty);
      }
    }
  }
  std::vector<TilePtr> hi_out(slots.size());
  std::vector<TilePtr> lo_out(slots.size());
  const TilePtr zero = make_zero_tile();
  pool.parallel_for(slots.size(), [&](std::size_t n) {
    const int tx = slots[n].first;
    const int ty = slots[n].second;
    const Tile &hi = raster.tile(tx, ty) ? *raster.tile(tx, ty) : *zero;
    const Tile &lo = low.tile(tx, ty) ? *low.tile(tx, ty) : hi;
    const MaskTile *m = mask ? mask->tile(tx, ty) : nullptr;
    const IRect local = local_of(intersect(raster.tile_rect(tx, ty), region), tx, ty);
    TilePtr h = clone_tile(hi);
    TilePtr l = clone_tile(lo);
    for (int y = local.y; y < local.y + local.h; ++y) {
      for (int x = local.x; x < local.x + local.w; ++x) {
        const std::size_t at = static_cast<std::size_t>(y) * kTileSize + static_cast<std::size_t>(x);
        const float cover = !m ? 1.0f : m->uniform >= 0 ? unorm8(static_cast<std::uint8_t>(m->uniform)) : unorm8(m->px[at]);
        if (cover <= 0.0f) {
          continue;
        }
        const std::uint8_t *hp = hi.px + at * 4;
        const std::uint8_t *lp = lo.px + at * 4;
        float c[3];
        for (int i = 0; i < 3; ++i) {
          c[i] = static_cast<float>((hp[i] << 8) | lp[i]) / 65535.0f;
        }
        float t[3];
        target_of_deep(params, k, c, t);
        for (int i = 0; i < 3; ++i) {
          const float v = std::clamp(store_value(c[i], t[i], cover), 0.0f, 1.0f);
          const unsigned w = static_cast<unsigned>(std::lround(v * 65535.0f));
          h->px[at * 4 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(w >> 8);
          l->px[at * 4 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(w & 255u);
        }
      }
    }
    update_tile_bounds(*h);
    update_tile_bounds(*l);
    hi_out[n] = std::move(h);
    lo_out[n] = std::move(l);
  });
  for (std::size_t n = 0; n < slots.size(); ++n) {
    raster.set_tile(slots[n].first, slots[n].second, std::move(hi_out[n]));
    low.set_tile(slots[n].first, slots[n].second, std::move(lo_out[n]));
  }
  return slots.empty() ? IRect{} : region;
}

AdjustParams composite_channel_only(const AdjustParams &params) {
  AdjustParams p = params;
  p.curves = {};
  p.channel_levels = {};
  return p;
}

float hue_range_weight(const std::array<int, 4> &bounds, float hue) {
  float r[4];
  hue_range_consts(bounds, r);
  return range_weight(r, hue);
}

const AdjustParams &grayscale_mixer() {
  static const AdjustParams params = [] {
    AdjustParams p;
    p.kind = AdjustKind::ChannelMixer;
    p.mixer = {30, 59, 11, 0, 30, 59, 11, 0, 30, 59, 11, 0};
    p.monochrome = true;
    return p;
  }();
  return params;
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
  const TileRange tiles = tile_range(region);
  for (int ty = tiles.ty0; ty <= tiles.ty1; ++ty) {
    for (int tx = tiles.tx0; tx <= tiles.tx1; ++tx) {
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

}
