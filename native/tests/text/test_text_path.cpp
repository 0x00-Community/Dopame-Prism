#include "harness.hpp"

#include "../../src/text/path_internal.hpp"
#include "editor/text/text_layout.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>

using namespace editor;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kArc = 0.5522847498307936;

TextEngine &typeset() {
  static TextEngine engine;
  const std::string here = __FILE__;
  engine.set_font_dir(here.substr(0, here.rfind("/text/")) + "/fixtures/fonts");
  return engine;
}

TextSpec base(const std::string &content, double size = 20.0) {
  TextSpec s;
  s.content = content;
  s.style.font = "\"Noto Sans\"";
  s.style.size = size;
  s.style.color = std::array<std::uint8_t, 3>{0, 0, 0};
  s.leading = size * 1.2;
  return s;
}

std::array<double, 6> corner(double x, double y) { return {x, y, x, y, x, y}; }

TextSubpath line_path(double x0, double y0, double x1, double y1) {
  TextSubpath sp;
  sp.anchors = {corner(x0, y0), corner(x1, y1)};
  return sp;
}

TextSubpath circle(double cx, double cy, double r) {
  const double k = r * kArc;
  TextSubpath sp;
  sp.closed = true;
  sp.anchors = {{cx - r, cy, cx - r, cy + k, cx - r, cy - k},
                {cx, cy - r, cx - k, cy - r, cx + k, cy - r},
                {cx + r, cy, cx + r, cy - k, cx + r, cy + k},
                {cx, cy + r, cx + k, cy + r, cx - k, cy + r}};
  return sp;
}

TextSubpath rect_path(double x, double y, double w, double h) {
  TextSubpath sp;
  sp.closed = true;
  sp.anchors = {corner(x, y), corner(x + w, y), corner(x + w, y + h), corner(x, y + h)};
  return sp;
}

TextSubpath star(double cx, double cy, double r, double inner, int points) {
  TextSubpath sp;
  sp.closed = true;
  for (int i = 0; i < points * 2; ++i) {
    const double a = -kPi / 2.0 + kPi * i / points;
    const double k = i % 2 == 1 ? inner : r;
    sp.anchors.push_back(corner(cx + std::cos(a) * k, cy + std::sin(a) * k));
  }
  return sp;
}

TextSpec on(const std::string &content, const TextSubpath &sp, double start = 0.0) {
  TextSpec s = base(content);
  TextPathSpec p;
  p.subpaths = {sp};
  p.start = start;
  s.path = p;
  return s;
}

TextSpec in(const std::string &content, std::vector<TextSubpath> rings, double size = 16.0) {
  TextSpec s = base(content, size);
  TextPathSpec p;
  p.mode = TextPathMode::In;
  p.subpaths = std::move(rings);
  s.path = p;
  return s;
}

void anchor_of(const PlacedGlyph &placed, const PlacedGlyph &flat, double &ax, double &ay) {
  const double lx = flat.x - flat.mid;
  const double ly = flat.y;
  const double c = std::cos(placed.angle);
  const double s = std::sin(placed.angle);
  ax = placed.x - (lx * c - ly * s);
  ay = placed.y - (lx * s + ly * c);
}

TextLayout flat_line(const TextSpec &spec) {
  TextSpec flat = spec;
  flat.path.reset();
  flat.x = 0.0;
  flat.y = 0.0;
  return typeset().layout(flat, 1.0);
}

double wrap_angle(double a) {
  while (a > kPi) {
    a -= 2.0 * kPi;
  }
  while (a <= -kPi) {
    a += 2.0 * kPi;
  }
  return a;
}

struct Bezier {
  double x[4];
  double y[4];

  void at(double t, double &px, double &py) const {
    const double u = 1.0 - t;
    px = u * u * u * x[0] + 3 * u * u * t * x[1] + 3 * u * t * t * x[2] + t * t * t * x[3];
    py = u * u * u * y[0] + 3 * u * u * t * y[1] + 3 * u * t * t * y[2] + t * t * t * y[3];
  }

  double tangent(double t) const {
    const double u = 1.0 - t;
    const double dx = 3 * u * u * (x[1] - x[0]) + 6 * u * t * (x[2] - x[1]) + 3 * t * t * (x[3] - x[2]);
    const double dy = 3 * u * u * (y[1] - y[0]) + 6 * u * t * (y[2] - y[1]) + 3 * t * t * (y[3] - y[2]);
    return std::atan2(dy, dx);
  }

