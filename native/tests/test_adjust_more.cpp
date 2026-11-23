#include "harness.hpp"
#include "service_env.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Px = std::array<int, 3>;

struct Doc {
  Env &env;
  std::string id;
  std::uint64_t rev = 0;
  std::string layer = "";

  Call commit(Json ops) {
    Call c = env.commit(id, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  }

  Px read(const char *method, int x, int y) {
    Json payload{{"document_id", id}, {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}};
    if (std::string(method) == "layer.read") {
      payload["layer_id"] = layer;
    }
    Call c = env.call(method, payload);
    const std::uint8_t *p = c.binary.bytes();
    return {p[0], p[1], p[2]};
  }
};

// One 1x1 swatch per colour along the top row of a fresh layer.
Doc swatches(Env &env, const std::vector<Px> &colors) {
  Json snap = env.create(static_cast<int>(colors.size()), 1);
  Doc d{env, snap["document_id"]};
  d.layer = snap["nodes"][0]["id"];
  Json ops = Json::array();
  for (std::size_t i = 0; i < colors.size(); ++i) {
    ops.push_back({{"op", "fill.apply"},
                   {"target_id", d.layer},
                   {"args",
                    {{"color", {colors[i][0], colors[i][1], colors[i][2], 255}},
                     {"rect", {{"x", static_cast<int>(i)}, {"y", 0}, {"w", 1}, {"h", 1}}}}}});
  }
  CHECK(d.commit(ops).ok());
  return d;
}

Px q(double r, double g, double b) {
  auto c = [](double v) { return static_cast<int>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0)); };
  return {c(r), c(g), c(b)};
}

bool near(const Px &a, const Px &b) {
  for (int i = 0; i < 3; ++i) {
    if (std::abs(a[static_cast<std::size_t>(i)] - b[static_cast<std::size_t>(i)]) > 1) {
      return false;
    }
  }
  return true;
}

double lin(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
double srgb(double c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055; }

void hsl(double r, double g, double b, double &h, double &s, double &l) {
  const double mx = std::max({r, g, b});
  const double mn = std::min({r, g, b});
  l = (mx + mn) / 2;
  const double d = mx - mn;
  if (d == 0) {
    h = s = 0;
    return;
  }
  s = d / (1 - std::fabs(2 * l - 1));
  h = mx == r ? 60 * std::fmod((g - b) / d + 6, 6) : mx == g ? 60 * ((b - r) / d + 2) : 60 * ((r - g) / d + 4);
}

Px rgb(double h, double s, double l) {
  const double c = (1 - std::fabs(2 * l - 1)) * s;
  const double x = c * (1 - std::fabs(std::fmod(h / 60, 2) - 1));
  const double m = l - c / 2;
  double r = 0, g = 0, b = 0;
  const int sector = static_cast<int>(h / 60) % 6;
  const double table[6][3] = {{c, x, 0}, {x, c, 0}, {0, c, x}, {0, x, c}, {x, 0, c}, {c, 0, x}};
  r = table[sector][0];
  g = table[sector][1];
  b = table[sector][2];
  return q(r + m, g + m, b + m);
}

Json adjust(const std::string &layer, Json args) {
  return {{{"op", "adjust.apply"}, {"target_id", layer}, {"args", std::move(args)}}};
}

}

TEST(adjust_more_exposure_matches_linear_light) {
  Env env;
  const std::vector<Px> colors = {{128, 128, 128}, {20, 60, 200}, {255, 255, 255}};
  Doc d = swatches(env, colors);
  REQUIRE(d.commit(adjust(d.layer, {{"kind", "exposure"}, {"exposure", 1.0}, {"offset", 0.01}, {"gamma", 1.2}})).ok());
  for (std::size_t i = 0; i < colors.size(); ++i) {
    std::array<double, 3> v{};
    for (std::size_t c = 0; c < 3; ++c) {
      double t = lin(colors[i][c] / 255.0) * 2.0 + 0.01;
      t = t <= 0 ? 0 : std::pow(t, 1 / 1.2);
      v[c] = srgb(std::clamp(t, 0.0, 1.0));
    }
    CHECK(near(d.read("layer.read", static_cast<int>(i), 0), q(v[0], v[1], v[2])));
  }
}

