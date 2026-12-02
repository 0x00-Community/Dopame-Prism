#include "harness.hpp"

#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/paint/brush.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <array>
#include <cmath>
#include <random>

using namespace editor;

namespace {

ThreadPool &pool() {
  static ThreadPool p(4);
  return p;
}

std::array<int, 4> px(const Raster &r, int x, int y) {
  const std::uint8_t *p = r.pixel(x, y);
  if (!p) {
    return {0, 0, 0, 0};
  }
  return {p[0], p[1], p[2], p[3]};
}

StrokeParams dab(float x, float y, float size, float hardness) {
  StrokeParams s;
  s.color = {{255, 0, 0}};
  s.size = size;
  s.hardness = hardness;
  s.dabs = {x, y};
  return s;
}

std::vector<std::uint8_t> dump(const Raster &r) {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(r.width()) * r.height() * 4);
  read_pixels(r, r.canvas(), out.data(), static_cast<std::size_t>(r.width()) * 4, pool());
  return out;
}

void reference_stroke(std::vector<std::uint8_t> &img, int w, int h, const StrokeParams &p) {
  float r = brush_radius(p.size);
  float inner = brush_inner(r, p.hardness);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      if (p.has_clip && (x < p.clip.x || x >= p.clip.right() || y < p.clip.y || y >= p.clip.bottom())) {
        continue;
      }
      float prod = 1.0f;
      for (std::size_t i = 0; i + 1 < p.dabs.size(); i += 2) {
        float dx = (static_cast<float>(x) + 0.5f) - p.dabs[i];
        float dy = (static_cast<float>(y) + 0.5f) - p.dabs[i + 1];
        float d = std::sqrt(dx * dx + dy * dy) / r;
        prod = prod * (1.0f - p.flow * brush_falloff(d, inner));
      }
      float s = (1.0f - prod) * p.opacity;
      if (s == 0.0f) {
        continue;
      }
      std::uint8_t *q = img.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      float al = unorm8(q[3]);
      if (p.eraser) {
        q[3] = quantize8(al * (1.0f - s));
        continue;
      }
      float a = s + al * (1.0f - s);
      for (int c = 0; c < 3; ++c) {
        float cb = unorm8(p.color[static_cast<std::size_t>(c)]);
        float cl = unorm8(q[c]);
        q[c] = quantize8(a > 0.0f ? (cb * s + cl * al * (1.0f - s)) / a : 0.0f);
      }
      q[3] = quantize8(a);
    }
  }
}

}

TEST(quantize_roundtrips_every_byte) {
  bool ok = true;
  for (int v = 0; v < 256; ++v) {
    ok = ok && quantize8(unorm8(static_cast<std::uint8_t>(v))) == v;
  }
  CHECK(ok);
  CHECK_EQ(quantize8(-0.5f), 0);
  CHECK_EQ(quantize8(2.0f), 255);
  CHECK_EQ(quantize8(0.5f), 128);
}

TEST(brush_radius_and_inner) {
  CHECK_EQ(brush_radius(20.0f), 10.0f);
  CHECK_EQ(brush_radius(0.2f), 0.5f);
  CHECK_EQ(brush_inner(10.0f, 0.5f), 0.5f);
  CHECK_NEAR(brush_inner(10.0f, 1.0f), 0.9, 1e-6);
  CHECK_EQ(brush_inner(0.5f, 1.0f), 0.0f);
  CHECK_EQ(brush_falloff(1.0f, 0.5f), 0.0f);
  CHECK_EQ(brush_falloff(0.5f, 0.5f), 1.0f);
  CHECK_EQ(brush_falloff(0.75f, 0.5f), 0.5f);
}

TEST(brush_golden_hardness_0) {
  Raster r(64, 32);
  IRect rect = apply_stroke(r, dab(10.5f, 10.5f, 20.0f, 0.0f), pool());
  CHECK(rect == (IRect{0, 0, 21, 21}));
  CHECK(px(r, 10, 10) == (std::array<int, 4>{255, 0, 0, 255}));
  CHECK(px(r, 12, 10) == (std::array<int, 4>{255, 0, 0, 228}));
  CHECK(px(r, 15, 10) == (std::array<int, 4>{255, 0, 0, 128}));
  CHECK(px(r, 18, 10) == (std::array<int, 4>{255, 0, 0, 27}));
  CHECK(px(r, 20, 10) == (std::array<int, 4>{0, 0, 0, 0}));
  CHECK(px(r, 10, 15) == (std::array<int, 4>{255, 0, 0, 128}));
}