  double param_at(double s) const {
    double px = x[0];
    double py = y[0];
    double walked = 0.0;
    const int n = 200000;
    for (int i = 1; i <= n; ++i) {
      double qx = 0.0;
      double qy = 0.0;
      at(static_cast<double>(i) / n, qx, qy);
      const double d = std::hypot(qx - px, qy - py);
      if (walked + d >= s) {
        return (i - 1 + (s - walked) / d) / n;
      }
      walked += d;
      px = qx;
      py = qy;
    }
    return 1.0;
  }
};

}

TEST(text_path_on_a_straight_line_matches_point_text) {
  const TextSpec spec = on("Path type", line_path(10, 100, 410, 100));
  const TextLayout l = typeset().layout(spec, 1.0);
  TextSpec point = base("Path type");
  point.x = 10;
  point.y = 100;
  const TextLayout p = typeset().layout(point, 1.0);
  CHECK_EQ(l.glyphs.size(), p.glyphs.size());
  CHECK(!l.overflow);
  for (std::size_t i = 0; i < l.glyphs.size() && i < p.glyphs.size(); ++i) {
    CHECK_NEAR(l.glyphs[i].x, p.glyphs[i].x, 1e-6);
    CHECK_NEAR(l.glyphs[i].y, p.glyphs[i].y, 1e-6);
    CHECK_NEAR(l.glyphs[i].angle, 0.0, 1e-9);
  }
  CHECK_EQ(l.path_carets.size(), l.carets.size());
  CHECK_NEAR(l.path_carets.back().x, p.carets.back(), 1e-6);
  CHECK_NEAR(l.path_length, 400.0, 1e-9);
}

TEST(text_path_on_a_diagonal_rotates_every_glyph) {
  const TextSpec spec = on("Slope", line_path(0, 0, 300, 300));
  const TextLayout l = typeset().layout(spec, 1.0);
  const TextLayout flat = flat_line(spec);
  CHECK_EQ(l.glyphs.size(), flat.glyphs.size());
  for (std::size_t i = 0; i < l.glyphs.size(); ++i) {
    CHECK_NEAR(l.glyphs[i].angle, kPi / 4.0, 1e-9);
    double ax = 0.0;
    double ay = 0.0;
    anchor_of(l.glyphs[i], flat.glyphs[i], ax, ay);
    CHECK_NEAR(ax, flat.glyphs[i].mid / std::sqrt(2.0), 1e-6);
    CHECK_NEAR(ay, flat.glyphs[i].mid / std::sqrt(2.0), 1e-6);
  }
}

TEST(text_path_on_a_circle_sits_each_glyph_midpoint_on_the_arc) {
  const double r = 96.0;
  const TextSpec spec = on("Text set on a circular path", circle(128, 128, r), 0.0);
  const TextLayout l = typeset().layout(spec, 1.0);
  const TextLayout flat = flat_line(spec);
  CHECK_EQ(l.glyphs.size(), flat.glyphs.size());
  CHECK_NEAR(l.path_length, 2.0 * kPi * r, 0.15);
  double worst_r = 0.0;
  double worst_a = 0.0;
  for (std::size_t i = 0; i < l.glyphs.size(); ++i) {
    double ax = 0.0;
    double ay = 0.0;
    anchor_of(l.glyphs[i], flat.glyphs[i], ax, ay);
    worst_r = std::max(worst_r, std::fabs(std::hypot(ax - 128, ay - 128) - r));
    const double polar = kPi + flat.glyphs[i].mid / r;
    CHECK_NEAR(std::atan2(std::sin(polar), std::cos(polar)), std::atan2(ay - 128, ax - 128), 2e-3);
    worst_a = std::max(worst_a, std::fabs(wrap_angle(l.glyphs[i].angle - (polar + kPi / 2.0))));
  }
  std::printf("  circle r=96: worst radius error %.4f px, worst angle error %.5f rad over %zu glyphs\n", worst_r,
              worst_a, l.glyphs.size());
  CHECK(worst_r < 0.05);
  CHECK(worst_a < 0.02);
}

