#include "harness.hpp"
#include "service_env.hpp"

#include "editor/layer_style.hpp"
#include "editor/thread_pool.hpp"

#include <cmath>
#include <random>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;

struct Doc {
  Env &env;
  std::string id;
  std::uint64_t rev = 0;

  Call commit(Json ops, const Json &extra = Json::object()) {
    Call c = env.commit(id, rev, std::move(ops), extra);
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  }

  Json nodes() { return env.call("document.snapshot", {{"document_id", id}}).result()["nodes"]; }

  Bytes composite(int level = 0) {
    Call c = env.call("composite.read", {{"document_id", id}, {"level", level}});
    return Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  }

  std::array<int, 4> at(int x, int y) {
    Call c = env.call("composite.read", {{"document_id", id}, {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    const std::uint8_t *p = c.binary.bytes();
    return {p[0], p[1], p[2], p[3]};
  }
};

bool near(const std::array<int, 4> &got, std::array<int, 4> want, int tol = 1) {
  for (int i = 0; i < 4; ++i) {
    if (std::abs(got[i] - want[i]) > tol) {
      std::fprintf(stderr, "got %d %d %d %d want %d %d %d %d\n", got[0], got[1], got[2], got[3], want[0], want[1],
                   want[2], want[3]);
      return false;
    }
  }
  return true;
}

int max_diff(const Bytes &a, const Bytes &b) {
  if (a.size() != b.size()) {
    return 999;
  }
  int worst = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    worst = std::max(worst, std::abs(int(a[i]) - int(b[i])));
  }
  return worst;
}

// White background, a blue 20x20 square at (20, 20) on layer "Square".
std::string square_doc(Doc &d) {
  const bool created = d.commit({{{"op", "layer.create"}, {"args", {{"name", "Square"}}}}}).ok();
  CHECK(created);
  if (!created) {
    return "";
  }
  const std::string sq = d.nodes()[1]["id"];
  CHECK(d.commit({{{"op", "fill.apply"},
                   {"target_id", sq},
                   {"args", {{"color", {0, 0, 255, 255}}, {"rect", {{"x", 20}, {"y", 20}, {"w", 20}, {"h", 20}}}}}}})
            .ok());
  return sq;
}

Json style_op(const std::string &id, Json style) {
  return {{{"op", "layer.style.set"}, {"target_id", id}, {"args", {{"style", std::move(style)}}}}};
}

}

TEST(styles_distance_transform_matches_brute_force) {
  ThreadPool pool(4);
  std::mt19937 rng(11);
  const int w = 37;
  const int h = 23;
  std::vector<float> grid(static_cast<std::size_t>(w) * h);
  std::vector<std::pair<int, int>> features;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const bool f = rng() % 17 == 0;
      grid[static_cast<std::size_t>(y) * w + x] = f ? 0.0f : 1e20f;
      if (f) {
        features.emplace_back(x, y);
      }
    }
  }
  REQUIRE(!features.empty());
  squared_distance_transform(grid, w, h, pool);
  int bad = 0;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      int best = 1 << 30;
      for (const auto &[fx, fy] : features) {
        best = std::min(best, (x - fx) * (x - fx) + (y - fy) * (y - fy));
      }
      if (std::abs(grid[static_cast<std::size_t>(y) * w + x] - static_cast<float>(best)) > 1e-3f) {
        ++bad;
      }
    }
  }
  CHECK_EQ(bad, 0);
}

