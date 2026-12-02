#include "harness.hpp"

#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/filter/filter.hpp"
#include "editor/operators/paint/flood.hpp"
#include "editor/operators/paint/gradient.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <cstdlib>
#include <deque>
#include <random>

using namespace editor;

namespace {

ThreadPool &pool() {
  static ThreadPool p(4);
  return p;
}

using Px = std::array<int, 4>;

Px px(const Raster &r, int x, int y) {
  const std::uint8_t *p = r.pixel(x, y);
  if (!p) {
    return {0, 0, 0, 0};
  }
  return {p[0], p[1], p[2], p[3]};
}

void paint(Raster &r, const IRect &rect, const Rgba8 &c) {
  std::vector<std::uint8_t> buf(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h) * 4);
  for (std::size_t i = 0; i < buf.size(); i += 4) {
    std::copy(c.begin(), c.end(), buf.begin() + static_cast<std::ptrdiff_t>(i));
  }
  write_pixels(r, rect.x, rect.y, buf.data(), rect.w, rect.h, static_cast<std::size_t>(rect.w) * 4, pool());
}

std::vector<std::uint8_t> dump(const Raster &r) {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(r.width()) * static_cast<std::size_t>(r.height()) * 4);
  read_pixels(r, r.canvas(), out.data(), static_cast<std::size_t>(r.width()) * 4, pool());
  return out;
}

Raster from_pixels(int w, int h, const std::vector<std::uint8_t> &data) {
  Raster r(w, h);
  write_pixels(r, 0, 0, data.data(), w, h, static_cast<std::size_t>(w) * 4, pool());
  return r;
}

FloodParams flood(int x, int y, Rgba8 color, int tolerance, bool contiguous) {
  FloodParams p;
  p.x = x;
  p.y = y;
  p.color = color;
  p.tolerance = tolerance;
  p.contiguous = contiguous;
  return p;
}

std::vector<std::uint8_t> reference_flood(const std::vector<std::uint8_t> &sample, std::vector<std::uint8_t> target,
                                          int w, int h, const FloodParams &p, IRect &rect) {
  IRect region = p.has_clip ? intersect({0, 0, w, h}, p.clip) : IRect{0, 0, w, h};
  auto at = [&](int x, int y) { return (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x) * 4; };
  const std::uint8_t *ref = sample.data() + at(p.x, p.y);
  auto inside = [&](int x, int y) {
    return x >= region.x && x < region.right() && y >= region.y && y < region.bottom();
  };
  auto matches = [&](int x, int y) {
    const std::uint8_t *s = sample.data() + at(x, y);
    int m = 0;
    for (int c = 0; c < 4; ++c) {
      m = std::max(m, std::abs(static_cast<int>(s[c]) - static_cast<int>(ref[c])));
    }
    return inside(x, y) && m <= p.tolerance;
  };
  std::vector<std::uint8_t> filled(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
  if (p.contiguous) {
    std::deque<std::pair<int, int>> queue;
    if (matches(p.x, p.y)) {
      filled[static_cast<std::size_t>(p.y) * w + p.x] = 1;
      queue.emplace_back(p.x, p.y);
    }
    while (!queue.empty()) {
      auto [x, y] = queue.front();
      queue.pop_front();
      const int nx[4] = {x - 1, x + 1, x, x};
      const int ny[4] = {y, y, y - 1, y + 1};
      for (int k = 0; k < 4; ++k) {
        if (nx[k] < 0 || ny[k] < 0 || nx[k] >= w || ny[k] >= h) {
          continue;
        }
        std::size_t i = static_cast<std::size_t>(ny[k]) * w + nx[k];
        if (!filled[i] && matches(nx[k], ny[k])) {
          filled[i] = 1;
          queue.emplace_back(nx[k], ny[k]);
        }
      }
    }
  } else {
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        filled[static_cast<std::size_t>(y) * w + x] = matches(x, y) ? 1 : 0;
      }
    }
  }
  float src[3] = {unorm8(p.color[0]), unorm8(p.color[1]), unorm8(p.color[2])};
  rect = {};
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      if (filled[static_cast<std::size_t>(y) * w + x]) {
        over_pixel(target.data() + at(x, y), src, unorm8(p.color[3]));
        rect = unite(rect, {x, y, 1, 1});
      }
    }
  }
  return target;
}

std::vector<std::uint8_t> maze(int w, int h, unsigned seed, double open) {
  std::mt19937 rng(seed);
  std::uniform_real_distribution<double> u(0.0, 1.0);
  std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  for (std::size_t i = 0; i < out.size(); i += 4) {
    bool o = u(rng) < open;
    for (int c = 0; c < 3; ++c) {
      out[i + static_cast<std::size_t>(c)] = static_cast<std::uint8_t>((o ? 20 : 200) + rng() % 6);
    }
    out[i + 3] = 255;
  }
  return out;
}

std::vector<std::uint8_t> serpentine(int w, int h) {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 255);
  for (int y = 1; y < h; y += 2) {
    int gap = (y / 2) % 2 == 0 ? w - 1 : 0;
    for (int x = 0; x < w; ++x) {
      if (x != gap) {
        std::uint8_t *p = out.data() + (static_cast<std::size_t>(y) * w + x) * 4;
        p[0] = 0;
        p[1] = 0;
        p[2] = 0;
      }
    }
  }
  return out;
}

}