TEST(text_path_on_a_bezier_follows_the_true_tangent) {
  const Bezier b{{20, 120, 280, 380}, {200, 20, 380, 200}};
  TextSubpath sp;
  sp.anchors = {{b.x[0], b.y[0], b.x[0], b.y[0], b.x[1], b.y[1]}, {b.x[3], b.y[3], b.x[2], b.y[2], b.x[3], b.y[3]}};
  const TextSpec spec = on("Along an S curve", sp, 12.0);
  const TextLayout l = typeset().layout(spec, 1.0);
  const TextLayout flat = flat_line(spec);
  CHECK_EQ(l.glyphs.size(), flat.glyphs.size());
  double worst_p = 0.0;
  double worst_a = 0.0;
  for (std::size_t i = 0; i < l.glyphs.size(); ++i) {
    const double t = b.param_at(12.0 + flat.glyphs[i].mid);
    double px = 0.0;
    double py = 0.0;
    b.at(t, px, py);
    double ax = 0.0;
    double ay = 0.0;
    anchor_of(l.glyphs[i], flat.glyphs[i], ax, ay);
    worst_p = std::max(worst_p, std::hypot(ax - px, ay - py));
    worst_a = std::max(worst_a, std::fabs(wrap_angle(l.glyphs[i].angle - b.tangent(t))));
  }
  std::printf("  S curve: worst position error %.4f px, worst angle error %.5f rad\n", worst_p, worst_a);
  CHECK(worst_p < 0.1);
  CHECK(worst_a < 0.02);
}

TEST(text_path_hides_what_overflows_the_end_of_an_open_path) {
  const TextSpec spec = on("This sentence is far too long for a short path", line_path(0, 50, 120, 50));
  const TextLayout l = typeset().layout(spec, 1.0);
  const TextLayout flat = flat_line(spec);
  CHECK(l.overflow);
  CHECK(l.glyphs.size() < flat.glyphs.size());
  CHECK(!l.glyphs.empty());
  for (const PlacedGlyph &g : l.glyphs) {
    CHECK(g.x + g.width / 2.0 <= 120.0 + 1e-6 + g.width);
  }
  CHECK_NEAR(l.path_carets.back().x, 120.0, 1e-6);
  TextSpec ranged = on("Path type", line_path(0, 50, 400, 50), 100.0);
  ranged.path->end = 130.0;
  const TextLayout r = typeset().layout(ranged, 1.0);
  CHECK(r.overflow);
  for (const PlacedGlyph &g : r.glyphs) {
    CHECK(g.x >= 100.0 - 1e-6);
  }
}

TEST(text_path_aligns_between_the_start_and_end_markers) {
  TextSpec spec = on("Middle", line_path(0, 50, 400, 50), 100.0);
  spec.path->end = 300.0;
  const TextLayout flat = flat_line(spec);
  const double width = flat.lines.front().width;
  spec.align = TextAlign::Center;
  const TextLayout c = typeset().layout(spec, 1.0);
  CHECK_NEAR(c.path_carets.front().x, 100.0 + (200.0 - width) / 2.0, 1e-6);
  spec.align = TextAlign::Right;
  const TextLayout r = typeset().layout(spec, 1.0);
  CHECK_NEAR(r.path_carets.back().x, 300.0, 1e-6);
  CHECK(!r.overflow);
}

TEST(text_path_flip_puts_the_type_on_the_other_side_reading_back) {
  TextSpec spec = on("Flip", line_path(0, 50, 400, 50));
  spec.path->flip = true;
  const TextLayout l = typeset().layout(spec, 1.0);
  const TextLayout flat = flat_line(spec);
  CHECK_EQ(l.glyphs.size(), flat.glyphs.size());
  for (std::size_t i = 0; i < l.glyphs.size(); ++i) {
    CHECK_NEAR(std::fabs(l.glyphs[i].angle), kPi, 1e-9);
    CHECK_NEAR(l.glyphs[i].y, 50.0 - flat.glyphs[i].y, 1e-6);
  }
  CHECK_NEAR(l.path_carets.front().x, 400.0, 1e-6);
  CHECK(l.path_carets.back().x < l.path_carets.front().x);
  TextSpec ring = on("Flip", circle(100, 100, 50), 0.0);
  const TextLayout outside = typeset().layout(ring, 1.0);
  ring.path->flip = true;
  const TextLayout inside = typeset().layout(ring, 1.0);
  CHECK_NEAR(inside.path_carets.front().x, outside.path_carets.front().x, 1e-6);
  CHECK_NEAR(inside.path_carets.front().y, outside.path_carets.front().y, 1e-6);
  const TextLayout ring_flat = flat_line(ring);
  auto body = [&](const TextLayout &l) {
    double ax = 0.0;
    double ay = 0.0;
    anchor_of(l.glyphs[0], ring_flat.glyphs[0], ax, ay);
    return std::hypot(ax + std::sin(l.glyphs[0].angle) * 8.0 - 100.0, ay - std::cos(l.glyphs[0].angle) * 8.0 - 100.0);
  };
  CHECK(body(inside) < 45.0);
  CHECK(body(outside) > 55.0);
}

