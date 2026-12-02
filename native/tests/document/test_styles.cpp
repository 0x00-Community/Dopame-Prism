#include "harness.hpp"
#include "service_env.hpp"

#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/operators/style/layer_style.hpp"
#include "editor/operators/style/shape.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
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

Contour cone_contour() {
  Contour c;
  c.name = "Cone";
  c.points = {{0, 0, true}, {127.5, 255, true}, {255, 0, true}};
  return c;
}

Contour ring_contour() {
  Contour c;
  c.name = "Ring";
  c.points = {{0, 0, false}, {80, 20, false}, {150, 230, false}, {200, 150, false}, {255, 40, false}};
  return c;
}

Json contour_wire(const Contour &c) {
  Json pts = Json::array();
  for (const ContourPoint &p : c.points) {
    pts.push_back(p.corner ? Json::array({p.x, p.y, true}) : Json::array({p.x, p.y}));
  }
  return {{"name", c.name}, {"points", pts}};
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

  REQUIRE(d.commit(style_op(sq, {{"stroke", {{"size", 3}, {"color", {255, 0, 0}}, {"position", "inside"}}}})).ok());
  CHECK(near(d.at(21, 30), {255, 0, 0, 255}));
  CHECK(near(d.at(24, 30), {0, 0, 255, 255}));
  CHECK(near(d.at(18, 30), {255, 255, 255, 255}));
  REQUIRE(d.commit(style_op(sq, {{"stroke", {{"size", 4}, {"color", {255, 0, 0}}, {"position", "center"}}}})).ok());
  CHECK(near(d.at(18, 30), {255, 0, 0, 255}));
  CHECK(near(d.at(21, 30), {255, 0, 0, 255}));
  CHECK(near(d.at(23, 30), {0, 0, 255, 255}));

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
  REQUIRE(
      d.commit(style_op(sq, {{"drop_shadow",
                              {{"opacity", 1.0}, {"mode", "normal"}, {"angle", 90}, {"distance", 10}, {"size", 9}}}}))
          .ok());
  const int a = d.at(30, 44)[0];
  const int b = d.at(30, 49)[0];
  const int c = d.at(30, 54)[0];
  CHECK(a < b);
  CHECK(b < c);

  REQUIRE(d.commit(style_op(sq, {{"color_overlay", {{"color", {0, 255, 0}}, {"opacity", 0.5}}}})).ok());
  CHECK(near(d.at(30, 30), {0, 128, 128, 255}));

  REQUIRE(
      d.commit(style_op(sq, {{"stroke", {{"size", 3}, {"color", {255, 0, 0}}}},
                             {"drop_shadow",
                              {{"opacity", 1.0}, {"mode", "normal"}, {"angle", 120}, {"distance", 4}, {"size", 2}}}}))
          .ok());
  REQUIRE(d.commit({{{"op", "layer.fill.set"}, {"target_id", sq}, {"args", {{"fill", 0.0}}}}}).ok());
  CHECK(near(d.at(30, 30), {255, 255, 255, 255}));
  CHECK(d.at(30, 44)[0] < 16);
  CHECK(near(d.at(18, 30), {255, 0, 0, 255}));
  CHECK_EQ(d.nodes()[1]["fill"].get<double>(), 0.0);
  REQUIRE(d.commit({{{"op", "layer.fill.set"}, {"target_id", sq}, {"args", {{"fill", 1.0}}}}}).ok());

  const Bytes stroked = d.composite();
  REQUIRE(d.commit({{{"op", "fill.apply"},
                     {"target_id", sq},
                     {"args", {{"color", {0, 0, 255, 255}}, {"rect", {{"x", 50}, {"y", 50}, {"w", 6}, {"h", 6}}}}}}})
              .ok());
  CHECK(near(d.at(48, 52), {255, 0, 0, 255}));
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  CHECK(d.composite() == stroked);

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

  CHECK(d.composite(1) != Bytes(d.composite(1).size(), 255));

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

  REQUIRE(
      d.commit(style_op(sq, {{"outer_glow", {{"size", 8}}}, {"inner_shadow", {{"size", 6}, {"distance", 3}}}})).ok());
  const Bytes before = d.composite();
  REQUIRE(d.commit({{{"op", "layer.merge_down"}, {"target_id", sq}, {"args", Json::object()}}}).ok());
  CHECK(max_diff(before, d.composite()) <= 1);
}

TEST(styles_satin) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string sq = square_doc(d);
  auto channel = [&](int x, int y) {
    Call c = env.call("layer.read", {{"document_id", d.id},
                                     {"layer_id", sq},
                                     {"channel", "satin"},
                                     {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    const std::uint8_t *p = c.binary.bytes();
    return std::array<int, 4>{p[0], p[1], p[2], p[3]};
  };
  REQUIRE(d.commit(style_op(sq, {{"satin", {{"angle", 0}, {"distance", 4}, {"size", 4}, {"color", {0, 0, 0}}}}})).ok());
  CHECK(channel(30, 30)[3] > 240);
  CHECK(channel(21, 30)[3] < 80);
  CHECK(channel(30, 21)[3] > channel(21, 30)[3]);
  CHECK_EQ(channel(18, 30)[3], 0);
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
  const std::string sq = square_doc(d);
  auto channel = [&](const char *name, int x, int y) {
    Call c = env.call("layer.read", {{"document_id", d.id},
                                     {"layer_id", sq},
                                     {"channel", name},
                                     {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    const std::uint8_t *p = c.binary.bytes();
    return std::array<int, 4>{p[0], p[1], p[2], p[3]};
  };

  REQUIRE(d.commit(style_op(sq, {{"inner_glow",
                                  {{"size", 6}, {"color", {255, 255, 0}}, {"opacity", 1.0}, {"mode", "normal"}}}}))
              .ok());
  CHECK(channel("inner_glow", 20, 30)[3] > channel("inner_glow", 23, 30)[3]);
  CHECK(channel("inner_glow", 23, 30)[3] > channel("inner_glow", 26, 30)[3]);
  CHECK(channel("inner_glow", 20, 30)[3] > 100);
  CHECK(channel("inner_glow", 30, 30)[3] <= 2);
  CHECK_EQ(channel("inner_glow", 18, 30)[3], 0);
  CHECK(d.at(20, 30)[0] > 100);
  CHECK(near(d.at(30, 30), {0, 0, 255, 255}, 2));
  Json st = d.nodes()[1]["style"];
  CHECK_EQ(st["inner_glow"]["source"].get<std::string>(), std::string("edge"));

  REQUIRE(d.commit(style_op(sq, {{"inner_glow", {{"size", 6}, {"source", "center"}, {"opacity", 1.0}}}})).ok());
  CHECK(channel("inner_glow", 30, 30)[3] >= 253);
  CHECK(channel("inner_glow", 20, 30)[3] < channel("inner_glow", 22, 30)[3]);
  CHECK(channel("inner_glow", 22, 30)[3] < channel("inner_glow", 30, 30)[3]);
  CHECK_EQ(d.commit(style_op(sq, {{"inner_glow", {{"source", "middle"}}}})).code(), std::string("INVALID_ARGUMENT"));

  REQUIRE(d.commit(style_op(sq, {{"gradient_overlay", {{"angle", 0}}}})).ok());
  CHECK(near(d.at(20, 30), {6, 6, 6, 255}, 2));
  CHECK(near(d.at(39, 30), {249, 249, 249, 255}, 2));
  CHECK(near(d.at(30, 30), {134, 134, 134, 255}, 2));
  CHECK(near(d.at(10, 30), {255, 255, 255, 255}, 0));
  REQUIRE(d.commit(style_op(sq, {{"gradient_overlay", {{"angle", 90}}}})).ok());
  CHECK(d.at(30, 21)[0] > 200);
  CHECK(d.at(30, 38)[0] < 50);
  REQUIRE(d.commit(style_op(sq, {{"gradient_overlay", {{"angle", 90}, {"reverse", true}}}})).ok());
  CHECK(d.at(30, 21)[0] < 50);
  REQUIRE(
      d.commit(style_op(sq, {{"gradient_overlay", {{"style", "radial"}, {"from", {255, 0, 0}}, {"to", {0, 0, 255}}}}}))
          .ok());
  CHECK(d.at(30, 30)[0] > 230);
  CHECK(d.at(20, 20)[2] >= 250);
  REQUIRE(d.commit(style_op(sq, {{"gradient_overlay", {{"angle", 0}}},
                                 {"color_overlay", {{"color", {0, 255, 0}}, {"opacity", 0.5}}}}))
              .ok());
  CHECK(near(d.at(20, 30), {3, 131, 3, 255}, 2));
  CHECK_EQ(d.commit(style_op(sq, {{"gradient_overlay", {{"style", "conic"}}}})).code(),
           std::string("INVALID_ARGUMENT"));

  REQUIRE(d.commit(style_op(sq, {{"gradient_overlay", {{"angle", 45}}}, {"inner_glow", {{"size", 5}}}})).ok());
  const Bytes before = d.composite();
  REQUIRE(d.commit({{{"op", "layer.merge_down"}, {"target_id", sq}, {"args", Json::object()}}}).ok());
  CHECK(max_diff(before, d.composite()) <= 1);
}

TEST(styles_bevel_and_emboss) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string sq = square_doc(d);
  auto alpha = [&](const char *name, int x, int y) {
    Call c = env.call("layer.read", {{"document_id", d.id},
                                     {"layer_id", sq},
                                     {"channel", name},
                                     {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    return static_cast<int>(c.binary.bytes()[3]);
  };

  REQUIRE(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 6}}}})).ok());
  CHECK(alpha("bevel_highlight", 21, 30) > 60);
  CHECK(alpha("bevel_highlight", 30, 21) > 60);
  CHECK_EQ(alpha("bevel_shadow", 21, 30), 0);
  CHECK(alpha("bevel_shadow", 38, 30) > 60);
  CHECK(alpha("bevel_shadow", 30, 38) > 60);
  CHECK_EQ(alpha("bevel_highlight", 38, 30), 0);
  CHECK(alpha("bevel_highlight", 30, 30) <= 8);
  CHECK(alpha("bevel_shadow", 30, 30) <= 8);
  CHECK_EQ(alpha("bevel_highlight", 17, 30), 0);
  CHECK(alpha("bevel_highlight", 30, 21) > alpha("bevel_highlight", 21, 30));
  CHECK(d.at(30, 21)[0] > 100);
  CHECK(d.at(38, 30)[2] < 200);
  Json st = d.nodes()[1]["style"]["bevel_emboss"];
  CHECK_EQ(st["style"].get<std::string>(), std::string("inner_bevel"));
  CHECK_EQ(st["altitude"].get<double>(), 30.0);

  REQUIRE(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 6}, {"direction", "down"}}}})).ok());
  CHECK(alpha("bevel_shadow", 21, 30) > 60);
  CHECK(alpha("bevel_highlight", 38, 30) > 60);

  REQUIRE(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 6}, {"style", "outer_bevel"}}}})).ok());
  CHECK(alpha("bevel_highlight", 17, 30) > 30);
  CHECK_EQ(alpha("bevel_highlight", 22, 30), 0);
  CHECK_EQ(alpha("bevel_shadow", 22, 30), 0);
  REQUIRE(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 8}, {"style", "emboss"}}}})).ok());
  CHECK(alpha("bevel_highlight", 18, 30) > 20);
  CHECK(alpha("bevel_highlight", 22, 30) > 20);
  REQUIRE(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 8}, {"style", "pillow_emboss"}}}})).ok());
  CHECK(alpha("bevel_highlight", 22, 30) > 20);
  CHECK(alpha("bevel_shadow", 17, 30) > 20);

  CHECK_EQ(d.commit(style_op(sq, {{"bevel_emboss", {{"style", "chisel"}}}})).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit(style_op(sq, {{"bevel_emboss", {{"technique", "chisel"}}}})).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit(style_op(sq, {{"outer_glow", {{"range", 0}}}})).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit(style_op(sq, {{"inner_glow", {{"fill_type", "pattern"}}}})).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit(style_op(sq, {{"bevel_emboss", {{"altitude", 91}}}})).code(), std::string("INVALID_ARGUMENT"));

  REQUIRE(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 5}, {"soften", 2}}}, {"stroke", {{"size", 2}}}})).ok());
  const Bytes before = d.composite();
  REQUIRE(d.commit({{{"op", "layer.merge_down"}, {"target_id", sq}, {"args", Json::object()}}}).ok());
  CHECK(max_diff(before, d.composite()) <= 1);
}

