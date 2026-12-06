#include "harness.hpp"
#include "precision_env.hpp"
#include "precision_ref.hpp"
#include "service_env.hpp"

#include "editor/operators/selection/layer_mask.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

using namespace editor;
using precision_env::commit;
using precision_env::layer_samples;
using precision_env::op;
using precision_env::open_samples;
using precision_env::Opened;
using precision_ref::Samples16;
using precision_ref::Stats;
using service_env::Env;

namespace {

using Plane = std::vector<double>;

struct Span {
  int left = 0;
  int right = 0;
};

std::vector<Span> box_spans(double sigma) {
  const int d = static_cast<int>(std::floor(sigma * 3.0 * std::sqrt(2.0 * 3.14159265358979323846) / 4.0 + 0.5));
  if (d % 2 == 1) {
    return {{(d - 1) / 2, (d - 1) / 2}, {(d - 1) / 2, (d - 1) / 2}, {(d - 1) / 2, (d - 1) / 2}};
  }
  return {{d / 2, d / 2 - 1}, {d / 2 - 1, d / 2}, {d / 2, d / 2}};
}

std::vector<double> line_box(const std::vector<double> &in, const Span &s) {
  const int n = static_cast<int>(in.size());
  std::vector<double> out(in.size());
  for (int i = 0; i < n; ++i) {
    double sum = 0.0;
    for (int j = -s.left; j <= s.right; ++j) {
      sum += in[static_cast<std::size_t>(std::clamp(i + j, 0, n - 1))];
    }
    out[static_cast<std::size_t>(i)] = sum / static_cast<double>(s.left + s.right + 1);
  }
  return out;
}

std::vector<double> line_taps(const std::vector<double> &in, const std::vector<double> &w) {
  const int n = static_cast<int>(in.size());
  const int r = static_cast<int>(w.size() / 2);
  std::vector<double> out(in.size());
  for (int i = 0; i < n; ++i) {
    double sum = 0.0;
    for (int j = -r; j <= r; ++j) {
      sum += w[static_cast<std::size_t>(j + r)] * in[static_cast<std::size_t>(std::clamp(i + j, 0, n - 1))];
    }
    out[static_cast<std::size_t>(i)] = sum;
  }
  return out;
}

std::vector<double> gauss_taps(double radius) {
  const int r = std::max(1, static_cast<int>(std::ceil(3.0 * radius)));
  std::vector<double> w(static_cast<std::size_t>(2 * r + 1));
  double sum = 0.0;
  for (int i = -r; i <= r; ++i) {
    w[static_cast<std::size_t>(i + r)] = std::exp(-static_cast<double>(i) * i / (2.0 * radius * radius));
    sum += w[static_cast<std::size_t>(i + r)];
  }
  for (double &v : w) {
    v /= sum;
  }
  return w;
}

std::vector<double> blur_line(const std::vector<double> &in, const std::string &kind, double radius) {
  if (kind == "box_blur") {
    const int r = static_cast<int>(std::lround(radius));
    return line_box(in, {r, r});
  }
  if (radius >= 2.0) {
    std::vector<double> v = in;
    for (const Span &s : box_spans(radius)) {
      v = line_box(v, s);
    }
    return v;
  }
  return line_taps(in, gauss_taps(radius));
}

std::vector<double> blur_unit(const std::vector<double> &src, int w, int h, const std::string &kind, double radius) {
  std::array<Plane, 4> p;
  for (int c = 0; c < 4; ++c) {
    p[static_cast<std::size_t>(c)].resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
  }
  for (std::size_t i = 0; i < p[0].size(); ++i) {
    const double a = src[i * 4 + 3];
    for (std::size_t c = 0; c < 3; ++c) {
      p[c][i] = src[i * 4 + c] * a;
    }
    p[3][i] = a;
  }
  for (Plane &plane : p) {
    for (int y = 0; y < h; ++y) {
      std::vector<double> row(plane.begin() + static_cast<std::ptrdiff_t>(y) * w, plane.begin() + static_cast<std::ptrdiff_t>(y + 1) * w);
      row = blur_line(row, kind, radius);
      std::copy(row.begin(), row.end(), plane.begin() + static_cast<std::ptrdiff_t>(y) * w);
    }
    for (int x = 0; x < w; ++x) {
      std::vector<double> col(static_cast<std::size_t>(h));
      for (int y = 0; y < h; ++y) {
        col[static_cast<std::size_t>(y)] = plane[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
      }
      col = blur_line(col, kind, radius);
      for (int y = 0; y < h; ++y) {
        plane[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] = col[static_cast<std::size_t>(y)];
      }
    }
  }
  std::vector<double> out(src.size());
  for (std::size_t i = 0; i < p[0].size(); ++i) {
    const double a = p[3][i];
    for (std::size_t c = 0; c < 3; ++c) {
      out[i * 4 + c] = a > 0.0 ? std::min(1.0, p[c][i] / a) : 0.0;
    }
    out[i * 4 + 3] = a;
  }
  return out;
}

std::vector<double> blur_reference(const Samples16 &src, int w, int h, const std::string &kind, double radius) {
  std::vector<double> unit(src.size());
  for (std::size_t i = 0; i < src.size(); ++i) {
    unit[i] = src[i] / 65535.0;
  }
  std::vector<double> out = blur_unit(unit, w, h, kind, radius);
  for (double &v : out) {
    v *= 65535.0;
  }
  return out;
}

Stats compare(const Samples16 &got, const std::vector<double> &want, double tolerance) {
  Stats s;
  s.tolerance = tolerance;
  for (std::size_t p = 0; p * 4 < got.size(); ++p) {
    if (want[p * 4 + 3] < 0.5) {
      continue;
    }
    for (std::size_t c = 0; c < 4; ++c) {
      s.add(got[p * 4 + c], want[p * 4 + c]);
    }
  }
  return s;
}

}

TEST(precision_gaussian_and_box_blur_match_float64) {
  Env env;
  const int w = 300;
  const int h = 200;
  struct Case {
    const char *kind;
    double radius;
  };
  const Case cases[] = {{"gaussian_blur", 1.5}, {"gaussian_blur", 6.0}, {"box_blur", 4.0}};
  for (bool opaque : {true, false}) {
    const Samples16 source = precision_ref::noise(w, h, opaque ? 81u : 82u, !opaque);
    for (const Case &k : cases) {
      Opened o = open_samples(env, w, h, source);
      REQUIRE(!o.id.empty());
      REQUIRE(commit(env, o, {op("filter.apply", o.layer, {{"kind", k.kind}, {"radius", k.radius}})}));
      const Samples16 got = layer_samples(env.kernel.documents().get(o.id)->state.layers[0]);
      const Stats s = compare(got, blur_reference(source, w, h, k.kind, k.radius), 1.0);
      const std::string what = std::string(k.kind) + " r" + std::to_string(k.radius).substr(0, 3) +
                               (opaque ? ", opaque" : ", translucent");
      s.print(what.c_str(), "LSB16");
      CHECK_EQ(s.over, std::size_t{0});
    }
  }
}

TEST(precision_blur_then_levels_keeps_the_ramp_on_a_sixteen_bit_band) {
  Env env;
  const int w = 4096;
  const int h = 8;
  const Samples16 source = precision_ref::ramp(w, h, 0x2000);
  Opened o = open_samples(env, w, h, source);
  REQUIRE(!o.id.empty());
  REQUIRE(commit(env, o, {op("filter.apply", o.layer, {{"kind", "gaussian_blur"}, {"radius", 3.0}})}));
  REQUIRE(commit(env, o, {op("adjust.apply", o.layer, {{"kind", "levels"}, {"in_black", 32}, {"in_white", 47}})}));
  const Samples16 got = layer_samples(env.kernel.documents().get(o.id)->state.layers[0]);
  const std::vector<double> blurred = blur_reference(source, w, h, "gaussian_blur", 3.0);
  std::vector<long> mine;
  std::vector<long> reference;
  for (int x = 0; x < w; ++x) {
    const std::size_t at = (static_cast<std::size_t>(h / 2) * w + static_cast<std::size_t>(x)) * 4;
    mine.push_back(got[at]);
    const double t = std::clamp((std::round(blurred[at]) / 65535.0 - 32.0 / 255.0) / (15.0 / 255.0), 0.0, 1.0);
    reference.push_back(std::lround(t * 65535.0));
  }
  const std::size_t have = precision_ref::distinct(mine);
  const std::size_t want = precision_ref::distinct(reference);
  std::printf("    gaussian r3 then levels on a 4096-value 16-bit ramp: %zu distinct outputs, float64 reference %zu (%.1f %%)\n",
              have, want, 100.0 * static_cast<double>(have) / static_cast<double>(want));
  CHECK(have * 10 >= want * 9);
}

namespace {

struct Rgb {
  double r = 0.0;
  double g = 0.0;
  double b = 0.0;
};

void hsl_of(const Rgb &c, double &h, double &s, double &l) {
  const double mx = std::max({c.r, c.g, c.b});
  const double mn = std::min({c.r, c.g, c.b});
  l = (mx + mn) / 2.0;
  const double d = mx - mn;
  if (d == 0.0) {
    h = 0.0;
    s = 0.0;
    return;
  }
  const double num = mx == c.r ? c.g - c.b : mx == c.g ? c.b - c.r : c.r - c.g;
  const double off = mx == c.r ? 0.0 : mx == c.g ? 2.0 : 4.0;
  h = 60.0 * (num / d + off);
  h = h < 0.0 ? h + 360.0 : h;
  s = d / (1.0 - std::fabs(2.0 * l - 1.0));
}

double hsl_channel(double n, double h, double s, double l) {
  const double a = s * std::min(l, 1.0 - l);
  double k = n + h / 30.0;
  k = k >= 12.0 ? k - 12.0 : k;
  return l - a * std::max(std::min({k - 3.0, 9.0 - k, 1.0}), -1.0);
}

Rgb rgb_of(double h, double s, double l) { return {hsl_channel(0.0, h, s, l), hsl_channel(8.0, h, s, l), hsl_channel(4.0, h, s, l)}; }

Rgb with_lightness(const Rgb &c, double l) {
  double h;
  double s;
  double ignored;
  hsl_of(c, h, s, ignored);
  return rgb_of(h, s, l);
}

double lightness(const Rgb &c) { return (std::max({c.r, c.g, c.b}) + std::min({c.r, c.g, c.b})) / 2.0; }

double clamp01(double v) { return std::clamp(v, 0.0, 1.0); }

struct Stop {
  double at;
  double mid;
  int r;
  int g;
  int b;
};

Rgb gradient_at(const std::vector<Stop> &stops, double t) {
  const auto rgb = [](const Stop &s) { return Rgb{s.r / 255.0, s.g / 255.0, s.b / 255.0}; };
  if (t <= stops.front().at) {
    return rgb(stops.front());
  }
  if (t >= stops.back().at) {
    return rgb(stops.back());
  }
  std::size_t i = 0;
  while (i + 2 < stops.size() && t >= stops[i + 1].at) {
    ++i;
  }
  const double u0 = (t - stops[i].at) / (stops[i + 1].at - stops[i].at);
  const double m = stops[i].mid;
  const double u = u0 < m ? 0.5 * u0 / m : 0.5 + 0.5 * (u0 - m) / (1.0 - m);
  const Rgb a = rgb(stops[i]);
  const Rgb b = rgb(stops[i + 1]);
  return {a.r + (b.r - a.r) * u, a.g + (b.g - a.g) * u, a.b + (b.b - a.b) * u};
}

struct Spline {
  std::vector<double> xs;
  std::vector<double> ys;
  std::vector<double> m;

