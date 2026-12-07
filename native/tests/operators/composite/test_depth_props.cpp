#include "harness.hpp"

#include "editor/base/tile_store.hpp"
#include "editor/model/blend_mode.hpp"
#include "editor/operators/adjust/adjust.hpp"
#include "editor/operators/composite/composite.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/paint/gradient.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cstdlib>
#include <random>
#include <set>
#include <vector>

using namespace editor;

namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr int kW = 61;
constexpr int kH = 37;

ThreadPool &pool() {
  static ThreadPool p(4);
  return p;
}

Bytes random_plane(std::mt19937 &rng, bool opaque) {
  Bytes b(static_cast<std::size_t>(kW) * kH * 4);
  for (std::size_t i = 0; i < b.size(); ++i) {
    b[i] = static_cast<std::uint8_t>(rng());
    if (opaque && i % 4 == 3) {
      b[i] = 255;
    }
  }
  return b;
}

Raster raster_from(const Bytes &b, bool plane) {
  Raster r(kW, kH);
  if (plane) {
    write_plane(r, 0, 0, b.data(), kW, kH, static_cast<std::size_t>(kW) * 4, pool());
  } else {
    write_pixels(r, 0, 0, b.data(), kW, kH, static_cast<std::size_t>(kW) * 4, pool());
  }
  return r;
}

Bytes dump(const Raster &r) {
  Bytes out(static_cast<std::size_t>(kW) * kH * 4);
  read_pixels(r, r.canvas(), out.data(), static_cast<std::size_t>(kW) * 4, pool());
  return out;
}

int to8(int hi, int lo) { return (hi * 256 + lo + 128) / 257; }

AdjustParams random_adjust(AdjustKind kind, std::mt19937 &rng) {
  auto pick = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
  AdjustParams p;
  p.kind = kind;
  switch (kind) {
  case AdjustKind::Levels:
    p.in_black = pick(0, 60);
    p.in_white = pick(190, 255);
    p.gamma = static_cast<float>(pick(50, 200)) / 100.0f;
    p.out_black = pick(0, 40);
    p.out_white = pick(210, 255);
    break;
  case AdjustKind::Curves: {
    std::vector<int> ys = {pick(0, 40), pick(40, 120), pick(120, 210), pick(210, 255)};
    std::sort(ys.begin(), ys.end());
    p.points = {{0, ys[0]}, {64, ys[1]}, {192, ys[2]}, {255, ys[3]}};
    for (int i = 0; i < 256; ++i) {
      const int seg = std::min(2, i / 86);
      const int x0 = seg == 0 ? 0 : seg == 1 ? 64 : 192;
      const int x1 = seg == 0 ? 64 : seg == 1 ? 192 : 255;
      const int y0 = p.points[static_cast<std::size_t>(seg)][1];
      const int y1 = p.points[static_cast<std::size_t>(seg) + 1][1];
      const int xi = std::clamp(i, x0, x1);
      p.lut[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(y0 + (y1 - y0) * (xi - x0) / std::max(1, x1 - x0));
    }
    break;
  }
  case AdjustKind::BrightnessContrast:
    p.brightness = pick(-100, 100);
    p.contrast = pick(-50, 80);
    break;
  case AdjustKind::Exposure:
    p.exposure = static_cast<float>(pick(-200, 200)) / 100.0f;
    p.offset = static_cast<float>(pick(-10, 10)) / 100.0f;
    p.exposure_gamma = static_cast<float>(pick(70, 140)) / 100.0f;
    break;
  case AdjustKind::HueSaturation:
    p.hue = pick(-180, 180);
    p.saturation = pick(-100, 100);
    p.lightness = pick(-60, 60);
    break;
  case AdjustKind::ChannelMixer:
    for (int &v : p.mixer) {
      v = pick(-50, 150);
    }
    break;
  default:
    break;
  }
  return p;
}

struct DepthDiff {
  int max = 0;
  long changed = 0;
};

DepthDiff adjust_depth_diff(const AdjustParams &p, const Bytes &src) {
  Raster eight = raster_from(src, false);
  apply_adjustment(eight, p, pool());
  Raster hi = raster_from(src, false);
  Raster lo = raster_from(src, true);
  apply_adjustment_deep(hi, lo, p, pool());
  const Bytes a = dump(eight);
  const Bytes h = dump(hi);
  const Bytes l = dump(lo);
  DepthDiff d;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (src[i / 4 * 4 + 3] == 0) {
      continue;
    }
    const int diff = std::abs(to8(h[i], l[i]) - a[i]);
    d.max = std::max(d.max, diff);
    d.changed += a[i] != src[i];
  }
  return d;
}

}