TEST(brush_golden_hardness_half_and_one) {
  Raster half(64, 32);
  apply_stroke(half, dab(11.0f, 10.5f, 20.0f, 0.5f), pool());
  CHECK(px(half, 13, 10) == (std::array<int, 4>{255, 0, 0, 255}));
  CHECK(px(half, 16, 10) == (std::array<int, 4>{255, 0, 0, 248}));
  CHECK(px(half, 18, 10) == (std::array<int, 4>{255, 0, 0, 128}));
  CHECK(px(half, 21, 10) == (std::array<int, 4>{0, 0, 0, 0}));
  Raster hard(64, 32);
  apply_stroke(hard, dab(10.5f, 10.5f, 20.0f, 1.0f), pool());
  CHECK(px(hard, 18, 10) == (std::array<int, 4>{255, 0, 0, 255}));
  CHECK(px(hard, 10, 2) == (std::array<int, 4>{255, 0, 0, 255}));
  CHECK(px(hard, 20, 10) == (std::array<int, 4>{0, 0, 0, 0}));
}

TEST(brush_flow_opacity_and_order_independence) {
  Raster one(32, 32);
  StrokeParams p = dab(10.5f, 10.5f, 20.0f, 1.0f);
  p.flow = 0.5f;
  apply_stroke(one, p, pool());
  CHECK_EQ(px(one, 10, 10)[3], 128);
  Raster two(32, 32);
  p.dabs = {10.5f, 10.5f, 10.5f, 10.5f};
  apply_stroke(two, p, pool());
  CHECK_EQ(px(two, 10, 10)[3], 191);
  Raster op(32, 32);
  StrokeParams q = dab(10.5f, 10.5f, 20.0f, 1.0f);
  q.opacity = 0.5f;
  apply_stroke(op, q, pool());
  CHECK_EQ(px(op, 10, 10)[3], 128);

  StrokeParams ab = dab(0, 0, 23.0f, 0.3f);
  ab.flow = 0.37f;
  ab.opacity = 0.81f;
  ab.color = {{30, 140, 220}};
  ab.dabs = {12.3f, 14.7f, 19.9f, 11.2f};
  StrokeParams ba = ab;
  ba.dabs = {19.9f, 11.2f, 12.3f, 14.7f};
  Raster r1(40, 30);
  Raster r2(40, 30);
  fill_raw(r1, {{200, 50, 10, 120}});
  fill_raw(r2, {{200, 50, 10, 120}});
  apply_stroke(r1, ab, pool());
  apply_stroke(r2, ba, pool());
  CHECK(dump(r1) == dump(r2));
}

TEST(brush_over_existing_color_and_eraser) {
  Raster r(32, 32);
  fill_raw(r, {{255, 0, 0, 255}});
  StrokeParams blue = dab(10.5f, 10.5f, 20.0f, 1.0f);
  blue.color = {{0, 0, 255}};
  blue.opacity = 0.5f;
  apply_stroke(r, blue, pool());
  CHECK(px(r, 10, 10) == (std::array<int, 4>{128, 0, 128, 255}));
  CHECK(px(r, 25, 25) == (std::array<int, 4>{255, 0, 0, 255}));

  Raster e(32, 32);
  fill_raw(e, {{255, 0, 0, 255}});
  StrokeParams half = dab(10.5f, 10.5f, 20.0f, 1.0f);
  half.eraser = true;
  half.opacity = 0.5f;
  apply_stroke(e, half, pool());
  CHECK(px(e, 10, 10) == (std::array<int, 4>{255, 0, 0, 128}));
  StrokeParams full = dab(10.5f, 10.5f, 20.0f, 1.0f);
  full.eraser = true;
  apply_stroke(e, full, pool());
  CHECK(px(e, 10, 10) == (std::array<int, 4>{255, 0, 0, 0}));
  CHECK(px(e, 25, 25) == (std::array<int, 4>{255, 0, 0, 255}));
}