TEST(over_pixel_opaque_source_is_a_copy) {
  int mismatches = 0;
  for (int c = 0; c < 256; ++c) {
    float src[3] = {unorm8(static_cast<std::uint8_t>(c)), unorm8(static_cast<std::uint8_t>(255 - c)),
                    unorm8(static_cast<std::uint8_t>(c / 2))};
    for (int cb = 0; cb < 256; ++cb) {
      for (int ab = 0; ab < 256; ++ab) {
        std::uint8_t d[4] = {static_cast<std::uint8_t>(cb), static_cast<std::uint8_t>(255 - cb),
                             static_cast<std::uint8_t>(cb ^ ab), static_cast<std::uint8_t>(ab)};
        over_pixel(d, src, 1.0f);
        mismatches += d[0] != c || d[1] != 255 - c || d[2] != c / 2 || d[3] != 255;
      }
    }
  }
  CHECK_EQ(mismatches, 0);
}

TEST(flood_contiguous_vs_global) {
  Raster r(600, 300);
  const Rgba8 red{{255, 0, 0, 255}};
  paint(r, {20, 20, 100, 100}, red);
  paint(r, {400, 200, 160, 90}, red);
  Raster global = r;
  IRect a = flood_fill(r, flood(50, 50, {{0, 255, 0, 255}}, 0, true), nullptr, pool());
  CHECK(a == (IRect{20, 20, 100, 100}));
  CHECK(px(r, 20, 20) == (Px{0, 255, 0, 255}));
  CHECK(px(r, 119, 119) == (Px{0, 255, 0, 255}));
  CHECK(px(r, 450, 260) == (Px{255, 0, 0, 255}));
  CHECK(px(r, 10, 10) == (Px{0, 0, 0, 0}));
  IRect b = flood_fill(global, flood(50, 50, {{0, 255, 0, 255}}, 0, false), nullptr, pool());
  CHECK(b == (IRect{20, 20, 540, 270}));
  CHECK(px(global, 450, 260) == (Px{0, 255, 0, 255}));
  CHECK(px(global, 559, 289) == (Px{0, 255, 0, 255}));
  CHECK(px(global, 300, 100) == (Px{0, 0, 0, 0}));
  IRect bg = flood_fill(r, flood(300, 10, {{0, 0, 255, 128}}, 0, true), nullptr, pool());
  CHECK(bg == r.canvas());
  CHECK(px(r, 300, 10) == (Px{0, 0, 255, 128}));
  CHECK(px(r, 599, 299) == (Px{0, 0, 255, 128}));
  CHECK(px(r, 50, 50) == (Px{0, 255, 0, 255}));
  CHECK(px(r, 450, 260) == (Px{255, 0, 0, 255}));
}

TEST(flood_is_four_connected) {
  Raster r(20, 20);
  fill_raw(r, {{255, 255, 255, 255}});
  for (int x = 0; x <= 10; ++x) {
    paint(r, {x, 10 - x, 1, 1}, {{0, 0, 0, 255}});
  }
  IRect rect = flood_fill(r, flood(0, 0, {{9, 9, 9, 255}}, 0, true), nullptr, pool());
  CHECK(rect == (IRect{0, 0, 10, 10}));
  CHECK(px(r, 2, 2) == (Px{9, 9, 9, 255}));
  CHECK(px(r, 5, 4) == (Px{9, 9, 9, 255}));
  CHECK(px(r, 5, 6) == (Px{255, 255, 255, 255}));
  CHECK(px(r, 19, 19) == (Px{255, 255, 255, 255}));
  CHECK(px(r, 5, 5) == (Px{0, 0, 0, 255}));
}

TEST(flood_tolerance_boundaries) {
  auto make = [] {
    Raster r(300, 10);
    fill_raw(r, {{100, 100, 100, 255}});
    paint(r, {5, 5, 1, 1}, {{100, 130, 90, 255}});
    paint(r, {6, 5, 1, 1}, {{100, 100, 100, 225}});
    paint(r, {7, 5, 1, 1}, {{131, 100, 100, 255}});
    paint(r, {8, 5, 1, 1}, {{70, 100, 100, 255}});
    return r;
  };
  const Rgba8 fill{{1, 2, 3, 255}};
  const Px f{1, 2, 3, 255};
  Raster t0 = make();
  flood_fill(t0, flood(0, 0, fill, 0, true), nullptr, pool());
  CHECK(px(t0, 4, 5) == f);
  CHECK(px(t0, 5, 5) == (Px{100, 130, 90, 255}));
  CHECK(px(t0, 6, 5) == (Px{100, 100, 100, 225}));
  CHECK(px(t0, 299, 9) == f);
  Raster t29 = make();
  flood_fill(t29, flood(0, 0, fill, 29, true), nullptr, pool());
  CHECK(px(t29, 5, 5) == (Px{100, 130, 90, 255}));
  CHECK(px(t29, 6, 5) == (Px{100, 100, 100, 225}));
  Raster t30 = make();
  flood_fill(t30, flood(0, 0, fill, 30, true), nullptr, pool());
  CHECK(px(t30, 5, 5) == f);
  CHECK(px(t30, 6, 5) == f);
  CHECK(px(t30, 7, 5) == (Px{131, 100, 100, 255}));
  CHECK(px(t30, 8, 5) == f);
  Raster t31 = make();
  flood_fill(t31, flood(0, 0, fill, 31, false), nullptr, pool());
  CHECK(px(t31, 7, 5) == f);
  Raster t255 = make();
  flood_fill(t255, flood(7, 5, fill, 255, true), nullptr, pool());
  CHECK(px(t255, 0, 0) == f);
  CHECK(px(t255, 7, 5) == f);
}