TEST(depth_property_adjustments_agree_between_8_and_16_bits) {
  struct Case {
    AdjustKind kind;
    int tolerance;
  };
  // 8-bit Levels rounds to a whole level after each of its three stages, as Photoshop does (native.md §6.116); the
  // toe's slope (up to about 4 levels per level) turns the half-level rounding of the input stage into 2 levels.
  const Case cases[] = {{AdjustKind::Invert, 0},        {AdjustKind::Desaturate, 1},
                        {AdjustKind::Levels, 2},        {AdjustKind::Curves, 1},
                        {AdjustKind::BrightnessContrast, 1}, {AdjustKind::Exposure, 1},
                        {AdjustKind::HueSaturation, 1}, {AdjustKind::ChannelMixer, 1}};
  std::mt19937 rng(387);
  for (const Case &c : cases) {
    int worst = 0;
    long changed = 0;
    for (int round = 0; round < 12; ++round) {
      const AdjustParams p = random_adjust(c.kind, rng);
      const DepthDiff d = adjust_depth_diff(p, random_plane(rng, round % 2 == 0));
      worst = std::max(worst, d.max);
      changed += d.changed;
    }
    CHECK(worst <= c.tolerance);
    CHECK(changed > 0);
  }
}

TEST(depth_property_invert_is_an_involution_in_16_bits) {
  std::mt19937 rng(11);
  const Bytes hi_src = random_plane(rng, true);
  const Bytes lo_src = random_plane(rng, true);
  Raster hi = raster_from(hi_src, false);
  Raster lo = raster_from(lo_src, true);
  AdjustParams p;
  p.kind = AdjustKind::Invert;
  apply_adjustment_deep(hi, lo, p, pool());
  const Bytes once = dump(hi);
  apply_adjustment_deep(hi, lo, p, pool());
  CHECK(dump(hi) == hi_src);
  CHECK(dump(lo) == lo_src);
  CHECK(once != hi_src);
}

TEST(depth_property_identity_adjustments_keep_16_bit_values) {
  std::mt19937 rng(12);
  const Bytes hi_src = random_plane(rng, true);
  const Bytes lo_src = random_plane(rng, true);
  for (AdjustKind kind : {AdjustKind::Levels, AdjustKind::BrightnessContrast, AdjustKind::Exposure,
                          AdjustKind::HueSaturation, AdjustKind::ChannelMixer}) {
    Raster hi = raster_from(hi_src, false);
    Raster lo = raster_from(lo_src, true);
    AdjustParams p;
    p.kind = kind;
    apply_adjustment_deep(hi, lo, p, pool());
    const Bytes h = dump(hi);
    const Bytes l = dump(lo);
    int worst = 0;
    for (std::size_t i = 0; i < h.size(); ++i) {
      worst = std::max(worst, std::abs((h[i] * 256 + l[i]) - (hi_src[i] * 256 + lo_src[i])));
    }
    CHECK(worst <= 1);
  }
}

TEST(depth_property_16_bit_levels_keep_more_steps_than_8_bit) {
  Bytes hi_src(static_cast<std::size_t>(kW) * kH * 4);
  Bytes lo_src(hi_src.size());
  const int n = kW * kH;
  for (int i = 0; i < n; ++i) {
    const int v = static_cast<int>(static_cast<long>(i) * 8191 / (n - 1)) + 4096;
    for (int c = 0; c < 4; ++c) {
      hi_src[static_cast<std::size_t>(i) * 4 + static_cast<std::size_t>(c)] = static_cast<std::uint8_t>(c == 3 ? 255 : v >> 8);
      lo_src[static_cast<std::size_t>(i) * 4 + static_cast<std::size_t>(c)] = static_cast<std::uint8_t>(c == 3 ? 255 : v & 255);
    }
  }
  AdjustParams p;
  p.kind = AdjustKind::Levels;
  p.in_black = 16;
  p.in_white = 48;
  p.gamma = 1.4f;
  Raster eight = raster_from(hi_src, false);
  apply_adjustment(eight, p, pool());
  Raster hi = raster_from(hi_src, false);
  Raster lo = raster_from(lo_src, true);
  apply_adjustment_deep(hi, lo, p, pool());
  const Bytes a = dump(eight);
  const Bytes h = dump(hi);
  const Bytes l = dump(lo);
  std::set<int> steps8;
  std::set<int> steps16;
  int last = -1;
  bool monotonic = true;
  for (int i = 0; i < n; ++i) {
    const std::size_t k = static_cast<std::size_t>(i) * 4;
    steps8.insert(a[k]);
    const int v = h[k] * 256 + l[k];
    steps16.insert(v);
    monotonic = monotonic && v >= last;
    last = v;
  }
  CHECK(monotonic);
  CHECK(steps16.size() >= steps8.size() * 8);
}

