#include "harness.hpp"

#include "editor/operators/segment/edge_map.hpp"
#include "editor/operators/segment/max_flow.hpp"
#include "editor/operators/segment/quick_select.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <array>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace editor;

namespace {

ThreadPool &pool() {
  static ThreadPool p(4);
  return p;
}

using Rgb8 = std::array<std::uint8_t, 3>;

constexpr Rgb8 kRed{200, 60, 60};
constexpr Rgb8 kBlue{60, 60, 200};

struct Image {
  int w = 0;
  int h = 0;
  std::vector<std::uint8_t> px;

  void set(int x, int y, Rgb8 c) {
    std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
    p[0] = c[0];
    p[1] = c[1];
    p[2] = c[2];
    p[3] = 255;
  }

  RgbaReader reader() const {
    return [this](const IRect &r, std::uint8_t *dst, std::size_t stride) {
      for (int y = 0; y < r.h; ++y) {
        std::memcpy(dst + static_cast<std::size_t>(y) * stride,
                    px.data() + (static_cast<std::size_t>(r.y + y) * w + r.x) * 4, static_cast<std::size_t>(r.w) * 4);
      }
    };
  }
};

Image scene(int w, int h, Rgb8 bg, Rgb8 fg, int x0, int y0, int x1, int y1) {
  Image img{w, h, std::vector<std::uint8_t>(static_cast<std::size_t>(w) * h * 4)};
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      img.set(x, y, x >= x0 && x < x1 && y >= y0 && y < y1 ? fg : bg);
    }
  }
  return img;
}

Image square(int w, int side, Rgb8 fg, Rgb8 bg) {
  const int x0 = (w - side) / 2;
  return scene(w, w, bg, fg, x0, x0, x0 + side, x0 + side);
}

struct Result {
  int w = 0;
  int h = 0;
  std::vector<std::uint8_t> cover;
  QuickRegion region;

  int at(int x, int y) const { return cover[static_cast<std::size_t>(y) * w + x]; }
  int count() const {
    int n = 0;
    for (std::uint8_t v : cover) {
      n += v >= 128 ? 1 : 0;
    }
    return n;
  }
  std::pair<int, int> inside_outside(int x0, int y0, int x1, int y1) const {
    int in = 0;
    int out = 0;
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        if (at(x, y) >= 128) {
          (x >= x0 && x < x1 && y >= y0 && y < y1 ? in : out) += 1;
        }
      }
    }
    return {in, out};
  }
};

Result run(const Image &img, const std::vector<double> &pts, double size, const Mask *existing = nullptr,
           QuickBias bias = QuickBias::None) {
  Result r;
  r.w = img.w;
  r.h = img.h;
  r.cover.assign(static_cast<std::size_t>(img.w) * img.h, 0);
  if (!quick_select(img.reader(), img.w, img.h, pts, size, existing, bias, pool(), r.region)) {
    return r;
  }
  const IRect &q = r.region.rect;
  for (int y = 0; y < q.h; ++y) {
    std::memcpy(r.cover.data() + static_cast<std::size_t>(q.y + y) * img.w + q.x,
                r.region.cover.data() + static_cast<std::size_t>(y) * q.w, static_cast<std::size_t>(q.w));
  }
  return r;
}

void expect(bool ok, const std::string &what) {
  if (!ok) {
    testing::report(__FILE__, __LINE__, what);
  }
}

SelectionPtr rect_selection(int w, int h, double x, double y, double rw, double rh) {
  SelectionShape s;
  s.kind = ShapeKind::Rect;
  s.x = x;
  s.y = y;
  s.w = rw;
  s.h = rh;
  return apply_coverage(nullptr, rasterize_shape(s, false, w, h, pool()), 0.0, SelectMode::Replace, pool());
}

}

TEST(max_flow_cuts_the_cheapest_edge) {
  FlowGraph g(3, 2);
  g.add_terminal(0, 5.0f, 0.0f);
  g.add_terminal(2, 0.0f, 5.0f);
  g.add_edge(0, 1, 3.0f, 3.0f);
  g.add_edge(1, 2, 1.0f, 1.0f);
  CHECK(std::abs(g.solve() - 1.0) < 1e-6);
  CHECK(g.source_side(0));
  CHECK(g.source_side(1));
  CHECK(!g.source_side(2));
}

TEST(max_flow_folds_both_terminal_capacities) {
  FlowGraph g(2, 1);
  g.add_terminal(0, 2.0f, 0.5f);
  g.add_terminal(1, 0.25f, 3.0f);
  g.add_edge(0, 1, 1.0f, 0.0f);
  CHECK(std::abs(g.solve() - 1.75) < 1e-6);
  CHECK(g.source_side(0));
  CHECK(!g.source_side(1));
}