TEST(adjust_more_vibrance_boosts_dull_colours_and_keeps_greys) {
  Env env;
  const std::vector<Px> colors = {{200, 100, 100}, {120, 120, 120}, {250, 10, 10}};
  Doc d = swatches(env, colors);
  REQUIRE(d.commit(adjust(d.layer, {{"kind", "vibrance"}, {"vibrance", 80}, {"saturation", -10}})).ok());
  for (std::size_t i = 0; i < colors.size(); ++i) {
    double h, s, l;
    hsl(colors[i][0] / 255.0, colors[i][1] / 255.0, colors[i][2] / 255.0, h, s, l);
    const double s1 = std::clamp(s * 0.9, 0.0, 1.0);
    const double s2 = std::clamp(s1 * (1 + 0.8 * (1 - s1)), 0.0, 1.0);
    CHECK(near(d.read("layer.read", static_cast<int>(i), 0), rgb(h, s2, l)));
  }
  CHECK(d.read("layer.read", 1, 0) == (Px{120, 120, 120}));
}

TEST(adjust_more_black_white_uses_the_six_hue_weights) {
  Env env;
  Doc d = swatches(env, {{255, 0, 0}, {255, 255, 0}, {200, 100, 50}, {255, 255, 255}, {0, 0, 255}, {40, 90, 160}});
  REQUIRE(d.commit(adjust(d.layer, {{"kind", "black_white"}})).ok());
  CHECK(d.read("layer.read", 0, 0) == (Px{102, 102, 102}));
  CHECK(d.read("layer.read", 1, 0) == (Px{153, 153, 153}));
  CHECK(near(d.read("layer.read", 2, 0), Px{120, 120, 120}));
  CHECK(d.read("layer.read", 3, 0) == (Px{255, 255, 255}));
  CHECK(d.read("layer.read", 4, 0) == (Px{51, 51, 51}));
  // blue max, green mid: 40 + (90 - 40) * cyans 0.6 + (160 - 90) * blues 0.2 = 84
  CHECK(near(d.read("layer.read", 5, 0), Px{84, 84, 84}));
  Doc e = swatches(env, {{255, 0, 0}, {0, 0, 255}});
  REQUIRE(e.commit(adjust(e.layer, {{"kind", "black_white"}, {"reds", 100}, {"blues", 300}})).ok());
  CHECK(e.read("layer.read", 0, 0) == (Px{255, 255, 255}));
  CHECK(e.read("layer.read", 1, 0) == (Px{255, 255, 255}));
}

TEST(adjust_more_gradient_map_follows_luminance) {
  Env env;
  Doc d = swatches(env, {{0, 0, 0}, {255, 255, 255}, {128, 128, 128}, {255, 0, 0}});
  Json gm{
      {"kind", "gradient_map"}, {"from_r", 255}, {"from_g", 0}, {"from_b", 0}, {"to_r", 0}, {"to_g", 0}, {"to_b", 255}};
  REQUIRE(d.commit(adjust(d.layer, gm)).ok());
  CHECK(d.read("layer.read", 0, 0) == (Px{255, 0, 0}));
  CHECK(d.read("layer.read", 1, 0) == (Px{0, 0, 255}));
  CHECK(near(d.read("layer.read", 2, 0), Px{127, 0, 128}));
  const double y = 299.0 * 255 / 255000.0;
  CHECK(near(d.read("layer.read", 3, 0), q(1 - y, 0, y)));
}