TEST(styles_stroke_shadow_overlay_and_fill) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string sq = square_doc(d);
  const Bytes plain = d.composite();

  // Outside stroke, 3 px red: covers 1..3 px outside the square, not 4+, not inside.
  Call set = d.commit(
      style_op(sq, {{"stroke", {{"enabled", true}, {"size", 3}, {"color", {255, 0, 0}}, {"position", "outside"}}}}));
  REQUIRE(set.ok());
  CHECK(set.result()["affected"]["structure"].get<bool>());
  bool stroke_rect = false;
  for (const Json &r : set.result()["affected"]["rects"]) {
    stroke_rect = stroke_rect || r.value("channel", "") == "stroke";
  }
  CHECK(stroke_rect);
  CHECK(near(d.at(17, 30), {255, 0, 0, 255}));
  CHECK(near(d.at(19, 30), {255, 0, 0, 255}));
  CHECK(near(d.at(16, 30), {255, 255, 255, 255}));
  CHECK(near(d.at(20, 30), {0, 0, 255, 255}));
  CHECK_EQ(d.nodes()[1]["style"]["stroke"]["size"].get<int>(), 3);
  Call read = env.call("layer.read", {{"document_id", d.id},
                                      {"layer_id", sq},
                                      {"channel", "stroke"},
                                      {"rect", {{"x", 18}, {"y", 30}, {"w", 1}, {"h", 1}}}});
  REQUIRE(read.ok());
  CHECK_EQ(int(read.binary.bytes()[3]), 255);
  CHECK_EQ(env.call("layer.read", {{"document_id", d.id}, {"layer_id", sq}, {"channel", "bogus"}}).code(),
           std::string("INVALID_ARGUMENT"));

  // Inside and center.
  REQUIRE(d.commit(style_op(sq, {{"stroke", {{"size", 3}, {"color", {255, 0, 0}}, {"position", "inside"}}}})).ok());
  CHECK(near(d.at(21, 30), {255, 0, 0, 255}));
  CHECK(near(d.at(24, 30), {0, 0, 255, 255}));
  CHECK(near(d.at(18, 30), {255, 255, 255, 255}));
  REQUIRE(d.commit(style_op(sq, {{"stroke", {{"size", 4}, {"color", {255, 0, 0}}, {"position", "center"}}}})).ok());
  CHECK(near(d.at(18, 30), {255, 0, 0, 255}));
  CHECK(near(d.at(21, 30), {255, 0, 0, 255}));
  CHECK(near(d.at(23, 30), {0, 0, 255, 255}));

  // Hard drop shadow straight down (light from above): black below the square.
  REQUIRE(d.commit(style_op(sq, {{"drop_shadow",
                                  {{"color", {0, 0, 0}},
                                   {"opacity", 1.0},
                                   {"mode", "normal"},
                                   {"angle", 90},
                                   {"distance", 10},
                                   {"size", 0}}}}))
              .ok());
  CHECK(near(d.at(30, 45), {0, 0, 0, 255}));
  CHECK(near(d.at(30, 52), {255, 255, 255, 255}));
  CHECK(near(d.at(30, 30), {0, 0, 255, 255}));
  // The stroke casts the shadow too: 4 px of stroke below the square, then 10 px down.
  REQUIRE(d.commit(style_op(sq, {{"stroke", {{"size", 4}, {"color", {255, 0, 0}}}},
                                 {"drop_shadow",
                                  {{"color", {0, 0, 0}},
                                   {"opacity", 1.0},
                                   {"mode", "normal"},
                                   {"angle", 90},
                                   {"distance", 10},
                                   {"size", 0}}}}))
              .ok());
  CHECK(near(d.at(30, 42), {255, 0, 0, 255}));
  CHECK(near(d.at(30, 52), {0, 0, 0, 255}));
  CHECK(near(d.at(30, 55), {255, 255, 255, 255}));
  // Soft: the shadow fades with distance from the edge.
  REQUIRE(
      d.commit(style_op(sq, {{"drop_shadow",
                              {{"opacity", 1.0}, {"mode", "normal"}, {"angle", 90}, {"distance", 10}, {"size", 9}}}}))
          .ok());
  const int a = d.at(30, 44)[0];
  const int b = d.at(30, 49)[0];
  const int c = d.at(30, 54)[0];
  CHECK(a < b);
  CHECK(b < c);

  // Color overlay at 50%: the square's blue mixes halfway to green.
  REQUIRE(d.commit(style_op(sq, {{"color_overlay", {{"color", {0, 255, 0}}, {"opacity", 0.5}}}})).ok());
  CHECK(near(d.at(30, 30), {0, 128, 128, 255}));

  // Fill 0 hides the pixels, not the effects.
  REQUIRE(
      d.commit(style_op(sq, {{"stroke", {{"size", 3}, {"color", {255, 0, 0}}}},
                             {"drop_shadow",
                              {{"opacity", 1.0}, {"mode", "normal"}, {"angle", 120}, {"distance", 4}, {"size", 2}}}}))
          .ok());
  REQUIRE(d.commit({{{"op", "layer.fill.set"}, {"target_id", sq}, {"args", {{"fill", 0.0}}}}}).ok());
  CHECK(near(d.at(30, 30), {255, 255, 255, 255})); // the shadow is knocked out under the layer
  CHECK(d.at(30, 44)[0] < 16);                     // and still there outside it
  CHECK(near(d.at(18, 30), {255, 0, 0, 255}));
  CHECK_EQ(d.nodes()[1]["fill"].get<double>(), 0.0);
  REQUIRE(d.commit({{{"op", "layer.fill.set"}, {"target_id", sq}, {"args", {{"fill", 1.0}}}}}).ok());

  // Effects follow pixel edits and undo.
  const Bytes stroked = d.composite();
  REQUIRE(d.commit({{{"op", "fill.apply"},
                     {"target_id", sq},
                     {"args", {{"color", {0, 0, 255, 255}}, {"rect", {{"x", 50}, {"y", 50}, {"w", 6}, {"h", 6}}}}}}})
              .ok());
  CHECK(near(d.at(48, 52), {255, 0, 0, 255}));
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  CHECK(d.composite() == stroked);

  // A mask that hides the right half: the stroke follows the visible shape.
  REQUIRE(d.commit({{{"op", "mask.add"}, {"target_id", sq}},
                    {{"op", "fill.apply"},
                     {"target_id", sq},
                     {"args",
                      {{"channel", "mask"},
                       {"color", {0, 0, 0, 255}},
                       {"rect", {{"x", 30}, {"y", 0}, {"w", 34}, {"h", 64}}}}}}})
              .ok());
  CHECK(near(d.at(31, 30), {255, 0, 0, 255}));
  CHECK(near(d.at(41, 30), {255, 255, 255, 255}));

  // Display levels include the effects.
  CHECK(d.composite(1) != Bytes(d.composite(1).size(), 255));

  // Removing the style restores the plain composite (mask aside).
  REQUIRE(d.commit({{{"op", "mask.delete"}, {"target_id", sq}}}).ok());
  REQUIRE(d.commit(style_op(sq, nullptr)).ok());
  CHECK(max_diff(d.composite(), plain) == 0);
  CHECK(!d.nodes()[1].contains("style"));
}