TEST(quick_select_photoshop254_works_at_full_or_exactly_half_resolution) {
  CHECK_EQ(quick_working_step(512, 512), 1);
  CHECK_EQ(quick_working_step(513, 512), 2);
  CHECK_EQ(quick_working_step(520, 300), 1);
  CHECK_EQ(quick_working_step(900, 300), 2);
  CHECK_EQ(quick_working_step(5000, 3500), 2);
  const Result r = run(square(640, 200, kRed, kBlue), {320.0, 320.0}, 30.0);
  const std::array<int, 7> want{0, 0, 0, 64, 191, 255, 255};
  for (int i = 0; i < 7; ++i) {
    expect(r.at(216 + i, 320) == want[static_cast<std::size_t>(i)],
           "edge step at x " + std::to_string(216 + i) + ": " + std::to_string(r.at(216 + i, 320)));
  }
}

TEST(quick_select_photoshop254_click_in_a_flat_area_selects_about_the_brush) {
  const Result r = run(scene(400, 400, kRed, kRed, 0, 0, 0, 0), {200.0, 200.0}, 30.0);
  const int n = r.count();
  expect(n >= 700 && n < 1600, "flat click selected " + std::to_string(n) + " px");
}

TEST(quick_select_photoshop254_click_takes_a_220_square_but_not_a_240_one) {
  const Result a = run(square(500, 220, kRed, kBlue), {250.0, 250.0}, 30.0);
  const auto [in, out] = a.inside_outside(140, 140, 360, 360);
  expect(in >= 220 * 220 - 10 && out == 0, "220: " + std::to_string(in) + " in, " + std::to_string(out) + " out");
  const int n = run(square(500, 240, kRed, kBlue), {250.0, 250.0}, 30.0).count();
  expect(n < 2000, "240: " + std::to_string(n) + " px");
}

TEST(quick_select_photoshop254_weak_edge_holds_a_94_square_but_not_a_120_one) {
  const Rgb8 lo{125, 110, 110};
  const Rgb8 hi{110, 110, 125};
  const Result a = run(square(500, 94, lo, hi), {250.0, 250.0}, 30.0);
  const auto [in, out] = a.inside_outside(203, 203, 297, 297);
  expect(in >= 94 * 94 - 10 && out == 0, "94: " + std::to_string(in) + " in, " + std::to_string(out) + " out");
  const int n = run(square(500, 120, lo, hi), {250.0, 250.0}, 30.0).count();
  expect(n < 2000, "120: " + std::to_string(n) + " px");
}

TEST(quick_select_photoshop254_takes_a_narrow_bar_end_to_end_but_only_the_end_near_it) {
  const Image img = scene(500, 500, kBlue, kRed, 100, 50, 180, 450);
  const auto [in, out] = run(img, {140.0, 250.0}, 30.0).inside_outside(100, 50, 180, 450);
  expect(in >= 80 * 400 - 10 && out == 0, "middle: " + std::to_string(in) + " in, " + std::to_string(out) + " out");
  const auto [end_in, rest] = run(img, {140.0, 420.0}, 30.0).inside_outside(100, 380, 180, 450);
  expect(end_in > 2500 && rest == 0, "end: " + std::to_string(end_in) + " in, " + std::to_string(rest) + " elsewhere");
}

TEST(quick_select_photoshop254_short_drag_takes_what_a_click_does_not) {
  const Image img = square(500, 300, kRed, kBlue);
  const int click = run(img, {250.0, 250.0}, 30.0).count();
  expect(click < 2000, "click: " + std::to_string(click) + " px");
  const auto [in, out] = run(img, {220.0, 250.0, 280.0, 250.0}, 30.0).inside_outside(100, 100, 400, 400);
  expect(in >= 300 * 300 - 10 && out == 0, "drag: " + std::to_string(in) + " in, " + std::to_string(out) + " out");
}

TEST(quick_select_photoshop254_large_document_grows_its_window_to_the_object) {
  const Image img = scene(1000, 600, kBlue, kRed, 20, 260, 980, 340);
  const Result r = run(img, {500.5, 300.5}, 30.0);
  const auto [in, out] = r.inside_outside(20, 260, 980, 340);
  expect(in >= 960 * 80 * 98 / 100 && out < 2000, std::to_string(in) + " in, " + std::to_string(out) + " out");
  expect(r.region.windows > 1, "windows tried: " + std::to_string(r.region.windows));
}