TEST(text_path_baseline_shift_and_tracking_apply_along_the_curve) {
  const TextSpec plain = on("abc", circle(0, 0, 100), 0.0);
  TextSpec shifted = plain;
  shifted.style.baseline_shift = 6.0;
  TextSpec tracked = plain;
  tracked.style.tracking = 200.0;
  const TextLayout a = typeset().layout(plain, 1.0);
  const TextLayout b = typeset().layout(shifted, 1.0);
  const TextLayout c = typeset().layout(tracked, 1.0);
  CHECK_EQ(a.glyphs.size(), 3u);
  CHECK_EQ(b.glyphs.size(), 3u);
  for (std::size_t i = 0; i < 3 && i < b.glyphs.size(); ++i) {
    const double ra = std::hypot(a.glyphs[i].x, a.glyphs[i].y);
    const double rb = std::hypot(b.glyphs[i].x, b.glyphs[i].y);
    CHECK_NEAR(rb - ra, 6.0, 0.05);
  }
  const double arc_a = (a.carets[2] - a.carets[1]);
  const double arc_c = (c.carets[2] - c.carets[1]);
  CHECK_NEAR(arc_c - arc_a, 20.0 * 200.0 / 1000.0, 1e-6);
}

TEST(text_path_vertical_type_turns_the_column_along_the_path) {
  TextSpec spec = on("\xe6\x96\x87\xe5\xad\x97" "Ab", line_path(0, 60, 400, 60));
  spec.style.font = "\"Noto Sans SC\"";
  spec.vertical = true;
  const TextLayout l = typeset().layout(spec, 1.0);
  CHECK(l.vertical);
  CHECK_EQ(l.glyphs.size(), 4u);
  CHECK_NEAR(l.glyphs[0].angle, -kPi / 2.0, 1e-9);
  CHECK(!l.glyphs[0].rotated);
  CHECK(l.glyphs[3].rotated);
  CHECK(l.glyphs[1].x > l.glyphs[0].x);
  for (const PlacedGlyph &g : l.glyphs) {
    CHECK(std::fabs(g.y - 60.0) < 20.0);
  }
}

TEST(text_path_rasterizes_rotated_glyphs_and_curved_underline) {
  TextSpec spec = on("Ring", circle(60, 60, 40), 0.0);
  spec.style.underline = true;
  const TextLayout l = typeset().layout(spec, 1.0);
  CHECK(l.decorations.empty());
  CHECK_EQ(l.polygons.size(), 1u);
  const TextRaster r = typeset().rasterize(spec, l);
  CHECK(r.rect.w > 0 && r.rect.h > 0);
  std::size_t ink = 0;
  for (std::size_t i = 3; i < r.rgba.size(); i += 4) {
    ink += r.rgba[i] > 128 ? 1 : 0;
  }
  CHECK(ink > 100);
  CHECK(r.rect.x < 20 && r.rect.x + r.rect.w > 20);
}

TEST(text_path_band_spans_follow_the_shape) {
  const text::Polyline ring = text::flatten(rect_path(10, 10, 100, 50), 1.0);
  const std::vector<text::Span> box = text::band_spans({ring}, 20, 30);
  CHECK_EQ(box.size(), 1u);
  CHECK_NEAR(box[0].first, 10.0, 1e-9);
  CHECK_NEAR(box[0].second, 110.0, 1e-9);
  const text::Polyline diamond = text::flatten(star(100, 100, 100, 100, 2), 1.0);
  const std::vector<text::Span> mid = text::band_spans({diamond}, 90, 110);
  CHECK_EQ(mid.size(), 1u);
  CHECK_NEAR(mid[0].first, 10.0, 1e-6);
  CHECK_NEAR(mid[0].second, 190.0, 1e-6);
  const text::Polyline hole = text::flatten(rect_path(40, 0, 20, 200), 1.0);
  const std::vector<text::Span> two = text::band_spans({text::flatten(rect_path(0, 0, 100, 200), 1.0), hole}, 50, 60);
  CHECK_EQ(two.size(), 2u);
  CHECK(text::band_spans({ring}, 70, 80).empty());
}