TEST(brush_zero_coverage_is_bit_identical_and_clip_respected) {
  Raster r(64, 32);
  fill_raw(r, {{10, 20, 30, 0}});
  StrokeParams p = dab(10.5f, 10.5f, 20.0f, 1.0f);
  p.has_clip = true;
  p.clip = {0, 0, 10, 32};
  IRect rect = apply_stroke(r, p, pool());
  CHECK(rect == (IRect{0, 0, 10, 21}));
  CHECK(px(r, 9, 10) == (std::array<int, 4>{255, 0, 0, 255}));
  CHECK(px(r, 10, 10) == (std::array<int, 4>{10, 20, 30, 0}));
  CHECK(px(r, 40, 10) == (std::array<int, 4>{10, 20, 30, 0}));
  StrokeParams none = dab(10.5f, 10.5f, 20.0f, 1.0f);
  none.opacity = 0.0f;
  CHECK(apply_stroke(r, none, pool()).empty());
}

TEST(brush_tiled_parallel_matches_reference) {
  const int w = 700;
  const int h = 530;
  std::mt19937 rng(1234);
  std::uniform_real_distribution<float> ux(-20.0f, 720.0f);
  std::uniform_real_distribution<float> uy(-20.0f, 550.0f);
  for (int round = 0; round < 3; ++round) {
    StrokeParams p;
    p.eraser = round == 2;
    p.color = {{static_cast<std::uint8_t>(40 * round), 200, 77}};
    p.size = 37.0f + 20.0f * round;
    p.hardness = 0.6f - 0.25f * round;
    p.flow = 0.7f;
    p.opacity = 0.9f;
    if (round == 1) {
      p.has_clip = true;
      p.clip = {100, 50, 400, 300};
    }
    for (int i = 0; i < 80; ++i) {
      p.dabs.push_back(ux(rng));
      p.dabs.push_back(uy(rng));
    }
    Raster r(w, h);
    fill_raw(r, {{90, 60, 30, 100}});
    std::vector<std::uint8_t> expected = dump(r);
    apply_stroke(r, p, pool());
    reference_stroke(expected, w, h, p);
    CHECK(dump(r) == expected);
  }
}

TEST(brush_dab_shapes_scale_size_flow_and_tip_per_dab) {
  auto covered = [](const Raster &r) {
    int n = 0;
    for (int y = 0; y < r.height(); ++y) {
      for (int x = 0; x < r.width(); ++x) {
        n += px(r, x, y)[3] > 0;
      }
    }
    return n;
  };
  Raster full(48, 48);
  StrokeParams p = dab(24.0f, 24.0f, 32.0f, 1.0f);
  apply_stroke(full, p, pool());
  Raster half(48, 48);
  p.shapes = {0.5f, 0.5f, 0.0f, 1.0f};
  apply_stroke(half, p, pool());
  const double ratio = static_cast<double>(covered(half)) / covered(full);
  CHECK(ratio > 0.2 && ratio < 0.3);
  CHECK_EQ(px(half, 24, 24)[3], 128);
  Raster flat(48, 48);
  StrokeParams q = dab(24.0f, 24.0f, 32.0f, 1.0f);
  q.roundness = 0.25f;
  q.shapes = {1.0f, 1.0f, 90.0f, 1.0f};
  apply_stroke(flat, q, pool());
  CHECK(px(flat, 24, 10)[3] > 0);
  CHECK_EQ(px(flat, 10, 24)[3], 0);
  Raster same(48, 48);
  StrokeParams s = dab(24.0f, 24.0f, 32.0f, 0.4f);
  Raster plain(48, 48);
  apply_stroke(plain, s, pool());
  s.shapes = {1.0f, 1.0f, 0.0f, 1.0f};
  apply_stroke(same, s, pool());
  CHECK(dump(same) == dump(plain));
}

TEST(brush_dab_opacity_is_a_per_dab_ceiling) {
  auto alpha = [](std::vector<float> dabs, std::vector<float> opacity, float flow) {
    Raster r(48, 48);
    StrokeParams p = dab(24.0f, 24.0f, 32.0f, 1.0f);
    p.dabs = std::move(dabs);
    p.flow = flow;
    p.opacities = std::move(opacity);
    apply_stroke(r, p, pool());
    return px(r, 24, 24)[3];
  };
  CHECK_EQ(alpha({24, 24}, {0.5f}, 1.0f), 128);
  CHECK_EQ(alpha({24, 24, 24, 24, 24, 24}, {0.5f, 0.5f, 0.5f}, 1.0f), 128);
  CHECK_EQ(alpha({24, 24, 24, 24}, {1.0f, 0.5f}, 1.0f), 255);
  CHECK_EQ(alpha({24, 24, 24, 24}, {0.5f, 1.0f}, 1.0f), 255);
  CHECK_EQ(alpha({24, 24, 24, 24}, {0.5f, 0.5f}, 0.5f), 96);
  CHECK_EQ(alpha({24, 24, 24, 24}, {0.25f, 0.75f}, 1.0f), 191);
  Raster plain(64, 48);
  StrokeParams s = dab(20.0f, 24.0f, 30.0f, 0.3f);
  s.dabs = {20, 24, 27, 24, 34, 25, 41, 23};
  s.flow = 0.6f;
  apply_stroke(plain, s, pool());
  Raster same(64, 48);
  s.opacities = {1.0f, 1.0f, 1.0f, 1.0f};
  apply_stroke(same, s, pool());
  CHECK(dump(same) == dump(plain));
}