namespace {

int pick(std::mt19937 &rng, int lo, int hi) { return lo + static_cast<int>(rng() % static_cast<unsigned>(hi - lo + 1)); }

void paint_disc(Raster &r, double cx, double cy, double radius, bool erase, std::array<std::uint8_t, 3> rgb) {
  const IRect box = intersect(IRect{static_cast<int>(std::floor(cx - radius - 1)),
                                    static_cast<int>(std::floor(cy - radius - 1)), static_cast<int>(2 * radius + 4),
                                    static_cast<int>(2 * radius + 4)},
                              r.canvas());
  if (box.empty()) {
    return;
  }
  for (int ty = box.y / kTileSize; ty <= (box.bottom() - 1) / kTileSize; ++ty) {
    for (int tx = box.x / kTileSize; tx <= (box.right() - 1) / kTileSize; ++tx) {
      Tile &t = r.writable(tx, ty);
      const IRect tr = intersect(r.tile_rect(tx, ty), box);
      for (int y = tr.y; y < tr.bottom(); ++y) {
        for (int x = tr.x; x < tr.right(); ++x) {
          const double cov = std::clamp(radius - std::hypot(x + 0.5 - cx, y + 0.5 - cy) + 0.5, 0.0, 1.0);
          if (cov <= 0.0) {
            continue;
          }
          std::uint8_t *p = t.px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride +
                            static_cast<std::size_t>(x - tx * kTileSize) * 4;
          if (erase) {
            p[3] = static_cast<std::uint8_t>(std::lround(p[3] * (1.0 - cov)));
          } else {
            p[0] = rgb[0];
            p[1] = rgb[1];
            p[2] = rgb[2];
            p[3] = std::max(p[3], static_cast<std::uint8_t>(std::lround(255.0 * cov)));
          }
        }
      }
      r.finish(tx, ty);
    }
  }
}

Bytes raster_bytes(const Raster &r, ThreadPool &pool) {
  Bytes out(static_cast<std::size_t>(r.width()) * static_cast<std::size_t>(r.height()) * 4);
  read_pixels(r, r.canvas(), out.data(), static_cast<std::size_t>(r.width()) * 4, pool);
  return out;
}

int effect_mismatches(const LayerEffects &a, const LayerEffects &b, ThreadPool &pool) {
  int bad = 0;
  for (const EffectChannel &c : kEffectChannels) {
    if (a.*c.has != b.*c.has) {
      std::fprintf(stderr, "channel %s: present %d vs %d\n", c.name, int(a.*c.has), int(b.*c.has));
      ++bad;
      continue;
    }
    if (!(a.*c.has)) {
      continue;
    }
    const Bytes x = raster_bytes(a.*c.raster, pool);
    const Bytes y = raster_bytes(b.*c.raster, pool);
    if (x != y) {
      std::size_t first = 0;
      while (first < x.size() && x[first] == y[first]) {
        ++first;
      }
      const int w = (a.*c.raster).width();
      std::fprintf(stderr, "channel %s differs, first at (%d, %d): %d vs %d\n", c.name,
                   static_cast<int>(first / 4 % static_cast<std::size_t>(w)),
                   static_cast<int>(first / 4 / static_cast<std::size_t>(w)), x[first], y[first]);
      ++bad;
    }
  }
  if (a.more.size() != b.more.size()) {
    std::fprintf(stderr, "instances %zu vs %zu\n", a.more.size(), b.more.size());
    return bad + 1;
  }
  for (std::size_t k = 0; k < a.more.size(); ++k) {
    bad += effect_mismatches(*a.more[k], *b.more[k], pool);
  }
  return bad;
}

std::array<std::uint8_t, 3> random_rgb(std::mt19937 &rng) {
  return {static_cast<std::uint8_t>(rng()), static_cast<std::uint8_t>(rng()), static_cast<std::uint8_t>(rng())};
}

void tweak_style(LayerStyle &s, std::mt19937 &rng, bool big) {
  const int scale = big ? 4 : 1;
  switch (pick(rng, 0, 14)) {
  case 0:
    s.shadow.enabled = true;
    s.shadow.size = pick(rng, 0, 30 * scale);
    s.shadow.distance = pick(rng, 0, 25);
    s.shadow.spread = pick(rng, 0, 100);
    s.shadow.angle = pick(rng, -180, 180);
    s.shadow.color = random_rgb(rng);
    break;
  case 1:
    s.stroke.enabled = true;
    s.stroke.size = pick(rng, 1, 12 * scale);
    s.stroke.position = static_cast<StrokePosition>(pick(rng, 0, 2));
    s.stroke.color = random_rgb(rng);
    break;
  case 2:
    s.glow.enabled = true;
    s.glow.size = pick(rng, 0, 30 * scale);
    s.glow.spread = pick(rng, 0, 100);
    s.glow.color = random_rgb(rng);
    break;
  case 3:
    s.inner.enabled = true;
    s.inner.size = pick(rng, 0, 25 * scale);
    s.inner.choke = pick(rng, 0, 100);
    s.inner.distance = pick(rng, 0, 20);
    s.inner.angle = pick(rng, -180, 180);
    s.inner.color = random_rgb(rng);
    break;
  case 4:
    s.inner_glow.enabled = true;
    s.inner_glow.size = pick(rng, 0, 25 * scale);
    s.inner_glow.choke = pick(rng, 0, 100);
    s.inner_glow.source = pick(rng, 0, 1) ? GlowSource::Center : GlowSource::Edge;
    s.inner_glow.color = random_rgb(rng);
    break;
  case 5:
    s.satin.enabled = true;
    s.satin.size = pick(rng, 1, 25 * scale);
    s.satin.distance = pick(rng, 0, 20);
    s.satin.angle = pick(rng, -180, 180);
    s.satin.invert = pick(rng, 0, 1) == 1;
    s.satin.color = random_rgb(rng);
    break;
  case 6:
    s.bevel.enabled = true;
    s.bevel.style = static_cast<BevelStyle>(pick(rng, 0, 3));
    s.bevel.size = pick(rng, 1, 20 * scale);
    s.bevel.soften = pick(rng, 0, 8 * scale);
    s.bevel.depth = pick(rng, 1, 300);
    s.bevel.up = pick(rng, 0, 1) == 1;
    s.bevel.angle = pick(rng, -180, 180);
    s.bevel.altitude = pick(rng, 0, 80);
    s.bevel.highlight_color = random_rgb(rng);
    s.bevel.shadow_color = random_rgb(rng);
    break;
  case 7:
    s.gradient.enabled = true;
    s.gradient.style = pick(rng, 0, 1) ? GradientStyle::Radial : GradientStyle::Linear;
    s.gradient.angle = pick(rng, -180, 180);
    s.gradient.scale = pick(rng, 10, 150);
    s.gradient.reverse = pick(rng, 0, 1) == 1;
    break;
  case 8:
    s.overlay.enabled = true;
    s.overlay.color = random_rgb(rng);
    break;
  case 9:
    s.pattern_overlay.scale = pick(rng, 25, 200);
    break;
  case 11: {
    const Contour shapes[] = {Contour{}, cone_contour(), ring_contour()};
    const Contour &c = shapes[pick(rng, 0, 2)];
    const bool aa = pick(rng, 0, 1) == 1;
    const double noise = pick(rng, 0, 2) == 0 ? pick(rng, 1, 100) / 100.0 : 0.0;
    switch (pick(rng, 0, 5)) {
    case 0:
      s.shadow.contour = c;
      s.shadow.anti_aliased = aa;
      s.shadow.noise = noise;
      break;
    case 1:
      s.glow.contour = c;
      s.glow.anti_aliased = aa;
      s.glow.noise = noise;
      break;
    case 2:
      s.inner.contour = c;
      s.inner.noise = noise;
      break;
    case 3:
      s.inner_glow.contour = c;
      s.inner_glow.noise = noise;
      break;
    case 4:
      s.satin.contour = c;
      s.satin.anti_aliased = aa;
      break;
    default:
      s.bevel.gloss = c;
      s.bevel.contour_enabled = pick(rng, 0, 1) == 1;
      s.bevel.contour = ring_contour();
      break;
    }
    break;
  }
  case 12:
    s.glow.range = pick(rng, 1, 100);
    s.inner_glow.gradient_fill = pick(rng, 0, 1) == 1;
    s.inner_glow.gradient.from = random_rgb(rng);
    s.inner_glow.jitter = pick(rng, 0, 2) / 2.0;
    s.bevel.technique = static_cast<BevelTechnique>(pick(rng, 0, 2));
    s.stroke.fill = pick(rng, 0, 1) ? StrokeFill::Gradient : StrokeFill::Color;
    s.stroke.gradient.style = static_cast<GradientStyle>(pick(rng, 0, 4));
    s.stroke.gradient.angle = pick(rng, -180, 180);
    s.stroke.gradient.from = random_rgb(rng);
    s.gradient.style = static_cast<GradientStyle>(pick(rng, 0, 4));
    break;
  case 13: {
    const int kind = pick(rng, 0, 4);
    const bool drop = pick(rng, 0, 3) == 0;
    auto edit = [&](auto &list, auto make) {
      if (drop && !list.empty()) {
        list.erase(list.begin() + pick(rng, 0, static_cast<int>(list.size()) - 1));
      } else if (list.size() < 3) {
        list.push_back(make());
      } else {
        list[static_cast<std::size_t>(pick(rng, 0, 2))] = make();
      }
    };
    if (kind == 0) {
      edit(s.more_shadows, [&] {
        DropShadow e;
        e.enabled = true;
        e.size = pick(rng, 0, 20 * scale);
        e.distance = pick(rng, 0, 30);
        e.angle = pick(rng, -180, 180);
        e.color = random_rgb(rng);
        e.noise = pick(rng, 0, 1) * 0.3;
        return e;
      });
    } else if (kind == 1) {
      edit(s.more_inner, [&] {
        InnerShadow e;
        e.enabled = true;
        e.size = pick(rng, 0, 15 * scale);
        e.distance = pick(rng, 0, 20);
        e.color = random_rgb(rng);
        return e;
      });
    } else if (kind == 2) {
      edit(s.more_strokes, [&] {
        StrokeEffect e;
        e.enabled = true;
        e.size = pick(rng, 1, 10 * scale);
        e.position = static_cast<StrokePosition>(pick(rng, 0, 2));
        e.color = random_rgb(rng);
        return e;
      });
    } else if (kind == 3) {
      edit(s.more_overlays, [&] {
        ColorOverlay e;
        e.enabled = true;
        e.color = random_rgb(rng);
        return e;
      });
    } else {
      edit(s.more_gradients, [&] {
        GradientOverlay e;
        e.enabled = true;
        e.style = static_cast<GradientStyle>(pick(rng, 0, 4));
        e.angle = pick(rng, -180, 180);
        return e;
      });
    }
    break;
  }
  case 10:
    s.shadow.opacity = pick(rng, 0, 100) / 100.0;
    s.bevel.highlight_opacity = pick(rng, 0, 100) / 100.0;
    break;
  default: {
    bool *flags[] = {&s.shadow.enabled,     &s.stroke.enabled, &s.glow.enabled,  &s.inner.enabled,
                     &s.inner_glow.enabled, &s.satin.enabled,  &s.bevel.enabled, &s.gradient.enabled,
                     &s.overlay.enabled,    &s.pattern_overlay.enabled};
    bool &f = *flags[pick(rng, 0, 9)];
    f = !f;
    break;
  }
  }
}

LayerStyle random_style(std::mt19937 &rng, const std::shared_ptr<const Raster> &pattern, bool big) {
  LayerStyle s;
  for (int i = 0; i < 10; ++i) {
    tweak_style(s, rng, big);
  }
  s.shadow.enabled = s.stroke.enabled = s.glow.enabled = s.inner.enabled = s.inner_glow.enabled = true;
  s.satin.enabled = s.bevel.enabled = s.gradient.enabled = s.overlay.enabled = true;
  s.pattern_overlay.enabled = true;
  s.pattern_overlay.pattern = pattern;
  s.pattern_overlay.w = pattern->width();
  s.pattern_overlay.h = pattern->height();
  for (int i = 0; i < 3; ++i) {
    if (pick(rng, 0, 3) == 0) {
      tweak_style(s, rng, big);
    }
  }
  return s;
}

std::vector<std::uint8_t> mask_bytes(int w, int h, std::mt19937 &rng) {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 255);
  const int cx = pick(rng, 0, w);
  const int cy = pick(rng, 0, h);
  const double r = pick(rng, w / 4, w);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const double d = std::hypot(x - cx, y - cy) / r;
      out[static_cast<std::size_t>(y) * w + x] = static_cast<std::uint8_t>(std::clamp(255.0 * (1.5 - d), 0.0, 255.0));
    }
  }
  return out;
}