  explicit Spline(const std::vector<std::array<int, 2>> &pts) {
    const std::size_t n = pts.size();
    for (const auto &p : pts) {
      xs.push_back(p[0]);
      ys.push_back(p[1]);
    }
    m.assign(n, 0.0);
    std::vector<double> a(n, 0.0), b(n, 1.0), c(n, 0.0), d(n, 0.0);
    for (std::size_t i = 1; i + 1 < n; ++i) {
      a[i] = xs[i] - xs[i - 1];
      c[i] = xs[i + 1] - xs[i];
      b[i] = 2.0 * (a[i] + c[i]);
      d[i] = 6.0 * ((ys[i + 1] - ys[i]) / c[i] - (ys[i] - ys[i - 1]) / a[i]);
    }
    for (std::size_t i = 1; i < n; ++i) {
      const double w = a[i] / b[i - 1];
      b[i] -= w * c[i - 1];
      d[i] -= w * d[i - 1];
    }
    m[n - 1] = d[n - 1] / b[n - 1];
    for (std::size_t k = n - 1; k-- > 0;) {
      m[k] = (d[k] - c[k] * m[k + 1]) / b[k];
    }
  }

  double unit(double v) const {
    const double x = v * 255.0;
    if (x <= xs.front()) {
      return ys.front() / 255.0;
    }
    if (x >= xs.back()) {
      return ys.back() / 255.0;
    }
    std::size_t i = 0;
    while (x > xs[i + 1]) {
      ++i;
    }
    const double h = xs[i + 1] - xs[i];
    const double t0 = xs[i + 1] - x;
    const double t1 = x - xs[i];
    const double y = (m[i] * t0 * t0 * t0 + m[i + 1] * t1 * t1 * t1) / (6.0 * h) + (ys[i] / h - m[i] * h / 6.0) * t0 +
                     (ys[i + 1] / h - m[i + 1] * h / 6.0) * t1;
    return std::clamp(y, 0.0, 255.0) / 255.0;
  }
};

Json points_json(const std::vector<std::array<int, 2>> &pts) {
  Json out = Json::array();
  for (const auto &p : pts) {
    out.push_back({p[0], p[1]});
  }
  return out;
}

Json lut_json(const Spline &s) {
  Json out = Json::array();
  for (int x = 0; x < 256; ++x) {
    out.push_back(static_cast<int>(std::floor(s.unit(x / 255.0) * 255.0 + 0.5)));
  }
  return out;
}

using AdjustRef = Rgb (*)(const Rgb &);

struct AdjustCase {
  const char *name;
  Json args;
  AdjustRef ref;
};

const std::vector<Stop> &map_stops() {
  static const std::vector<Stop> stops = {{0.0, 0.5, 20, 30, 120}, {0.37, 0.3, 240, 120, 40}, {1.0, 0.5, 250, 250, 210}};
  return stops;
}

Rgb balance(const Rgb &c, bool preserve) {
  const int k[9] = {30, -10, 5, -20, 15, 0, 10, 0, -25};
  const double l = lightness(c);
  const double a = 0.25;
  const double b = 0.333;
  const double shadows = std::clamp((l - b) / -a + 0.5, 0.0, 1.0) * 0.7;
  const double midtones = std::clamp((l - b) / a + 0.5, 0.0, 1.0) * std::clamp((l + b - 1.0) / -a + 0.5, 0.0, 1.0) * 0.7;
  const double highlights = std::clamp((l + b - 1.0) / a + 0.5, 0.0, 1.0) * 0.7;
  const auto shift = [&](int ch) { return (k[ch] * shadows + k[3 + ch] * midtones + k[6 + ch] * highlights) / 100.0; };
  const Rgb out{clamp01(c.r + shift(0)), clamp01(c.g + shift(1)), clamp01(c.b + shift(2))};
  return preserve ? with_lightness(out, l) : out;
}

Rgb photo(const Rgb &c) {
  const double f[3] = {236 / 255.0, 138 / 255.0, 0.0};
  const double density = 0.6;
  const Rgb out{c.r + (c.r * f[0] - c.r) * density, c.g + (c.g * f[1] - c.g) * density, c.b + (c.b * f[2] - c.b) * density};
  return with_lightness(out, lightness(c));
}

Rgb replace(const Rgb &c) {
  const double d = std::sqrt(std::pow(c.r * 255.0 - 128.0, 2) + std::pow(c.g * 255.0 - 96.0, 2) + std::pow(c.b * 255.0 - 160.0, 2));
  const double fuzz = 120.0;
  const double w = std::clamp((fuzz - d) / (fuzz / 2.0), 0.0, 1.0);
  double h;
  double s;
  double l;
  hsl_of(c, h, s, l);
  double h2 = h + 40.0;
  h2 = h2 >= 360.0 ? h2 - 360.0 : h2;
  const double s2 = clamp01(s * (1.0 - 0.3));
  const double light = 0.1;
  const auto lighten = [&](double v) { return v * (1.0 - light) + light; };
  const Rgb t = rgb_of(h2, s2, l);
  const Rgb shifted{lighten(t.r), lighten(t.g), lighten(t.b)};
  return {c.r + (shifted.r - c.r) * w, c.g + (shifted.g - c.g) * w, c.b + (shifted.b - c.b) * w};
}

const std::vector<std::array<int, 2>> kMaster = {{0, 0}, {64, 40}, {192, 220}, {255, 255}};
const std::vector<std::array<int, 2>> kRed = {{0, 10}, {128, 150}, {255, 240}};

Rgb curves(const Rgb &c) {
  static const Spline master(kMaster);
  static const Spline red(kRed);
  return {master.unit(red.unit(c.r)), master.unit(c.g), master.unit(c.b)};
}

std::vector<AdjustCase> adjust_cases() {
  Json stops = Json::array();
  for (const Stop &s : map_stops()) {
    stops.push_back({{"at", s.at}, {"mid", s.mid}, {"color", {s.r, s.g, s.b}}});
  }
  return {
      {"gradient map, three stops",
       {{"kind", "gradient_map"}, {"stops", stops}},
       [](const Rgb &c) { return gradient_at(map_stops(), 0.299 * c.r + 0.587 * c.g + 0.114 * c.b); }},
      {"color balance, preserve luminosity",
       {{"kind", "color_balance"}, {"shadow_r", 30}, {"shadow_g", -10}, {"shadow_b", 5}, {"mid_r", -20}, {"mid_g", 15},
        {"high_r", 10}, {"high_b", -25}, {"preserve", 1}},
       [](const Rgb &c) { return balance(c, true); }},
      {"color balance, plain",
       {{"kind", "color_balance"}, {"shadow_r", 30}, {"shadow_g", -10}, {"shadow_b", 5}, {"mid_r", -20}, {"mid_g", 15},
        {"high_r", 10}, {"high_b", -25}, {"preserve", 0}},
       [](const Rgb &c) { return balance(c, false); }},
      {"photo filter, preserve luminosity",
       {{"kind", "photo_filter"}, {"filter_r", 236}, {"filter_g", 138}, {"filter_b", 0}, {"density", 60}, {"preserve", 1}},
       photo},
      {"replace color",
       {{"kind", "replace_color"}, {"color_r", 128}, {"color_g", 96}, {"color_b", 160}, {"fuzziness", 120}, {"hue", 40},
        {"saturation", -30}, {"lightness", 10}},
       replace},
      {"curves, master and red points",
       {{"kind", "curves"}, {"points", points_json(kMaster)}, {"lut", lut_json(Spline(kMaster))},
        {"points_red", points_json(kRed)}, {"lut_red", lut_json(Spline(kRed))}},
       curves},
  };
}

}

TEST(precision_sixteen_bit_adjustments_read_both_planes) {
  Env env;
  const int side = 256;
  const Samples16 source = precision_ref::noise(side, side, 91u, false);
  for (const AdjustCase &k : adjust_cases()) {
    Opened o = open_samples(env, side, side, source);
    REQUIRE(!o.id.empty());
    REQUIRE(commit(env, o, {op("adjust.apply", o.layer, k.args)}));
    const Samples16 got = layer_samples(env.kernel.documents().get(o.id)->state.layers[0]);
    Stats s;
    s.tolerance = 1.0;
    for (std::size_t p = 0; p * 4 < got.size(); ++p) {
      const Rgb in{source[p * 4] / 65535.0, source[p * 4 + 1] / 65535.0, source[p * 4 + 2] / 65535.0};
      const Rgb want = k.ref(in);
      s.add(got[p * 4], clamp01(want.r) * 65535.0);
      s.add(got[p * 4 + 1], clamp01(want.g) * 65535.0);
      s.add(got[p * 4 + 2], clamp01(want.b) * 65535.0);
      s.add(got[p * 4 + 3], source[p * 4 + 3]);
    }
    s.print((std::string("adjust.apply ") + k.name).c_str(), "LSB16");
    CHECK_EQ(s.over, std::size_t{0});
  }
}

TEST(precision_gradient_map_keeps_the_ramp_on_a_sixteen_bit_band) {
  Env env;
  const int w = 4096;
  const Samples16 source = precision_ref::ramp(w, 1, 0x2000);
  Opened o = open_samples(env, w, 1, source);
  REQUIRE(!o.id.empty());
  const Json map{{"kind", "gradient_map"}, {"stops", {{{"at", 0.0}, {"color", {0, 0, 0}}}, {{"at", 1.0}, {"color", {255, 255, 255}}}}}};
  REQUIRE(commit(env, o, {op("adjust.apply", o.layer, map)}));
  const Samples16 got = layer_samples(env.kernel.documents().get(o.id)->state.layers[0]);
  std::vector<long> mine;
  for (int x = 0; x < w; ++x) {
    mine.push_back(got[static_cast<std::size_t>(x) * 4]);
  }
  const std::size_t have = precision_ref::distinct(mine);
  std::printf("    gradient map on a 4096-value 16-bit ramp: %zu distinct outputs of 4096 inputs\n", have);
  CHECK(have * 10 >= 4096 * 9);
}

namespace {

std::string paste_top(Env &env, Opened &o, const Samples16 &top, int x, int y, int w, int h) {
  const Json rect{{"x", x}, {"y", y}, {"w", w}, {"h", h}};
  if (!commit(env, o, {{{"op", "pixels.paste"}, {"args", {{"rect", rect}, {"name", "Top"}, {"index", 1}, {"depth", 16}}}}},
              precision_ref::planes(top))) {
    return {};
  }
  return env.kernel.documents().get(o.id)->state.layers[1].id;
}

}

TEST(precision_merge_down_matches_float64) {
  Env env;
  const int side = 256;
  struct Case {
    const char *name;
    bool styled;
    bool translucent;
    const char *mode;
    double opacity;
  };
  for (const Case &k : {Case{"styled opaque lower, screen at 0.7", true, false, "screen", 0.7},
                        Case{"translucent lower, normal at 0.6", false, true, "normal", 0.6},
                        Case{"translucent lower, multiply at 1", false, true, "multiply", 1.0}}) {
    const Samples16 bottom = precision_ref::noise(side, side, 61u, k.translucent);
    const Samples16 top = precision_ref::noise(side, side, 62u, true);
    Opened o = open_samples(env, side, side, bottom);
    REQUIRE(!o.id.empty());
    const std::string top_id = paste_top(env, o, top, 0, 0, side, side);
    REQUIRE(!top_id.empty());
    if (k.styled) {
      const Json style{{"drop_shadow", {{"angle", 135}, {"distance", 6}, {"size", 6}}}};
      REQUIRE(commit(env, o, {op("layer.style.set", o.layer, {{"style", style}})}));
    }
    REQUIRE(commit(env, o, {op("layer.opacity.set", o.layer, {{"opacity", 0.5}}), op("layer.blend.set", top_id, {{"mode", k.mode}}),
                            op("layer.opacity.set", top_id, {{"opacity", k.opacity}})}));
    REQUIRE(commit(env, o, {op("layer.merge_down", top_id, Json::object())}));
    const auto &layers = env.kernel.documents().get(o.id)->state.layers;
    REQUIRE(layers.size() == 1);
    CHECK(!layers[0].style);
    CHECK(layers[0].opacity == 0.5);
    const Samples16 got = layer_samples(layers[0]);
    Stats s;
    s.tolerance = 1.0;
    for (std::size_t p = 0; p < static_cast<std::size_t>(side) * side; ++p) {
      const auto want = precision_ref::over(k.mode, precision_ref::pixel(bottom, p), precision_ref::pixel(top, p), k.opacity);
      if (want[3] < 0.5 / 65535.0) {
        continue;
      }
      for (std::size_t c = 0; c < 4; ++c) {
        s.add(got[p * 4 + c], want[c] * 65535.0);
      }
    }
    s.print((std::string("layer.merge_down, ") + k.name).c_str(), "LSB16");
    CHECK_EQ(s.over, std::size_t{0});
  }
}

TEST(precision_merge_down_keeps_pixels_the_upper_layer_does_not_reach) {
  Env env;
  const int side = 128;
  const Samples16 bottom = precision_ref::noise(side, side, 71u, true);
  const Samples16 top = precision_ref::noise(32, 32, 72u, true);
  Opened o = open_samples(env, side, side, bottom);
  REQUIRE(!o.id.empty());
  const std::string top_id = paste_top(env, o, top, 40, 40, 32, 32);
  REQUIRE(!top_id.empty());
  REQUIRE(commit(env, o, {op("layer.merge_down", top_id, Json::object())}));
  const Samples16 got = layer_samples(env.kernel.documents().get(o.id)->state.layers[0]);
  std::size_t changed = 0;
  for (int y = 0; y < side; ++y) {
    for (int x = 0; x < side; ++x) {
      if (x >= 40 && x < 72 && y >= 40 && y < 72) {
        continue;
      }
      const std::size_t p = (static_cast<std::size_t>(y) * side + static_cast<std::size_t>(x)) * 4;
      for (std::size_t c = 0; c < 4; ++c) {
        changed += got[p + c] != bottom[p + c] ? 1 : 0;
      }
    }
  }
  CHECK_EQ(changed, std::size_t{0});
}

TEST(precision_locked_fill_matches_float64_and_keeps_alpha) {
  Env env;
  const int side = 256;
  const Samples16 source = precision_ref::noise(side, side, 101u, true);
  Opened o = open_samples(env, side, side, source);
  REQUIRE(!o.id.empty());
  const Json hole{{"x", 16}, {"y", 16}, {"w", 40}, {"h", 40}};
  REQUIRE(commit(env, o, {op("pixels.clear", o.layer, {{"rect", hole}})}));
  REQUIRE(commit(env, o, {op("layer.locks.set", o.layer, {{"transparent", true}})}));
  REQUIRE(commit(env, o, {op("fill.apply", o.layer, {{"color", {200, 100, 50, 128}}})}));
  const Layer &layer = env.kernel.documents().get(o.id)->state.layers[0];
  const Samples16 got = layer_samples(layer);
  const double a = 128.0 / 255.0;
  const double col[3] = {200.0 / 255.0, 100.0 / 255.0, 50.0 / 255.0};
  Stats s;
  s.tolerance = 1.0;
  std::size_t hole_nonzero = 0;
  for (int y = 0; y < side; ++y) {
    for (int x = 0; x < side; ++x) {
      const std::size_t p = (static_cast<std::size_t>(y) * side + static_cast<std::size_t>(x)) * 4;
      if (x >= 16 && x < 56 && y >= 16 && y < 56) {
        for (std::size_t c = 0; c < 4; ++c) {
          hole_nonzero += got[p + c] != 0 ? 1 : 0;
        }
        continue;
      }
      for (std::size_t c = 0; c < 3; ++c) {
        s.add(got[p + c], (source[p + c] / 65535.0 * (1.0 - a) + col[c] * a) * 65535.0);
      }
      s.add(got[p + 3], source[p + 3]);
    }
  }
  s.print("fill.apply, transparency locked, colour alpha 128", "LSB16");
  CHECK_EQ(s.over, std::size_t{0});
  CHECK_EQ(hole_nonzero, std::size_t{0});
}

TEST(precision_locked_gradient_and_blur_equal_the_unlocked_colours_with_the_old_alpha) {
  Env env;
  const int side = 256;
  const Samples16 source = precision_ref::noise(side, side, 111u, true);
  Samples16 opaque = source;
  for (std::size_t p = 3; p < opaque.size(); p += 4) {
    opaque[p] = 65535;
  }
  const Json gradient{{"kind", "linear"}, {"x0", 0}, {"y0", 0}, {"x1", side}, {"y1", side}, {"from", {10, 40, 200, 255}},
                      {"to", {250, 220, 30, 255}}, {"opacity", 0.6}};
  struct Case {
    const char *name;
    const char *op;
    Json args;
    bool opaque_reference;
  };
  for (const Case &k : {Case{"gradient.apply", "gradient.apply", gradient, true},
                        Case{"filter.apply gaussian r4", "filter.apply", Json{{"kind", "gaussian_blur"}, {"radius", 4}}, false}}) {
    Opened locked = open_samples(env, side, side, source);
    Opened plain = open_samples(env, side, side, k.opaque_reference ? opaque : source);
    REQUIRE(!locked.id.empty());
    REQUIRE(!plain.id.empty());
    REQUIRE(commit(env, locked, {op("layer.locks.set", locked.layer, {{"transparent", true}})}));
    REQUIRE(commit(env, locked, {op(k.op, locked.layer, k.args)}));
    REQUIRE(commit(env, plain, {op(k.op, plain.layer, k.args)}));
    const Samples16 got = layer_samples(env.kernel.documents().get(locked.id)->state.layers[0]);
    const Samples16 want = layer_samples(env.kernel.documents().get(plain.id)->state.layers[0]);
    std::size_t colour = 0;
    std::size_t alpha = 0;
    std::size_t low_differs = 0;
    for (std::size_t p = 0; p < got.size(); p += 4) {
      for (std::size_t c = 0; c < 3; ++c) {
        colour += got[p + c] != want[p + c] ? 1 : 0;
        low_differs += (got[p + c] >> 8) != (got[p + c] & 255) ? 1 : 0;
      }
      alpha += got[p + 3] != source[p + 3] ? 1 : 0;
    }
    std::printf("    %s, transparency locked: %zu colour samples differ from the unlocked run, %zu alpha samples changed, "
                "%zu colour samples with lo != hi\n",
                k.name, colour, alpha, low_differs);
    CHECK_EQ(colour, std::size_t{0});
    CHECK_EQ(alpha, std::size_t{0});
    CHECK(low_differs > got.size() / 2);
  }
}

TEST(precision_fade_matches_float64) {
  Env env;
  const int side = 192;
  const Samples16 source = precision_ref::noise(side, side, 121u, true);
  for (const char *mode : {"normal", "multiply"}) {
    Opened o = open_samples(env, side, side, source);
    REQUIRE(!o.id.empty());
    REQUIRE(commit(env, o, {op("filter.apply", o.layer, {{"kind", "gaussian_blur"}, {"radius", 3}})}));
    const Samples16 after = layer_samples(env.kernel.documents().get(o.id)->state.layers[0]);
    const double opacity = std::string(mode) == "normal" ? 0.4 : 0.7;
    REQUIRE(commit(env, o, {op("history.fade", o.layer, {{"step", 1}, {"opacity", opacity}, {"mode", mode}})}));
    const Samples16 got = layer_samples(env.kernel.documents().get(o.id)->state.layers[0]);
    Stats s;
    s.tolerance = 1.0;
    for (std::size_t p = 0; p * 4 < got.size(); ++p) {
      const auto b = precision_ref::pixel(source, p);
      const auto n = precision_ref::pixel(after, p);
      std::array<double, 4> want{};
      if (std::string(mode) == "normal") {
        const double am = b[3] + (n[3] - b[3]) * opacity;
        for (std::size_t c = 0; c < 3; ++c) {
          want[c] = am > 0.0 ? (b[c] * b[3] + (n[c] * n[3] - b[c] * b[3]) * opacity) / am : 0.0;
        }
        want[3] = am;
      } else {
        want = precision_ref::over(mode, b, n, opacity);
      }
      for (std::size_t c = 0; c < 4; ++c) {
        s.add(got[p * 4 + c], want[c] * 65535.0);
      }
    }
    s.print((std::string("history.fade, ") + mode + " at " + (std::string(mode) == "normal" ? "0.4" : "0.7")).c_str(), "LSB16");
    CHECK_EQ(s.over, std::size_t{0});
  }
}

namespace {

double levels_unit(double v) {
  double t = std::clamp((v - 20.0 / 255.0) / (210.0 / 255.0), 0.0, 1.0);
  t = t > 0.0 ? std::pow(t, 1.0 / 1.3) : 0.0;
  return 6.0 / 255.0 + (243.0 / 255.0) * t;
}

}

TEST(precision_chain_levels_blur_curves_three_rounds_stays_in_budget) {
  Env env;
  const int w = 4096;
  const int h = 12;
  Samples16 source(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t p = (static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)) * 4;
      const double t = static_cast<double>(x) / (w - 1);
      source[p] = static_cast<std::uint16_t>(std::lround((0.15 + 0.7 * t) * 65535.0));
      source[p + 1] = static_cast<std::uint16_t>(std::lround((0.25 + 0.5 * t) * 65535.0));
      source[p + 2] = static_cast<std::uint16_t>(std::lround((0.55 + 0.4 * t) * 65535.0));
      source[p + 3] = 65535;
    }
  }
  Opened o = open_samples(env, w, h, source);
  REQUIRE(!o.id.empty());
  const Json levels{{"kind", "levels"}, {"in_black", 20}, {"in_white", 230}, {"gamma", 1.3}, {"out_black", 6}, {"out_white", 249}};
  const Json curve{{"kind", "curves"}, {"points", points_json(kMaster)}, {"lut", lut_json(Spline(kMaster))}};
  const Spline master(kMaster);
  std::vector<double> want(source.size());
  for (std::size_t i = 0; i < source.size(); ++i) {
    want[i] = source[i] / 65535.0;
  }
  Json receipts = Json::array();
  for (int round = 0; round < 3; ++round) {
    REQUIRE(commit(env, o, {op("adjust.apply", o.layer, levels)}));
    REQUIRE(commit(env, o, {op("filter.apply", o.layer, {{"kind", "gaussian_blur"}, {"radius", 2.5}})}));
    REQUIRE(commit(env, o, {op("adjust.apply", o.layer, curve)}));
    for (std::size_t i = 0; i < want.size(); ++i) {
      want[i] = i % 4 == 3 ? want[i] : levels_unit(want[i]);
    }
    want = blur_unit(want, w, h, "gaussian_blur", 2.5);
    for (std::size_t i = 0; i < want.size(); ++i) {
      want[i] = i % 4 == 3 ? want[i] : master.unit(want[i]);
    }
  }
  const Samples16 got = layer_samples(env.kernel.documents().get(o.id)->state.layers[0]);
  Stats s;
  s.tolerance = 16.0;
  std::vector<long> mine;
  std::vector<long> reference;
  for (std::size_t i = 0; i < got.size(); ++i) {
    s.add(got[i], want[i] * 65535.0);
  }
  for (int x = 0; x < w; ++x) {
    const std::size_t at = (static_cast<std::size_t>(h / 2) * w + static_cast<std::size_t>(x)) * 4;
    mine.push_back(got[at]);
    reference.push_back(std::lround(want[at] * 65535.0));
  }
  s.print("chain: (levels, gaussian r2.5, curves) x 3 on a 16-bit gradient, budget 16", "LSB16");
  const std::size_t have = precision_ref::distinct(mine);
  const std::size_t expect = precision_ref::distinct(reference);
  std::printf("    chain: %zu distinct red levels on the middle row, float64 reference %zu (%.1f %%), budget 90 %%\n", have, expect,
              100.0 * static_cast<double>(have) / static_cast<double>(expect));
  CHECK_EQ(s.over, std::size_t{0});
  CHECK(have * 10 >= expect * 9);
  CHECK(env.kernel.documents().get(o.id)->history.back().precision.empty());
}