TEST(brush_sampled_tip_paints_its_image_scaled_and_rotated) {
  auto stroke = [](std::vector<std::uint8_t> tip, int w, int h, float angle) {
    Raster r(64, 64);
    StrokeParams p = dab(32.0f, 32.0f, 40.0f, 1.0f);
    p.tip = std::move(tip);
    p.tip_w = w;
    p.tip_h = h;
    p.angle = angle;
    apply_stroke(r, p, pool());
    return r;
  };
  const Raster square = stroke(std::vector<std::uint8_t>(64, 255), 8, 8, 0.0f);
  CHECK_EQ(px(square, 32, 32)[3], 255);
  CHECK_EQ(px(square, 49, 49)[3], 255);
  CHECK_EQ(px(square, 14, 14)[3], 255);
  CHECK_EQ(px(square, 56, 32)[3], 0);
  Raster round(64, 64);
  apply_stroke(round, dab(32.0f, 32.0f, 40.0f, 1.0f), pool());
  CHECK_EQ(px(round, 49, 49)[3], 0);
  const Raster diamond = stroke(std::vector<std::uint8_t>(64, 255), 8, 8, 45.0f);
  CHECK_EQ(px(diamond, 49, 49)[3], 0);
  CHECK_EQ(px(diamond, 32, 54)[3], 255);
  std::vector<std::uint8_t> half(64, 0);
  for (int y = 0; y < 8; ++y) {
    for (int x = 0; x < 4; ++x) {
      half[static_cast<std::size_t>(y * 8 + x)] = 255;
    }
  }
  const Raster left = stroke(half, 8, 8, 0.0f);
  CHECK_EQ(px(left, 20, 32)[3], 255);
  CHECK_EQ(px(left, 44, 32)[3], 0);
  std::vector<std::uint8_t> ring(64, 255);
  for (int y = 2; y < 6; ++y) {
    for (int x = 2; x < 6; ++x) {
      ring[static_cast<std::size_t>(y * 8 + x)] = 0;
    }
  }
  const Raster hollow = stroke(ring, 8, 8, 0.0f);
  CHECK_EQ(px(hollow, 32, 32)[3], 0);
  CHECK_EQ(px(hollow, 15, 32)[3], 255);
}

TEST(pencil_is_aliased_and_color_replace_keeps_luminance) {
  Raster r(40, 40);
  StrokeParams pencil;
  pencil.aliased = true;
  pencil.color = {{0, 0, 0}};
  pencil.size = 11.0f;
  pencil.hardness = 0.0f;
  pencil.dabs = {20.3f, 20.7f};
  apply_stroke(r, pencil, pool());
  int partial = 0;
  int full = 0;
  for (int y = 0; y < 40; ++y) {
    for (int x = 0; x < 40; ++x) {
      const int a = px(r, x, y)[3];
      partial += a != 0 && a != 255 ? 1 : 0;
      full += a == 255 ? 1 : 0;
    }
  }
  CHECK_EQ(partial, 0);
  CHECK(full > 80 && full < 110);

  const int w = 60;
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(w) * w * 4);
  for (int y = 0; y < w; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = bytes.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const bool red = x < 30;
      p[0] = red ? 200 : 20;
      p[1] = red ? 30 : 40;
      p[2] = red ? 30 : 210;
      p[3] = 255;
    }
  }
  Raster img(w, w);
  write_pixels(img, 0, 0, bytes.data(), w, w, static_cast<std::size_t>(w) * 4, pool());
  StrokeParams rep;
  rep.replace = true;
  rep.color = {{0, 200, 0}};
  rep.size = 30.0f;
  rep.hardness = 1.0f;
  rep.dabs = {28.0f, 30.0f};
  apply_stroke(img, rep, pool());
  const auto g = px(img, 25, 30);
  CHECK(g[1] > g[0] && g[1] > g[2]);
  const double before = 0.3 * 200 + 0.59 * 30 + 0.11 * 30;
  CHECK(std::abs(0.3 * g[0] + 0.59 * g[1] + 0.11 * g[2] - before) <= 2.0);
  CHECK(px(img, 35, 30) == (std::array<int, 4>{20, 40, 210, 255}));
  StrokeParams blue = rep;
  blue.dabs = {33.0f, 30.0f};
  Raster img2(w, w);
  write_pixels(img2, 0, 0, bytes.data(), w, w, static_cast<std::size_t>(w) * 4, pool());
  apply_stroke(img2, blue, pool());
  CHECK(px(img2, 25, 30) == (std::array<int, 4>{200, 30, 30, 255}));
}

