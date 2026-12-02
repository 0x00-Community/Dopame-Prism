#include "harness.hpp"

#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/composite.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>

using namespace editor;

namespace {

struct Case {
  const char *mode;
  float cb;
  float cs;
  double expected;
};

const Case kCases[] = {
    {"normal", 0.2f, 0.6f, 0.6},        {"multiply", 0.2f, 0.6f, 0.12},    {"screen", 0.2f, 0.6f, 0.68},
    {"overlay", 0.2f, 0.6f, 0.24},      {"darken", 0.2f, 0.6f, 0.2},       {"lighten", 0.2f, 0.6f, 0.6},
    {"color-dodge", 0.2f, 0.6f, 0.5},   {"color-burn", 0.2f, 0.6f, 0.0},   {"hard-light", 0.2f, 0.6f, 0.36},
    {"soft-light", 0.2f, 0.6f, 0.2496}, {"difference", 0.2f, 0.6f, 0.4},   {"exclusion", 0.2f, 0.6f, 0.56},
    {"linear-dodge", 0.2f, 0.6f, 0.8},  {"normal", 0.8f, 0.3f, 0.3},       {"multiply", 0.8f, 0.3f, 0.24},
    {"screen", 0.8f, 0.3f, 0.86},       {"overlay", 0.8f, 0.3f, 0.72},     {"darken", 0.8f, 0.3f, 0.3},
    {"lighten", 0.8f, 0.3f, 0.8},       {"color-dodge", 0.8f, 0.3f, 1.0},  {"color-burn", 0.8f, 0.3f, 1.0 / 3.0},
    {"hard-light", 0.8f, 0.3f, 0.48},   {"soft-light", 0.8f, 0.3f, 0.736}, {"difference", 0.8f, 0.3f, 0.5},
    {"exclusion", 0.8f, 0.3f, 0.62},    {"linear-dodge", 0.8f, 0.3f, 1.0}, {"color-dodge", 0.0f, 0.7f, 0.0},
    {"color-dodge", 0.4f, 1.0f, 1.0},   {"color-burn", 1.0f, 0.2f, 1.0},   {"color-burn", 0.4f, 0.0f, 0.0},
    {"soft-light", 0.64f, 0.75f, 0.72}, {"overlay", 0.5f, 0.5f, 0.5},      {"hard-light", 0.7f, 0.5f, 0.7},
    {"color-burn", 0.5f, 0.8f, 0.375},  {"color-dodge", 0.3f, 0.4f, 0.5}};

}

TEST(blend_modes_w3c_points_opaque) {
  for (const Case &c : kCases) {
    BlendMode mode;
    REQUIRE(parse_blend_mode(c.mode, mode));
    CHECK_NEAR(blend_channel(mode, c.cb, c.cs), c.expected, 1e-5);
    float rgb[3] = {c.cb, c.cb, c.cb};
    float a = 1.0f;
    float src[3] = {c.cs, c.cs, c.cs};
    composite_pixel(mode, rgb, a, src, 1.0f);
    CHECK_NEAR(rgb[0], c.expected, 1e-5);
    CHECK_NEAR(a, 1.0, 1e-7);
    if (std::fabs(rgb[0] - c.expected) > 1e-5) {
      std::fprintf(stderr, "    mode %s cb=%g cs=%g\n", c.mode, c.cb, c.cs);
    }
  }
  CHECK_EQ(blend_mode_names().size(), static_cast<std::size_t>(27));
  BlendMode m;
  CHECK(!parse_blend_mode("pass-through", m));
  CHECK(parse_blend_mode("hue", m) && m == BlendMode::Hue);
}

TEST(blend_partial_alpha_formula) {
  float rgb[3] = {0.2f, 0.2f, 0.2f};
  float ab = 0.5f;
  float src[3] = {0.6f, 0.6f, 0.6f};
  composite_pixel(BlendMode::Multiply, rgb, ab, src, 0.5f);
  CHECK_NEAR(ab, 0.75, 1e-6);
  CHECK_NEAR(rgb[0], (0.5 * 0.36 + 0.5 * 0.2 * 0.5) / 0.75, 1e-6);
  float rgb2[3] = {0.0f, 0.0f, 0.0f};
  float a2 = 0.0f;
  float src2[3] = {0.9f, 0.1f, 0.4f};
  composite_pixel(BlendMode::Screen, rgb2, a2, src2, 0.25f);
  CHECK_NEAR(a2, 0.25, 1e-7);
  CHECK_NEAR(rgb2[0], 0.9, 1e-6);
  CHECK_NEAR(rgb2[2], 0.4, 1e-6);
  float rgb3[3] = {0.3f, 0.3f, 0.3f};
  float a3 = 0.0f;
  float src3[3] = {0.5f, 0.5f, 0.5f};
  composite_pixel(BlendMode::Normal, rgb3, a3, src3, 0.0f);
  CHECK_EQ(a3, 0.0f);
  CHECK_EQ(rgb3[0], 0.0f);
}

