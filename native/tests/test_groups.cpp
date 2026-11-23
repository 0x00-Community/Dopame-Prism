#include "harness.hpp"
#include "service_env.hpp"

#include "editor/blend.hpp"

#include <cmath>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

struct Px {
  float r = 0, g = 0, b = 0, a = 0;
};

Px over(Px dst, const Px &src, float opacity, BlendMode mode) {
  float rgb[3] = {dst.r, dst.g, dst.b};
  const float s[3] = {src.r, src.g, src.b};
  if (src.a * opacity > 0.0f) {
    composite_pixel(mode, rgb, dst.a, s, src.a * opacity);
  }
  return {rgb[0], rgb[1], rgb[2], dst.a};
}

Px mix(const Px &b, const Px &g, float o) {
  const float a = b.a + (g.a - b.a) * o;
  if (a <= 0.0f) {
    return {};
  }
  return {(b.r * b.a * (1 - o) + g.r * g.a * o) / a, (b.g * b.a * (1 - o) + g.g * g.a * o) / a,
          (b.b * b.a * (1 - o) + g.b * g.a * o) / a, a};
}

Px rgba(int r, int g, int b, int a) { return {r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f}; }

std::uint8_t q(float v) { return quantize8(v); }

struct Doc {
  Env &env;
  std::string id;
  std::uint64_t rev = 0;

  Call commit(Json ops) {
    Call c = env.commit(id, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  }

  Json nodes() { return env.call("document.snapshot", {{"document_id", id}}).result()["nodes"]; }

  std::string top() { return nodes().back()["id"]; }

  std::string add(const std::string &name, Json fill) {
    const bool created = commit({{{"op", "layer.create"}, {"args", {{"name", name}, {"index", nodes().size()}}}}}).ok();
    CHECK(created);
    if (!created) {
      return "";
    }
    std::string lid = top();
    CHECK(commit({{{"op", "fill.apply"}, {"target_id", lid}, {"args", {{"color", fill}}}}}).ok());
    return lid;
  }

  std::vector<std::uint8_t> pixel() {
    Call c = env.call("composite.read", {{"document_id", id}, {"rect", {{"x", 3}, {"y", 3}, {"w", 1}, {"h", 1}}}});
    return std::vector<std::uint8_t>(c.binary.bytes(), c.binary.bytes() + 4);
  }
};

bool close_to(const std::vector<std::uint8_t> &got, const Px &want) {
  const std::uint8_t w[4] = {q(want.r), q(want.g), q(want.b), q(want.a)};
  for (int i = 0; i < 4; ++i) {
    if (std::abs(int(got[i]) - int(w[i])) > 1) {
      std::fprintf(stderr, "got %d %d %d %d want %d %d %d %d\n", got[0], got[1], got[2], got[3], w[0], w[1], w[2],
                   w[3]);
      return false;
    }
  }
  return true;
}

}