TEST(color_replace_luminosity_of_black_on_grey_gives_black) {
  const int w = 40;
  for (const std::uint8_t v : {125, 154, 180, 232, 251}) {
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(w) * w * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 4) {
      bytes[i] = bytes[i + 1] = bytes[i + 2] = v;
      bytes[i + 3] = 255;
    }
    Raster img(w, w);
    write_pixels(img, 0, 0, bytes.data(), w, w, static_cast<std::size_t>(w) * 4, pool());
    StrokeParams rep;
    rep.replace = true;
    rep.replace_mode = ReplaceMode::Luminosity;
    rep.color = {{0, 0, 0}};
    rep.size = 20.0f;
    rep.hardness = 1.0f;
    rep.dabs = {20.0f, 20.0f};
    apply_stroke(img, rep, pool());
    CHECK(px(img, 20, 20) == (std::array<int, 4>{0, 0, 0, 255}));
    CHECK(px(img, 1, 1) == (std::array<int, 4>{v, v, v, 255}));
    Raster half(w, w);
    write_pixels(half, 0, 0, bytes.data(), w, w, static_cast<std::size_t>(w) * 4, pool());
    rep.opacity = 0.5f;
    apply_stroke(half, rep, pool());
    const auto mid = px(half, 20, 20);
    CHECK(std::abs(mid[0] - v / 2) <= 1);
    CHECK(mid[0] == mid[1] && mid[1] == mid[2]);
  }
}

TEST(brush_texture_modulates_each_dab_by_canvas_position) {
  auto paint = [](float depth, bool subtract, float scale) {
    Raster r(32, 32);
    StrokeParams p = dab(16.0f, 16.0f, 24.0f, 1.0f);
    p.texture = {255, 0};
    p.tex_w = 2;
    p.tex_h = 1;
    p.tex_scale = scale;
    p.tex_depth = depth;
    p.tex_subtract = subtract;
    apply_stroke(r, p, pool());
    return r;
  };
  const Raster full = paint(1.0f, false, 1.0f);
  CHECK_EQ(px(full, 16, 16)[3], 255);
  CHECK_EQ(px(full, 17, 16)[3], 0);
  CHECK_EQ(px(full, 18, 16)[3], 255);
  const Raster half = paint(0.5f, false, 1.0f);
  CHECK_EQ(px(half, 17, 16)[3], 128);
  const Raster sub = paint(0.75f, true, 1.0f);
  CHECK_EQ(px(sub, 16, 16)[3], 255);
  CHECK_EQ(px(sub, 17, 16)[3], 64);
  const Raster wide = paint(1.0f, false, 4.0f);
  CHECK_EQ(px(wide, 16, 16)[3], 255);
  CHECK_EQ(px(wide, 19, 16)[3], 255);
  CHECK_EQ(px(wide, 20, 16)[3], 0);
  Raster plain(32, 32);
  apply_stroke(plain, dab(16.0f, 16.0f, 24.0f, 1.0f), pool());
  const Raster none = paint(0.0f, false, 1.0f);
  CHECK(dump(none) == dump(plain));
}