TEST(composite_region_bytes_known_values) {
  ThreadPool pool(2);
  Raster bottom(4, 4);
  Raster top(4, 4);
  fill_raw(bottom, {{51, 51, 51, 255}});
  fill_raw(top, {{153, 153, 153, 255}});
  std::uint8_t out[4 * 4 * 4];
  composite_region({{&bottom, 1.0f, BlendMode::Normal}, {&top, 1.0f, BlendMode::Multiply}}, {0, 0, 4, 4}, out, 16,
                   pool);
  CHECK_EQ(out[0], 31);
  CHECK_EQ(out[3], 255);
  composite_region({{&bottom, 1.0f, BlendMode::Normal}, {&top, 0.5f, BlendMode::Multiply}}, {0, 0, 4, 4}, out, 16,
                   pool);
  CHECK_EQ(out[0], 41);
  composite_region({{&bottom, 1.0f, BlendMode::Normal}, {&top, 1.0f, BlendMode::Screen}}, {1, 1, 2, 2}, out, 8, pool);
  CHECK_EQ(out[0], 173);
  Raster empty(4, 4);
  composite_region({{&empty, 1.0f, BlendMode::Normal}}, {0, 0, 4, 4}, out, 16, pool);
  CHECK_EQ(out[0], 0);
  CHECK_EQ(out[3], 0);
}

namespace {

using D3 = std::array<double, 3>;

double ref_lum(const D3 &c) { return 0.3 * c[0] + 0.59 * c[1] + 0.11 * c[2]; }

D3 ref_clip(D3 c) {
  const double l = ref_lum(c);
  const double n = std::min({c[0], c[1], c[2]});
  const double x = std::max({c[0], c[1], c[2]});
  if (n < 0.0) {
    for (double &v : c) {
      v = l - n > 0.0 && l > 0.0 ? l + (v - l) * l / (l - n) : l;
    }
  }
  if (x > 1.0) {
    for (double &v : c) {
      v = x - l > 0.0 && l < 1.0 ? l + (v - l) * (1.0 - l) / (x - l) : l;
    }
  }
  return c;
}

D3 ref_set_lum(const D3 &c, double l) {
  const double d = l - ref_lum(c);
  return ref_clip({c[0] + d, c[1] + d, c[2] + d});
}

double ref_sat(const D3 &c) { return std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]}); }

D3 ref_set_sat(const D3 &c, double s) {
  std::array<int, 3> i = {0, 1, 2};
  std::sort(i.begin(), i.end(), [&](int a, int b) { return c[a] < c[b]; });
  D3 out = {0.0, 0.0, 0.0};
  if (c[i[2]] > c[i[0]]) {
    out[i[1]] = (c[i[1]] - c[i[0]]) * s / (c[i[2]] - c[i[0]]);
    out[i[2]] = s;
  }
  return out;
}

double ref_screen(double x, double y) { return x + y - x * y; }

double ref_hard(double x, double y) { return y <= 0.5 ? x * 2.0 * y : ref_screen(x, 2.0 * y - 1.0); }