TEST(flood_clip_and_alpha) {
  Raster r(600, 300);
  fill_raw(r, {{200, 200, 200, 255}});
  FloodParams p = flood(150, 60, {{0, 0, 255, 128}}, 0, true);
  p.has_clip = true;
  p.clip = {100, 50, 300, 100};
  IRect rect = flood_fill(r, p, nullptr, pool());
  CHECK(rect == p.clip);
  CHECK(px(r, 100, 50) == (Px{100, 100, 228, 255}));
  CHECK(px(r, 399, 149) == (Px{100, 100, 228, 255}));
  CHECK(px(r, 99, 50) == (Px{200, 200, 200, 255}));
  CHECK(px(r, 400, 149) == (Px{200, 200, 200, 255}));
  CHECK(px(r, 150, 150) == (Px{200, 200, 200, 255}));
  Raster outside(600, 300);
  fill_raw(outside, {{200, 200, 200, 255}});
  FloodParams q = flood(10, 10, {{0, 0, 255, 255}}, 0, true);
  q.has_clip = true;
  q.clip = {100, 50, 300, 100};
  CHECK(flood_fill(outside, q, nullptr, pool()).empty());
  CHECK(px(outside, 150, 60) == (Px{200, 200, 200, 255}));
  q.contiguous = false;
  CHECK(flood_fill(outside, q, nullptr, pool()) == q.clip);
  CHECK(px(outside, 150, 60) == (Px{0, 0, 255, 255}));
  CHECK(px(outside, 10, 10) == (Px{200, 200, 200, 255}));
  Raster none(64, 64);
  fill_raw(none, {{1, 1, 1, 255}});
  CHECK(flood_fill(none, flood(0, 0, {{9, 9, 9, 0}}, 0, true), nullptr, pool()).empty());
  CHECK(px(none, 0, 0) == (Px{1, 1, 1, 255}));
}

TEST(flood_composite_sampling) {
  Raster bg(600, 300);
  fill_raw(bg, {{255, 255, 255, 255}});
  paint(bg, {200, 100, 150, 120}, {{255, 0, 0, 255}});
  Raster top(600, 300);
  std::vector<CompositeLayer> layers = {{&bg, 1.0f, BlendMode::Normal}, {&top, 1.0f, BlendMode::Normal}};
  CHECK(flood_reference(top, &layers, 250, 150, pool()) == (Rgba8{{255, 0, 0, 255}}));
  CHECK(flood_reference(top, nullptr, 250, 150, pool()) == (Rgba8{{0, 0, 0, 0}}));
  IRect rect = flood_fill(top, flood(5, 5, {{0, 255, 0, 255}}, 0, true), &layers, pool());
  CHECK(rect == top.canvas());
  CHECK(px(top, 5, 5) == (Px{0, 255, 0, 255}));
  CHECK(px(top, 250, 150) == (Px{0, 0, 0, 0}));
  CHECK(px(top, 199, 150) == (Px{0, 255, 0, 255}));
  CHECK(px(top, 350, 219) == (Px{0, 255, 0, 255}));
  CHECK(px(top, 349, 219) == (Px{0, 0, 0, 0}));
  CHECK(px(bg, 5, 5) == (Px{255, 255, 255, 255}));
  Raster plain(600, 300);
  IRect all = flood_fill(plain, flood(5, 5, {{0, 255, 0, 255}}, 0, true), nullptr, pool());
  CHECK(all == plain.canvas());
  CHECK(px(plain, 250, 150) == (Px{0, 255, 0, 255}));
  Raster hidden(600, 300);
  std::vector<CompositeLayer> half = {{&bg, 0.5f, BlendMode::Normal}, {&hidden, 1.0f, BlendMode::Normal}};
  CHECK(flood_reference(hidden, &half, 250, 150, pool()) == (Rgba8{{255, 0, 0, 128}}));
}

TEST(flood_matches_naive_reference) {
  const int w = 700;
  const int h = 530;
  std::mt19937 rng(11);
  for (int round = 0; round < 6; ++round) {
    std::vector<std::uint8_t> sample = maze(w, h, 100 + static_cast<unsigned>(round), 0.66);
    Raster r = from_pixels(w, h, sample);
    FloodParams p;
    do {
      p.x = static_cast<int>(rng() % w);
      p.y = static_cast<int>(rng() % h);
    } while (sample[(static_cast<std::size_t>(p.y) * w + p.x) * 4] > 100);
    p.color = {{static_cast<std::uint8_t>(rng()), static_cast<std::uint8_t>(rng()), static_cast<std::uint8_t>(rng()),
                static_cast<std::uint8_t>(round % 2 == 0 ? 255 : 90)}};
    p.tolerance = 5 + round;
    p.contiguous = round != 3;
    if (round >= 4) {
      p.has_clip = true;
      p.clip = {50, 40, 500, 400};
      p.x = 300;
      p.y = 200;
      for (int c = 0; c < 3; ++c) {
        sample[(static_cast<std::size_t>(p.y) * w + p.x) * 4 + static_cast<std::size_t>(c)] = 22;
      }
      r = from_pixels(w, h, sample);
    }
    IRect expected_rect;
    std::vector<std::uint8_t> expected = reference_flood(sample, sample, w, h, p, expected_rect);
    IRect rect = flood_fill(r, p, nullptr, pool());
    CHECK(dump(r) == expected);
    CHECK(rect == expected_rect);
    CHECK(rect.w > 100);
  }
}