TEST(brush_mirrored_dab_flips_a_sampled_tip_and_leaves_ellipses_alone) {
  std::vector<std::uint8_t> corner(64, 0);
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      corner[static_cast<std::size_t>(y * 8 + x)] = 255;
    }
  }
  auto stroke = [&](float shape_angle, float shape_round) {
    Raster r(64, 64);
    StrokeParams p = dab(32.0f, 32.0f, 40.0f, 1.0f);
    p.tip = corner;
    p.tip_w = 8;
    p.tip_h = 8;
    p.angle = 30.0f;
    p.shapes = {1.0f, 1.0f, shape_angle, shape_round};
    apply_stroke(r, p, pool());
    return r;
  };
  const Raster plain = stroke(0.0f, 1.0f);
  const Raster mirrored = stroke(120.0f, -1.0f);
  int max_diff = 0;
  int painted = 0;
  int differs = 0;
  for (int y = 0; y < 64; ++y) {
    for (int x = 0; x < 64; ++x) {
      const int a = px(mirrored, x, y)[3];
      max_diff = std::max(max_diff, std::abs(a - px(plain, 63 - x, y)[3]));
      painted += a > 0;
      differs += a != px(plain, x, y)[3];
    }
  }
  CHECK(painted > 100);
  CHECK(differs > 100);
  CHECK(max_diff <= 1);
  auto ellipse = [](float k) {
    Raster r(64, 64);
    StrokeParams p = dab(32.0f, 32.0f, 40.0f, 0.5f);
    p.roundness = 0.5f;
    p.angle = 20.0f;
    p.shapes = {1.0f, 1.0f, 0.0f, k};
    apply_stroke(r, p, pool());
    return r;
  };
  CHECK(dump(ellipse(1.0f)) == dump(ellipse(-1.0f)));
}

TEST(brush_dual_tip_limits_the_stroke_to_where_both_tips_paint) {
  auto stroke = [](DualMode mode) {
    Raster r(64, 64);
    StrokeParams p = dab(32.0f, 32.0f, 40.0f, 1.0f);
    p.has_dual = true;
    p.dual.size = 16.0f;
    p.dual.hardness = 1.0f;
    p.dual.mode = mode;
    p.dual.dabs = {44.0f, 32.0f};
    apply_stroke(r, p, pool());
    return r;
  };
  const Raster multiply = stroke(DualMode::Multiply);
  CHECK_EQ(px(multiply, 44, 32)[3], 255);
  CHECK_EQ(px(multiply, 20, 32)[3], 0);
  CHECK_EQ(px(multiply, 32, 20)[3], 0);
  const Raster darken = stroke(DualMode::Darken);
  CHECK_EQ(px(darken, 44, 32)[3], 255);
  CHECK_EQ(px(darken, 20, 32)[3], 0);
  const Raster overlay = stroke(DualMode::Overlay);
  CHECK_EQ(px(overlay, 20, 32)[3], 255);
  CHECK_EQ(px(overlay, 44, 32)[3], 255);
  CHECK_EQ(px(overlay, 32, 13)[3], 255);
  const Raster burn = stroke(DualMode::LinearBurn);
  CHECK_EQ(px(burn, 44, 32)[3], 255);
  CHECK_EQ(px(burn, 20, 32)[3], 0);
}

TEST(brush_dab_colors_paint_each_tip_in_its_own_colour) {
  Raster r(96, 32);
  StrokeParams p = dab(16.0f, 16.0f, 24.0f, 1.0f);
  p.dabs = {16.0f, 16.0f, 48.0f, 16.0f, 80.0f, 16.0f};
  p.dab_colors = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
  apply_stroke(r, p, pool());
  CHECK_EQ(px(r, 16, 16)[0], 255);
  CHECK_EQ(px(r, 16, 16)[1], 0);
  CHECK_EQ(px(r, 48, 16)[1], 255);
  CHECK_EQ(px(r, 48, 16)[0], 0);
  CHECK_EQ(px(r, 80, 16)[2], 255);
  Raster overlap(64, 32);
  StrokeParams q = dab(24.0f, 16.0f, 24.0f, 1.0f);
  q.dabs = {24.0f, 16.0f, 36.0f, 16.0f};
  q.dab_colors = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
  q.flow = 0.5f;
  apply_stroke(overlap, q, pool());
  const auto mid = px(overlap, 30, 16);
  CHECK(mid[2] > mid[0]);
  CHECK(mid[0] > 0);
  CHECK_EQ(px(overlap, 14, 16)[2], 0);
}