double ref_channel(const std::string &m, double b, double s) {
  if (m == "multiply") {
    return b * s;
  }
  if (m == "screen") {
    return ref_screen(b, s);
  }
  if (m == "overlay") {
    return ref_hard(s, b);
  }
  if (m == "darken") {
    return std::min(b, s);
  }
  if (m == "lighten") {
    return std::max(b, s);
  }
  if (m == "color-dodge") {
    return b == 0.0 ? 0.0 : s == 1.0 ? 1.0 : std::min(1.0, b / (1.0 - s));
  }
  if (m == "color-burn") {
    return b == 1.0 ? 1.0 : s == 0.0 ? 0.0 : 1.0 - std::min(1.0, (1.0 - b) / s);
  }
  if (m == "hard-light") {
    return ref_hard(b, s);
  }
  if (m == "soft-light") {
    if (s <= 0.5) {
      return b - (1.0 - 2.0 * s) * b * (1.0 - b);
    }
    const double d = b <= 0.25 ? ((16.0 * b - 12.0) * b + 4.0) * b : std::sqrt(b);
    return b + (2.0 * s - 1.0) * (d - b);
  }
  if (m == "difference") {
    return std::fabs(b - s);
  }
  if (m == "exclusion") {
    return b + s - 2.0 * b * s;
  }
  if (m == "linear-dodge") {
    return std::min(1.0, b + s);
  }
  if (m == "linear-burn") {
    return std::max(0.0, b + s - 1.0);
  }
  if (m == "vivid-light") {
    if (s <= 0.5) {
      return s == 0.0 ? 0.0 : 1.0 - std::min(1.0, (1.0 - b) / (2.0 * s));
    }
    return s == 1.0 ? 1.0 : std::min(1.0, b / (2.0 * (1.0 - s)));
  }
  if (m == "linear-light") {
    return std::clamp(b + 2.0 * s - 1.0, 0.0, 1.0);
  }
  if (m == "pin-light") {
    return s <= 0.5 ? std::min(b, 2.0 * s) : std::max(b, 2.0 * s - 1.0);
  }
  if (m == "hard-mix") {
    return b == 0.0 ? 0.0 : b == 1.0 ? 1.0 : (b + s >= 1.0 - 1e-9 ? 1.0 : 0.0);
  }
  if (m == "subtract") {
    return std::max(0.0, b - s);
  }
  if (m == "divide") {
    return s == 0.0 ? (b == 0.0 ? 0.0 : 1.0) : std::min(1.0, b / s);
  }
  return s;
}

D3 ref_blend(const std::string &m, const D3 &b, const D3 &s) {
  if (m == "darker-color") {
    return ref_lum(s) < ref_lum(b) - 1e-5 ? s : b;
  }
  if (m == "lighter-color") {
    return ref_lum(s) > ref_lum(b) + 1e-5 ? s : b;
  }
  if (m == "hue") {
    return ref_set_lum(ref_set_sat(s, ref_sat(b)), ref_lum(b));
  }
  if (m == "saturation") {
    return ref_set_lum(ref_set_sat(b, ref_sat(s)), ref_lum(b));
  }
  if (m == "color") {
    return ref_set_lum(s, ref_lum(b));
  }
  if (m == "luminosity") {
    return ref_set_lum(b, ref_lum(s));
  }
  return {ref_channel(m, b[0], s[0]), ref_channel(m, b[1], s[1]), ref_channel(m, b[2], s[2])};
}

const char *const kSpecialEight[] = {"color-burn",  "linear-burn",  "color-dodge", "linear-dodge",
                                     "vivid-light", "linear-light", "hard-mix",    "difference"};

bool ref_special(const std::string &m) {
  for (const char *s : kSpecialEight) {
    if (m == s) {
      return true;
    }
  }
  return false;
}

double ref_neutral(const std::string &m) {
  if (m == "color-burn" || m == "linear-burn") {
    return 1.0;
  }
  if (m == "vivid-light" || m == "linear-light") {
    return 0.5;
  }
  return 0.0;
}

std::array<double, 4> ref_composite(const std::string &m, const D3 &cb, double ab, const D3 &cs, double as,
                                    double fill) {
  std::array<double, 4> out{};
  if (fill < 1.0 && ref_special(m)) {
    D3 b;
    const double n = ref_neutral(m);
    for (int c = 0; c < 3; ++c) {
      b[c] = m == "hard-mix" ? std::clamp((cb[c] - fill * (1.0 - cs[c])) / (1.0 - fill), 0.0, 1.0)
                             : ref_channel(m, cb[c], n + (cs[c] - n) * fill);
    }
    const double alone = as * fill;
    const double ao = ab + (1.0 - ab) * alone;
    for (int c = 0; c < 3; ++c) {
      out[c] = ao > 0.0 ? (ab * (1.0 - as) * cb[c] + ab * as * b[c] + (1.0 - ab) * alone * cs[c]) / ao : 0.0;
    }
    out[3] = ao;
    return out;
  }
  const double a = as * fill;
  const D3 b = ref_blend(m, cb, cs);
  const double ao = a + ab * (1.0 - a);
  for (int c = 0; c < 3; ++c) {
    out[c] = ao > 0.0 ? (a * ((1.0 - ab) * cs[c] + ab * b[c]) + ab * cb[c] * (1.0 - a)) / ao : 0.0;
  }
  out[3] = ao;
  return out;
}

using Px = std::array<std::uint8_t, 4>;

struct Grid {
  std::vector<std::uint8_t> bottom;
  std::vector<std::uint8_t> top;
  int n = 0;
};

