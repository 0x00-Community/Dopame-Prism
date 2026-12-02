#include "harness.hpp"

#include "editor/document/args/adjust_args.hpp"
#include "editor/operators/adjust/adjust.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <vector>

using namespace editor;

namespace {

ThreadPool &pool() {
  static ThreadPool p(4);
  return p;
}

using Bytes = std::vector<std::uint8_t>;
using Px = std::array<int, 3>;

Raster raster_of(const std::vector<Px> &in, int plane_value = -1) {
  const int w = static_cast<int>(in.size());
  Bytes data(static_cast<std::size_t>(w) * 4);
  for (std::size_t i = 0; i < in.size(); ++i) {
    for (std::size_t c = 0; c < 3; ++c) {
      data[i * 4 + c] = static_cast<std::uint8_t>(plane_value >= 0 ? plane_value : in[i][c]);
    }
    data[i * 4 + 3] = 255;
  }
  Raster r(w, 1);
  write_pixels(r, 0, 0, data.data(), w, 1, static_cast<std::size_t>(w) * 4, pool());
  return r;
}

Bytes dump(const Raster &r) {
  Bytes out(static_cast<std::size_t>(r.width()) * static_cast<std::size_t>(r.height()) * 4);
  read_pixels(r, r.canvas(), out.data(), static_cast<std::size_t>(r.width()) * 4, pool());
  return out;
}

Px one(const AdjustParams &p, Px in) {
  Raster r = raster_of({in});
  apply_adjustment(r, p, pool());
  const Bytes out = dump(r);
  return {out[0], out[1], out[2]};
}

Px target(const AdjustParams &p, Px in) {
  const std::uint8_t rgb[3] = {static_cast<std::uint8_t>(in[0]), static_cast<std::uint8_t>(in[1]),
                               static_cast<std::uint8_t>(in[2])};
  float t[3];
  adjust_target(p, rgb, t);
  return {quantize8(t[0]), quantize8(t[1]), quantize8(t[2])};
}

std::array<std::uint8_t, 256> table(int (*f)(int)) {
  std::array<std::uint8_t, 256> t{};
  for (int i = 0; i < 256; ++i) {
    t[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(f(i));
  }
  return t;
}

AdjustParams curves(int (*master)(int)) {
  AdjustParams p;
  p.kind = AdjustKind::Curves;
  p.lut = table(master);
  return p;
}

AdjustParams hue_sat() {
  AdjustParams p;
  p.kind = AdjustKind::HueSaturation;
  return p;
}

int same(int v) { return v; }
int inverse(int v) { return 255 - v; }
int half(int v) { return v / 2; }
int lift(int v) { return std::min(255, v + 40); }

bool near(const Px &a, const Px &b, int tol = 1) {
  for (std::size_t i = 0; i < 3; ++i) {
    if (std::abs(a[i] - b[i]) > tol) {
      return false;
    }
  }
  return true;
}

std::vector<Px> sweep() {
  std::vector<Px> out;
  for (int i = 0; i < 300; ++i) {
    out.push_back({(i * 37) % 256, (i * 91 + 17) % 256, (i * 53 + 101) % 256});
  }
  for (int v = 0; v < 256; v += 15) {
    out.push_back({v, v, v});
  }
  return out;
}

std::vector<Px> deep_run(const AdjustParams &p, const std::vector<Px> &in, std::vector<Px> &lo_out) {
  Raster hi = raster_of(in);
  std::vector<Px> lows(in.size());
  for (std::size_t i = 0; i < in.size(); ++i) {
    lows[i] = in[i];
  }
  Raster lo = raster_of(lows);
  apply_adjustment_deep(hi, lo, p, pool());
  const Bytes h = dump(hi);
  const Bytes l = dump(lo);
  std::vector<Px> out(in.size());
  lo_out.assign(in.size(), {});
  for (std::size_t i = 0; i < in.size(); ++i) {
    for (std::size_t c = 0; c < 3; ++c) {
      out[i][c] = h[i * 4 + c];
      lo_out[i][c] = l[i * 4 + c];
    }
  }
  return out;
}

std::vector<AdjustParams> channel_cases() {
  std::vector<AdjustParams> out;
  AdjustParams c = curves(lift);
  c.curves[0] = {true, table(inverse), {}};
  c.curves[2] = {true, table(half), {}};
  out.push_back(c);
  AdjustParams l;
  l.kind = AdjustKind::Levels;
  l.gamma = 1.3f;
  l.channel_levels[0] = {40, 220, 0.7f, 10, 250};
  l.channel_levels[1] = {0, 128, 1.0f, 0, 255};
  out.push_back(l);
  AdjustParams h = hue_sat();
  h.hue = 15;
  h.ranges[0].saturation = -60;
  h.ranges[2].hue = 90;
  h.ranges[4].lightness = 40;
  h.ranges[5].lightness = -50;
  out.push_back(h);
  AdjustParams z = hue_sat();
  z.colorize = true;
  z.hue = 210;
  z.saturation = 60;
  z.lightness = -20;
  out.push_back(z);
  AdjustParams b;
  b.kind = AdjustKind::BlackWhite;
  b.tint = true;
  b.tint_color = {200, 120, 60};
  out.push_back(b);
  return out;
}

}

TEST(adjust_curves_per_channel_then_composite) {
  AdjustParams p = curves(same);
  p.curves[0] = {true, table(inverse), {}};
  p.curves[1] = {true, table(half), {}};
  CHECK((one(p, {10, 200, 30}) == Px{245, 100, 30}));
  p.lut = table(lift);
  CHECK((one(p, {10, 200, 30}) == Px{255, 140, 70}));
  CHECK((one(p, {250, 100, 0}) == Px{45, 90, 40}));
  p.lut = table(inverse);
  CHECK((one(p, {100, 100, 100}) == Px{100, 205, 155}));
  CHECK((target(p, {100, 100, 100}) == Px{100, 205, 155}));
  const Json wire = adjust_json(p);
  CHECK(wire.contains("lut_red") && wire.contains("lut_green") && !wire.contains("lut_blue"));
  const AdjustParams back = parse_adjust(wire);
  CHECK(back.curves[0].on && back.curves[1].on && !back.curves[2].on);
  CHECK((one(back, {100, 100, 100}) == Px{100, 205, 155}));
  Json bad = wire;
  bad.erase("lut_red");
  bad["points_red"] = Json::array({Json::array({0, 0}), Json::array({255, 255})});
  bool threw = false;
  try {
    parse_adjust(bad);
  } catch (...) {
    threw = true;
  }
  CHECK(threw);
}

TEST(adjust_levels_per_channel_then_composite) {
  AdjustParams p;
  p.kind = AdjustKind::Levels;
  p.channel_levels[0] = {50, 200, 1.0f, 0, 255};
  CHECK((one(p, {126, 126, 126}) == Px{129, 126, 126}));
  CHECK((one(p, {40, 210, 0}) == Px{0, 210, 0}));
  p.out_white = 128;
  CHECK((one(p, {126, 126, 126}) == Px{65, 63, 63}));
  p.out_white = 255;
  p.channel_levels[2] = {0, 255, 2.0f, 0, 255};
  CHECK((one(p, {0, 0, 64}) == Px{0, 0, 128}));
  p.channel_levels[1] = {0, 255, 1.0f, 255, 0};
  CHECK((one(p, {0, 64, 0}) == Px{0, 191, 0}));
  const Json wire = adjust_json(p);
  CHECK(wire.contains("green_out_black") && wire.contains("blue_gamma") && wire.contains("red_in_black"));
  CHECK_EQ(wire["red_in_white"].get<int>(), 200);
  const AdjustParams back = parse_adjust(wire);
  CHECK((one(back, {125, 64, 64}) == one(p, {125, 64, 64})));
  AdjustParams plain;
  plain.kind = AdjustKind::Levels;
  CHECK(!adjust_json(plain).contains("red_in_black"));
}

TEST(adjust_hue_ranges_weight_at_their_bounds) {
  const auto reds = kHueRangeDefaults[0];
  CHECK(hue_range_weight(reds, 315.0f) == 0.0f);
  CHECK(hue_range_weight(reds, 330.0f) == 0.5f);
  CHECK(hue_range_weight(reds, 345.0f) == 1.0f);
  CHECK(hue_range_weight(reds, 0.0f) == 1.0f);
  CHECK(hue_range_weight(reds, 15.0f) == 1.0f);
  CHECK(hue_range_weight(reds, 30.0f) == 0.5f);
  CHECK(hue_range_weight(reds, 45.0f) == 0.0f);
  CHECK(hue_range_weight(reds, 180.0f) == 0.0f);
  const auto yellows = kHueRangeDefaults[1];
  CHECK(hue_range_weight(yellows, 30.0f) == 0.5f);
  CHECK(hue_range_weight(yellows, 60.0f) == 1.0f);
  CHECK(hue_range_weight(yellows, 105.0f) == 0.0f);
  for (float h = 0.0f; h < 360.0f; h += 7.5f) {
    float sum = 0.0f;
    for (const auto &b : kHueRangeDefaults) {
      sum += hue_range_weight(b, h);
    }
    CHECK(std::fabs(sum - 1.0f) < 1e-5f);
  }
  CHECK(hue_range_weight({350, 10, 20, 30}, 0.0f) == 0.5f);
  CHECK(hue_range_weight({0, 0, 20, 20}, 0.0f) == 1.0f);
  CHECK(hue_range_weight({0, 0, 20, 20}, 20.0f) == 1.0f);
  CHECK(hue_range_weight({0, 0, 20, 20}, 21.0f) == 0.0f);
}

TEST(adjust_hue_saturation_ranges_golden) {
  AdjustParams p = hue_sat();
  p.ranges[0].saturation = -100;
  CHECK((one(p, {255, 0, 0}) == Px{128, 128, 128}));
  CHECK((one(p, {0, 255, 0}) == Px{0, 255, 0}));
  CHECK((one(p, {255, 255, 0}) == Px{255, 255, 0}));
  CHECK((one(p, {255, 128, 0}) == Px{192, 128, 63}));
  CHECK((one(p, {255, 0, 255}) == Px{255, 0, 255}));
  CHECK((one(p, {90, 90, 90}) == Px{90, 90, 90}));
  AdjustParams blue = hue_sat();
  blue.ranges[4].hue = 120;
  CHECK((one(blue, {0, 0, 255}) == Px{255, 0, 0}));
  CHECK((one(blue, {0, 255, 0}) == Px{0, 255, 0}));
  blue.ranges[4].hue = 0;
  blue.ranges[4].lightness = 100;
  CHECK((one(blue, {0, 0, 255}) == Px{255, 255, 255}));
  blue.ranges[4].lightness = 50;
  CHECK((one(blue, {0, 0, 200}) == Px{100, 100, 200}));
  blue.ranges[4].lightness = -100;
  CHECK((one(blue, {60, 60, 200}) == Px{60, 60, 60}));
  AdjustParams both = hue_sat();
  both.hue = 30;
  both.ranges[2].hue = 30;
  CHECK((one(both, {0, 255, 0}) == Px{0, 255, 255}));
  CHECK((one(both, {255, 0, 0}) == Px{255, 128, 0}));
  const Json wire = adjust_json(both);
  CHECK(wire.contains("greens_hue") && !wire.contains("reds_hue"));
  CHECK_EQ(wire["greens_from"].get<int>(), 75);
  AdjustParams moved = hue_sat();
  moved.ranges[3].bounds = {150, 170, 190, 200};
  CHECK(adjust_json(moved).contains("cyans_to"));
  CHECK((parse_adjust(adjust_json(moved)).ranges[3].bounds == std::array<int, 4>{150, 170, 190, 200}));
}

TEST(adjust_hue_saturation_colorize_golden) {
  AdjustParams p = hue_sat();
  p.colorize = true;
  p.saturation = 100;
  CHECK((one(p, {128, 128, 128}) == Px{255, 1, 1}));
  CHECK((one(p, {255, 0, 0}) == Px{255, 0, 0}));
  CHECK((one(p, {0, 0, 0}) == Px{0, 0, 0}));
  p.hue = 120;
  CHECK((one(p, {0, 0, 255}) == Px{0, 255, 0}));
  p.hue = 360;
  CHECK((one(p, {128, 128, 128}) == Px{255, 1, 1}));
  p.hue = 240;
  p.saturation = 50;
  p.lightness = 100;
  CHECK((one(p, {10, 80, 30}) == Px{255, 255, 255}));
  p.lightness = -50;
  CHECK((one(p, {255, 255, 255}) == Px{64, 64, 191}));
  p.lightness = 0;
  p.ranges[0].hue = 90;
  CHECK((one(p, {255, 255, 255}) == Px{255, 255, 255}));
  const Json wire = adjust_json(p);
  CHECK_EQ(wire["colorize"].get<int>(), 1);
  CHECK_EQ(wire["hue"].get<int>(), 240);
  bool threw = false;
  try {
    Json bad = wire;
    bad["saturation"] = -10;
    parse_adjust(bad);
  } catch (...) {
    threw = true;
  }
  CHECK(threw);
  CHECK(!adjust_json(hue_sat()).contains("colorize"));
}

TEST(adjust_black_white_tint_golden) {
  AdjustParams p;
  p.kind = AdjustKind::BlackWhite;
  p.tint = true;
  CHECK((one(p, {128, 128, 128}) == Px{141, 127, 95}));
  CHECK((one(p, {255, 255, 255}) == Px{255, 255, 255}));
  CHECK((one(p, {0, 0, 0}) == Px{0, 0, 0}));
  p.tint_color = {255, 0, 0};
  CHECK((one(p, {128, 128, 128}) == Px{255, 74, 74}));
  CHECK((one(p, {20, 20, 20}) == Px{67, 0, 0}));
  p.tint = false;
  CHECK((one(p, {128, 128, 128}) == Px{128, 128, 128}));
  p.tint = true;
  const Json wire = adjust_json(p);
  CHECK_EQ(wire["tint"].get<int>(), 1);
  CHECK_EQ(wire["tint_r"].get<int>(), 255);
  CHECK((parse_adjust(wire).tint_color == std::array<int, 3>{255, 0, 0}));
}

TEST(adjust_channel_kinds_match_their_formula_and_mask_uses_composite) {
  for (const AdjustParams &p : channel_cases()) {
    for (const Px &px : sweep()) {
      CHECK((one(p, px) == target(p, px)));
    }
    AdjustMap map(p);
    for (const Px &px : sweep()) {
      const std::uint8_t rgb[3] = {static_cast<std::uint8_t>(px[0]), static_cast<std::uint8_t>(px[1]),
                                   static_cast<std::uint8_t>(px[2])};
      float a[3];
      float b[3];
      map.apply(rgb, a);
      adjust_target(p, rgb, b);
      CHECK(a[0] == b[0] && a[1] == b[1] && a[2] == b[2]);
    }
  }
  AdjustParams c = channel_cases()[0];
  const AdjustParams grey = composite_channel_only(c);
  CHECK(!grey.curves[0].on && !grey.curves[2].on);
  CHECK((target(grey, {100, 100, 100}) == Px{140, 140, 140}));
}

TEST(adjust_channel_kinds_deep_follow_the_8bit_result) {
  for (const AdjustParams &p : channel_cases()) {
    std::vector<Px> lo;
    const std::vector<Px> in = sweep();
    const std::vector<Px> hi = deep_run(p, in, lo);
    for (std::size_t i = 0; i < in.size(); ++i) {
      const Px eight = target(p, in[i]);
      Px deep{};
      for (std::size_t c = 0; c < 3; ++c) {
        deep[c] = static_cast<int>(std::lround((hi[i][c] * 256 + lo[i][c]) / 257.0));
      }
      CHECK(near(deep, eight));
    }
  }
  AdjustParams p = curves(same);
  p.curves[0] = {true, table(inverse), {}};
  std::vector<Px> lo;
  Raster hi = raster_of({{100, 50, 50}});
  Raster low = raster_of({{128, 0, 0}});
  apply_adjustment_deep(hi, low, p, pool());
  const Bytes h = dump(hi);
  const Bytes l = dump(low);
  const int v = h[0] * 256 + l[0];
  const double want = (155.0 - (100.0 * 256 + 128) / 65535.0 * 255.0 + 100.0) / 255.0 * 65535.0;
  CHECK(std::abs(v - static_cast<int>(std::lround(want))) <= 1);
  CHECK_EQ(+h[1], 50);
  AdjustParams lv;
  lv.kind = AdjustKind::Levels;
  lv.channel_levels[0] = {0, 255, 2.0f, 0, 255};
  Raster hi2 = raster_of({{64, 64, 64}});
  Raster low2 = raster_of({{128, 128, 128}});
  apply_adjustment_deep(hi2, low2, lv, pool());
  const Bytes h2 = dump(hi2);
  const Bytes l2 = dump(low2);
  const double x = (64.0 * 256 + 128) / 65535.0;
  CHECK(std::abs(h2[0] * 256 + l2[0] - static_cast<int>(std::lround(std::sqrt(x) * 65535.0))) <= 1);
  CHECK_EQ(h2[1] * 256 + l2[1], 64 * 256 + 128);
}