TEST(brush_texture_on_the_whole_stroke_ignores_dab_overlap) {
  auto stroke = [](bool each) {
    Raster r(64, 32);
    StrokeParams p = dab(20.0f, 16.0f, 24.0f, 1.0f);
    p.dabs = {20.0f, 16.0f, 26.0f, 16.0f, 32.0f, 16.0f, 38.0f, 16.0f, 44.0f, 16.0f};
    p.flow = 0.5f;
    p.texture = {128, 255, 255, 128};
    p.tex_w = 2;
    p.tex_h = 2;
    p.tex_depth = 1.0f;
    p.tex_each = each;
    apply_stroke(r, p, pool());
    return r;
  };
  const Raster each = stroke(true);
  const Raster whole = stroke(false);
  const int full = px(whole, 33, 16)[3];
  const int half = px(whole, 32, 16)[3];
  CHECK(full > 200);
  CHECK(half * 10 > full * 4 && half * 10 < full * 6);
  CHECK(px(each, 32, 16)[3] > half + 20);
  CHECK_EQ(px(each, 33, 16)[3], full);
}

TEST(brush_mixer_load_runs_the_paint_dry_along_the_stroke) {
  auto stroke = [](float load) {
    Raster r(400, 32);
    fill_raw(r, {{255, 255, 255, 255}});
    StrokeParams p = dab(8.0f, 16.0f, 12.0f, 1.0f);
    p.smudge = true;
    p.finger = true;
    p.color = {{0, 0, 0}};
    p.opacity = 1.0f;
    p.dabs.clear();
    for (int x = 8; x < 392; x += 2) {
      p.dabs.push_back(static_cast<float>(x));
      p.dabs.push_back(16.0f);
    }
    p.mixer_load = load;
    apply_stroke(r, p, pool());
    return r;
  };
  const Raster full = stroke(1.0f);
  const Raster dry = stroke(0.0f);
  CHECK(px(full, 20, 16)[0] < 40);
  CHECK(px(dry, 20, 16)[0] < 60);
  CHECK(px(dry, 380, 16)[0] > px(full, 380, 16)[0] + 60);
  CHECK(px(dry, 380, 16)[0] > 100);
}

TEST(brush_paints_with_blend_modes_behind_and_clear) {
  auto stroke = [](void (*set)(StrokeParams &)) {
    Raster r(64, 32);
    fill_raw(r, {{200, 100, 50, 255}});
    StrokeParams p = dab(16.0f, 16.0f, 20.0f, 1.0f);
    p.color = {{128, 128, 128}};
    set(p);
    apply_stroke(r, p, pool());
    return r;
  };
  const Raster multiply = stroke([](StrokeParams &p) { p.blend = BlendMode::Multiply; });
  CHECK(std::abs(px(multiply, 16, 16)[0] - 100) <= 1);
  CHECK(std::abs(px(multiply, 16, 16)[1] - 50) <= 1);
  CHECK_EQ(px(multiply, 40, 16)[0], 200);
  const Raster behind = stroke([](StrokeParams &p) { p.behind = true; });
  CHECK_EQ(px(behind, 16, 16)[0], 200);
  const Raster cleared = stroke([](StrokeParams &p) { p.clear = true; });
  CHECK_EQ(px(cleared, 16, 16)[3], 0);
  CHECK_EQ(px(cleared, 40, 16)[3], 255);
  Raster empty(64, 32);
  StrokeParams q = dab(16.0f, 16.0f, 20.0f, 1.0f);
  q.color = {{128, 128, 128}};
  q.behind = true;
  apply_stroke(empty, q, pool());
  CHECK_EQ(px(empty, 16, 16)[3], 255);
  CHECK_EQ(px(empty, 16, 16)[0], 128);
}

TEST(brush_sharpen_protect_detail_limits_edge_overshoot) {
  auto stroke = [](bool protect) {
    Raster r(64, 32);
    std::vector<std::uint8_t> px(64 * 32 * 4);
    for (int y = 0; y < 32; ++y) {
      for (int x = 0; x < 64; ++x) {
        std::uint8_t *q = px.data() + (y * 64 + x) * 4;
        const std::uint8_t v = x < 32 ? 60 : 190;
        q[0] = v;
        q[1] = v;
        q[2] = v;
        q[3] = 255;
      }
    }
    write_pixels(r, 0, 0, px.data(), 64, 32, 64 * 4, pool());
    StrokeParams p = dab(32.0f, 16.0f, 30.0f, 1.0f);
    p.focus = FocusTool::Sharpen;
    p.protect_detail = protect;
    apply_stroke(r, p, pool());
    return r;
  };
  const Raster plain = stroke(false);
  const Raster kept = stroke(true);
  CHECK(px(plain, 31, 16)[0] < 50);
  CHECK(px(kept, 31, 16)[0] > px(plain, 31, 16)[0] + 5);
  CHECK(px(kept, 31, 16)[0] < 60);
  CHECK_EQ(px(kept, 20, 16)[0], 60);
}