Grid blend_grid() {
  const Px backs[] = {{0, 0, 0, 255},     {255, 255, 255, 255}, {51, 128, 204, 255},
                      {230, 77, 26, 255}, {128, 128, 128, 255}, {10, 240, 120, 255}};
  const Px srcs[] = {{255, 0, 0, 255}, {64, 191, 128, 255},  {204, 204, 51, 255},
                     {0, 0, 0, 255},   {255, 255, 255, 255}, {128, 128, 128, 255}};
  const std::uint8_t back_alpha[] = {255, 128};
  const std::uint8_t src_alpha[] = {255, 153, 64};
  Grid g;
  for (const Px &b : backs) {
    for (const Px &s : srcs) {
      for (std::uint8_t ab : back_alpha) {
        for (std::uint8_t as : src_alpha) {
          g.bottom.insert(g.bottom.end(), {b[0], b[1], b[2], ab});
          g.top.insert(g.top.end(), {s[0], s[1], s[2], as});
          ++g.n;
        }
      }
    }
  }
  return g;
}

D3 rgb_of(const std::uint8_t *p) { return {p[0] / 255.0, p[1] / 255.0, p[2] / 255.0}; }

int grid_misses(const std::string &name, float opacity, float fill, bool deep, double *worst) {
  ThreadPool pool(2);
  const Grid g = blend_grid();
  BlendMode mode;
  if (!parse_blend_mode(name, mode)) {
    return -1;
  }
  Raster bottom(g.n, 1);
  Raster top(g.n, 1);
  write_pixels(bottom, 0, 0, g.bottom.data(), g.n, 1, static_cast<std::size_t>(g.n) * 4, pool);
  write_pixels(top, 0, 0, g.top.data(), g.n, 1, static_cast<std::size_t>(g.n) * 4, pool);
  CompositeLayer lb{&bottom, 1.0f, BlendMode::Normal};
  CompositeLayer lt{&top, opacity, mode};
  lt.fill = fill;
  if (deep) {
    lb.low = &bottom;
    lt.low = &top;
  }
  std::vector<std::uint8_t> out(static_cast<std::size_t>(g.n) * (deep ? 8 : 4));
  if (deep) {
    composite_region_deep({lb, lt}, {0, 0, g.n, 1}, out.data(), out.size(), pool);
  } else {
    composite_region({lb, lt}, {0, 0, g.n, 1}, out.data(), out.size(), pool);
  }
  int misses = 0;
  const double scale = deep ? 65535.0 : 255.0;
  for (int i = 0; i < g.n; ++i) {
    const std::uint8_t *b = g.bottom.data() + i * 4;
    const std::uint8_t *s = g.top.data() + i * 4;
    const std::array<double, 4> want =
        ref_composite(name, rgb_of(b), b[3] / 255.0, rgb_of(s), s[3] / 255.0 * opacity, fill);
    for (int c = 0; c < 4; ++c) {
      const double got = deep ? ((out[i * 8 + c] << 8) | out[i * 8 + 4 + c]) : out[i * 4 + c];
      const double diff = std::fabs(got - std::floor(want[c] * scale + 0.5));
      *worst = std::max(*worst, diff);
      if (diff > 1.0) {
        if (misses == 0) {
          std::fprintf(stderr, "    %s px %d ch %d got %g want %g\n", name.c_str(), i, c, got, want[c] * scale);
        }
        ++misses;
      }
    }
  }
  return misses;
}

}

TEST(every_blend_mode_matches_the_w3c_reference_at_8_and_16_bits) {
  for (const std::string &name : blend_mode_names()) {
    if (name == "dissolve") {
      continue;
    }
    double worst8 = 0.0;
    double worst16 = 0.0;
    CHECK_EQ(grid_misses(name, 1.0f, 1.0f, false, &worst8), 0);
    CHECK_EQ(grid_misses(name, 0.7f, 1.0f, false, &worst8), 0);
    CHECK_EQ(grid_misses(name, 1.0f, 1.0f, true, &worst16), 0);
    CHECK_EQ(grid_misses(name, 0.7f, 1.0f, true, &worst16), 0);
  }
}