TEST(depth_property_gradient_agrees_between_8_and_16_bits) {
  std::mt19937 rng(13);
  auto pick = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
  int worst = 0;
  for (int round = 0; round < 16; ++round) {
    GradientParams g;
    g.kind = static_cast<GradientKind>(round % 5);
    g.x0 = static_cast<float>(pick(0, kW));
    g.y0 = static_cast<float>(pick(0, kH));
    g.x1 = static_cast<float>(pick(0, kW));
    g.y1 = static_cast<float>(pick(0, kH)) + 0.5f;
    g.from = {{static_cast<std::uint8_t>(pick(0, 255)), static_cast<std::uint8_t>(pick(0, 255)),
               static_cast<std::uint8_t>(pick(0, 255)), static_cast<std::uint8_t>(pick(0, 255))}};
    g.to = {{static_cast<std::uint8_t>(pick(0, 255)), static_cast<std::uint8_t>(pick(0, 255)),
             static_cast<std::uint8_t>(pick(0, 255)), static_cast<std::uint8_t>(pick(0, 255))}};
    g.color_stops = two_color_stops(g.from, g.to);
    g.alpha_stops = two_alpha_stops(g.from[3] / 255.0f, g.to[3] / 255.0f);
    g.opacity = static_cast<float>(pick(30, 100)) / 100.0f;
    g.blend = round % 3 == 0 ? BlendMode::Multiply : BlendMode::Normal;
    const Bytes src = random_plane(rng, round % 2 == 0);
    Raster eight = raster_from(src, false);
    apply_gradient(eight, g, pool());
    Raster hi = raster_from(src, false);
    Raster lo = raster_from(src, true);
    apply_gradient_deep(hi, lo, g, pool());
    const Bytes a = dump(eight);
    const Bytes h = dump(hi);
    const Bytes l = dump(lo);
    for (std::size_t i = 0; i < a.size(); ++i) {
      if (a[i / 4 * 4 + 3] == 0) {
        continue;
      }
      worst = std::max(worst, std::abs(to8(h[i], l[i]) - a[i]));
    }
  }
  CHECK(worst <= 1);
}

TEST(depth_property_composite_agrees_between_8_and_16_bits_for_every_blend_mode) {
  std::mt19937 rng(14);
  const Bytes bottom_px = random_plane(rng, false);
  const Bytes top_px = random_plane(rng, false);
  const Raster bottom = raster_from(bottom_px, false);
  const Raster top = raster_from(top_px, false);
  const Raster bottom_lo = raster_from(bottom_px, true);
  const Raster top_lo = raster_from(top_px, true);
  int worst_all = 0;
  for (const std::string &name : blend_mode_names()) {
    BlendMode mode = BlendMode::Normal;
    REQUIRE(parse_blend_mode(name, mode));
    if (mode == BlendMode::Dissolve) {
      continue;
    }
    const float opacity = static_cast<float>(std::uniform_int_distribution<int>(20, 100)(rng)) / 100.0f;
    std::vector<CompositeLayer> layers = {{&bottom, 1.0f, BlendMode::Normal}, {&top, opacity, mode}};
    Bytes eight(static_cast<std::size_t>(kW) * kH * 4);
    composite_region(layers, {0, 0, kW, kH}, eight.data(), static_cast<std::size_t>(kW) * 4, pool());
    layers[0].low = &bottom_lo;
    layers[1].low = &top_lo;
    Bytes deep(static_cast<std::size_t>(kW) * kH * 8);
    composite_region_deep(layers, {0, 0, kW, kH}, deep.data(), static_cast<std::size_t>(kW) * 8, pool());
    int worst = 0;
    for (std::size_t p = 0; p < static_cast<std::size_t>(kW) * kH; ++p) {
      if (eight[p * 4 + 3] == 0) {
        continue;
      }
      for (std::size_t c = 0; c < 4; ++c) {
        worst = std::max(worst, std::abs(to8(deep[p * 8 + c], deep[p * 8 + 4 + c]) - eight[p * 4 + c]));
      }
    }
    worst_all = std::max(worst_all, worst);
  }
  CHECK(worst_all <= 1);
}
