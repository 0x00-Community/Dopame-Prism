#include "harness.hpp"

#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace editor;

namespace {

using Polygon = std::vector<std::array<double, 2>>;

double area_in_pixel(Polygon poly, double x0, double y0) {
  const double edges[4][3] = {{1, 0, x0}, {-1, 0, -(x0 + 1)}, {0, 1, y0}, {0, -1, -(y0 + 1)}};
  for (const auto &e : edges) {
    Polygon out;
    for (std::size_t i = 0; i < poly.size(); ++i) {
      const auto &p = poly[i];
      const auto &q = poly[(i + 1) % poly.size()];
      const double dp = e[0] * p[0] + e[1] * p[1] - e[2];
      const double dq = e[0] * q[0] + e[1] * q[1] - e[2];
      if (dp >= 0) {
        out.push_back(p);
      }
      if ((dp >= 0) != (dq >= 0)) {
        const double t = dp / (dp - dq);
        out.push_back({p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t});
      }
    }
    poly = std::move(out);
    if (poly.empty()) {
      return 0.0;
    }
  }
  double area = 0.0;
  for (std::size_t i = 0; i < poly.size(); ++i) {
    const auto &p = poly[i];
    const auto &q = poly[(i + 1) % poly.size()];
    area += p[0] * q[1] - q[0] * p[1];
  }
  return std::fabs(area) / 2.0;
}

Polygon random_polygon(std::mt19937 &rng, int iter, int w, int h) {
  std::uniform_real_distribution<double> ux(-50, w + 50);
  std::uniform_real_distribution<double> uy(-50, h + 50);
  if (iter % 3 == 0) {
    double x0 = ux(rng);
    double y0 = uy(rng);
    double x1 = ux(rng);
    double y1 = uy(rng);
    if (x1 < x0) {
      std::swap(x0, x1);
    }
    if (y1 < y0) {
      std::swap(y0, y1);
    }
    return {{{x0, y0}}, {{x1, y0}}, {{x1, y1}}, {{x0, y1}}};
  }
  const double cx = ux(rng);
  const double cy = uy(rng);
  Polygon poly;
  for (int k = 0; k < 7; ++k) {
    const double a = k * 2 * 3.14159265358979323846 / 7;
    const double r = 100 + 250 * static_cast<double>(rng() % 100) / 100.0;
    poly.push_back({{cx + r * std::cos(a), cy + r * std::sin(a)}});
  }
  return poly;
}

}

TEST(rasterize_area_is_the_exact_area_of_polygons_across_tiles) {
  ThreadPool pool(4);
  std::mt19937 rng(7);
  constexpr int kW = 700;
  constexpr int kH = 600;
  int overall = 0;
  for (int iter = 0; iter < 40; ++iter) {
    const Polygon poly = random_polygon(rng, iter, kW, kH);
    std::vector<double> points;
    for (const auto &p : poly) {
      points.push_back(p[0]);
      points.push_back(p[1]);
    }
    const Coverage c = rasterize_area(points, {}, kW, kH, pool);
    std::vector<std::uint8_t> got(static_cast<std::size_t>(kW) * kH);
    read_selection(c.grid, IRect{0, 0, kW, kH}, got.data(), kW, pool);
    int worst = 0;
    for (int y = 0; y < kH; ++y) {
      for (int x = 0; x < kW; ++x) {
        const int exact = static_cast<int>(std::lround(area_in_pixel(poly, x, y) * 255));
        worst = std::max(worst, std::abs(exact - got[static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)]));
      }
    }
    overall = std::max(overall, worst);
    CHECK(worst <= 1);
  }
  std::printf("  40 polygons on 700x600: worst edge alpha error %d against the exact area\n", overall);
}

TEST(rasterize_area_keeps_edges_that_end_on_a_tile_boundary) {
  ThreadPool pool(4);
  std::mt19937 rng(11);
  std::uniform_real_distribution<double> uy(0, 600);
  constexpr int kW = 700;
  constexpr int kH = 600;
  int overall = 0;
  for (int iter = 0; iter < 60; ++iter) {
    const double tip = (iter % 2 == 0) ? 256.0 : 512.0;
    const double far = (iter % 4 < 2) ? tip + 37.0 + uy(rng) / 4 : tip - 37.0 - uy(rng) / 4;
    double ya = uy(rng);
    double yb = uy(rng);
    if (yb < ya) {
      std::swap(ya, yb);
    }
    const Polygon poly = {{{far, ya}}, {{tip, ya + (yb - ya) * 0.37}}, {{far, yb}}};
    std::vector<double> points;
    for (const auto &p : poly) {
      points.push_back(p[0]);
      points.push_back(p[1]);
    }
    const Coverage c = rasterize_area(points, {}, kW, kH, pool);
    std::vector<std::uint8_t> got(static_cast<std::size_t>(kW) * kH);
    read_selection(c.grid, IRect{0, 0, kW, kH}, got.data(), kW, pool);
    int worst = 0;
    for (int y = 0; y < kH; ++y) {
      for (int x = 0; x < kW; ++x) {
        const int exact = static_cast<int>(std::lround(area_in_pixel(poly, x, y) * 255));
        worst = std::max(worst, std::abs(exact - got[static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)]));
      }
    }
    overall = std::max(overall, worst);
    CHECK(worst <= 1);
  }
  std::printf("  60 triangles with a corner on a tile boundary: worst edge alpha error %d\n", overall);
}

TEST(rasterize_area_fills_only_the_covered_rows_of_a_tile) {
  ThreadPool pool(4);
  constexpr int kW = 640;
  constexpr int kH = 1394;
  const Polygon rects[] = {{{{0, 900}}, {{640, 900}}, {{640, 1394}}, {{0, 1394}}},
                           {{{-106, -30}}, {{702, -30}}, {{702, 100}}, {{-106, 100}}},
                           {{{40, 1242}}, {{600, 1242}}, {{600, 1244}}, {{40, 1244}}}};
  int overall = 0;
  for (const Polygon &poly : rects) {
    std::vector<double> points;
    for (const auto &p : poly) {
      points.push_back(p[0]);
      points.push_back(p[1]);
    }
    const SelectionPtr area =
        apply_coverage(nullptr, rasterize_area(points, {}, kW, kH, pool), 0.0, SelectMode::Replace, pool);
    REQUIRE(area != nullptr);
    std::vector<std::uint8_t> got(static_cast<std::size_t>(kW) * kH);
    read_selection(*area, IRect{0, 0, kW, kH}, got.data(), kW, pool);
    int worst = 0;
    for (int y = 0; y < kH; ++y) {
      for (int x = 0; x < kW; ++x) {
        const int exact = static_cast<int>(std::lround(area_in_pixel(poly, x, y) * 255));
        worst = std::max(worst, std::abs(exact - got[static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)]));
      }
    }
    overall = std::max(overall, worst);
    CHECK(worst == 0);
  }
  std::printf("  pixel-aligned rects that end inside a tile row: worst error %d\n", overall);
}