MaskPtr edit_mask(const MaskPtr &grid, std::vector<std::uint8_t> &bytes, int w, int h, std::mt19937 &rng,
                  ThreadPool &pool) {
  const int cx = pick(rng, 0, w);
  const int cy = pick(rng, 0, h);
  const int r = pick(rng, 5, 120);
  const std::uint8_t v = static_cast<std::uint8_t>(pick(rng, 0, 255));
  for (int y = std::max(0, cy - r); y < std::min(h, cy + r); ++y) {
    for (int x = std::max(0, cx - r); x < std::min(w, cx + r); ++x) {
      if (std::hypot(x - cx, y - cy) < r) {
        bytes[static_cast<std::size_t>(y) * w + x] = v;
      }
    }
  }
  MaskPtr rebuilt = mask_from_bytes(w, h, 255, IRect{0, 0, w, h}, bytes.data(), static_cast<std::size_t>(w), pool);
  auto out = std::make_shared<Mask>(*grid);
  for (int ty = std::max(0, cy - r) / kTileSize; ty <= std::min(h - 1, cy + r) / kTileSize; ++ty) {
    for (int tx = std::max(0, cx - r) / kTileSize; tx <= std::min(w - 1, cx + r) / kTileSize; ++tx) {
      out->set_tile(tx, ty, rebuilt->tile_ptr(tx, ty));
    }
  }
  return out;
}

}

TEST(styles_incremental_effects_match_a_full_render) {
  ThreadPool pool(4);
  std::mt19937 rng(20261125);
  struct Case {
    int w;
    int h;
    bool big;
    bool masked;
  };
  const Case cases[] = {{700, 520, false, false},  {1100, 900, false, true}, {1500, 1300, true, false},
                        {2048, 1536, false, true}, {900, 1300, true, true},  {1800, 1800, false, false}};
  int steps = 0;
  int partial = 0;
  int narrow = 0;
  int restyled = 0;
  int mismatches = 0;
  for (const Case &c : cases) {
    for (int trial = 0; trial < 2; ++trial) {
      auto pattern = std::make_shared<Raster>(pick(rng, 3, 40), pick(rng, 3, 40));
      {
        std::vector<std::uint8_t> px(static_cast<std::size_t>(pattern->width()) * pattern->height() * 4);
        for (std::uint8_t &b : px) {
          b = static_cast<std::uint8_t>(rng());
        }
        write_pixels(*pattern, 0, 0, px.data(), pattern->width(), pattern->height(),
                     static_cast<std::size_t>(pattern->width()) * 4, pool);
      }
      LayerStyle style = random_style(rng, pattern, c.big);
      ShapeSpec shape;
      shape.kind = pick(rng, 0, 1) ? ShapeLayerKind::RoundedRect : ShapeLayerKind::Ellipse;
      shape.x = pick(rng, -c.w / 4, c.w / 3);
      shape.y = pick(rng, -c.h / 4, c.h / 3);
      shape.w = pick(rng, c.w / 3, c.w);
      shape.h = pick(rng, c.h / 3, c.h);
      shape.radius = pick(rng, 0, 80);
      shape.fill = random_rgb(rng);
      Raster pixels = render_shape(shape, c.w, c.h, pool);
      std::vector<std::uint8_t> mbytes = mask_bytes(c.w, c.h, rng);
      std::optional<LayerMask> mask;
      if (c.masked) {
        mask = LayerMask(
            mask_from_bytes(c.w, c.h, 255, IRect{0, 0, c.w, c.h}, mbytes.data(), static_cast<std::size_t>(c.w), pool),
            255, true, 1);
      }
      std::uint64_t version = 1;
      const LayerMask *m = mask ? &*mask : nullptr;
      auto fx = render_effects(pixels, m, style, effects_source(pixels, m, version), pool);
      for (int step = 0; step < 6; ++step) {
        const int kind = pick(rng, 0, 9);
        const IRect b = pixels.bounds();
        if (kind <= 4 && !b.empty()) {
          const double r = pick(rng, 4, 150);
          const double cx = b.x + r + rng() % static_cast<unsigned>(std::max(1.0, b.w - 2 * r));
          const double cy = b.y + r + rng() % static_cast<unsigned>(std::max(1.0, b.h - 2 * r));
          paint_disc(pixels, cx, cy, r, kind % 2 == 0, random_rgb(rng));
        } else if (kind == 5) {
          paint_disc(pixels, pick(rng, -50, c.w + 50), pick(rng, -50, c.h + 50), pick(rng, 4, 150), pick(rng, 0, 1),
                     random_rgb(rng));
        } else if (kind == 6 && mask) {
          mask->grid = edit_mask(mask->grid, mbytes, c.w, c.h, rng, pool);
        } else if (kind == 6 || kind == 7) {
          paint_disc(pixels, pick(rng, 0, c.w), pick(rng, 0, c.h), pick(rng, 4, 60), true, random_rgb(rng));
        } else {
          tweak_style(style, rng, c.big);
          ++version;
          ++restyled;
          if (kind == 9 && !b.empty()) {
            paint_disc(pixels, b.x + b.w / 2.0, b.y + b.h / 2.0, pick(rng, 4, 100), true, random_rgb(rng));
          }
        }
        EffectsUpdate info;
        auto next = update_effects(fx, pixels, m, style, effects_source(pixels, m, version), pool, &info);
        auto ref = render_effects(pixels, m, style, effects_source(pixels, m, version), pool);
        const int bad = effect_mismatches(*next, *ref, pool);
        if (bad) {
          std::fprintf(stderr, "case %dx%d trial %d step %d kind %d: update kind %d window %d,%d %dx%d\n", c.w, c.h,
                       trial, step, kind, static_cast<int>(info.kind), info.window.x, info.window.y, info.window.w,
                       info.window.h);
        }
        mismatches += bad;
        partial += info.kind == EffectsUpdate::Kind::Partial ? 1 : 0;
        const long long area = static_cast<long long>(info.window.w) * info.window.h;
        narrow += info.windowed && !info.window.empty() && area * 2 < static_cast<long long>(c.w) * c.h ? 1 : 0;
        fx = next;
        ++steps;
      }
    }
  }
  CHECK_EQ(mismatches, 0);
  CHECK(partial * 2 > steps);
  CHECK(narrow > 0);
  CHECK(restyled > 0);
}