TEST(special_eight_fill_pulls_the_source_toward_neutral_instead_of_coverage) {
  ThreadPool pool(2);
  for (const char *name : kSpecialEight) {
    double worst = 0.0;
    CHECK_EQ(grid_misses(name, 1.0f, 0.5f, false, &worst), 0);
    CHECK_EQ(grid_misses(name, 0.6f, 0.5f, false, &worst), 0);
    CHECK_EQ(grid_misses(name, 1.0f, 0.5f, true, &worst), 0);
    BlendMode mode;
    REQUIRE(parse_blend_mode(name, mode));
    Raster bottom(1, 1);
    Raster top(1, 1);
    fill_raw(bottom, {{90, 140, 200, 255}});
    fill_raw(top, {{200, 60, 160, 255}});
    std::uint8_t by_fill[4];
    std::uint8_t by_opacity[4];
    CompositeLayer lt{&top, 1.0f, mode};
    lt.fill = 0.5f;
    composite_region({{&bottom, 1.0f, BlendMode::Normal}, lt}, {0, 0, 1, 1}, by_fill, 4, pool);
    composite_region({{&bottom, 1.0f, BlendMode::Normal}, {&top, 0.5f, mode}}, {0, 0, 1, 1}, by_opacity, 4, pool);
    int apart = 0;
    for (int c = 0; c < 3; ++c) {
      apart = std::max(apart, std::abs(by_fill[c] - by_opacity[c]));
    }
    CHECK(apart > 2);
    if (apart <= 2) {
      std::fprintf(stderr, "    %s fill 50%% equals opacity 50%%\n", name);
    }
    Raster empty(1, 1);
    std::uint8_t alone[4];
    composite_region({{&empty, 1.0f, BlendMode::Normal}, lt}, {0, 0, 1, 1}, alone, 4, pool);
    CHECK_EQ(alone[3], 128);
    CHECK_EQ(alone[0], 200);
  }
  double worst = 0.0;
  CHECK_EQ(grid_misses("multiply", 1.0f, 0.5f, false, &worst), 0);
  CHECK_EQ(grid_misses("soft-light", 0.8f, 0.4f, true, &worst), 0);
}

TEST(dissolve_is_a_deterministic_function_of_document_coordinates) {
  ThreadPool pool(2);
  const int w = 300;
  const int h = 40;
  Raster bottom(w, h);
  Raster top(w, h);
  fill_raw(bottom, {{20, 40, 60, 255}});
  fill_raw(top, {{250, 120, 10, 128}});
  const std::vector<CompositeLayer> layers = {{&bottom, 1.0f, BlendMode::Normal}, {&top, 1.0f, BlendMode::Dissolve}};
  std::vector<std::uint8_t> whole(static_cast<std::size_t>(w) * h * 4);
  composite_region(layers, {0, 0, w, h}, whole.data(), static_cast<std::size_t>(w) * 4, pool);
  std::vector<std::uint8_t> part(static_cast<std::size_t>(100) * 10 * 4);
  composite_region(layers, {170, 13, 100, 10}, part.data(), 400, pool);
  int shown = 0;
  int wrong = 0;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::uint8_t *p = whole.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const bool expect = dissolve_noise(x, y) < 128.0f / 255.0f;
      const bool top_px = p[0] == 250 && p[1] == 120 && p[2] == 10 && p[3] == 255;
      const bool back_px = p[0] == 20 && p[1] == 40 && p[2] == 60 && p[3] == 255;
      wrong += expect ? !top_px : !back_px;
      shown += top_px;
      if (x >= 170 && x < 270 && y >= 13 && y < 23) {
        wrong += std::memcmp(p, part.data() + ((y - 13) * 100 + (x - 170)) * 4, 4) != 0;
      }
    }
  }
  CHECK_EQ(wrong, 0);
  CHECK(std::abs(shown - w * h / 2) < w * h / 20);
  CHECK_EQ(coord_hash(0, 0), 0u);
  CHECK(coord_hash(1, 0) != coord_hash(0, 1));
  std::vector<std::uint8_t> deep(static_cast<std::size_t>(w) * h * 8);
  std::vector<CompositeLayer> deep_layers = layers;
  deep_layers[0].low = &bottom;
  deep_layers[1].low = &top;
  composite_region_deep(deep_layers, {0, 0, w, h}, deep.data(), static_cast<std::size_t>(w) * 8, pool);
  int deep_wrong = 0;
  for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) {
    deep_wrong += deep[i * 8] != whole[i * 4];
  }
  CHECK_EQ(deep_wrong, 0);
}

TEST(hsl_clip_keeps_equal_channels_finite_outside_the_unit_range) {
  for (const float v : {-0.25f, -1e-7f, 1.0f + 1e-6f, 1.25f}) {
    float c[3] = {v, v, v};
    blend_clip_color(c);
    CHECK(std::isfinite(c[0]) && std::isfinite(c[1]) && std::isfinite(c[2]));
    CHECK_EQ(c[0], c[1]);
    CHECK_EQ(c[1], c[2]);
  }
  float out[3];
  const float grey[3] = {0.5f, 0.5f, 0.5f};
  blend_set_sat(grey, 0.75f, out);
  CHECK_EQ(out[0], 0.0f);
  CHECK_EQ(out[1], 0.0f);
  CHECK_EQ(out[2], 0.0f);
}