TEST(flood_serpentine_revisits_tiles) {
  const int w = 8192;
  const int h = 520;
  std::vector<std::uint8_t> sample = serpentine(w, h);
  Raster r = from_pixels(w, h, sample);
  FloodParams p = flood(0, 0, {{255, 0, 0, 255}}, 0, true);
  IRect expected_rect;
  std::vector<std::uint8_t> expected = reference_flood(sample, sample, w, h, p, expected_rect);
  IRect rect = flood_fill(r, p, nullptr, pool());
  CHECK(rect == expected_rect);
  CHECK(dump(r) == expected);
  CHECK(px(r, 0, h - 2) == (Px{255, 0, 0, 255}));
}

TEST(flood_8192_uniform_shares_tiles) {
  Raster r(8192, 8192);
  fill_raw(r, {{255, 255, 255, 255}});
  paint(r, {4000, 4000, 300, 300}, {{0, 0, 0, 255}});
  Raster before = r;
  IRect rect = flood_fill(r, flood(10, 10, {{10, 20, 30, 255}}, 0, true), nullptr, pool());
  CHECK(rect == r.canvas());
  CHECK(px(r, 8191, 8191) == (Px{10, 20, 30, 255}));
  CHECK(px(r, 4100, 4100) == (Px{0, 0, 0, 255}));
  CHECK(px(r, 3999, 4100) == (Px{10, 20, 30, 255}));
  CHECK(r.tile(0, 0) == r.tile(31, 31));
  CHECK(r.tile(0, 0) != before.tile(0, 0));
  CHECK(px(before, 8191, 8191) == (Px{255, 255, 255, 255}));
  CHECK(r.tile(16, 16) != r.tile(0, 0));
  Raster empty(768, 512);
  flood_fill(empty, flood(0, 0, {{1, 2, 3, 255}}, 0, true), nullptr, pool());
  CHECK(empty.tile(0, 0) == empty.tile(2, 1));
  CHECK(empty.bounds() == empty.canvas());
}

namespace {

GradientParams linear(float x0, float y0, float x1, float y1, Rgba8 from, Rgba8 to, float opacity = 1.0f) {
  GradientParams g;
  g.x0 = x0;
  g.y0 = y0;
  g.x1 = x1;
  g.y1 = y1;
  g.from = from;
  g.to = to;
  g.opacity = opacity;
  return g;
}

void reference_gradient(std::vector<std::uint8_t> &pixels, int w, int h, const GradientParams &g) {
  IRect region = g.has_clip ? intersect({0, 0, w, h}, g.clip) : IRect{0, 0, w, h};
  for (int y = region.y; y < region.bottom(); ++y) {
    for (int x = region.x; x < region.right(); ++x) {
      float px = static_cast<float>(x) + 0.5f;
      float py = static_cast<float>(y) + 0.5f;
      float ax = g.x0;
      float ay = g.y0;
      float bx = g.x1;
      float by = g.y1;
      float qx = px - ax;
      float qy = py - ay;
      float ex = bx - ax;
      float ey = by - ay;
      float e2 = ex * ex + ey * ey;
      float t;
      switch (g.kind) {
      case GradientKind::Radial:
        t = std::sqrt(qx * qx + qy * qy) / std::sqrt(e2);
        break;
      case GradientKind::Angle: {
        const float two_pi = 6.28318530717958647692f;
        float a = std::atan2(-qy, qx) - std::atan2(-ey, ex);
        if (a < 0.0f) {
          a += two_pi;
        }
        if (a >= two_pi) {
          a -= two_pi;
        }
        t = a / two_pi;
        break;
      }
      case GradientKind::Reflected:
        t = std::fabs(qx * ex + qy * ey) / e2;
        break;
      case GradientKind::Diamond:
        t = (std::fabs(qx * ex + qy * ey) + std::fabs(qx * ey - qy * ex)) / e2;
        break;
      default:
        t = (qx * ex + qy * ey) / e2;
        break;
      }
      t = std::min(std::max(t, 0.0f), 1.0f);
      float gc[4];
      for (int c = 0; c < 4; ++c) {
        gc[c] =
            unorm8(g.from[static_cast<std::size_t>(c)]) * (1.0f - t) + unorm8(g.to[static_cast<std::size_t>(c)]) * t;
      }
      float s = gc[3] * g.opacity;
      if (s == 0.0f) {
        continue;
      }
      std::uint8_t *p = pixels.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      float al = unorm8(p[3]);
      float a = s + al * (1.0f - s);
      for (int c = 0; c < 3; ++c) {
        float cl = unorm8(p[c]);
        p[c] = quantize8(a > 0.0f ? (gc[c] * s + cl * al * (1.0f - s)) / a : 0.0f);
      }
      p[3] = quantize8(a);
    }
  }
}

}