TEST(styles_incremental_effects_share_tiles_away_from_a_dab) {
  ThreadPool pool(4);
  const int size = 2048;
  ShapeSpec shape;
  shape.kind = ShapeLayerKind::RoundedRect;
  shape.x = 200;
  shape.y = 200;
  shape.w = 1600;
  shape.h = 1600;
  shape.radius = 100;
  shape.fill = {40, 90, 200};
  Raster pixels = render_shape(shape, size, size, pool);
  LayerStyle style;
  style.shadow.enabled = style.stroke.enabled = style.glow.enabled = style.inner.enabled = true;
  style.inner_glow.enabled = style.satin.enabled = style.bevel.enabled = style.gradient.enabled = true;
  style.overlay.enabled = true;
  style.shadow.size = style.glow.size = style.inner.size = style.inner_glow.size = style.bevel.size = 20;
  style.stroke.size = 6;
  auto fx = render_effects(pixels, nullptr, style, effects_source(pixels, nullptr, 1), pool);
  paint_disc(pixels, 200, 900, 50, true, {0, 0, 0});
  EffectsUpdate info;
  auto next = update_effects(fx, pixels, nullptr, style, effects_source(pixels, nullptr, 1), pool, &info);
  CHECK(info.kind == EffectsUpdate::Kind::Partial);
  CHECK_EQ(info.rebuilt, 0u);
  CHECK_EQ(info.changed_tiles, 1);
  CHECK(info.window.w < 1024 && info.window.h < 1024);
  auto ref = render_effects(pixels, nullptr, style, effects_source(pixels, nullptr, 1), pool);
  CHECK_EQ(effect_mismatches(*next, *ref, pool), 0);
  for (const EffectChannel &c : kEffectChannels) {
    if (!(next.get()->*c.has)) {
      continue;
    }
    const Raster &a = fx.get()->*c.raster;
    const Raster &b = next.get()->*c.raster;
    int fresh = 0;
    for (int ty = 0; ty < a.tiles_y(); ++ty) {
      for (int tx = 0; tx < a.tiles_x(); ++tx) {
        fresh += a.shares_tile(b, tx, ty) ? 0 : 1;
      }
    }
    CHECK(fresh <= 6);
    CHECK(a.shares_tile(b, 6, 6));
  }

  LayerStyle recolored = style;
  recolored.shadow.color = {200, 0, 0};
  recolored.shadow.opacity = 0.3;
  auto shaded = update_effects(next, pixels, nullptr, recolored, effects_source(pixels, nullptr, 2), pool, &info);
  CHECK(info.kind == EffectsUpdate::Kind::Partial);
  CHECK_EQ(info.rebuilt, 1u);
  CHECK(shaded->stroke.shares_tile(next->stroke, 0, 3));
  auto shaded_ref = render_effects(pixels, nullptr, recolored, effects_source(pixels, nullptr, 2), pool);
  CHECK_EQ(effect_mismatches(*shaded, *shaded_ref, pool), 0);

  LayerStyle faded = recolored;
  faded.glow.opacity = 0.1;
  auto same = update_effects(shaded, pixels, nullptr, faded, effects_source(pixels, nullptr, 3), pool, &info);
  CHECK(info.kind == EffectsUpdate::Kind::Reused);
  CHECK(same->glow.shares_tile(shaded->glow, 0, 3));
}

TEST(styles_paint_on_a_styled_layer_reports_only_the_window) {
  Env env;
  const Json style{{"drop_shadow", {{"enabled", true}, {"size", 12}, {"distance", 8}}},
                   {"stroke", {{"enabled", true}, {"size", 4}}},
                   {"outer_glow", {{"enabled", true}, {"size", 10}}},
                   {"inner_shadow", {{"enabled", true}, {"size", 10}}},
                   {"inner_glow", {{"enabled", true}, {"size", 10}}},
                   {"satin", {{"enabled", true}}},
                   {"bevel_emboss", {{"enabled", true}, {"size", 10}}},
                   {"gradient_overlay", {{"enabled", true}}},
                   {"color_overlay", {{"enabled", true}, {"opacity", 0.5}}}};
  auto build = [&](Doc &d, bool styled_first, std::string &id, Json &painted) {
    Call made = d.commit({{{"op", "shape.create"},
                           {"args",
                            {{"shape",
                              {{"kind", "rounded_rect"},
                               {"x", 100},
                               {"y", 100},
                               {"w", 1300},
                               {"h", 1100},
                               {"radius", 60},
                               {"fill", {40, 90, 200}}}}}}}});
    REQUIRE(made.ok());
    id = d.nodes().back()["id"];
    REQUIRE(d.commit({{{"op", "layer.rasterize"}, {"target_id", id}}}).ok());
    const Json erase{{"op", "stroke.apply"},
                     {"target_id", id},
                     {"args",
                      {{"tool", "eraser"},
                       {"color", {0, 0, 0}},
                       {"size", 120},
                       {"hardness", 1},
                       {"opacity", 1},
                       {"flow", 1},
                       {"clip", nullptr},
                       {"dabs", {100, 700, 160, 760}}}}};
    Call last;
    if (styled_first) {
      REQUIRE(d.commit(style_op(id, style)).ok());
      last = d.commit(Json::array({erase}));
    } else {
      REQUIRE(d.commit(Json::array({erase})).ok());
      last = d.commit(style_op(id, style));
    }
    REQUIRE(last.ok());
    painted = last.result();
  };
  Doc a{env, env.create(1600, 1400)["document_id"]};
  Doc b{env, env.create(1600, 1400)["document_id"]};
  std::string a_id;
  std::string b_id;
  Json a_result;
  Json b_result;
  build(a, true, a_id, a_result);
  build(b, false, b_id, b_result);
  REQUIRE(!a_id.empty() && !b_id.empty());
  int effect_rects = 0;
  for (const Json &r : a_result["affected"]["rects"]) {
    const std::string channel = r.value("channel", "");
    if (channel.empty() || channel == "mask") {
      continue;
    }
    ++effect_rects;
    CHECK(r["x"].get<int>() >= 0);
    CHECK(r["x"].get<int>() + r["w"].get<int>() <= 768);
    CHECK(r["y"].get<int>() >= 256);
    CHECK(r["y"].get<int>() + r["h"].get<int>() <= 1280);
  }
  CHECK(effect_rects >= 9);
  for (const EffectChannel &c : kEffectChannels) {
    Call ra = env.call("layer.read", {{"document_id", a.id}, {"layer_id", a_id}, {"channel", c.name}});
    Call rb = env.call("layer.read", {{"document_id", b.id}, {"layer_id", b_id}, {"channel", c.name}});
    REQUIRE(ra.ok());
    REQUIRE(rb.ok());
    const Bytes x(ra.binary.bytes(), ra.binary.bytes() + ra.binary.size);
    const Bytes y(rb.binary.bytes(), rb.binary.bytes() + rb.binary.size);
    CHECK(x == y);
  }
  CHECK(a.composite() == b.composite());
}