TEST(groups_composite_pass_through_isolated_hidden_and_nested) {
  Env env;
  Json snap = env.create(8, 8);
  Doc d{env, snap["document_id"]};
  const std::string red = d.add("Red", {220, 30, 40, 255});
  const std::string blue = d.add("Blue", {20, 60, 230, 128});
  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", blue}, {"args", {{"mode", "multiply"}}}}}).ok());
  REQUIRE(d.commit({{{"op", "layer.group"}, {"target_id", red}, {"args", {{"name", "G"}}}}}).ok());
  Json nodes = d.nodes();
  std::string g;
  for (const Json &n : nodes) {
    if (n["kind"] == "group") {
      g = n["id"];
    }
  }
  REQUIRE(!g.empty());
  REQUIRE(d.commit({{{"op", "layer.move"}, {"target_id", blue}, {"args", {{"parent", g}, {"index", 1}}}}}).ok());
  nodes = d.nodes();
  REQUIRE(nodes.size() == 4);
  CHECK_EQ(nodes[1]["id"].get<std::string>(), red);
  CHECK_EQ(nodes[2]["id"].get<std::string>(), blue);
  CHECK_EQ(nodes[3]["id"].get<std::string>(), g);
  CHECK_EQ(nodes[3]["blend_mode"].get<std::string>(), std::string("pass-through"));
  CHECK_EQ(nodes[2]["parent_id"].get<std::string>(), g);

  const Px white = rgba(255, 255, 255, 255);
  const Px r = rgba(220, 30, 40, 255);
  const Px b = rgba(20, 60, 230, 128);
  const Px through = over(over(white, r, 1, BlendMode::Normal), b, 1, BlendMode::Multiply);
  CHECK(close_to(d.pixel(), through));

  REQUIRE(d.commit({{{"op", "layer.opacity.set"}, {"target_id", g}, {"args", {{"opacity", 0.4}}}}}).ok());
  CHECK(close_to(d.pixel(), mix(white, through, 0.4f)));

  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", g}, {"args", {{"mode", "normal"}}}}}).ok());
  const Px isolated = over(over(Px{}, r, 1, BlendMode::Normal), b, 1, BlendMode::Multiply);
  CHECK(close_to(d.pixel(), over(white, isolated, 0.4f, BlendMode::Normal)));

  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", g}, {"args", {{"mode", "screen"}}}}}).ok());
  CHECK(close_to(d.pixel(), over(white, isolated, 0.4f, BlendMode::Screen)));

  REQUIRE(d.commit({{{"op", "layer.visibility.set"}, {"target_id", g}, {"args", {{"visible", false}}}}}).ok());
  CHECK(close_to(d.pixel(), white));
  REQUIRE(d.commit({{{"op", "layer.visibility.set"}, {"target_id", g}, {"args", {{"visible", true}}}},
                    {{"op", "layer.blend.set"}, {"target_id", g}, {"args", {{"mode", "pass-through"}}}},
                    {{"op", "layer.opacity.set"}, {"target_id", g}, {"args", {{"opacity", 1.0}}}}})
              .ok());
  REQUIRE(d.commit({{{"op", "layer.group"}, {"target_id", blue}, {"args", {{"name", "Inner"}}}}}).ok());
  std::string inner = d.nodes()[3]["id"];
  CHECK_EQ(d.nodes()[3]["kind"].get<std::string>(), std::string("group"));
  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", inner}, {"args", {{"mode", "normal"}}}},
                    {{"op", "layer.opacity.set"}, {"target_id", inner}, {"args", {{"opacity", 0.5}}}}})
              .ok());
  const Px nested =
      over(over(white, r, 1, BlendMode::Normal), over(Px{}, b, 1, BlendMode::Multiply), 0.5f, BlendMode::Normal);
  CHECK(close_to(d.pixel(), nested));
}