TEST(gradient_linear_golden) {
  Raster r(300, 4);
  IRect rect = apply_gradient(r, linear(10.5f, 1.0f, 210.5f, 1.0f, {{0, 0, 0, 255}}, {{255, 255, 255, 255}}), pool());
  CHECK(rect == r.canvas());
  CHECK(px(r, 0, 0) == (Px{0, 0, 0, 255}));
  CHECK(px(r, 10, 0) == (Px{0, 0, 0, 255}));
  CHECK(px(r, 11, 0) == (Px{1, 1, 1, 255}));
  CHECK(px(r, 60, 3) == (Px{64, 64, 64, 255}));
  CHECK(px(r, 110, 2) == (Px{128, 128, 128, 255}));
  CHECK(px(r, 210, 0) == (Px{255, 255, 255, 255}));
  CHECK(px(r, 299, 3) == (Px{255, 255, 255, 255}));
  GradientParams diag = linear(0.0f, 0.0f, 100.0f, 100.0f, {{0, 0, 0, 255}}, {{255, 255, 255, 255}});
  CHECK_EQ(gradient_t(diag, 49.5f, 50.5f), 0.5f);
  CHECK_EQ(gradient_t(diag, -3.0f, 1.0f), 0.0f);
  CHECK_EQ(gradient_t(diag, 300.0f, 1.0f), 1.0f);
}

TEST(gradient_radial_golden) {
  Raster r(300, 300);
  GradientParams g = linear(100.5f, 100.5f, 150.5f, 100.5f, {{255, 0, 0, 255}}, {{0, 0, 255, 255}});
  g.kind = GradientKind::Radial;
  apply_gradient(r, g, pool());
  CHECK(px(r, 100, 100) == (Px{255, 0, 0, 255}));
  CHECK(px(r, 125, 100) == (Px{128, 0, 128, 255}));
  CHECK(px(r, 75, 100) == (Px{128, 0, 128, 255}));
  CHECK(px(r, 100, 140) == (Px{51, 0, 204, 255}));
  CHECK(px(r, 118, 124) == (Px{102, 0, 153, 255}));
  CHECK(px(r, 130, 140) == (Px{0, 0, 255, 255}));
  CHECK(px(r, 299, 299) == (Px{0, 0, 255, 255}));
  CHECK(px(r, 0, 0) == (Px{0, 0, 255, 255}));
}

TEST(gradient_angle_reflected_diamond_golden) {
  GradientParams g = linear(100.5f, 100.5f, 140.5f, 100.5f, {{0, 0, 0, 255}}, {{255, 255, 255, 255}});
  g.kind = GradientKind::Angle;
  CHECK_EQ(gradient_t(g, 130.5f, 100.5f), 0.0f);
  CHECK(std::fabs(gradient_t(g, 100.5f, 60.5f) - 0.25f) < 1.0e-6f);
  CHECK(std::fabs(gradient_t(g, 60.5f, 100.5f) - 0.5f) < 1.0e-6f);
  CHECK(std::fabs(gradient_t(g, 100.5f, 140.5f) - 0.75f) < 1.0e-6f);
  CHECK(gradient_t(g, 130.5f, 100.6f) > 0.99f);
  g.kind = GradientKind::Reflected;
  CHECK_EQ(gradient_t(g, 120.5f, 7.0f), 0.5f);
  CHECK_EQ(gradient_t(g, 80.5f, 300.0f), 0.5f);
  CHECK_EQ(gradient_t(g, 0.0f, 0.0f), 1.0f);
  g.kind = GradientKind::Diamond;
  CHECK_EQ(gradient_t(g, 120.5f, 100.5f), 0.5f);
  CHECK_EQ(gradient_t(g, 110.5f, 110.5f), 0.5f);
  CHECK_EQ(gradient_t(g, 100.5f, 80.5f), 0.5f);
  CHECK_EQ(gradient_t(g, 140.5f, 140.5f), 1.0f);
  Raster r(200, 200);
  apply_gradient(r, g, pool());
  CHECK(px(r, 100, 100) == (Px{0, 0, 0, 255}));
  CHECK(px(r, 110, 110) == (Px{128, 128, 128, 255}));
  CHECK(px(r, 90, 90) == (Px{128, 128, 128, 255}));
  CHECK(px(r, 120, 100) == (Px{128, 128, 128, 255}));
  CHECK(px(r, 199, 0) == (Px{255, 255, 255, 255}));
}