TEST(precision_chain_sixteen_masked_layers_composite_stays_in_budget) {
  Env env;
  const int side = 128;
  const int count = 16;
  const char *modes[] = {"normal", "multiply", "screen", "darken", "lighten", "difference"};
  std::vector<Samples16> layers;
  for (int i = 0; i < count; ++i) {
    layers.push_back(precision_ref::noise(side, side, 200u + static_cast<std::uint32_t>(i), i != 0));
  }
  Opened o = open_samples(env, side, side, layers[0]);
  REQUIRE(!o.id.empty());
  std::vector<std::string> ids{o.layer};
  for (int i = 1; i < count; ++i) {
    const Json rect{{"x", 0}, {"y", 0}, {"w", side}, {"h", side}};
    REQUIRE(commit(env, o, {{{"op", "pixels.paste"}, {"args", {{"rect", rect}, {"name", "L" + std::to_string(i)}, {"index", i}, {"depth", 16}}}}},
                   precision_ref::planes(layers[static_cast<std::size_t>(i)])));
    ids.push_back(env.kernel.documents().get(o.id)->state.layers[static_cast<std::size_t>(i)].id);
  }
  for (int i = 0; i < count; ++i) {
    const std::string &id = ids[static_cast<std::size_t>(i)];
    const double angle = 0.4 * i;
    const Json gradient{{"kind", "linear"}, {"x0", side / 2 - 60 * std::cos(angle)}, {"y0", side / 2 - 60 * std::sin(angle)},
                        {"x1", side / 2 + 60 * std::cos(angle)}, {"y1", side / 2 + 60 * std::sin(angle)},
                        {"from", {40, 40, 40, 255}}, {"to", {255, 255, 255, 255}}, {"opacity", 1}, {"channel", "mask"}};
    REQUIRE(commit(env, o, {op("layer.blend.set", id, {{"mode", modes[i % 6]}}), op("layer.opacity.set", id, {{"opacity", 0.7}}),
                            op("mask.add", id, Json::object()), op("gradient.apply", id, gradient)}));
  }
  std::vector<std::vector<std::uint8_t>> masks;
  for (const Layer &l : env.kernel.documents().get(o.id)->state.layers) {
    REQUIRE(l.mask.has_value());
    std::vector<std::uint8_t> m(static_cast<std::size_t>(side) * side);
    read_layer_mask(*l.mask, {0, 0, side, side}, m.data(), static_cast<std::size_t>(side), env.pool);
    masks.push_back(std::move(m));
  }
  Json with = Json::array();
  for (int i = 0; i + 1 < count; ++i) {
    with.push_back(ids[static_cast<std::size_t>(i)]);
  }
  REQUIRE(commit(env, o, {op("layer.merge", ids.back(), {{"with", with}})}));
  const Samples16 got = layer_samples(env.kernel.documents().get(o.id)->state.layers[0]);
  Stats s;
  s.tolerance = 8.0;
  for (std::size_t p = 0; p < static_cast<std::size_t>(side) * side; ++p) {
    std::array<double, 4> acc{0.0, 0.0, 0.0, 0.0};
    for (int i = 0; i < count; ++i) {
      const double k = 0.7 * masks[static_cast<std::size_t>(i)][p] / 255.0;
      acc = precision_ref::over(modes[i % 6], acc, precision_ref::pixel(layers[static_cast<std::size_t>(i)], p), k);
    }
    if (acc[3] < 0.5 / 65535.0) {
      continue;
    }
    for (std::size_t c = 0; c < 4; ++c) {
      s.add(got[p * 4 + c], acc[c] * 65535.0);
    }
  }
  s.print("chain: 16 masked layers, modes rotating, opacity 0.7, budget 8", "LSB16");
  CHECK_EQ(s.over, std::size_t{0});
}