TEST(styles_contour_curves_and_noise) {
  CHECK(Contour{}.identity());
  const Contour cone = cone_contour();
  CHECK(!cone.identity());
  CHECK(std::abs(contour_eval(cone, 0.0)) < 1e-9);
  CHECK(std::abs(contour_eval(cone, 127.5) - 255.0) < 1e-9);
  CHECK(std::abs(contour_eval(cone, 63.75) - 127.5) < 1e-9);
  CHECK(std::abs(contour_eval(cone, 255.0)) < 1e-9);
  const Contour ring = ring_contour();
  for (const ContourPoint &p : ring.points) {
    CHECK(std::abs(contour_eval(ring, p.x) - p.y) < 1e-9);
  }
  double prev = contour_eval(ring, 80.0);
  for (int x = 81; x <= 150; ++x) {
    const double y = contour_eval(ring, x);
    CHECK(y >= prev - 1e-9);
    prev = y;
  }
  const ContourTable hard = contour_table(cone, false);
  const ContourTable soft = contour_table(cone, true);
  CHECK(!hard.identity);
  CHECK(std::abs(hard(0.5f) - 1.0f) < 0.01f);
  CHECK(soft(0.5f) < hard(0.5f));
  CHECK(std::abs(soft(0.25f) - 0.5f) < 0.01f);
  CHECK(contour_table(Contour{}, true).identity);
  double sum = 0.0;
  int lo = 0;
  for (int y = 0; y < 200; ++y) {
    for (int x = 0; x < 200; ++x) {
      const float v = style_noise(x, y, 1);
      CHECK(v >= 0.0f && v < 1.0f);
      CHECK_EQ(v, style_noise(x, y, 1));
      sum += v;
      lo += v < 0.5f ? 1 : 0;
    }
  }
  CHECK(std::abs(sum / 40000.0 - 0.5) < 0.01);
  CHECK(std::abs(lo / 40000.0 - 0.5) < 0.01);
  CHECK(style_noise(5, 7, 1) != style_noise(5, 7, 2));
}

TEST(styles_contour_and_noise_follow_the_cpu_reference) {
  ThreadPool pool(4);
  ShapeSpec shape;
  shape.kind = ShapeLayerKind::Ellipse;
  shape.x = 60;
  shape.y = 50;
  shape.w = 180;
  shape.h = 140;
  shape.fill = {40, 90, 200};
  const Raster pixels = render_shape(shape, 320, 260, pool);
  LayerStyle plain;
  plain.shadow.enabled = plain.glow.enabled = plain.inner.enabled = plain.inner_glow.enabled = true;
  plain.satin.enabled = true;
  plain.shadow.size = plain.glow.size = 24;
  plain.inner.size = plain.inner_glow.size = 18;
  plain.shadow.distance = 9;
  const auto base = render_effects(pixels, nullptr, plain, effects_source(pixels, nullptr, 1), pool);
  const Contour cone = cone_contour();
  for (const bool aa : {false, true}) {
    LayerStyle shaped = plain;
    shaped.glow.contour = shaped.inner_glow.contour = shaped.satin.contour = cone;
    shaped.glow.anti_aliased = shaped.inner_glow.anti_aliased = shaped.satin.anti_aliased = aa;
    const auto fx = render_effects(pixels, nullptr, shaped, effects_source(pixels, nullptr, 2), pool);
    const ContourTable table = contour_table(cone, aa);
    auto compare = [&](const Raster &a, const Raster &b, bool inside) {
      const IRect r{0, 0, 320, 260};
      std::vector<std::uint8_t> pa(320 * 260 * 4), pb(320 * 260 * 4), src(320 * 260 * 4);
      read_pixels(a, r, pa.data(), 320 * 4, pool);
      read_pixels(b, r, pb.data(), 320 * 4, pool);
      read_pixels(pixels, r, src.data(), 320 * 4, pool);
      int worst = 0;
      int lit = 0;
      for (std::size_t i = 0; i < pa.size(); i += 4) {
        const float alpha = src[i + 3] / 255.0f;
        if (inside && alpha < 1.0f) {
          continue;
        }
        if (!inside && alpha > 0.0f) {
          continue;
        }
        const int want = static_cast<int>(std::lround(table(pa[i + 3] / 255.0f) * 255.0f));
        worst = std::max(worst, std::abs(want - static_cast<int>(pb[i + 3])));
        lit += pb[i + 3] > 128 ? 1 : 0;
      }
      CHECK(lit > 200);
      return worst;
    };
    CHECK(compare(base->glow, fx->glow, false) <= 2);
    CHECK(compare(base->inner_glow, fx->inner_glow, true) <= 2);
  }
  LayerStyle noisy = plain;
  noisy.shadow.noise = noisy.glow.noise = 0.6;
  const auto n1 = render_effects(pixels, nullptr, noisy, effects_source(pixels, nullptr, 3), pool);
  const auto n2 = render_effects(pixels, nullptr, noisy, effects_source(pixels, nullptr, 4), pool);
  CHECK(raster_bytes(n1->shadow, pool) == raster_bytes(n2->shadow, pool));
  const Bytes a = raster_bytes(base->glow, pool);
  const Bytes b = raster_bytes(n1->glow, pool);
  double sa = 0.0, sb = 0.0;
  int bounded = 0, changed = 0, total = 0;
  for (std::size_t i = 3; i < a.size(); i += 4) {
    if (a[i] == 0 || a[i] > 160) {
      continue;
    }
    ++total;
    sa += a[i];
    sb += b[i];
    changed += a[i] != b[i] ? 1 : 0;
    bounded += b[i] >= std::floor(a[i] * 0.4) - 1 && b[i] <= std::ceil(a[i] * 1.6) + 1 ? 1 : 0;
  }
  CHECK(total > 1000);
  CHECK_EQ(bounded, total);
  CHECK(changed > total / 2);
  CHECK(std::abs(sb / sa - 1.0) < 0.03);
}

TEST(styles_five_gradient_styles) {
  GradientOverlay g;
  const IRect b{0, 0, 200, 100};
  g.angle = 0;
  g.style = GradientStyle::Linear;
  CHECK(std::abs(gradient_position(g, b, 0, 50) - 0.0) < 1e-9);
  CHECK(std::abs(gradient_position(g, b, 200, 50) - 1.0) < 1e-9);
  g.style = GradientStyle::Radial;
  CHECK(std::abs(gradient_position(g, b, 100, 50)) < 1e-9);
  CHECK(std::abs(gradient_position(g, b, 150, 50) - 0.5) < 1e-9);
  g.style = GradientStyle::Reflected;
  CHECK(std::abs(gradient_position(g, b, 100, 20)) < 1e-9);
  CHECK(std::abs(gradient_position(g, b, 50, 50) - 0.5) < 1e-9);
  CHECK(std::abs(gradient_position(g, b, 150, 50) - 0.5) < 1e-9);
  CHECK(std::abs(gradient_position(g, b, 0, 50) - 1.0) < 1e-9);
  g.style = GradientStyle::Angle;
  CHECK(std::abs(gradient_position(g, b, 150, 50)) < 1e-9);
  CHECK(std::abs(gradient_position(g, b, 100, 0) - 0.25) < 1e-9);
  CHECK(std::abs(gradient_position(g, b, 50, 50) - 0.5) < 1e-9);
  CHECK(std::abs(gradient_position(g, b, 100, 100) - 0.75) < 1e-9);
  g.angle = 90;
  CHECK(std::abs(gradient_position(g, b, 100, 0)) < 1e-9);
  CHECK(std::abs(gradient_position(g, b, 50, 50) - 0.25) < 1e-9);
  g.angle = 0;
  g.style = GradientStyle::Diamond;
  CHECK(std::abs(gradient_position(g, b, 100, 50)) < 1e-9);
  CHECK(std::abs(gradient_position(g, b, 150, 50) - 0.5) < 1e-9);
  CHECK(std::abs(gradient_position(g, b, 125, 75) - 0.5) < 1e-9);
  CHECK(std::abs(gradient_position(g, b, 150, 100) - 1.0) < 1e-9);
  g.angle = 45;
  CHECK(std::abs(gradient_position(g, b, 100 + 50 / std::sqrt(2.0), 50 - 50 / std::sqrt(2.0)) - 0.5) < 1e-9);
  CHECK(std::abs(gradient_position(g, b, 150, 50) - 1.0 / std::sqrt(2.0)) < 1e-9);
  g.reverse = true;
  CHECK(std::abs(gradient_position(g, b, 100, 50) - 1.0) < 1e-9);
}