TEST(gradient_opacity_alpha_and_clip) {
  Raster white(300, 20);
  fill_raw(white, {{255, 255, 255, 255}});
  apply_gradient(white, linear(0.0f, 0.0f, 10.0f, 0.0f, {{0, 0, 0, 255}}, {{0, 0, 0, 255}}, 0.5f), pool());
  CHECK(px(white, 0, 0) == (Px{128, 128, 128, 255}));
  CHECK(px(white, 299, 19) == (Px{128, 128, 128, 255}));
  Raster quarter(16, 16);
  fill_raw(quarter, {{255, 255, 255, 255}});
  apply_gradient(quarter, linear(0.0f, 0.0f, 10.0f, 0.0f, {{0, 0, 0, 255}}, {{0, 0, 0, 255}}, 0.25f), pool());
  CHECK(px(quarter, 7, 7) == (Px{191, 191, 191, 255}));
  Raster alpha(300, 4);
  paint(alpha, {5, 0, 1, 1}, {{9, 9, 9, 0}});
  IRect rect = apply_gradient(alpha, linear(10.5f, 0.0f, 110.5f, 0.0f, {{255, 0, 0, 0}}, {{255, 0, 0, 255}}), pool());
  CHECK(rect == alpha.canvas());
  CHECK(px(alpha, 5, 0) == (Px{9, 9, 9, 0}));
  CHECK(px(alpha, 4, 0) == (Px{0, 0, 0, 0}));
  CHECK(px(alpha, 60, 1) == (Px{255, 0, 0, 128}));
  CHECK(px(alpha, 110, 2) == (Px{255, 0, 0, 255}));
  Raster clipped(600, 300);
  GradientParams c = linear(0.0f, 0.0f, 600.0f, 0.0f, {{0, 0, 0, 255}}, {{255, 255, 255, 255}});
  c.has_clip = true;
  c.clip = {250, 10, 20, 280};
  CHECK(apply_gradient(clipped, c, pool()) == c.clip);
  CHECK(px(clipped, 249, 100) == (Px{0, 0, 0, 0}));
  CHECK(px(clipped, 270, 100) == (Px{0, 0, 0, 0}));
  CHECK(px(clipped, 250, 9) == (Px{0, 0, 0, 0}));
  CHECK(px(clipped, 250, 10) == (Px{106, 106, 106, 255}));
  CHECK(clipped.tile(0, 0) != nullptr);
  CHECK(clipped.tile(2, 0) == nullptr);
  Raster none(64, 64);
  CHECK(apply_gradient(none, linear(0.0f, 0.0f, 10.0f, 0.0f, {{1, 1, 1, 0}}, {{1, 1, 1, 0}}), pool()).empty());
  CHECK(apply_gradient(none, linear(0.0f, 0.0f, 10.0f, 0.0f, {{1, 1, 1, 9}}, {{1, 1, 1, 9}}, 0.0f), pool()).empty());
  CHECK(none.tile(0, 0) == nullptr);
  CHECK(gradient_degenerate(linear(5.0f, 5.0f, 5.0f, 5.0f, {{0, 0, 0, 255}}, {{0, 0, 0, 255}})));
  CHECK(!gradient_degenerate(linear(5.0f, 5.0f, 5.0f, 5.5f, {{0, 0, 0, 255}}, {{0, 0, 0, 255}})));
}

TEST(gradient_matches_naive_reference) {
  const int w = 700;
  const int h = 530;
  std::mt19937 rng(7);
  std::uniform_real_distribution<float> coord(-200.0f, 900.0f);
  for (int round = 0; round < 10; ++round) {
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4);
    for (auto &b : pixels) {
      b = static_cast<std::uint8_t>(rng());
    }
    for (std::size_t i = 3; i < pixels.size(); i += 4 * 7) {
      pixels[i] = 0;
    }
    Raster r = from_pixels(w, h, pixels);
    GradientParams g;
    g.kind = static_cast<GradientKind>(round % 5);
    g.x0 = coord(rng);
    g.y0 = coord(rng);
    g.x1 = coord(rng);
    g.y1 = coord(rng);
    for (int c = 0; c < 4; ++c) {
      g.from[static_cast<std::size_t>(c)] = static_cast<std::uint8_t>(rng());
      g.to[static_cast<std::size_t>(c)] = static_cast<std::uint8_t>(rng());
    }
    if (round == 2) {
      g.from[3] = 0;
    }
    g.opacity = round == 4 || round == 8 ? 0.37f : 1.0f;
    if (round == 4 || round == 7) {
      g.has_clip = true;
      g.clip = {33, 270, 500, 200};
    }
    reference_gradient(pixels, w, h, g);
    apply_gradient(r, g, pool());
    CHECK(dump(r) == pixels);
  }
}

TEST(filter_minimum_maximum_match_naive) {
  const int w = 61;
  const int h = 47;
  std::mt19937 rng(5);
  std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < pixels.size(); i += 4) {
    const bool clear = rng() % 5 == 0;
    for (int c = 0; c < 3; ++c) {
      pixels[i + static_cast<std::size_t>(c)] = clear ? 0 : static_cast<std::uint8_t>(rng());
    }
    pixels[i + 3] = clear ? 0 : static_cast<std::uint8_t>(64 + rng() % 192);
  }
  for (FilterKind kind : {FilterKind::Minimum, FilterKind::Maximum}) {
    for (int r : {1, 3}) {
      Raster img = from_pixels(w, h, pixels);
      FilterParams p(kind, RadiusParams{static_cast<double>(r)});
      apply_filter(img, p, pool());
      const std::vector<std::uint8_t> got = dump(img);
      const bool maximum = kind == FilterKind::Maximum;
      int worst = 0;
      for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
          float e[4] = {maximum ? -1.0f : 2.0f, maximum ? -1.0f : 2.0f, maximum ? -1.0f : 2.0f, maximum ? -1.0f : 2.0f};
          for (int j = -r; j <= r; ++j) {
            for (int i = -r; i <= r; ++i) {
              const int sx = std::min(std::max(x + i, 0), w - 1);
              const int sy = std::min(std::max(y + j, 0), h - 1);
              const std::uint8_t *q = pixels.data() + (static_cast<std::size_t>(sy) * w + sx) * 4;
              for (int c = 0; c < 4; ++c) {
                if (c < 3 && q[3] == 0) {
                  continue;
                }
                const float v = unorm8(q[c]);
                e[c] = maximum ? std::max(e[c], v) : std::min(e[c], v);
              }
            }
          }
          const std::uint8_t *g = got.data() + (static_cast<std::size_t>(y) * w + x) * 4;
          const int a = quantize8(e[3]);
          worst = std::max(worst, std::abs(g[3] - a));
          if (a > 0) {
            for (int c = 0; c < 3; ++c) {
              const float v = e[c] < 0.0f || e[c] > 1.0f ? 0.0f : e[c];
              worst = std::max(worst, std::abs(g[c] - quantize8(v)));
            }
          }
        }
      }
      CHECK(worst <= 1);
    }
  }
}