TEST(brush_smudge_and_blur_sample_another_raster) {
  Raster merged(64, 32);
  fill_raw(merged, {{255, 0, 0, 255}});
  auto smudge = [&](const Raster *source) {
    Raster layer(64, 32);
    StrokeParams p = dab(16.0f, 16.0f, 12.0f, 1.0f);
    p.smudge = true;
    p.opacity = 0.5f;
    p.dabs = {16.0f, 16.0f, 20.0f, 16.0f, 24.0f, 16.0f};
    p.source = source;
    apply_stroke(layer, p, pool());
    return layer;
  };
  const Raster own = smudge(nullptr);
  const Raster all = smudge(&merged);
  CHECK_EQ(px(own, 20, 16)[3], 0);
  CHECK(px(all, 20, 16)[3] > 200);
  CHECK(px(all, 20, 16)[0] > 200);
  Raster layer(64, 32);
  StrokeParams b = dab(32.0f, 16.0f, 20.0f, 1.0f);
  b.focus = FocusTool::Blur;
  b.source = &merged;
  apply_stroke(layer, b, pool());
  CHECK(px(layer, 32, 16)[3] > 200);
  CHECK(px(layer, 32, 16)[0] > 200);
}

TEST(brush_wet_edges_lighten_the_middle_and_keep_a_rim) {
  CHECK_EQ(wet_edge(0.0f), 0.0f);
  CHECK(std::fabs(wet_edge(1.0f) - 0.5f) < 1e-6f);
  CHECK(std::fabs(wet_edge(0.5f) - 0.625f) < 1e-6f);
  CHECK(std::fabs(wet_edge(2.0f / 3.0f) - 2.0f / 3.0f) < 1e-6f);
  CHECK(std::fabs(wet_edge(0.25f) - 0.40625f) < 1e-6f);
  auto paint = [](bool wet, float hardness) {
    Raster r(64, 64);
    StrokeParams p = dab(32.0f, 32.0f, 40.0f, hardness);
    p.wet_edges = wet;
    apply_stroke(r, p, pool());
    return r;
  };
  const Raster hard = paint(true, 1.0f);
  CHECK(std::abs(px(hard, 32, 32)[3] - 128) <= 1);
  CHECK_EQ(px(hard, 0, 0)[3], 0);
  const Raster plain = paint(false, 0.0f);
  const Raster soft = paint(true, 0.0f);
  CHECK(std::abs(px(soft, 32, 32)[3] - 128) <= 1);
  int rim = 0;
  for (int x = 32; x < 64; ++x) {
    rim = std::max(rim, static_cast<int>(px(soft, x, 32)[3]));
    const float m = static_cast<float>(px(plain, x, 32)[3]) / 255.0f;
    CHECK(std::abs(px(soft, x, 32)[3] - static_cast<int>(std::lround(wet_edge(m) * 255.0f))) <= 2);
  }
  CHECK(rim >= 168 && rim > px(soft, 32, 32)[3] + 30);
}

TEST(brush_noise_roughens_soft_edges_only) {
  auto soft = [](bool noise) {
    Raster r(64, 64);
    StrokeParams p = dab(32.0f, 32.0f, 40.0f, 0.0f);
    p.noise = noise;
    apply_stroke(r, p, pool());
    return r;
  };
  const Raster plain = soft(false);
  const Raster rough = soft(true);
  int changed = 0;
  for (int y = 0; y < 64; ++y) {
    for (int x = 0; x < 64; ++x) {
      const int a = px(plain, x, y)[3];
      const int b = px(rough, x, y)[3];
      changed += a != b;
    }
  }
  CHECK(changed > 200);
  CHECK_EQ(px(rough, 55, 32)[3], 0);
  CHECK_EQ(px(rough, 0, 0)[3], 0);
  CHECK_EQ(px(rough, 32, 32)[3], px(plain, 32, 32)[3]);
  CHECK(dump(rough) == dump(soft(true)));
}