TEST(styles_stroke_gradient_and_gradient_styles_through_ops) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string sq = square_doc(d);
  auto channel = [&](const char *name, int x, int y) {
    Call c = env.call("layer.read", {{"document_id", d.id},
                                     {"layer_id", sq},
                                     {"channel", name},
                                     {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    const std::uint8_t *p = c.binary.bytes();
    return std::array<int, 4>{p[0], p[1], p[2], p[3]};
  };
  REQUIRE(d.commit(style_op(sq, {{"stroke",
                                  {{"size", 4},
                                   {"fill_type", "gradient"},
                                   {"gradient", {{"from", {255, 0, 0}}, {"to", {0, 0, 255}}, {"angle", 0}}}}}}))
              .ok());
  const auto left = channel("stroke", 17, 30);
  const auto right = channel("stroke", 42, 30);
  CHECK_EQ(left[3], 255);
  CHECK(left[0] > 200 && left[2] < 60);
  CHECK(right[2] > 200 && right[0] < 60);
  Json st = d.nodes()[1]["style"];
  CHECK_EQ(st["stroke"]["fill_type"].get<std::string>(), std::string("gradient"));
  REQUIRE(d.commit(style_op(sq, {{"stroke",
                                  {{"size", 4},
                                   {"fill_type", "gradient"},
                                   {"gradient", {{"from", {255, 0, 0}}, {"to", {0, 0, 255}}, {"style", "reflected"}}}}}}))
              .ok());
  CHECK(channel("stroke", 30, 17)[2] > 200);
  CHECK(channel("stroke", 30, 42)[2] > 200);
  CHECK_EQ(d.commit(style_op(sq, {{"stroke", {{"fill_type", "pattern"}}}})).code(), std::string("INVALID_ARGUMENT"));
  for (const char *name : {"angle", "reflected", "diamond"}) {
    REQUIRE(d.commit(style_op(sq, {{"gradient_overlay", {{"style", name}}}})).ok());
    CHECK_EQ(d.nodes()[1]["style"]["gradient_overlay"]["style"].get<std::string>(), std::string(name));
  }
  REQUIRE(d.commit(style_op(sq, {{"gradient_overlay", {{"style", "diamond"}, {"from", {0, 0, 0}}, {"to", {255, 255, 255}}}}}))
              .ok());
  CHECK(d.at(30, 30)[0] < 40);
  CHECK(d.at(21, 21)[0] > 200);
  CHECK_EQ(d.commit(style_op(sq, {{"outer_glow", {{"contour", {{"points", {{0, 0}, {0, 255}}}}}}}})).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit(style_op(sq, {{"outer_glow", {{"noise", 1.5}}}})).code(), std::string("INVALID_ARGUMENT"));
}

TEST(styles_contours_noise_and_gradients_round_trip_through_psd) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string sq = square_doc(d);
  const Json cone = contour_wire(cone_contour());
  const Json ring = contour_wire(ring_contour());
  const Json style = {
      {"drop_shadow", {{"size", 6}, {"contour", cone}, {"anti_aliased", true}, {"noise", 0.25}}},
      {"inner_shadow", {{"size", 5}, {"contour", ring}, {"noise", 0.5}}},
      {"outer_glow",
       {{"size", 7},
        {"contour", ring},
        {"anti_aliased", true},
        {"noise", 0.1},
        {"range", 30},
        {"jitter", 0.25},
        {"fill_type", "gradient"},
        {"gradient", {{"from", {255, 0, 0}}, {"to", {0, 0, 255}}, {"to_opacity", 0.5}}}}},
      {"inner_glow", {{"size", 4}, {"contour", cone}, {"noise", 0.75}, {"range", 80}}},
      {"satin", {{"contour", ring}, {"anti_aliased", false}}},
      {"bevel_emboss",
       {{"gloss_contour", ring},
        {"technique", "chisel_soft"},
        {"gloss_anti_aliased", true},
        {"contour_enabled", true},
        {"contour", cone},
        {"contour_anti_aliased", true}}},
      {"stroke",
       {{"size", 3},
        {"fill_type", "gradient"},
        {"gradient", {{"from", {255, 0, 0}}, {"to", {0, 255, 0}}, {"style", "diamond"}, {"angle", 30}, {"scale", 80}}}}},
      {"gradient_overlay", {{"style", "angle"}, {"angle", 45}, {"opacity", 0.5}}}};
  REQUIRE(d.commit(style_op(sq, style)).ok());
  const Json before = d.nodes()[1]["style"];
  const Bytes composite = d.composite();
  Call exported = env.call("document.export", {{"document_id", d.id}, {"format", "psd"}});
  REQUIRE(exported.ok());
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
  const Json after = opened.result()["nodes"][1]["style"];
  for (const char *effect : {"drop_shadow", "inner_shadow", "outer_glow", "inner_glow", "satin", "bevel_emboss", "stroke",
                             "gradient_overlay"}) {
    for (auto it = before[effect].begin(); it != before[effect].end(); ++it) {
      if (it.key() == "use_global_light") {
        continue;
      }
      if (after[effect][it.key()] != it.value()) {
        std::fprintf(stderr, "%s.%s: %s -> %s\n", effect, it.key().c_str(), it.value().dump().c_str(),
                     after[effect][it.key()].dump().c_str());
      }
      CHECK(after[effect][it.key()] == it.value());
    }
  }
  Doc reopened{env, opened.result()["document_id"]};
  reopened.rev = opened.result()["revision"];
  CHECK(max_diff(composite, reopened.composite()) <= 1);
}

TEST(styles_multiple_instances_render_like_single_effects) {
  Env env;
  Json snap = env.create(96, 80);
  Doc d{env, snap["document_id"]};
  const std::string sq = square_doc(d);
  REQUIRE(d.commit({{{"op", "layer.duplicate"}, {"target_id", sq}}}).ok());
  const std::string copy = d.nodes()[2]["id"];
  const Json second{{"size", 4}, {"distance", 9}, {"angle", 90}, {"color", {255, 0, 0}}, {"opacity", 1.0}, {"mode", "normal"}};
  const Json third{{"size", 0}, {"distance", 14}, {"angle", 0}, {"color", {0, 255, 0}}, {"noise", 0.4}};
  const Json stroke2{{"size", 6}, {"color", {0, 0, 255}}, {"fill_type", "gradient"}, {"gradient", {{"style", "diamond"}}}};
  REQUIRE(d.commit(style_op(sq, {{"drop_shadow", {{"size", 3}}},
                                 {"drop_shadow_more", {second, third}},
                                 {"stroke", {{"size", 2}}},
                                 {"stroke_more", {stroke2}},
                                 {"color_overlay_more", {{{"color", {10, 200, 30}}, {"opacity", 0.5}}}},
                                 {"gradient_overlay_more", {{{"style", "angle"}, {"opacity", 0.7}}}}}))
              .ok());
  auto read = [&](const std::string &layer, const std::string &channel) {
    Call c = env.call("layer.read", {{"document_id", d.id}, {"layer_id", layer}, {"channel", channel}});
    CHECK(c.ok());
    return Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  };
  const Bytes s1 = read(sq, "shadow~1");
  const Bytes s2 = read(sq, "shadow~2");
  const Bytes k1 = read(sq, "stroke~3");
  const Bytes c1 = read(sq, "color_overlay~4");
  const Bytes g1 = read(sq, "gradient_overlay~5");
  CHECK(read(sq, "shadow~3") == Bytes(s1.size(), 0));
  CHECK_EQ(env.call("layer.read", {{"document_id", d.id}, {"layer_id", sq}, {"channel", "shadow~x"}}).code(),
           std::string("INVALID_ARGUMENT"));
  REQUIRE(d.commit(style_op(copy, {{"drop_shadow", second}})).ok());
  CHECK(read(copy, "shadow") == s1);
  REQUIRE(d.commit(style_op(copy, {{"drop_shadow", third}})).ok());
  CHECK(read(copy, "shadow") == s2);
  REQUIRE(d.commit(style_op(copy, {{"stroke", stroke2}})).ok());
  CHECK(read(copy, "stroke") == k1);
  REQUIRE(d.commit(style_op(copy, {{"color_overlay", {{"color", {10, 200, 30}}, {"opacity", 0.5}}}})).ok());
  CHECK(read(copy, "color_overlay") == c1);
  REQUIRE(d.commit(style_op(copy, {{"gradient_overlay", {{"style", "angle"}, {"opacity", 0.7}}}})).ok());
  CHECK(read(copy, "gradient_overlay") == g1);
  REQUIRE(d.commit({{{"op", "layer.delete"}, {"target_id", copy}}}).ok());
  Json st = d.nodes()[1]["style"];
  CHECK_EQ(st["drop_shadow_more"].size(), 2u);
  CHECK_EQ(st["drop_shadow_more"][0]["color"], Json::array({255, 0, 0}));
  CHECK_EQ(st["stroke_more"][0]["fill_type"].get<std::string>(), std::string("gradient"));
  const auto red = d.at(30, 48);
  CHECK(red[0] > 200 && red[1] < 200 && red[2] < 200);
  CHECK(d.at(30, 44)[0] == d.at(30, 44)[1]);
  CHECK(d.at(12, 30)[1] > 100 && d.at(12, 30)[0] < 120);

  const Bytes before = d.composite();
  Call exported = env.call("document.export", {{"document_id", d.id}, {"format", "psd"}});
  REQUIRE(exported.ok());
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
  const Json after = opened.result()["nodes"][1]["style"];
  for (const char *key : {"drop_shadow_more", "stroke_more", "color_overlay_more", "gradient_overlay_more"}) {
    if (after[key] != st[key]) {
      std::fprintf(stderr, "%s: %s -> %s\n", key, st[key].dump().c_str(), after[key].dump().c_str());
    }
    CHECK(after[key] == st[key]);
  }
  CHECK(after["drop_shadow"] == st["drop_shadow"]);
  Doc reopened{env, opened.result()["document_id"]};
  CHECK(max_diff(before, reopened.composite()) <= 1);

  REQUIRE(d.commit({{{"op", "layer.merge_down"}, {"target_id", sq}, {"args", Json::object()}}}).ok());
  CHECK(max_diff(before, d.composite()) <= 1);
  Json many = Json::array();
  for (int i = 0; i < 10; ++i) {
    many.push_back(second);
  }
  CHECK_EQ(d.commit(style_op(d.nodes()[0]["id"], {{"drop_shadow_more", many}})).code(), std::string("INVALID_ARGUMENT"));
}

TEST(styles_instances_draw_in_order) {
  ThreadPool pool(2);
  ShapeSpec shape;
  shape.kind = ShapeLayerKind::Ellipse;
  shape.x = 20;
  shape.y = 20;
  shape.w = 60;
  shape.h = 40;
  shape.fill = {40, 90, 200};
  const Raster pixels = render_shape(shape, 128, 96, pool);
  LayerStyle s;
  s.shadow.enabled = true;
  s.shadow.opacity = 0.1;
  DropShadow e;
  e.enabled = true;
  e.opacity = 0.2;
  s.more_shadows = {e, e};
  s.more_shadows[1].opacity = 0.3;
  s.overlay.enabled = true;
  s.overlay.opacity = 0.4;
  s.gradient.enabled = true;
  s.gradient.opacity = 0.5;
  ColorOverlay o;
  o.enabled = true;
  o.opacity = 0.6;
  s.more_overlays = {o};
  GradientOverlay g;
  g.enabled = true;
  g.opacity = 0.7;
  s.more_gradients = {g};
  const auto fx = render_effects(pixels, nullptr, s, effects_source(pixels, nullptr, 1), pool);
  REQUIRE(fx->more.size() == 4u);
  std::vector<double> below;
  for (const EffectDraw &dr : effect_draws(*fx, s, EffectStage::Below)) {
    below.push_back(dr.opacity);
  }
  CHECK(below == (std::vector<double>{0.1, 0.2, 0.3}));
  std::vector<double> over;
  for (const EffectDraw &dr : effect_draws(*fx, s, EffectStage::Overlay)) {
    over.push_back(dr.opacity);
  }
  CHECK(over == (std::vector<double>{0.5, 0.4, 0.6, 0.7}));
}

TEST(styles_merge_down_onto_a_styled_layer_rasterizes_its_style) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string sq = square_doc(d);
  REQUIRE(d.commit(style_op(sq, {{"drop_shadow", {{"angle", 135}, {"distance", 6}, {"size", 6}}},
                                 {"stroke", {{"size", 3}, {"color", {250, 200, 0}}}},
                                 {"color_overlay", {{"color", {20, 160, 60}}, {"opacity", 0.5}}}}))
              .ok());
  REQUIRE(d.commit({{{"op", "layer.fill.set"}, {"target_id", sq}, {"args", {{"fill", 0.7}}}}}).ok());
  REQUIRE(d.commit({{{"op", "layer.create"}, {"args", {{"name", "Top"}}}}}).ok());
  const std::string top = d.nodes().back()["id"];
  REQUIRE(d.commit({{{"op", "fill.apply"},
                     {"target_id", top},
                     {"args", {{"color", {200, 0, 0, 200}}, {"rect", {{"x", 30}, {"y", 30}, {"w", 20}, {"h", 20}}}}}}})
              .ok());
  const Bytes before = d.composite();
  Call merged = d.commit({{{"op", "layer.merge_down"}, {"target_id", top}}});
  REQUIRE(merged.ok());
  Json nodes = d.nodes();
  REQUIRE(nodes.size() == std::size_t{2});
  CHECK(nodes[1]["id"] == sq);
  CHECK(nodes[1].find("style") == nodes[1].end() || nodes[1]["style"].is_null());
  CHECK(nodes[1].find("fill") == nodes[1].end() || nodes[1]["fill"].get<double>() == 1.0);
  CHECK(max_diff(d.composite(), before) <= 1);
  bool covers = false;
  for (const Json &r : merged.result()["affected"]["rects"]) {
    if (r["layer_id"] == sq && r["x"].get<int>() <= 17 && r["y"].get<int>() <= 17) {
      covers = true;
    }
  }
  CHECK(covers);
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  CHECK(d.nodes()[1]["style"]["stroke"]["size"].get<int>() == 3);
  CHECK(d.composite() == before);
  REQUIRE(d.commit({{{"op", "mask.add"}, {"target_id", sq}, {"args", {{"from", "reveal_all"}}}}}).ok());
  CHECK_EQ(d.commit({{{"op", "layer.merge_down"}, {"target_id", top}}}).code(), std::string("UNSUPPORTED"));
}