TEST(groups_ops_move_duplicate_delete_ungroup_and_refuse_pixels) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string a = d.add("A", {200, 0, 0, 255});
  const std::string b = d.add("B", {0, 200, 0, 255});
  REQUIRE(d.commit({{{"op", "layer.group"}, {"target_id", a}}}).ok());
  std::string g = d.nodes()[2]["id"];
  CHECK_EQ(d.nodes()[2]["kind"].get<std::string>(), std::string("group"));
  CHECK_EQ(d.commit({{{"op", "fill.apply"}, {"target_id", g}, {"args", {{"color", {1, 2, 3, 255}}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({{{"op", "mask.apply"}, {"target_id", g}}}).code(), std::string("NOT_FOUND"));
  REQUIRE(d.commit({{{"op", "layer.move"}, {"target_id", b}, {"args", {{"parent", g}, {"index", 0}}}}}).ok());
  Json n = d.nodes();
  CHECK_EQ(n[1]["id"].get<std::string>(), b);
  CHECK_EQ(n[2]["id"].get<std::string>(), a);
  CHECK_EQ(n[3]["id"].get<std::string>(), g);
  CHECK_EQ(d.commit({{{"op", "layer.move"}, {"target_id", g}, {"args", {{"parent", g}, {"index", 0}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  REQUIRE(d.commit({{{"op", "layer.translate"}, {"target_id", g}, {"args", {{"dx", 10}, {"dy", 5}}}}}).ok());
  n = d.nodes();
  CHECK_EQ(n[1]["bounds"]["x"].get<int>(), 10);
  CHECK_EQ(n[2]["bounds"]["y"].get<int>(), 5);
  CHECK_EQ(n[3]["bounds"], n[2]["bounds"]); // a group reports the bounds of its contents
  REQUIRE(d.commit({{{"op", "layer.duplicate"}, {"target_id", g}}}).ok());
  n = d.nodes();
  REQUIRE(n.size() == 7);
  CHECK_EQ(n[6]["kind"].get<std::string>(), std::string("group"));
  CHECK_EQ(n[4]["parent_id"].get<std::string>(), n[6]["id"].get<std::string>());
  CHECK(n[4]["id"] != n[1]["id"]);
  REQUIRE(d.commit({{{"op", "layer.delete"}, {"target_id", n[6]["id"]}}}).ok());
  CHECK_EQ(d.nodes().size(), std::size_t{4});
  REQUIRE(d.commit({{{"op", "layer.ungroup"}, {"target_id", g}}}).ok());
  n = d.nodes();
  REQUIRE(n.size() == 3);
  CHECK(n[1]["parent_id"].is_null());
  CHECK(n[2]["parent_id"].is_null());
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  CHECK_EQ(d.nodes().size(), std::size_t{4});
  CHECK_EQ(d.commit({{{"op", "layer.blend.set"}, {"target_id", a}, {"args", {{"mode", "pass-through"}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  REQUIRE(d.commit({{{"op", "layer.create"}, {"args", {{"name", "Inside"}, {"index", 2}}}}}).ok());
  n = d.nodes();
  CHECK_EQ(n[2]["name"].get<std::string>(), std::string("Inside"));
  CHECK_EQ(n[2]["parent_id"].get<std::string>(), g);
  // An empty group lands directly above its anchor, as the anchor's sibling.
  REQUIRE(d.commit({{{"op", "layer.group"}, {"target_id", b}, {"args", {{"empty", true}, {"name", "Empty"}}}}}).ok());
  n = d.nodes();
  CHECK_EQ(n[2]["name"].get<std::string>(), std::string("Empty"));
  CHECK_EQ(n[2]["parent_id"].get<std::string>(), g);
  CHECK_EQ(n[1]["parent_id"].get<std::string>(), g);
  CHECK_EQ(d.commit({{{"op", "layer.group"}, {"target_id", b}, {"args", {{"empty", 1}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(groups_round_trip_through_psd) {
  Env env;
  Json snap = env.create(96, 80);
  Doc d{env, snap["document_id"]};
  const std::string a = d.add("A", {200, 40, 10, 255});
  const std::string b = d.add("B", {20, 160, 220, 140});
  REQUIRE(d.commit({{{"op", "layer.group"}, {"target_id", a}, {"args", {{"name", "Outer"}}}}}).ok());
  std::string outer = d.nodes()[2]["id"];
  REQUIRE(d.commit({{{"op", "layer.move"}, {"target_id", b}, {"args", {{"parent", outer}, {"index", 1}}}}}).ok());
  REQUIRE(d.commit({{{"op", "layer.group"}, {"target_id", b}, {"args", {{"name", "Inner"}}}}}).ok());
  std::string inner = d.nodes()[3]["id"];
  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", inner}, {"args", {{"mode", "screen"}}}},
                    {{"op", "layer.opacity.set"}, {"target_id", outer}, {"args", {{"opacity", 0.6}}}}})
              .ok());
  Call exported = env.call("document.export", {{"document_id", d.id}, {"format", "psd"}});
  REQUIRE(exported.ok());
  CHECK(exported.result()["export_report"]["preserved"].dump().find("2 layer groups") != std::string::npos);
  std::vector<std::uint8_t> file;
  const std::size_t size = exported.result()["size"];
  for (std::size_t at = 0; at < size; at += 300000) {
    Call r = env.call("asset.read", {{"asset_id", exported.result()["asset_id"]}, {"offset", at}, {"length", 300000}});
    file.insert(file.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
  }
  Call begun = env.call("asset.begin", {{"name", "g.psd"}, {"size", file.size()}});
  std::string asset = begun.result()["asset_id"];
  env.call("asset.chunk", {{"asset_id", asset}, {"offset", 0}}, file);
  env.call("asset.commit", {{"asset_id", asset}});
  Call opened = env.call("document.open", {{"asset_id", asset}});
  REQUIRE(opened.ok());
  const Json before = d.nodes();
  const Json after = opened.result()["nodes"];
  REQUIRE(after.size() == before.size());
  for (std::size_t i = 0; i < after.size(); ++i) {
    CHECK_EQ(after[i]["kind"].get<std::string>(), before[i]["kind"].get<std::string>());
    CHECK_EQ(after[i]["name"].get<std::string>(), before[i]["name"].get<std::string>());
    CHECK_EQ(after[i]["blend_mode"].get<std::string>(), before[i]["blend_mode"].get<std::string>());
    CHECK(std::abs(after[i]["opacity"].get<double>() - before[i]["opacity"].get<double>()) < 1.0 / 255.0 + 1e-9);
    CHECK_EQ(after[i]["parent_id"].is_null(), before[i]["parent_id"].is_null());
  }
  CHECK(env.read_composite(opened.result()["document_id"]) == env.read_composite(d.id));
}

TEST(groups_group_several_selected_layers) {
  Env env;
  Json snap = env.create(32, 32);
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  };
  auto nodes = [&]() { return env.call("document.snapshot", {{"document_id", doc}}).result()["nodes"]; };
  for (const char *name : {"A", "B", "C", "D"}) {
    REQUIRE(commit({{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", name}}}}}).ok());
  }
  Json n = nodes();
  const std::string a = n[1]["id"], b = n[2]["id"], c = n[3]["id"], d = n[4]["id"];
  REQUIRE(commit({{{"op", "layer.group"}, {"target_id", d}, {"args", {{"name", "G"}, {"with", {a, b}}}}}}).ok());
  n = nodes();
  REQUIRE(n.size() == 6);
  std::vector<std::string> order;
  for (const Json &x : n) {
    order.push_back(x["name"]);
  }
  CHECK(order == (std::vector<std::string>{"Background", "C", "A", "B", "D", "G"}));
  const std::string g = n[5]["id"];
  CHECK_EQ(n[2]["parent_id"].get<std::string>(), g);
  CHECK_EQ(n[3]["parent_id"].get<std::string>(), g);
  CHECK_EQ(n[4]["parent_id"].get<std::string>(), g);
  CHECK(n[1]["parent_id"].is_null());

  // A layer inside a selected group moves with it; grouping a group with its own child fails.
  REQUIRE(commit({{{"op", "layer.group"}, {"target_id", g}, {"args", {{"name", "Outer"}, {"with", {c, a}}}}}}).ok());
  n = nodes();
  CHECK_EQ(n[n.size() - 1]["name"].get<std::string>(), std::string("Outer"));
  CHECK_EQ(n[1]["name"].get<std::string>(), std::string("C"));
  CHECK_EQ(n[2]["parent_id"].get<std::string>(), g);
  CHECK_EQ(commit({{{"op", "layer.group"}, {"target_id", a}, {"args", {{"with", {g}}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(commit({{{"op", "layer.group"}, {"target_id", a}, {"args", {{"with", {"L999"}}}}}}).code(),
           std::string("NOT_FOUND"));
}

TEST(groups_merge_layers_visible_and_flatten) {
  Env env;
  Json snap = env.create(48, 32);
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  };
  auto nodes = [&]() { return env.call("document.snapshot", {{"document_id", doc}}).result()["nodes"]; };
  auto composite = [&]() {
    Call c = env.call("composite.read", {{"document_id", doc}});
    return std::vector<std::uint8_t>(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  };
  auto diff = [](const std::vector<std::uint8_t> &a, const std::vector<std::uint8_t> &b) {
    int worst = a.size() == b.size() ? 0 : 999;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
      worst = std::max(worst, std::abs(int(a[i]) - int(b[i])));
    }
    return worst;
  };
  for (const char *name : {"A", "B", "C", "Hidden"}) {
    REQUIRE(commit({{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", name}}}}}).ok());
  }
  Json n = nodes();
  const std::string a = n[1]["id"], b = n[2]["id"], c = n[3]["id"], h = n[4]["id"];
  auto fill = [&](const std::string &id, std::array<int, 4> col, int x) {
    return Json{
        {"op", "fill.apply"},
        {"target_id", id},
        {"args", {{"color", {col[0], col[1], col[2], col[3]}}, {"rect", {{"x", x}, {"y", 4}, {"w", 20}, {"h", 20}}}}}};
  };
  REQUIRE(
      commit({fill(a, {200, 30, 30, 255}, 2),
              fill(b, {30, 200, 30, 200}, 10),
              fill(c, {30, 30, 200, 255}, 18),
              fill(h, {255, 255, 0, 255}, 0),
              // Multiply on A, over the white Background: merging it by itself keeps its look
              // (a mode is only lost against layers left out of the merge, as in Photoshop).
              {{"op", "layer.blend.set"}, {"target_id", a}, {"args", {{"mode", "multiply"}}}},
              {{"op", "layer.opacity.set"}, {"target_id", c}, {"args", {{"opacity", 0.6}}}},
              {{"op", "layer.fill.set"}, {"target_id", c}, {"args", {{"fill", 0.8}}}},
              {{"op", "layer.style.set"}, {"target_id", c}, {"args", {{"style", {{"drop_shadow", {{"size", 3}}}}}}}},
              {{"op", "layer.visibility.set"}, {"target_id", h}, {"args", {{"visible", false}}}}})
          .ok());
  const auto before = composite();
  CHECK_EQ(commit({{{"op", "layer.merge"}, {"target_id", b}, {"args", {{"with", {c}}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  // Merge Layers: B and C into C (the topmost), then A as well, the hidden layer dropped.
  REQUIRE(commit({{{"op", "layer.merge"}, {"target_id", c}, {"args", {{"with", {b}}}}}}).ok());
  CHECK(diff(before, composite()) <= 1);
  n = nodes();
  REQUIRE(n.size() == 4);
  CHECK_EQ(n[2]["name"].get<std::string>(), std::string("C"));
  CHECK_EQ(n[2]["opacity"].get<double>(), 1.0);
  CHECK_EQ(n[2]["blend_mode"].get<std::string>(), std::string("normal"));
  CHECK(!n[2].contains("style"));
  REQUIRE(commit({{{"op", "layer.merge"}, {"target_id", h}, {"args", {{"with", {a, c}}, {"name", "Merged"}}}}}).ok());
  CHECK(diff(before, composite()) <= 1);
  n = nodes();
  REQUIRE(n.size() == 2);
  CHECK_EQ(n[1]["name"].get<std::string>(), std::string("Merged"));

  // Flatten: everything over white into one opaque layer.
  REQUIRE(commit({{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Top"}}}}}).ok());
  const std::string top = nodes()[2]["id"];
  const std::string bg = nodes()[0]["id"];
  REQUIRE(commit({{{"op", "pixels.clear"}, {"target_id", bg}, {"args", Json::object()}}}).ok());
  REQUIRE(
      commit({{{"op", "layer.merge"},
               {"target_id", top},
               {"args", {{"with", {bg, nodes()[1]["id"]}}, {"background", {255, 255, 255}}, {"name", "Background"}}}}})
          .ok());
  n = nodes();
  REQUIRE(n.size() == 1);
  CHECK_EQ(n[0]["name"].get<std::string>(), std::string("Background"));
  Call px = env.call("layer.read",
                     {{"document_id", doc}, {"layer_id", top}, {"rect", {{"x", 47}, {"y", 31}, {"w", 1}, {"h", 1}}}});
  CHECK(std::vector<int>(px.binary.bytes(), px.binary.bytes() + 4) == (std::vector<int>{255, 255, 255, 255}));
}

TEST(groups_merge_group_keeps_its_look) {
  Env env;
  Json snap = env.create(16, 16);
  Doc d{env, snap["document_id"]};
  const std::string red = d.add("Red", {220, 30, 40, 255});
  const std::string blue = d.add("Blue", {20, 60, 230, 128});
  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", blue}, {"args", {{"mode", "multiply"}}}},
                    {{"op", "fill.apply"},
                     {"target_id", red},
                     {"args", {{"color", {0, 0, 0, 0}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 4}, {"h", 16}}}}}}})
              .ok());
  REQUIRE(d.commit({{{"op", "layer.group"}, {"target_id", red}, {"args", {{"name", "G"}}}}}).ok());
  std::string g;
  for (const Json &n : d.nodes()) {
    if (n["kind"] == "group") {
      g = n["id"];
    }
  }
  REQUIRE(!g.empty());
  REQUIRE(d.commit({{{"op", "layer.move"}, {"target_id", blue}, {"args", {{"parent", g}, {"index", 1}}}}}).ok());
  auto composite = [&]() {
    Call c = env.call("composite.read", {{"document_id", d.id}});
    return std::vector<std::uint8_t>(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  };
  auto worst = [](const std::vector<std::uint8_t> &a, const std::vector<std::uint8_t> &b) {
    int w = a.size() == b.size() ? 0 : 999;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
      w = std::max(w, std::abs(int(a[i]) - int(b[i])));
    }
    return w;
  };
  // An isolated Screen group at 40 %.
  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", g}, {"args", {{"mode", "screen"}}}},
                    {{"op", "layer.opacity.set"}, {"target_id", g}, {"args", {{"opacity", 0.4}}}}})
              .ok());
  const auto before = composite();
  REQUIRE(d.commit({{{"op", "layer.merge"}, {"target_id", g}}}).ok());
  CHECK(worst(before, composite()) <= 1);
  Json n = d.nodes();
  REQUIRE(n.size() == 2);
  CHECK_EQ(n[1]["id"].get<std::string>(), g);
  CHECK_EQ(n[1]["name"].get<std::string>(), std::string("G"));
  CHECK_EQ(n[1]["kind"].get<std::string>(), std::string("raster"));
  CHECK_EQ(n[1]["blend_mode"].get<std::string>(), std::string("screen"));
  CHECK_EQ(n[1]["opacity"].get<double>(), 0.4);

  // A pass-through group of Normal layers becomes a Normal layer that looks the same.
  REQUIRE(d.commit({{{"op", "layer.create"}, {"args", {{"name", "A"}, {"index", 2}}}}}).ok());
  const std::string a = d.top();
  REQUIRE(d.commit({{{"op", "fill.apply"},
                     {"target_id", a},
                     {"args", {{"color", {40, 200, 90, 160}}, {"rect", {{"x", 2}, {"y", 2}, {"w", 9}, {"h", 9}}}}}},
                    {{"op", "layer.group"}, {"target_id", a}, {"args", {{"name", "P"}}}}})
              .ok());
  const std::string p = d.top();
  const auto before2 = composite();
  REQUIRE(d.commit({{{"op", "layer.merge"}, {"target_id", p}}}).ok());
  CHECK(worst(before2, composite()) <= 1);
  n = d.nodes();
  REQUIRE(n.size() == 3);
  CHECK_EQ(n[2]["blend_mode"].get<std::string>(), std::string("normal"));
  CHECK_EQ(n[2]["kind"].get<std::string>(), std::string("raster"));
}

TEST(groups_masks_scale_the_group_result) {
  Env env;
  Json snap = env.create(16, 8);
  Doc d{env, snap["document_id"]};
  const std::string red = d.add("Red", {220, 30, 40, 255});
  const std::string blue = d.add("Blue", {20, 60, 230, 128});
  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", blue}, {"args", {{"mode", "multiply"}}}}}).ok());
  REQUIRE(d.commit({{{"op", "layer.group"}, {"target_id", red}, {"args", {{"name", "G"}}}}}).ok());
  std::string g;
  for (const Json &n : d.nodes()) {
    if (n["kind"] == "group") {
      g = n["id"];
    }
  }
  REQUIRE(!g.empty());
  REQUIRE(d.commit({{{"op", "layer.move"}, {"target_id", blue}, {"args", {{"parent", g}, {"index", 1}}}}}).ok());
  auto at = [&](int x) {
    Call c = env.call("composite.read", {{"document_id", d.id}, {"rect", {{"x", x}, {"y", 3}, {"w", 1}, {"h", 1}}}});
    return std::vector<std::uint8_t>(c.binary.bytes(), c.binary.bytes() + 4);
  };
  const Px white = rgba(255, 255, 255, 255);
  const Px r = rgba(220, 30, 40, 255);
  const Px b = rgba(20, 60, 230, 128);
  const Px through = over(over(white, r, 1, BlendMode::Normal), b, 1, BlendMode::Multiply);
  // Reveal the right half only: the left shows the white Background.
  Json sel{{"op", "selection.set"},
           {"target_id", ""},
           {"args", {{"mode", "replace"}, {"shape", {{"kind", "rect"}, {"x", 8}, {"y", 0}, {"w", 8}, {"h", 8}}}}}};
  REQUIRE(d.commit({sel, {{"op", "mask.add"}, {"target_id", g}, {"args", {{"from", "selection"}}}}}).ok());
  CHECK(d.nodes()[3].contains("mask"));
  CHECK(close_to(at(2), white));
  CHECK(close_to(at(12), through));
  // Isolated Screen at 50 %: the mask multiplies the opacity.
  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", g}, {"args", {{"mode", "screen"}}}},
                    {{"op", "layer.opacity.set"}, {"target_id", g}, {"args", {{"opacity", 0.5}}}}})
              .ok());
  const Px isolated = over(over(Px{}, r, 1, BlendMode::Normal), b, 1, BlendMode::Multiply);
  CHECK(close_to(at(2), white));
  CHECK(close_to(at(12), over(white, isolated, 0.5f, BlendMode::Screen)));
  // Disabled: the whole group shows again.
  REQUIRE(d.commit({{{"op", "mask.enable"}, {"target_id", g}, {"args", {{"enabled", false}}}}}).ok());
  CHECK(close_to(at(2), over(white, isolated, 0.5f, BlendMode::Screen)));
  // A group has no pixels to apply the mask to.
  CHECK_EQ(d.commit({{{"op", "mask.apply"}, {"target_id", g}}}).code(), std::string("INVALID_ARGUMENT"));
  // Moving the group moves its mask: the revealed half shifts left by 4.
  REQUIRE(d.commit({{{"op", "layer.translate"}, {"target_id", g}, {"args", {{"dx", -4}, {"dy", 0}}}}}).ok());
  CHECK(close_to(at(2), over(white, isolated, 0.5f, BlendMode::Screen)));
  REQUIRE(d.commit({{{"op", "mask.enable"}, {"target_id", g}, {"args", {{"enabled", true}}}}}).ok());
  CHECK(close_to(at(2), white));
  CHECK(close_to(at(5), over(white, isolated, 0.5f, BlendMode::Screen)));
  REQUIRE(d.commit({{{"op", "layer.translate"}, {"target_id", g}, {"args", {{"dx", 4}, {"dy", 0}}}}}).ok());
  // PSD keeps the group's mask (the folder record's mask channel).
  Call exported = env.call("document.export", {{"document_id", d.id}, {"format", "psd"}});
  REQUIRE(exported.ok());
  std::vector<std::uint8_t> file;
  const std::size_t size = exported.result()["size"];
  for (std::size_t off = 0; off < size; off += 300000) {
    Call r = env.call("asset.read", {{"asset_id", exported.result()["asset_id"]}, {"offset", off}, {"length", 300000}});
    file.insert(file.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
  }
  Call begun = env.call("asset.begin", {{"name", "g.psd"}, {"size", file.size()}});
  std::string asset = begun.result()["asset_id"];
  env.call("asset.chunk", {{"asset_id", asset}, {"offset", 0}}, file);
  env.call("asset.commit", {{"asset_id", asset}});
  Call opened = env.call("document.open", {{"asset_id", asset}});
  REQUIRE(opened.ok());
  CHECK(opened.result()["nodes"][3].contains("mask"));
  CHECK(env.read_composite(opened.result()["document_id"]) == env.read_composite(d.id));
  // Merge Group keeps the mask on the result.
  REQUIRE(d.commit({{{"op", "layer.merge"}, {"target_id", g}}}).ok());
  CHECK(close_to(at(2), white));
  CHECK(close_to(at(12), over(white, isolated, 0.5f, BlendMode::Screen)));
}

TEST(groups_stamp_visible_and_selected_keep_the_originals) {
  Env env;
  Json snap = env.create(16, 16);
  Doc d{env, snap["document_id"]};
  const std::string red = d.add("Red", {220, 30, 40, 255});
  const std::string blue = d.add("Blue", {20, 60, 230, 128});
  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", blue}, {"args", {{"mode", "multiply"}}}},
                    {{"op", "fill.apply"},
                     {"target_id", red},
                     {"args", {{"color", {0, 0, 0, 0}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 4}, {"h", 16}}}}}}})
              .ok());
  auto composite = [&]() {
    Call c = env.call("composite.read", {{"document_id", d.id}});
    return std::vector<std::uint8_t>(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  };
  auto worst = [](const std::vector<std::uint8_t> &a, const std::vector<std::uint8_t> &b) {
    int w = a.size() == b.size() ? 0 : 999;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
      w = std::max(w, std::abs(int(a[i]) - int(b[i])));
    }
    return w;
  };
  const auto before = composite();
  const std::size_t count = d.nodes().size();
  REQUIRE(d.commit({{{"op", "layer.stamp"}, {"target_id", red}, {"args", {{"name", "Stamp"}}}}}).ok());
  Json n = d.nodes();
  REQUIRE(n.size() == count + 1);
  CHECK_EQ(n[count - 1]["name"].get<std::string>(), std::string("Stamp"));
  CHECK_EQ(n[count]["id"].get<std::string>(), blue);
  const std::string stamp = n[count - 1]["id"];
  for (const Json &node : n) {
    if (node["id"] != stamp) {
      REQUIRE(
          d.commit({{{"op", "layer.visibility.set"}, {"target_id", node["id"]}, {"args", {{"visible", false}}}}}).ok());
    }
  }
  CHECK(worst(before, composite()) <= 1);
  REQUIRE(d.commit({{{"op", "layer.visibility.set"}, {"target_id", red}, {"args", {{"visible", true}}}},
                    {{"op", "layer.visibility.set"}, {"target_id", blue}, {"args", {{"visible", true}}}},
                    {{"op", "layer.visibility.set"}, {"target_id", stamp}, {"args", {{"visible", false}}}}})
              .ok());
  CHECK_EQ(d.commit({{{"op", "layer.stamp"}, {"target_id", red}, {"args", {{"with", {blue}}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  REQUIRE(d.commit({{{"op", "layer.stamp"}, {"target_id", blue}, {"args", {{"with", {red}}}}}}).ok());
  n = d.nodes();
  REQUIRE(n.size() == count + 2);
  CHECK_EQ(n[count + 1]["name"].get<std::string>(), std::string("Layer"));
  Call px = env.call(
      "layer.read",
      {{"document_id", d.id}, {"layer_id", n[count + 1]["id"]}, {"rect", {{"x", 1}, {"y", 1}, {"w", 1}, {"h", 1}}}});
  const auto shown = composite();
  const std::size_t at = (1 * 16 + 1) * 4;
  CHECK(std::vector<int>(px.binary.bytes(), px.binary.bytes() + 4) ==
        std::vector<int>(shown.begin() + at, shown.begin() + at + 4));
  Call red_px = env.call(
      "layer.read", {{"document_id", d.id}, {"layer_id", red}, {"rect", {{"x", 8}, {"y", 8}, {"w", 1}, {"h", 1}}}});
  CHECK_EQ(int(red_px.binary.bytes()[0]), 220);
}

TEST(groups_stamp_down_keeps_the_upper_layer) {
  Env env;
  Json snap = env.create(16, 16);
  Doc d{env, snap["document_id"]};
  const std::string red = d.add("Red", {220, 30, 40, 255});
  const std::string blue = d.add("Blue", {20, 60, 230, 128});
  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", blue}, {"args", {{"mode", "multiply"}}}}}).ok());
  auto pixel = [&](const std::string &id) {
    Call px = env.call("layer.read",
                       {{"document_id", d.id}, {"layer_id", id}, {"rect", {{"x", 5}, {"y", 5}, {"w", 1}, {"h", 1}}}});
    return std::vector<int>(px.binary.bytes(), px.binary.bytes() + 4);
  };
  const std::vector<int> blue_before = pixel(blue);
  const std::size_t count = d.nodes().size();
  for (const Json &node : d.nodes()) {
    if (node["id"] != red && node["id"] != blue) {
      REQUIRE(
          d.commit({{{"op", "layer.visibility.set"}, {"target_id", node["id"]}, {"args", {{"visible", false}}}}}).ok());
    }
  }
  Call c = env.call("composite.read", {{"document_id", d.id}, {"rect", {{"x", 5}, {"y", 5}, {"w", 1}, {"h", 1}}}});
  const std::vector<int> shown(c.binary.bytes(), c.binary.bytes() + 4);
  REQUIRE(d.commit({{{"op", "layer.merge_down"}, {"target_id", blue}, {"args", {{"keep", true}}}}}).ok());
  CHECK_EQ(d.nodes().size(), count);
  CHECK(pixel(blue) == blue_before);
  CHECK(pixel(red) == shown);
}