TEST(quick_select_photocraft_stops_at_a_thin_dark_line) {
  std::mt19937 rng(9);
  std::normal_distribution<double> noise(0.0, 0.03 * 255.0);
  Image img{120, 80, std::vector<std::uint8_t>(120 * 80 * 4)};
  for (int y = 0; y < 80; ++y) {
    for (int x = 0; x < 120; ++x) {
      if (x == 60 || x == 61) {
        img.set(x, y, {13, 13, 13});
        continue;
      }
      const double n = noise(rng);
      auto c = [&](double v) { return static_cast<std::uint8_t>(std::clamp(v + n, 0.0, 255.0)); };
      img.set(x, y, {c(153.0), c(153.0), c(140.0)});
    }
  }
  const Result r = run(img, {30.0, 40.0}, 6.0);
  CHECK(r.at(10, 10) >= 128);
  CHECK(r.at(50, 70) >= 128);
  const auto [right, left] = r.inside_outside(63, 0, 120, 80);
  expect(right == 0 && left > 0, "crossed the line: " + std::to_string(right) + " px");
}

TEST(quick_select_misses_off_canvas_strokes) {
  const Image img = square(100, 40, kRed, kBlue);
  QuickRegion region;
  CHECK(!quick_select(img.reader(), 100, 100, {-500.0, -500.0}, 8.0, nullptr, QuickBias::None, pool(), region));
  CHECK(!quick_select(img.reader(), 100, 100, {5000.0, 50.0}, 8.0, nullptr, QuickBias::None, pool(), region));
}

TEST(quick_select_is_deterministic) {
  std::mt19937 rng(4);
  std::uniform_int_distribution<int> u(0, 255);
  Image img{700, 520, std::vector<std::uint8_t>(700 * 520 * 4)};
  for (int y = 0; y < 520; ++y) {
    for (int x = 0; x < 700; ++x) {
      const int base = (x / 90 + y / 70) % 3 * 70 + 40;
      img.set(x, y, {static_cast<std::uint8_t>(base + u(rng) % 20), static_cast<std::uint8_t>(base),
                     static_cast<std::uint8_t>(255 - base - u(rng) % 20)});
    }
  }
  const std::vector<double> stroke{300.0, 250.0, 340.0, 260.0, 380.0, 240.0};
  const Result a = run(img, stroke, 40.0);
  const Result b = run(img, stroke, 40.0);
  CHECK(a.count() > 0);
  CHECK(a.cover == b.cover);
  CHECK(a.region.rect == b.region.rect);
}

TEST(quick_select_subtract_frees_pixels_outside_the_selection) {
  const Image img = scene(300, 300, kBlue, kRed, 100, 100, 200, 200);
  SelectionPtr leak = rect_selection(300, 300, 100, 100, 130, 100);
  const Result plain = run(img, {215.0, 150.0}, 20.0);
  const Result r = run(img, {215.0, 150.0}, 20.0, leak.get(), QuickBias::Subtract);
  SelectionPtr after = apply_coverage(leak.get(), [&] {
    Coverage c;
    c.grid = Mask(300, 300);
    for (int ty = 0; ty < c.grid.tiles_y(); ++ty) {
      for (int tx = 0; tx < c.grid.tiles_x(); ++tx) {
        const IRect tr = c.grid.tile_rect(tx, ty);
        auto tile = std::make_shared<MaskTile>();
        std::memset(tile->px, 0, kMaskTilePixels);
        for (int y = 0; y < tr.h; ++y) {
          std::memcpy(tile->px + static_cast<std::size_t>(y) * kTileSize,
                      r.cover.data() + static_cast<std::size_t>(tr.y + y) * 300 + tr.x, static_cast<std::size_t>(tr.w));
        }
        c.grid.set_tile(tx, ty, finish_mask_tile(std::move(tile), {0, 0, tr.w, tr.h}));
      }
    }
    return c;
  }(), 0.0, SelectMode::Subtract, pool());
  CHECK_EQ(after->at(150, 150), 255);
  CHECK_EQ(after->at(199, 101), 255);
  CHECK_EQ(after->at(205, 105), 0);
  CHECK_EQ(after->at(228, 197), 0);
  expect(plain.at(228, 197) == 0, "without the selection the click should stay near the brush");
}

TEST(quick_select_subtract_across_a_band_cuts_only_near_the_stroke) {
  const Image img = scene(1000, 2000, kBlue, kBlue, 0, 0, 0, 0);
  SelectionPtr band = rect_selection(1000, 2000, 425, 200, 150, 1600);
  std::vector<double> pts;
  for (int x = 380; x <= 620; x += 20) {
    pts.push_back(x);
    pts.push_back(1000.0);
  }
  const Result r = run(img, pts, 150.0, band.get(), QuickBias::Subtract);
  CHECK(r.at(500, 1000) >= 128);
  CHECK(r.at(500, 300) < 128);
  CHECK(r.at(500, 1700) < 128);
}