TEST(gradient_stops_midpoints_and_opacity) {
  const Rgba8 black{{0, 0, 0, 255}};
  const Rgba8 white{{255, 255, 255, 255}};
  Raster two(300, 2);
  apply_gradient(two, linear(10.5f, 1.0f, 210.5f, 1.0f, black, white), pool());
  GradientParams g = linear(10.5f, 1.0f, 210.5f, 1.0f, black, white);
  g.color_stops = {{0.0f, 0.5f, black}, {1.0f, 0.5f, white}};
  g.alpha_stops = {{}};
  Raster lut(300, 2);
  apply_gradient(lut, g, pool());
  const std::vector<std::uint8_t> a = dump(two);
  const std::vector<std::uint8_t> b = dump(lut);
  int worst = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    worst = std::max(worst, std::abs(a[i] - b[i]));
  }
  CHECK(worst <= 1);
  Raster three(300, 2);
  g.color_stops = {{0.0f, 0.5f, black}, {0.5f, 0.25f, {{255, 0, 0, 255}}}, {1.0f, 0.5f, white}};
  apply_gradient(three, g, pool());
  CHECK(px(three, 110, 0) == (Px{255, 0, 0, 255}));
  CHECK(px(three, 60, 0) == (Px{128, 0, 0, 255}));
  const Px mid = px(three, 135, 0);
  CHECK(mid[0] == 255 && std::abs(mid[1] - 128) <= 1 && std::abs(mid[2] - 128) <= 1);
  Raster faded(300, 2);
  g.color_stops = {{0.0f, 0.5f, black}, {1.0f, 0.5f, black}};
  g.alpha_stops = {{0.0f, 0.5f, 1.0f}, {0.5f, 0.5f, 0.0f}, {1.0f, 0.5f, 1.0f}};
  apply_gradient(faded, g, pool());
  CHECK(px(faded, 10, 0) == (Px{0, 0, 0, 255}));
  CHECK(px(faded, 110, 0) == (Px{0, 0, 0, 0}));
  CHECK(px(faded, 210, 0) == (Px{0, 0, 0, 255}));
  const std::vector<float> table = gradient_lut({{0.25f, 0.5f, white}}, {{0.0f, 0.5f, 0.5f}});
  CHECK_EQ(table[0], 1.0f);
  CHECK_EQ(table[3], 0.5f);
}