TEST(styles_merge_down_amend_and_refusals) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string sq = square_doc(d);
  REQUIRE(d.commit(style_op(sq, {{"drop_shadow", {{"angle", 135}, {"distance", 6}, {"size", 6}}},
                                 {"stroke", {{"size", 2}, {"color", {250, 200, 0}}}},
                                 {"color_overlay", {{"color", {20, 160, 60}}, {"opacity", 0.7}}}}))
              .ok());
  REQUIRE(d.commit({{{"op", "layer.opacity.set"}, {"target_id", sq}, {"args", {{"opacity", 0.8}}}},
                    {{"op", "layer.fill.set"}, {"target_id", sq}, {"args", {{"fill", 0.6}}}}})
              .ok());
  const Bytes styled = d.composite();
  REQUIRE(d.commit({{{"op", "layer.merge_down"}, {"target_id", sq}}}).ok());
  CHECK(d.nodes().size() == std::size_t{1});
  CHECK(max_diff(d.composite(), styled) <= 1);
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;

  // amend: a dialog's previews collapse into one history step.
  const std::size_t cursor = env.call("history.list", {{"document_id", d.id}}).result()["cursor"];
  const Bytes before = d.composite();
  for (int size : {3, 5, 8}) {
    REQUIRE(d.commit(style_op(sq, {{"stroke", {{"size", size}, {"color", {255, 0, 0}}}}}),
                     {{"label", "Layer Style"}, {"amend", true}})
                .ok());
  }
  Json listed = env.call("history.list", {{"document_id", d.id}}).result();
  CHECK_EQ(listed["cursor"].get<std::size_t>(), cursor + 1);
  CHECK_EQ(listed["entries"].size(), cursor + 1);
  CHECK_EQ(d.nodes()[1]["style"]["stroke"]["size"].get<int>(), 8);
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  CHECK(d.composite() == before);

  CHECK_EQ(d.commit(style_op(sq, {{"stroke", {{"size", 0}}}})).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit(style_op(sq, {{"stroke", {{"position", "around"}}}})).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit(style_op(sq, {{"drop_shadow", {{"mode", "glow"}}}})).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({{{"op", "layer.fill.set"}, {"target_id", sq}, {"args", {{"fill", 1.5}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  REQUIRE(d.commit({{{"op", "layer.group"}, {"target_id", sq}}}).ok());
  CHECK_EQ(d.commit(style_op(d.nodes()[2]["id"], {{"stroke", {{"size", 2}}}})).code(), std::string("UNSUPPORTED"));
  REQUIRE(d.commit({{{"op", "adjustment.create"}, {"args", {{"kind", "invert"}}}}}).ok());
  CHECK_EQ(d.commit(style_op(d.nodes().back()["id"], {{"stroke", {{"size", 2}}}})).code(), std::string("UNSUPPORTED"));
}

TEST(styles_fill_opacity_round_trips_through_psd) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string sq = square_doc(d);
  REQUIRE(d.commit({{{"op", "layer.fill.set"}, {"target_id", sq}, {"args", {{"fill", 0.6}}}},
                    {{"op", "layer.opacity.set"}, {"target_id", sq}, {"args", {{"opacity", 0.8}}}}})
              .ok());
  REQUIRE(d.commit(style_op(sq, {{"stroke", {{"size", 2}}}})).ok());
  Call exported = env.call("document.export", {{"document_id", d.id}, {"format", "psd"}});
  REQUIRE(exported.ok());
  CHECK(exported.result()["export_report"]["lost"].dump().find("layer style") == std::string::npos);
  CHECK(exported.result()["export_report"]["preserved"].dump().find("layer styles") != std::string::npos);
  std::vector<std::uint8_t> file;
  const std::size_t size = exported.result()["size"];
  for (std::size_t at = 0; at < size; at += 300000) {
    Call r = env.call("asset.read", {{"asset_id", exported.result()["asset_id"]}, {"offset", at}, {"length", 300000}});
    file.insert(file.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
  }
  Call begun = env.call("asset.begin", {{"name", "f.psd"}, {"size", file.size()}});
  const std::string asset = begun.result()["asset_id"];
  env.call("asset.chunk", {{"asset_id", asset}, {"offset", 0}}, file);
  env.call("asset.commit", {{"asset_id", asset}});
  Call opened = env.call("document.open", {{"asset_id", asset}});
  REQUIRE(opened.ok());
  const Json node = opened.result()["nodes"][1];
  CHECK(std::abs(node["fill"].get<double>() - 153.0 / 255.0) < 1e-9);
  CHECK(std::abs(node["opacity"].get<double>() - 204.0 / 255.0) < 1e-9);
}

TEST(styles_shadow_blur_approximates_a_gaussian) {
  ThreadPool pool(4);
  for (double sigma : {2.0, 7.0, 25.0}) {
    // A vertical edge on a plane tall enough that the middle row sees no top/bottom.
    const int w = 600;
    const int h = static_cast<int>(10 * sigma) + 3;
    std::vector<float> plane(static_cast<std::size_t>(w) * h);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        plane[static_cast<std::size_t>(y) * w + x] = x < w / 2 ? 1.0f : 0.0f;
      }
    }
    gaussian_like_blur(plane, w, h, sigma, pool);
    const float *row = plane.data() + static_cast<std::size_t>(h / 2) * w;
    double worst = 0.0;
    for (int x = static_cast<int>(4 * sigma); x < w - static_cast<int>(4 * sigma); ++x) {
      const double ideal = 0.5 * std::erfc((x + 0.5 - w / 2.0) / (sigma * std::sqrt(2.0)));
      worst = std::max(worst, std::abs(row[x] - ideal));
    }
    if (worst > 0.03) {
      std::fprintf(stderr, "sigma %.1f: worst %.4f\n", sigma, worst);
    }
    CHECK(worst <= 0.03);
  }
}

TEST(styles_outer_glow_and_inner_shadow) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string sq = square_doc(d);
  const std::string bg = d.nodes()[0]["id"];
  REQUIRE(d.commit({{{"op", "fill.apply"}, {"target_id", bg}, {"args", {{"color", {0, 0, 0, 255}}}}}}).ok());
  auto channel = [&](const char *name, int x, int y) {
    Call c = env.call("layer.read", {{"document_id", d.id},
                                     {"layer_id", sq},
                                     {"channel", name},
                                     {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    const std::uint8_t *p = c.binary.bytes();
    return std::array<int, 4>{p[0], p[1], p[2], p[3]};
  };

  // Outer glow: red, fading away from the square, under it.
  REQUIRE(d.commit(style_op(sq, {{"outer_glow",
                                  {{"size", 10}, {"color", {255, 0, 0}}, {"opacity", 1.0}, {"mode", "normal"}}}}))
              .ok());
  const int a19 = channel("glow", 19, 30)[3];
  const int a14 = channel("glow", 14, 30)[3];
  const int a8 = channel("glow", 8, 30)[3];
  CHECK(a19 > a14);
  CHECK(a14 > a8);
  CHECK(a14 > 0);
  CHECK_EQ(channel("glow", 19, 30)[0], 255);
  const auto glow_px = d.at(17, 30);
  CHECK(glow_px[0] > 30);
  CHECK_EQ(glow_px[1], 0);
  CHECK(d.at(30, 30) == (std::array<int, 4>{0, 0, 255, 255}));
  Json st = d.nodes()[1]["style"];
  CHECK(st["outer_glow"]["enabled"].get<bool>());
  CHECK_EQ(st["outer_glow"]["size"].get<int>(), 10);
  CHECK_EQ(st["inner_shadow"]["enabled"].get<bool>(), false);

  // Inner shadow: black, light from 120 degrees, so the left and top edges darken.
  REQUIRE(
      d.commit(style_op(sq, {{"inner_shadow", {{"size", 4}, {"distance", 4}, {"opacity", 1.0}, {"mode", "normal"}}}}))
          .ok());
  CHECK(channel("inner", 21, 30)[3] > 100);
  CHECK_EQ(channel("inner", 30, 30)[3], 0);
  CHECK_EQ(channel("inner", 45, 30)[3], 0);
  CHECK(d.at(21, 30)[2] < 150);
  CHECK(d.at(30, 30) == (std::array<int, 4>{0, 0, 255, 255}));
  CHECK(d.at(21, 30)[2] < d.at(38, 30)[2]);
  CHECK(d.at(45, 30) == (std::array<int, 4>{0, 0, 0, 255}));
  CHECK_EQ(d.commit(style_op(sq, {{"inner_shadow", {{"choke", 101}}}})).code(), std::string("INVALID_ARGUMENT"));

  // Both effects together, baked by Merge Down exactly as composited.
  REQUIRE(
      d.commit(style_op(sq, {{"outer_glow", {{"size", 8}}}, {"inner_shadow", {{"size", 6}, {"distance", 3}}}})).ok());
  const Bytes before = d.composite();
  REQUIRE(d.commit({{{"op", "layer.merge_down"}, {"target_id", sq}, {"args", Json::object()}}}).ok());
  CHECK(max_diff(before, d.composite()) <= 1);
}

// Satin (protocol §5.12): blurred copies moved apart along the angle; inverted, it is
// full where both agree and dark where only one covers.
TEST(styles_satin) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string sq = square_doc(d); // 20x20 at (20, 20)
  auto channel = [&](int x, int y) {
    Call c = env.call("layer.read", {{"document_id", d.id},
                                     {"layer_id", sq},
                                     {"channel", "satin"},
                                     {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    const std::uint8_t *p = c.binary.bytes();
    return std::array<int, 4>{p[0], p[1], p[2], p[3]};
  };
  REQUIRE(d.commit(style_op(sq, {{"satin", {{"angle", 0}, {"distance", 4}, {"size", 4}, {"color", {0, 0, 0}}}}})).ok());
  CHECK(channel(30, 30)[3] > 240);                // both copies inside
  CHECK(channel(21, 30)[3] < 80);                 // the left edge along the offset: only one covers
  CHECK(channel(30, 21)[3] > channel(21, 30)[3]); // the top edge is across the offset
  CHECK_EQ(channel(18, 30)[3], 0);                // outside the shape
  // Not inverted: the opposite.
  REQUIRE(d.commit(style_op(sq, {{"satin", {{"angle", 0}, {"distance", 4}, {"size", 4}, {"invert", false}}}})).ok());
  CHECK(channel(30, 30)[3] < 15);
  CHECK(channel(21, 30)[3] > 175);
  Json style = d.nodes().back()["style"];
  CHECK_EQ(style["satin"]["mode"].get<std::string>(), std::string("multiply"));
  CHECK_EQ(style["satin"]["invert"].get<bool>(), false);
}

TEST(styles_inner_glow_and_gradient_overlay) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string sq = square_doc(d); // blue 20x20 at (20, 20)
  auto channel = [&](const char *name, int x, int y) {
    Call c = env.call("layer.read", {{"document_id", d.id},
                                     {"layer_id", sq},
                                     {"channel", name},
                                     {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    const std::uint8_t *p = c.binary.bytes();
    return std::array<int, 4>{p[0], p[1], p[2], p[3]};
  };

  // Inner glow from the edge: strongest at the edge, gone in the middle, nothing outside.
  REQUIRE(d.commit(style_op(sq, {{"inner_glow",
                                  {{"size", 6}, {"color", {255, 255, 0}}, {"opacity", 1.0}, {"mode", "normal"}}}}))
              .ok());
  CHECK(channel("inner_glow", 20, 30)[3] > channel("inner_glow", 23, 30)[3]);
  CHECK(channel("inner_glow", 23, 30)[3] > channel("inner_glow", 26, 30)[3]);
  CHECK(channel("inner_glow", 20, 30)[3] > 100);
  CHECK(channel("inner_glow", 30, 30)[3] <= 2);
  CHECK_EQ(channel("inner_glow", 18, 30)[3], 0);
  CHECK(d.at(20, 30)[0] > 100); // yellow over blue at the edge
  CHECK(near(d.at(30, 30), {0, 0, 255, 255}, 2));
  Json st = d.nodes()[1]["style"];
  CHECK_EQ(st["inner_glow"]["source"].get<std::string>(), std::string("edge"));

  // From the centre: the opposite.
  REQUIRE(d.commit(style_op(sq, {{"inner_glow", {{"size", 6}, {"source", "center"}, {"opacity", 1.0}}}})).ok());
  CHECK(channel("inner_glow", 30, 30)[3] >= 253);
  CHECK(channel("inner_glow", 20, 30)[3] < channel("inner_glow", 22, 30)[3]);
  CHECK(channel("inner_glow", 22, 30)[3] < channel("inner_glow", 30, 30)[3]);
  CHECK_EQ(d.commit(style_op(sq, {{"inner_glow", {{"source", "middle"}}}})).code(), std::string("INVALID_ARGUMENT"));

  // Gradient overlay, linear at 0 degrees: black on the left edge to white on the right,
  // across the layer's bounds (20..40).
  REQUIRE(d.commit(style_op(sq, {{"gradient_overlay", {{"angle", 0}}}})).ok());
  CHECK(near(d.at(20, 30), {6, 6, 6, 255}, 2)); // pixel centre 20.5 -> t = 0.025
  CHECK(near(d.at(39, 30), {249, 249, 249, 255}, 2));
  CHECK(near(d.at(30, 30), {134, 134, 134, 255}, 2));
  CHECK(near(d.at(10, 30), {255, 255, 255, 255}, 0)); // outside the layer: background
  // 90 degrees runs bottom to top; reverse flips it.
  REQUIRE(d.commit(style_op(sq, {{"gradient_overlay", {{"angle", 90}}}})).ok());
  CHECK(d.at(30, 21)[0] > 200);
  CHECK(d.at(30, 38)[0] < 50);
  REQUIRE(d.commit(style_op(sq, {{"gradient_overlay", {{"angle", 90}, {"reverse", true}}}})).ok());
  CHECK(d.at(30, 21)[0] < 50);
  // Radial: from the centre out to half the larger side.
  REQUIRE(
      d.commit(style_op(sq, {{"gradient_overlay", {{"style", "radial"}, {"from", {255, 0, 0}}, {"to", {0, 0, 255}}}}}))
          .ok());
  CHECK(d.at(30, 30)[0] > 230);
  CHECK(d.at(20, 20)[2] >= 250);
  // Color Overlay goes on top of the gradient.
  REQUIRE(d.commit(style_op(sq, {{"gradient_overlay", {{"angle", 0}}},
                                 {"color_overlay", {{"color", {0, 255, 0}}, {"opacity", 0.5}}}}))
              .ok());
  CHECK(near(d.at(20, 30), {3, 131, 3, 255}, 2));
  CHECK_EQ(d.commit(style_op(sq, {{"gradient_overlay", {{"style", "angle"}}}})).code(),
           std::string("INVALID_ARGUMENT"));

  // Baked by Merge Down exactly as composited.
  REQUIRE(d.commit(style_op(sq, {{"gradient_overlay", {{"angle", 45}}}, {"inner_glow", {{"size", 5}}}})).ok());
  const Bytes before = d.composite();
  REQUIRE(d.commit({{{"op", "layer.merge_down"}, {"target_id", sq}, {"args", Json::object()}}}).ok());
  CHECK(max_diff(before, d.composite()) <= 1);
}

TEST(styles_bevel_and_emboss) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string sq = square_doc(d); // blue 20x20 at (20, 20)
  auto alpha = [&](const char *name, int x, int y) {
    Call c = env.call("layer.read", {{"document_id", d.id},
                                     {"layer_id", sq},
                                     {"channel", name},
                                     {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    return static_cast<int>(c.binary.bytes()[3]);
  };

  // Inner bevel, light from 120 degrees (upper left): the left and top edges catch the
  // highlight, the right and bottom ones the shadow; the flat middle neither.
  REQUIRE(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 6}}}})).ok());
  CHECK(alpha("bevel_highlight", 21, 30) > 60);
  CHECK(alpha("bevel_highlight", 30, 21) > 60);
  CHECK_EQ(alpha("bevel_shadow", 21, 30), 0);
  CHECK(alpha("bevel_shadow", 38, 30) > 60);
  CHECK(alpha("bevel_shadow", 30, 38) > 60);
  CHECK_EQ(alpha("bevel_highlight", 38, 30), 0);
  CHECK(alpha("bevel_highlight", 30, 30) <= 8); // "Smooth" rounds the profile a little
  CHECK(alpha("bevel_shadow", 30, 30) <= 8);
  CHECK_EQ(alpha("bevel_highlight", 17, 30), 0);                              // nothing outside an inner bevel
  CHECK(alpha("bevel_highlight", 30, 21) > alpha("bevel_highlight", 21, 30)); // the light is mostly from above
  CHECK(d.at(30, 21)[0] > 100);                                               // white screened over the blue
  CHECK(d.at(38, 30)[2] < 200);                                               // black multiplied over it
  Json st = d.nodes()[1]["style"]["bevel_emboss"];
  CHECK_EQ(st["style"].get<std::string>(), std::string("inner_bevel"));
  CHECK_EQ(st["altitude"].get<double>(), 30.0);

  // Direction down swaps them.
  REQUIRE(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 6}, {"direction", "down"}}}})).ok());
  CHECK(alpha("bevel_shadow", 21, 30) > 60);
  CHECK(alpha("bevel_highlight", 38, 30) > 60);

  // Outer bevel: only outside the shape; emboss: on both sides of the edge.
  REQUIRE(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 6}, {"style", "outer_bevel"}}}})).ok());
  CHECK(alpha("bevel_highlight", 17, 30) > 30);
  CHECK_EQ(alpha("bevel_highlight", 22, 30), 0);
  CHECK_EQ(alpha("bevel_shadow", 22, 30), 0);
  REQUIRE(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 8}, {"style", "emboss"}}}})).ok());
  CHECK(alpha("bevel_highlight", 18, 30) > 20);
  CHECK(alpha("bevel_highlight", 22, 30) > 20);
  REQUIRE(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 8}, {"style", "pillow_emboss"}}}})).ok());
  // Pillow (inner bevel up, outer bevel down): the edge sinks, so on the lit left side
  // the inside catches the light and the outside is in shadow.
  CHECK(alpha("bevel_highlight", 22, 30) > 20);
  CHECK(alpha("bevel_shadow", 17, 30) > 20);

  CHECK_EQ(d.commit(style_op(sq, {{"bevel_emboss", {{"style", "chisel"}}}})).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit(style_op(sq, {{"bevel_emboss", {{"altitude", 91}}}})).code(), std::string("INVALID_ARGUMENT"));

  // Baked by Merge Down exactly as composited.
  REQUIRE(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 5}, {"soften", 2}}}, {"stroke", {{"size", 2}}}})).ok());
  const Bytes before = d.composite();
  REQUIRE(d.commit({{{"op", "layer.merge_down"}, {"target_id", sq}, {"args", Json::object()}}}).ok());
  CHECK(max_diff(before, d.composite()) <= 1);
}