TEST(text_path_inside_a_rectangle_breaks_like_box_text) {
  const std::string words = "Type inside a closed path follows the shape of the path line by line.";
  const TextSpec shaped = in(words, {rect_path(20, 30, 180, 400)});
  TextSpec boxed = base(words, 16.0);
  boxed.x = 20;
  boxed.y = 30;
  boxed.box = TextBoxSpec{180, 400};
  const TextLayout a = typeset().layout(shaped, 1.0);
  const TextLayout b = typeset().layout(boxed, 1.0);
  CHECK_EQ(a.lines.size(), b.lines.size());
  for (std::size_t i = 0; i < a.lines.size() && i < b.lines.size(); ++i) {
    CHECK_EQ(a.lines[i].start, b.lines[i].start);
    CHECK_EQ(a.lines[i].end, b.lines[i].end);
    CHECK_NEAR(a.lines[i].x, b.lines[i].x, 1e-6);
    CHECK_NEAR(a.lines[i].baseline, b.lines[i].baseline, 1e-6);
  }
  CHECK(!a.overflow);
}

TEST(text_path_inside_a_shape_keeps_every_line_inside_its_band) {
  const std::string words =
      "Lines of area type take the horizontal span of the shape at their own height, so the paragraph narrows "
      "towards the points of the star and widens in the middle where the shape is broad.";
  for (const TextSubpath &shape : {star(200, 200, 190, 90, 5), circle(200, 200, 180)}) {
    TextSpec spec = in(words, {shape}, 14.0);
    spec.align = TextAlign::Center;
    const TextLayout l = typeset().layout(spec, 1.0);
    CHECK(l.lines.size() > 4);
    const text::Polyline ring = text::flatten(shape, 1.0);
    double narrow = 1e9;
    double wide = 0.0;
    for (const TextLine &line : l.lines) {
      bool inside = false;
      for (const text::Span &sp : text::band_spans({ring}, line.baseline - 14.0 * 1.069, line.baseline + 14.0 * 0.293)) {
        inside = inside || (line.x >= sp.first - 1e-6 && line.x + line.width <= sp.second + 1e-6);
      }
      CHECK(inside);
      narrow = std::min(narrow, line.width);
      wide = std::max(wide, line.width);
    }
    CHECK(wide > narrow * 2.0);
  }
}

TEST(text_path_inside_a_small_shape_reports_overflow) {
  const TextSpec spec = in("A paragraph much longer than the small ellipse can hold, so the rest is hidden.",
                           {circle(50, 50, 30)}, 12.0);
  const TextLayout l = typeset().layout(spec, 1.0);
  CHECK(l.overflow);
  CHECK(!l.lines.empty());
  CHECK(l.lines.back().end < spec.content.size());
  CHECK_NEAR(l.carets.back(), l.carets[l.lines.back().end], 1e-9);
}

TEST(text_path_long_string_on_a_complex_path_lays_out_quickly) {
  TextSubpath wave;
  for (int i = 0; i <= 40; ++i) {
    const double x = 20.0 + i * 60.0;
    const double y = 300.0 + (i % 2 == 0 ? -120.0 : 120.0);
    wave.anchors.push_back({x, y, x - 25.0, y, x + 25.0, y});
  }
  std::string text;
  while (text.size() < 2000) {
    text += "The quick brown fox jumps over the lazy dog. ";
  }
  const TextSpec spec = on(text, wave);
  typeset().layout(spec, 1.0);
  const auto t0 = std::chrono::steady_clock::now();
  const TextLayout l = typeset().layout(spec, 1.0);
  const auto t1 = std::chrono::steady_clock::now();
  const TextRaster r = typeset().rasterize(spec, l);
  const auto t2 = std::chrono::steady_clock::now();
  const double ms_layout = std::chrono::duration<double, std::milli>(t1 - t0).count();
  const double ms_raster = std::chrono::duration<double, std::milli>(t2 - t1).count();
  std::printf("  %zu characters on a 40-segment wave (%.0f px): layout %.2f ms, raster %.2f ms, %zu glyphs\n",
              text.size(), l.path_length, ms_layout, ms_raster, l.glyphs.size());
  CHECK(l.glyphs.size() > 500);
  CHECK(l.overflow);
  CHECK(r.rect.w > 0);
}