TEST(styles_glow_range_jitter_and_gradient_follow_the_cpu_reference) {
  ThreadPool pool(4);
  ShapeSpec shape;
  shape.kind = ShapeLayerKind::Ellipse;
  shape.x = 60;
  shape.y = 50;
  shape.w = 180;
  shape.h = 140;
  shape.fill = {40, 90, 200};
  const Raster pixels = render_shape(shape, 320, 260, pool);
  const IRect all{0, 0, 320, 260};
  auto bytes = [&](const Raster &r) {
    std::vector<std::uint8_t> out(320 * 260 * 4);
    read_pixels(r, all, out.data(), 320 * 4, pool);
    return out;
  };
  const std::vector<std::uint8_t> src = bytes(pixels);
  LayerStyle plain;
  plain.glow.enabled = plain.inner_glow.enabled = true;
  plain.glow.size = 24;
  plain.inner_glow.size = 18;
  const auto base = render_effects(pixels, nullptr, plain, effects_source(pixels, nullptr, 1), pool);
  const std::vector<std::uint8_t> glow0 = bytes(base->glow);
  const std::vector<std::uint8_t> inner0 = bytes(base->inner_glow);
  unsigned source = 2;
  auto render = [&](const LayerStyle &s) {
    return render_effects(pixels, nullptr, s, effects_source(pixels, nullptr, source++), pool);
  };

  CHECK_EQ(glow_range(0.3f, 50), 0.3f);
  CHECK_EQ(glow_range(0.3f, 25), 0.6f);
  CHECK_EQ(glow_range(0.8f, 25), 1.0f);
  for (const int range : {10, 25, 100}) {
    LayerStyle s = plain;
    s.glow.range = s.inner_glow.range = range;
    const auto fx = render(s);
    const std::vector<std::uint8_t> g = bytes(fx->glow);
    int worst = 0, lit = 0;
    for (std::size_t i = 3; i < g.size(); i += 4) {
      if (src[i] > 0 || glow0[i] == 0) {
        continue;
      }
      const int want = static_cast<int>(std::lround(255.0f * glow_range(glow0[i] / 255.0f, range)));
      worst = std::max(worst, std::abs(want - static_cast<int>(g[i])));
      ++lit;
    }
    CHECK(lit > 1000);
    CHECK(worst <= 2 + 50 / range);
  }

  LayerStyle same = plain;
  same.glow.gradient_fill = same.inner_glow.gradient_fill = true;
  same.glow.gradient.from = same.glow.gradient.to = same.glow.color;
  same.glow.gradient.to_alpha = 0.0;
  same.inner_glow.gradient = same.glow.gradient;
  const auto fs = render(same);
  CHECK(max_diff(raster_bytes(base->glow, pool), raster_bytes(fs->glow, pool)) <= 1);
  CHECK(max_diff(raster_bytes(base->inner_glow, pool), raster_bytes(fs->inner_glow, pool)) <= 1);

  LayerStyle redblue = plain;
  redblue.glow.gradient_fill = redblue.inner_glow.gradient_fill = true;
  redblue.glow.gradient.from = {255, 0, 0};
  redblue.glow.gradient.to = {0, 0, 255};
  redblue.glow.gradient.from_alpha = redblue.glow.gradient.to_alpha = 1.0;
  redblue.inner_glow.gradient = redblue.glow.gradient;
  const auto rb = render(redblue);
  const std::vector<std::uint8_t> g = bytes(rb->glow);
  const std::vector<std::uint8_t> ig = bytes(rb->inner_glow);
  int worst = 0, counted = 0;
  for (std::size_t i = 0; i < g.size(); i += 4) {
    if (src[i + 3] > 0 || glow0[i + 3] < 2) {
      continue;
    }
    ++counted;
    worst = std::max(worst, std::abs(static_cast<int>(g[i]) - static_cast<int>(glow0[i + 3])));
    worst = std::max(worst, std::abs(static_cast<int>(g[i + 2]) - (255 - static_cast<int>(glow0[i + 3]))));
    CHECK_EQ(static_cast<int>(g[i + 3]), 255);
  }
  CHECK(counted > 1000);
  CHECK(worst <= 2);
  int inner_worst = 0;
  for (std::size_t i = 0; i < ig.size(); i += 4) {
    if (src[i + 3] < 255 || inner0[i + 3] < 2) {
      continue;
    }
    inner_worst = std::max(inner_worst, std::abs(static_cast<int>(ig[i]) - static_cast<int>(inner0[i + 3])));
  }
  CHECK(inner_worst <= 2);

  LayerStyle jittered = redblue;
  jittered.glow.jitter = 0.5;
  const auto j1 = render(jittered);
  const auto j2 = render(jittered);
  CHECK(raster_bytes(j1->glow, pool) == raster_bytes(j2->glow, pool));
  const std::vector<std::uint8_t> jg = bytes(j1->glow);
  int changed = 0, total = 0, bounded = 0;
  double sum0 = 0.0, sum1 = 0.0;
  for (std::size_t i = 0; i < jg.size(); i += 4) {
    if (src[i + 3] > 0 || glow0[i + 3] < 70 || glow0[i + 3] > 185) {
      continue;
    }
    ++total;
    changed += jg[i] != g[i] ? 1 : 0;
    bounded += std::abs(static_cast<int>(jg[i]) - static_cast<int>(g[i])) <= 65 ? 1 : 0;
    sum0 += g[i];
    sum1 += jg[i];
  }
  CHECK(total > 1000);
  CHECK(changed > total / 2);
  CHECK_EQ(bounded, total);
  CHECK(std::abs(sum1 / sum0 - 1.0) < 0.03);
  LayerStyle solid_jitter = plain;
  solid_jitter.glow.jitter = 0.5;
  CHECK(raster_bytes(render(solid_jitter)->glow, pool) == raster_bytes(base->glow, pool));
}