TEST(adjust_more_gradient_map_stops) {
  Env env;
  Doc d = swatches(env, {{0, 0, 0}, {128, 128, 128}, {255, 255, 255}, {64, 64, 64}});
  Json gm{{"kind", "gradient_map"},
          {"stops",
           {{{"at", 0.0}, {"color", {0, 0, 0}}},
            {{"at", 0.5}, {"mid", 0.25}, {"color", {255, 0, 0}}},
            {{"at", 1.0}, {"color", {255, 255, 255}}}}}};
  REQUIRE(d.commit(adjust(d.layer, gm)).ok());
  CHECK(d.read("layer.read", 0, 0) == (Px{0, 0, 0}));
  CHECK(near(d.read("layer.read", 1, 0), Px{255, 1, 1}));
  CHECK(d.read("layer.read", 2, 0) == (Px{255, 255, 255}));
  CHECK(near(d.read("layer.read", 3, 0), Px{128, 0, 0}));
}

TEST(adjust_more_color_balance_ranges_and_luminosity) {
  Env env;
  const std::vector<Px> colors = {{30, 30, 30}, {128, 128, 128}, {230, 230, 230}};
  Doc d = swatches(env, colors);
  // Shadows +100 red, preserve luminosity off: only dark pixels move.
  REQUIRE(d.commit(adjust(d.layer, {{"kind", "color_balance"}, {"shadow_r", 100}, {"preserve", 0}})).ok());
  CHECK(near(d.read("layer.read", 0, 0), q(30 / 255.0 + 0.7, 30 / 255.0, 30 / 255.0)));
  CHECK(d.read("layer.read", 2, 0) == (Px{230, 230, 230}));
  // Midtones +50 blue with luminosity preserved: the grey's HSL lightness stays.
  Doc e = swatches(env, colors);
  REQUIRE(e.commit(adjust(e.layer, {{"kind", "color_balance"}, {"mid_b", 50}})).ok());
  const Px mid = e.read("layer.read", 1, 0);
  double h, s, l;
  hsl(128 / 255.0, 128 / 255.0, std::min(1.0, 128 / 255.0 + 0.35), h, s, l);
  CHECK(near(mid, rgb(h, s, 128 / 255.0)));
  CHECK(mid[2] > mid[0]);
  CHECK_EQ(e.commit(adjust(e.layer, {{"kind", "color_balance"}, {"mid_b", 101}})).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(adjust_more_layers_composite_like_the_destructive_op) {
  Env env;
  const std::vector<Px> colors = {{200, 100, 50}, {40, 90, 160}, {250, 250, 10}};
  for (const Json &args :
       {Json{{"kind", "vibrance"}, {"vibrance", 60}, {"saturation", 20}},
        Json{{"kind", "black_white"}, {"greens", 120}}, Json{{"kind", "exposure"}, {"exposure", -0.5}},
        Json{{"kind", "color_balance"}, {"high_r", -40}, {"mid_g", 30}},
        Json{{"kind", "gradient_map"}, {"from_r", 20}, {"to_g", 200}},
        Json{{"kind", "selective_color"}, {"reds_c", -40}, {"blues_y", 60}, {"neutrals_k", 30}, {"relative", 0}}}) {
    Doc a = swatches(env, colors);
    REQUIRE(a.commit(adjust(a.layer, args)).ok());
    Doc b = swatches(env, colors);
    Json create = args;
    REQUIRE(b.commit({{{"op", "adjustment.create"}, {"target_id", ""}, {"args", create}}}).ok());
    Json snap = env.call("document.snapshot", {{"document_id", b.id}}).result();
    CHECK_EQ(snap["nodes"][1]["adjustment"]["kind"], args["kind"]);
    for (int x = 0; x < 3; ++x) {
      CHECK(near(a.read("layer.read", x, 0), b.read("composite.read", x, 0)));
    }
  }
}

TEST(adjust_more_selective_color_changes_only_its_ranges) {
  Env env;
  // red, grey, white, blue
  const std::vector<Px> colors = {{255, 0, 0}, {128, 128, 128}, {255, 255, 255}, {20, 40, 200}};
  auto run = [&](Json args) -> std::vector<Px> {
    Doc d = swatches(env, colors);
    CHECK(d.commit(adjust(d.layer, args)).ok());
    std::vector<Px> out;
    for (int x = 0; x < 4; ++x) {
      out.push_back(d.read("layer.read", x, 0));
    }
    return out;
  };
  // All zero: nothing changes.
  std::vector<Px> same = run({{"kind", "selective_color"}});
  for (int x = 0; x < 4; ++x) {
    CHECK(same[static_cast<std::size_t>(x)] == colors[static_cast<std::size_t>(x)]);
  }
  // Reds +100 % cyan: Relative has no red ink to scale on pure red; Absolute adds it all.
  CHECK(run({{"kind", "selective_color"}, {"reds_c", 100}})[0] == (Px{255, 0, 0}));
  std::vector<Px> abs = run({{"kind", "selective_color"}, {"reds_c", 100}, {"relative", 0}});
  CHECK(abs[0] == (Px{0, 0, 0}));
  CHECK(abs[1] == colors[1]); // grey is not red
  CHECK(abs[3] == colors[3]); // nor is blue
  // Neutrals +50 % black, relative, on mid grey: ink 127/255 grows by w * 0.5 * ink.
  std::vector<Px> grey = run({{"kind", "selective_color"}, {"neutrals_k", 50}});
  const double v = 128 / 255.0;
  const double w = 1.0 - 2.0 * std::fabs(v - 0.5);
  const double ink = 1.0 - v;
  const int want = static_cast<int>(std::lround((1.0 - std::min(1.0, ink + w * 0.5 * ink)) * 255.0));
  CHECK(std::abs(grey[1][0] - want) <= 1 && grey[1][0] == grey[1][1] && grey[1][1] == grey[1][2]);
  CHECK(grey[2] == colors[2]); // pure white is not neutral
  // Whites -100 % black (absolute) cannot brighten white further; Blues -50 % yellow adds blue.
  CHECK(run({{"kind", "selective_color"}, {"whites_k", -100}, {"relative", 0}})[2] == colors[2]);
  CHECK(run({{"kind", "selective_color"}, {"blues_y", -50}, {"relative", 0}})[3][2] > 200);
  Doc bad = swatches(env, colors);
  CHECK_EQ(bad.commit(adjust(bad.layer, {{"kind", "selective_color"}, {"reds_c", 101}})).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(adjust_more_replace_color_moves_only_the_sampled_colour) {
  Env env;
  // red, a slightly different red, a far blue, an in-between red
  const std::vector<Px> colors = {{255, 0, 0}, {245, 10, 5}, {20, 40, 200}, {225, 20, 20}};
  Doc d = swatches(env, colors);
  REQUIRE(d.commit(adjust(d.layer, {{"kind", "replace_color"},
                                    {"color_r", 255},
                                    {"color_g", 0},
                                    {"color_b", 0},
                                    {"fuzziness", 80},
                                    {"hue", 120}}))
              .ok());
  CHECK(near(d.read("layer.read", 0, 0), Px{0, 255, 0})); // the sampled red turns green
  const Px close = d.read("layer.read", 1, 0);            // distance ~15: weight 1
  CHECK(close[1] > 200 && close[0] < 40);
  CHECK(d.read("layer.read", 2, 0) == colors[2]); // far from red: unchanged
  // Distance ~45 with fuzziness 80: weight (80 - 45) / 40 ~ 0.87, partly moved.
  const Px partial = d.read("layer.read", 3, 0);
  CHECK(partial[0] > 20 && partial[0] < 225 && partial[1] > 20);
  // Fuzziness 0 only moves the exact colour.
  Doc e = swatches(env, colors);
  REQUIRE(e.commit(adjust(e.layer, {{"kind", "replace_color"},
                                    {"color_r", 255},
                                    {"color_g", 0},
                                    {"color_b", 0},
                                    {"fuzziness", 0},
                                    {"lightness", -100}}))
              .ok());
  CHECK(e.read("layer.read", 0, 0) == (Px{0, 0, 0}));
  CHECK(e.read("layer.read", 1, 0) == colors[1]);
  CHECK_EQ(e.commit(adjust(e.layer, {{"kind", "replace_color"}, {"fuzziness", 201}})).code(),
           std::string("INVALID_ARGUMENT"));
}