TEST(gradient_interpolation_methods_match_reference_values) {
  const Rgba8 black{{0, 0, 0, 255}};
  const Rgba8 white{{255, 255, 255, 255}};
  const Rgba8 red{{255, 0, 0, 255}};
  const Rgba8 blue{{0, 0, 255, 255}};
  const Rgba8 yellow{{255, 255, 0, 255}};
  struct Case {
    Rgba8 a;
    Rgba8 b;
    GradientInterpolation method;
    float expect[3];
  };
  const Case cases[] = {
      {black, white, GradientInterpolation::Classic, {0.5001f, 0.5001f, 0.5001f}},
      {black, white, GradientInterpolation::Linear, {0.7354f, 0.7354f, 0.7354f}},
      {black, white, GradientInterpolation::Perceptual, {0.3887f, 0.3887f, 0.3887f}},
      {red, blue, GradientInterpolation::Linear, {0.7353f, 0.0f, 0.7354f}},
      {red, blue, GradientInterpolation::Perceptual, {0.5503f, 0.3256f, 0.6366f}},
      {yellow, blue, GradientInterpolation::Perceptual, {0.4224f, 0.6723f, 0.7806f}},
  };
  for (const Case &k : cases) {
    const std::vector<float> lut = gradient_lut(two_color_stops(k.a, k.b), two_alpha_stops(1.0f, 0.5f), k.method);
    const float *mid = lut.data() + static_cast<std::size_t>(2048) * 4;
    for (int c = 0; c < 3; ++c) {
      CHECK(std::abs(mid[c] - k.expect[c]) < 2e-3f);
    }
    CHECK(std::abs(mid[3] - 0.75f) < 1e-3f);
    const float *first = lut.data();
    const float *last = lut.data() + static_cast<std::size_t>(kGradientLut - 1) * 4;
    for (int c = 0; c < 3; ++c) {
      CHECK(std::abs(first[c] - unorm8(k.a[static_cast<std::size_t>(c)])) < 1e-4f);
      CHECK(std::abs(last[c] - unorm8(k.b[static_cast<std::size_t>(c)])) < 1e-4f);
    }
  }
  for (int v = 0; v < 256; v += 5) {
    const float rgb[3] = {unorm8(static_cast<std::uint8_t>(v)), unorm8(static_cast<std::uint8_t>(255 - v)), 0.25f};
    for (GradientInterpolation m : {GradientInterpolation::Linear, GradientInterpolation::Perceptual}) {
      float space[3];
      float back[3];
      gradient_to_space(m, rgb, space);
      gradient_from_space(m, space, back);
      for (int c = 0; c < 3; ++c) {
        CHECK(std::abs(back[c] - rgb[c]) < 2e-4f);
      }
    }
  }
  Raster classic(256, 1);
  Raster linear_light(256, 1);
  GradientParams p = linear(0.0f, 0.5f, 256.0f, 0.5f, black, white);
  apply_gradient(classic, p, pool());
  p.interpolation = GradientInterpolation::Linear;
  apply_gradient(linear_light, p, pool());
  CHECK(std::abs(px(classic, 128, 0)[0] - 128) <= 1);
  CHECK(std::abs(px(linear_light, 128, 0)[0] - 188) <= 1);
  CHECK(px(linear_light, 0, 0)[0] <= 7 && px(classic, 0, 0)[0] <= 1);
  CHECK(px(linear_light, 255, 0)[0] >= 254);
  GradientInterpolation parsed = GradientInterpolation::Classic;
  CHECK(parse_gradient_interpolation("perceptual", parsed) && parsed == GradientInterpolation::Perceptual);
  CHECK(!parse_gradient_interpolation("smooth", parsed));
  CHECK_EQ(std::string(gradient_interpolation_name(GradientInterpolation::Linear)), std::string("linear"));
}

TEST(gradient_and_bucket_blend_modes_and_gradient_dither) {
  Raster g(200, 4);
  fill_raw(g, {{200, 100, 50, 255}});
  GradientParams p = linear(0.5f, 1.0f, 199.5f, 1.0f, {{255, 255, 255, 255}}, {{0, 0, 0, 255}});
  p.blend = BlendMode::Multiply;
  apply_gradient(g, p, pool());
  CHECK(std::abs(px(g, 0, 1)[0] - 200) <= 2);
  CHECK(px(g, 100, 1)[0] < 120);
  CHECK(px(g, 199, 1)[0] <= 2);
  Raster plain(200, 4);
  Raster dithered(200, 4);
  GradientParams q = linear(0.5f, 1.0f, 199.5f, 1.0f, {{0, 0, 0, 255}}, {{40, 40, 40, 255}});
  apply_gradient(plain, q, pool());
  q.dither = true;
  apply_gradient(dithered, q, pool());
  int changed = 0;
  int worst = 0;
  for (int x = 0; x < 200; ++x) {
    const int d = std::abs(px(dithered, x, 2)[0] - px(plain, x, 2)[0]);
    changed += d != 0;
    worst = std::max(worst, d);
  }
  CHECK(changed > 20);
  CHECK(worst <= 1);
  Raster b(20, 20);
  fill_raw(b, {{200, 100, 50, 255}});
  FloodParams f = flood(5, 5, {{128, 128, 128, 255}}, 0, true);
  f.blend = BlendMode::Multiply;
  flood_fill(b, f, nullptr, pool());
  CHECK(std::abs(px(b, 5, 5)[0] - 100) <= 1);
  CHECK(std::abs(px(b, 5, 5)[1] - 50) <= 1);
}

TEST(bucket_antialias_softens_only_the_region_edge) {
  auto disk = [] {
    Raster r(64, 64);
    fill_raw(r, {{255, 255, 255, 255}});
    std::vector<std::uint8_t> px(64 * 64 * 4);
    read_pixels(r, r.canvas(), px.data(), 64 * 4, pool());
    for (int y = 0; y < 64; ++y) {
      for (int x = 0; x < 64; ++x) {
        if ((x - 32) * (x - 32) + (y - 32) * (y - 32) < 15 * 15) {
          std::uint8_t *q = px.data() + (y * 64 + x) * 4;
          q[0] = 0;
          q[1] = 0;
          q[2] = 0;
        }
      }
    }
    write_pixels(r, 0, 0, px.data(), 64, 64, 64 * 4, pool());
    return r;
  };
  Raster hard = disk();
  Raster soft = disk();
  FloodParams f = flood(32, 32, {{255, 0, 0, 255}}, 0, true);
  flood_fill(hard, f, nullptr, pool());
  f.antialias = true;
  flood_fill(soft, f, nullptr, pool());
  CHECK(px(soft, 32, 32) == (Px{255, 0, 0, 255}));
  CHECK(px(soft, 2, 2) == (Px{255, 255, 255, 255}));
  int partial = 0;
  for (int x = 10; x < 54; ++x) {
    const Px p = px(soft, x, 32);
    partial += p[0] == 255 && p[1] > 0 && p[1] < 255;
  }
  CHECK(partial >= 2);
  CHECK(px(hard, 17, 32)[1] == 255 || px(hard, 17, 32)[1] == 0);
}