TEST(quick_select_add_closes_a_gap_to_the_selection) {
  const Image img = scene(300, 300, kBlue, kBlue, 0, 0, 0, 0);
  SelectionPtr left = rect_selection(300, 300, 0, 0, 150, 300);
  const Result plain = run(img, {166.0, 150.0}, 20.0);
  const Result r = run(img, {166.0, 150.0}, 20.0, left.get(), QuickBias::Add);
  CHECK(plain.at(151, 150) < 128);
  CHECK(r.at(151, 150) >= 128);
  CHECK(r.at(166, 150) >= 128);
  CHECK(r.at(200, 150) < 128);
}

TEST(quick_select_add_leaves_the_selection_far_from_the_stroke_alone) {
  const Image img = scene(400, 300, kBlue, kRed, 0, 0, 155, 300);
  SelectionPtr left = rect_selection(400, 300, 0, 0, 150, 300);
  const Result r = run(img, {300.0, 150.0}, 20.0, left.get(), QuickBias::Add);
  CHECK(r.at(300, 150) >= 128);
  CHECK(r.at(152, 280) < 128);
  CHECK(r.at(152, 150) < 128);
  CHECK(r.at(260, 150) < 128);
}

TEST(quick_select_rim_dips_just_inside_the_edge) {
  std::vector<std::uint8_t> cover(40 * 40, 0);
  for (int y = 10; y < 30; ++y) {
    for (int x = 10; x < 30; ++x) {
      cover[static_cast<std::size_t>(y) * 40 + x] = 255;
    }
  }
  enhance_rim(cover, 40, 40, 4.0f, 0.01f);
  CHECK_EQ(cover[20 * 40 + 20], 255);
  const int edge = cover[20 * 40 + 10];
  CHECK(edge >= 252 && edge <= 254);
  CHECK_EQ(cover[20 * 40 + 9], 0);
}

TEST(edge_map_places_ridges_at_the_sub_pixel_edge_centre) {
  const int w = 24;
  const int h = 12;
  std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::uint8_t v = x < 10 ? 0 : x == 10 ? 64 : x == 11 ? 191 : 255;
      std::uint8_t *p = rgba.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      p[0] = p[1] = p[2] = v;
      p[3] = 255;
    }
  }
  const IRect canvas{0, 0, w, h};
  const IRect area{4, 2, 16, 8};
  const IRect source = edge_source_rect(area, canvas);
  CHECK(source == (IRect{2, 0, 20, 12}));
  std::vector<std::uint8_t> crop(static_cast<std::size_t>(source.w) * source.h * 4);
  for (int y = 0; y < source.h; ++y) {
    std::memcpy(crop.data() + static_cast<std::size_t>(y) * source.w * 4,
                rgba.data() + (static_cast<std::size_t>(source.y + y) * w + source.x) * 4,
                static_cast<std::size_t>(source.w) * 4);
  }
  std::vector<std::uint8_t> out(static_cast<std::size_t>(area.w) * area.h * 4);
  edge_features(crop.data(), source, area, out.data(), pool());
  auto px = [&](int x, int y) { return out.data() + (static_cast<std::size_t>(y - area.y) * area.w + (x - area.x)) * 4; };
  auto offset = [](std::uint8_t b) { return static_cast<int>(static_cast<std::int8_t>(b)) / 254.0; };
  CHECK(px(10, 5)[0] > px(9, 5)[0]);
  CHECK_EQ(px(10, 5)[1], 0);
  CHECK(px(10, 5)[2] != kEdgeNoRidge);
  CHECK(px(11, 5)[2] != kEdgeNoRidge);
  CHECK_EQ(px(9, 5)[2], kEdgeNoRidge);
  CHECK_EQ(px(15, 5)[2], kEdgeNoRidge);
  CHECK(std::abs(10.5 + offset(px(10, 5)[2]) - 11.0) < 0.02);
  CHECK(std::abs(11.5 + offset(px(11, 5)[2]) - 11.0) < 0.02);
  CHECK(std::abs(offset(px(10, 5)[3])) < 0.01);
}

TEST(edge_map_encodes_the_gradient_axis) {
  const Image img = scene(20, 20, kBlue, kRed, 0, 0, 20, 10);
  const IRect canvas{0, 0, 20, 20};
  const IRect area{0, 0, 20, 20};
  std::vector<std::uint8_t> out(20 * 20 * 4);
  edge_features(img.px.data(), edge_source_rect(area, canvas), area, out.data(), pool());
  const std::uint8_t *edge = out.data() + (9 * 20 + 10) * 4;
  CHECK_EQ(edge[0], 140);
  CHECK_EQ(edge[1], 128);
  CHECK_EQ(out[(2 * 20 + 2) * 4], 0);
}