TEST(styles_bevel_techniques) {
  BevelEmboss b;
  b.size = 20;
  CHECK(std::fabs(bevel_sigma(b) - 5.0) < 1e-9);
  CHECK_EQ(bevel_direction_sigma(b), 0.0);
  b.technique = BevelTechnique::ChiselHard;
  CHECK_EQ(bevel_sigma(b), 0.0);
  CHECK_EQ(bevel_direction_sigma(b), 2.5);
  b.technique = BevelTechnique::ChiselSoft;
  CHECK(std::fabs(bevel_sigma(b) - 2.5) < 1e-9);
  CHECK_EQ(bevel_direction_sigma(b), 2.5);
  b.soften = 3;
  b.technique = BevelTechnique::ChiselHard;
  CHECK_EQ(bevel_sigma(b), 3.0);

  ThreadPool pool(4);
  Raster pixels(200, 200);
  {
    std::vector<std::uint8_t> px(200 * 200 * 4, 0);
    for (int y = 40; y < 160; ++y) {
      for (int x = 40; x < 160; ++x) {
        std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * 200 + static_cast<std::size_t>(x)) * 4;
        p[0] = 120;
        p[1] = 120;
        p[2] = 120;
        p[3] = 255;
      }
    }
    write_pixels(pixels, 0, 0, px.data(), 200, 200, 200 * 4, pool);
  }
  auto column = [&](BevelTechnique t) {
    LayerStyle s;
    s.bevel.enabled = true;
    s.bevel.size = 20;
    s.bevel.technique = t;
    const auto fx = render_effects(pixels, nullptr, s, effects_source(pixels, nullptr, 7 + static_cast<unsigned>(t)), pool);
    std::vector<std::uint8_t> px(20 * 4);
    read_pixels(fx->bevel_highlight, IRect{100, 40, 1, 20}, px.data(), 4, pool);
    std::vector<int> a;
    for (int i = 0; i < 20; ++i) {
      a.push_back(px[static_cast<std::size_t>(i) * 4 + 3]);
    }
    return a;
  };
  const std::vector<int> hard = column(BevelTechnique::ChiselHard);
  const std::vector<int> smooth = column(BevelTechnique::Smooth);
  const std::vector<int> soft = column(BevelTechnique::ChiselSoft);
  auto spread = [](const std::vector<int> &a, int from, int to) {
    const auto [lo, hi] = std::minmax_element(a.begin() + from, a.begin() + to);
    return *hi - *lo;
  };
  CHECK(spread(hard, 2, 18) <= 2);
  CHECK(std::abs(hard[10] - 196) <= 2);
  CHECK(spread(smooth, 2, 18) > 12);
  CHECK(spread(soft, 2, 18) > spread(hard, 2, 18) + 5);
  CHECK(spread(soft, 2, 18) < spread(smooth, 2, 18));
  ShapeSpec oval;
  oval.kind = ShapeLayerKind::Ellipse;
  oval.x = 40;
  oval.y = 20;
  oval.w = 150;
  oval.h = 260;
  oval.fill = {150, 110, 140};
  const Raster ellipse = render_shape(oval, 230, 300, pool);
  auto ripple = [&](BevelTechnique t) {
    LayerStyle s;
    s.bevel.enabled = true;
    s.bevel.size = 24;
    s.bevel.technique = t;
    const auto fx = render_effects(ellipse, nullptr, s, effects_source(ellipse, nullptr, 20 + static_cast<unsigned>(t)), pool);
    std::vector<std::uint8_t> hi(230 * 300 * 4), lo(230 * 300 * 4);
    read_pixels(fx->bevel_highlight, IRect{0, 0, 230, 300}, hi.data(), 230 * 4, pool);
    read_pixels(fx->bevel_shadow, IRect{0, 0, 230, 300}, lo.data(), 230 * 4, pool);
    double sum = 0.0;
    int n = 0;
    for (int y = 30; y < 290; ++y) {
      for (int x = 1; x < 229; ++x) {
        auto v = [&](int xx) {
          const std::size_t i = (static_cast<std::size_t>(y) * 230 + static_cast<std::size_t>(xx)) * 4 + 3;
          return static_cast<int>(hi[i]) - static_cast<int>(lo[i]);
        };
        const int second = v(x - 1) - 2 * v(x) + v(x + 1);
        if (hi[(static_cast<std::size_t>(y) * 230 + static_cast<std::size_t>(x)) * 4 + 3] > 0 ||
            lo[(static_cast<std::size_t>(y) * 230 + static_cast<std::size_t>(x)) * 4 + 3] > 0) {
          sum += std::abs(second);
          ++n;
        }
      }
    }
    return sum / n;
  };
  const double smooth_ripple = ripple(BevelTechnique::Smooth);
  const double hard_ripple = ripple(BevelTechnique::ChiselHard);
  const double soft_ripple = ripple(BevelTechnique::ChiselSoft);
  CHECK(hard_ripple < 4.0 * smooth_ripple);
  CHECK(soft_ripple < 4.0 * smooth_ripple);
}

TEST(styles_bevel_texture) {
  ThreadPool pool(4);
  auto square = [&](int x0) {
    Raster r(120, 120);
    std::vector<std::uint8_t> px(80 * 80 * 4, 0);
    for (std::size_t i = 0; i < px.size(); i += 4) {
      px[i] = px[i + 1] = px[i + 2] = 120;
      px[i + 3] = 255;
    }
    write_pixels(r, x0, 20, px.data(), 80, 80, 80 * 4, pool);
    return r;
  };
  auto checker = std::make_shared<Raster>(4, 4);
  {
    std::vector<std::uint8_t> px(4 * 4 * 4, 255);
    for (int y = 0; y < 4; ++y) {
      for (int x = 0; x < 4; ++x) {
        const std::uint8_t v = ((x / 2) + (y / 2)) % 2 ? 255 : 0;
        std::uint8_t *p = px.data() + static_cast<std::size_t>(y * 4 + x) * 4;
        p[0] = p[1] = p[2] = v;
      }
    }
    write_pixels(*checker, 0, 0, px.data(), 4, 4, 16, pool);
  }
  unsigned source = 100;
  auto render = [&](const Raster &pixels, bool on, int scale, bool invert, bool link) {
    LayerStyle s;
    s.bevel.enabled = true;
    s.bevel.size = 6;
    s.bevel.texture_enabled = on;
    s.bevel.texture.pattern_id = "checker";
    s.bevel.texture.w = s.bevel.texture.h = 4;
    s.bevel.texture.pattern = checker;
    s.bevel.texture.scale = scale;
    s.bevel.texture_depth = 300;
    s.bevel.texture_invert = invert;
    s.bevel.texture_link = link;
    const auto fx = render_effects(pixels, nullptr, s, effects_source(pixels, nullptr, source++), pool);
    return std::make_pair(raster_bytes(fx->bevel_highlight, pool), raster_bytes(fx->bevel_shadow, pool));
  };
  auto a = [](const Bytes &b, int x, int y) { return static_cast<int>(b[(static_cast<std::size_t>(y) * 120 + x) * 4 + 3]); };
  const Raster base = square(20);
  const auto [hi0, lo0] = render(base, false, 100, false, true);
  const auto [hi, lo] = render(base, true, 100, false, true);
  int max_hi0 = 0, max_hi = 0, max_lo = 0, periodic = 0, compared = 0, best_x = 0, best_y = 0;
  for (int y = 40; y < 80; ++y) {
    for (int x = 40; x < 80; ++x) {
      max_hi0 = std::max({max_hi0, a(hi0, x, y), a(lo0, x, y)});
      if (a(hi, x, y) > max_hi) {
        max_hi = a(hi, x, y);
        best_x = x;
        best_y = y;
      }
      max_lo = std::max(max_lo, a(lo, x, y));
      ++compared;
      periodic += a(hi, x, y) == a(hi, x + 4, y) && a(lo, x, y) == a(lo, x, y + 4) ? 1 : 0;
    }
  }
  CHECK(max_hi0 <= 8);
  CHECK(max_hi > 40);
  CHECK(max_lo > 40);
  CHECK_EQ(periodic, compared);
  const auto [hi2, lo2] = render(base, true, 200, false, true);
  int period8 = 0, period4 = 0;
  for (int y = 40; y < 80; ++y) {
    for (int x = 40; x < 72; ++x) {
      period8 += a(hi2, x, y) == a(hi2, x + 8, y) ? 1 : 0;
      period4 += a(hi2, x, y) == a(hi2, x + 4, y) ? 1 : 0;
    }
  }
  CHECK_EQ(period8, 40 * 32);
  CHECK(period4 < 40 * 32 / 2);
  const auto [hiv, lov] = render(base, true, 100, true, true);
  CHECK(a(lov, best_x, best_y) > 40);
  CHECK(a(hiv, best_x, best_y) < max_hi / 4);
  const Raster moved = square(21);
  const Bytes hil = render(moved, true, 100, false, true).first;
  const Bytes hif = render(moved, true, 100, false, false).first;
  const Bytes hib = render(base, true, 100, false, false).first;
  int follows = 0, fixed = 0, n = 0;
  for (int y = 40; y < 80; ++y) {
    for (int x = 40; x < 80; ++x) {
      ++n;
      follows += a(hil, x + 1, y) == a(hi, x, y) ? 1 : 0;
      fixed += a(hif, x, y) == a(hib, x, y) ? 1 : 0;
    }
  }
  CHECK_EQ(follows, n);
  CHECK_EQ(fixed, n);

  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string sq = square_doc(d);
  std::vector<std::uint8_t> bin(4 * 4 * 4);
  read_pixels(*checker, IRect{0, 0, 4, 4}, bin.data(), 16, pool);
  const Json tex{{"pattern_id", "checker"}, {"w", 4}, {"h", 4}, {"depth", 300}};
  CHECK_EQ(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 4}, {"texture", tex}}}})).code(),
           std::string("INVALID_ARGUMENT"));
  Json with_pixels = tex;
  with_pixels["binary_index"] = 0;
  Call made = env.commit(d.id, d.rev, style_op(sq, {{"bevel_emboss", {{"size", 4}, {"texture", with_pixels}}}}),
                         Json::object(), bin);
  REQUIRE(made.ok());
  d.rev = made.result()["revision"];
  const Json st = d.nodes()[1]["style"]["bevel_emboss"]["texture"];
  CHECK(st["enabled"].get<bool>());
  CHECK_EQ(st["depth"].get<int>(), 300);
  CHECK(st["link"].get<bool>());
  const Bytes textured = d.composite();
  REQUIRE(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 4}, {"texture", tex}}}})).ok());
  CHECK(max_diff(textured, d.composite()) == 0);
  REQUIRE(d.commit(style_op(sq, {{"bevel_emboss", {{"size", 4}}}})).ok());
  CHECK(max_diff(textured, d.composite()) > 10);
}
