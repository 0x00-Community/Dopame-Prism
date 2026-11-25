#include "harness.hpp"

#include "editor/operators/blend.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <cmath>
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
  CHECK_EQ(blend_mode_names().size(), static_cast<std::size_t>(13));
  BlendMode m;
  CHECK(!parse_blend_mode("hue", m));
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
