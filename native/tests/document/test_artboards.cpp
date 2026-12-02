#include "harness.hpp"
#include "service_env.hpp"

#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/composite.hpp"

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

Px rgba(int r, int g, int b, int a) { return {r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f}; }

Px over(Px dst, const Px &src, float opacity, BlendMode mode) {
  float rgb[3] = {dst.r, dst.g, dst.b};
  const float s[3] = {src.r, src.g, src.b};
  if (src.a * opacity > 0.0f) {
    composite_pixel(mode, rgb, dst.a, s, src.a * opacity);
  }
  return {rgb[0], rgb[1], rgb[2], dst.a};
}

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

  Json snap() { return env.snapshot(id); }
  Json nodes() { return snap()["nodes"]; }
  std::string top() { return nodes().back()["id"]; }

  std::string add(const std::string &name, Json fill, Json rect = nullptr) {
    const bool created = commit({{{"op", "layer.create"}, {"args", {{"name", name}, {"index", nodes().size()}}}}}).ok();
    CHECK(created);
    if (!created) {
      return "";
    }
    std::string lid = top();
    Json args{{"color", fill}};
    if (!rect.is_null()) {
      args["rect"] = rect;
    }
    CHECK(commit({{{"op", "fill.apply"}, {"target_id", lid}, {"args", args}}}).ok());
    return lid;
  }

  Json node(const std::string &lid) {
    for (const Json &n : nodes()) {
      if (n["id"] == lid) {
        return n;
      }
    }
    return Json();
  }

  std::vector<std::uint8_t> at(int x, int y, int level = 0) {
    Call c = env.call("composite.read",
                      {{"document_id", id}, {"level", level}, {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    return std::vector<std::uint8_t>(c.binary.bytes(), c.binary.bytes() + 4);
  }
};

Json rect(int x, int y, int w, int h) { return Json{{"x", x}, {"y", y}, {"w", w}, {"h", h}}; }

bool near(const std::vector<std::uint8_t> &got, const Px &want) {
  const std::uint8_t w[4] = {quantize8(want.r), quantize8(want.g), quantize8(want.b), quantize8(want.a)};
  for (int i = 0; i < 4; ++i) {
    if (std::abs(int(got[i]) - int(w[i])) > 1) {
      std::fprintf(stderr, "got %d %d %d %d want %d %d %d %d\n", got[0], got[1], got[2], got[3], w[0], w[1], w[2],
                   w[3]);
      return false;
    }
  }
  return true;
}

std::string created_artboard(Doc &d) {
  std::string last;
  for (const Json &n : d.nodes()) {
    if (n.contains("artboard")) {
      last = n["id"];
    }
  }
  return last;
}

std::vector<std::uint8_t> download(Env &env, const Json &exported) {
  std::vector<std::uint8_t> file;
  const std::size_t size = exported["size"];
  for (std::size_t at = 0; at < size; at += 300000) {
    Call r = env.call("asset.read", {{"asset_id", exported["asset_id"]}, {"offset", at}, {"length", 300000}});
    file.insert(file.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
  }
  return file;
}

Call reopen(Env &env, const std::vector<std::uint8_t> &file) {
  Call begun = env.call("asset.begin", {{"name", "a.psd"}, {"size", file.size()}});
  std::string asset = begun.result()["asset_id"];
  env.call("asset.chunk", {{"asset_id", asset}, {"offset", 0}}, file);
  env.call("asset.commit", {{"asset_id", asset}});
  return env.call("document.open", {{"asset_id", asset}});
}

}

TEST(artboards_clip_children_and_draw_their_background) {
  Env env;
  Json snap = env.create(96, 48, "transparent");
  Doc d{env, snap["document_id"]};
  const std::string loose = d.add("Loose", {10, 200, 30, 255}, rect(0, 40, 96, 8));
  const std::string red = d.add("Red", {220, 30, 40, 200}, rect(0, 0, 40, 30));
  REQUIRE(d.commit({{{"op", "artboard.create"},
                     {"args", {{"layers", {red}}, {"rect", rect(4, 4, 20, 16)}, {"background", "custom"},
                               {"color", {40, 60, 200}}, {"name", "A"}}}}})
              .ok());
  const std::string a = created_artboard(d);
  REQUIRE(!a.empty());
  REQUIRE(d.commit({{{"op", "artboard.create"}, {"args", {{"rect", rect(30, 4, 20, 16)}, {"background", "black"}}}}})
              .ok());
  const std::string b = created_artboard(d);
  REQUIRE(d.commit({{{"op", "artboard.create"}, {"args", {{"rect", rect(56, 4, 20, 16)}, {"background", "transparent"}}}}})
              .ok());
  const std::string c = created_artboard(d);
  const std::string mul = d.add("Mul", {200, 220, 90, 255}, rect(40, 0, 56, 40));
  REQUIRE(d.commit({{{"op", "layer.move"}, {"target_id", mul}, {"args", {{"parent", b}, {"index", 0}}}},
                    {{"op", "layer.blend.set"}, {"target_id", mul}, {"args", {{"mode", "screen"}}}}})
              .ok());
  const Json na = d.node(a);
  CHECK_EQ(na["kind"].get<std::string>(), std::string("group"));
  CHECK_EQ(na["artboard"]["background"].get<std::string>(), std::string("custom"));
  CHECK_EQ(na["artboard"]["rect"]["w"].get<int>(), 20);
  CHECK_EQ(d.node(red)["parent_id"].get<std::string>(), a);
  CHECK_EQ(d.node(b)["name"].get<std::string>(), std::string("Artboard 1"));
  CHECK_EQ(d.node(c)["name"].get<std::string>(), std::string("Artboard 2"));

  const Px blue = rgba(40, 60, 200, 255);
  const Px r = rgba(220, 30, 40, 200);
  CHECK(near(d.at(5, 5), over(blue, r, 1, BlendMode::Normal)));
  CHECK(near(d.at(23, 19), over(blue, r, 1, BlendMode::Normal)));
  CHECK(near(d.at(24, 5), Px{}));
  CHECK(near(d.at(3, 5), Px{}));
  CHECK(near(d.at(5, 20), Px{}));
  CHECK(near(d.at(45, 10), over(rgba(0, 0, 0, 255), rgba(200, 220, 90, 255), 1, BlendMode::Screen)));
  CHECK(near(d.at(35, 10), rgba(0, 0, 0, 255)));
  CHECK(near(d.at(52, 10), Px{}));
  CHECK(near(d.at(57, 10), Px{}));
  CHECK(near(d.at(10, 44), rgba(10, 200, 30, 255)));

  REQUIRE(d.commit({{{"op", "layer.visibility.set"}, {"target_id", a}, {"args", {{"visible", false}}}}}).ok());
  CHECK(near(d.at(5, 5), Px{}));
}

TEST(artboards_pass_through_children_blend_with_the_background) {
  Env env;
  Json snap = env.create(32, 32, "transparent");
  Doc d{env, snap["document_id"]};
  const std::string s = d.add("Screen", {30, 90, 150, 255});
  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", s}, {"args", {{"mode", "screen"}}}},
                    {{"op", "artboard.create"},
                     {"args", {{"layers", {s}}, {"rect", rect(0, 0, 16, 32)}, {"background", "custom"}, {"color", {200, 40, 10}}}}}})
              .ok());
  CHECK(near(d.at(3, 3), over(rgba(200, 40, 10, 255), rgba(30, 90, 150, 255), 1, BlendMode::Screen)));
  CHECK(near(d.at(20, 3), Px{}));
}

TEST(artboards_level_reads_use_block_centres) {
  CHECK(level_clip(IRect{4, 4, 20, 16}, 0) == (IRect{4, 4, 20, 16}));
  CHECK(level_clip(IRect{4, 4, 20, 16}, 1) == (IRect{2, 2, 10, 8}));
  CHECK(level_clip(IRect{5, 3, 20, 17}, 1) == (IRect{2, 1, 10, 9}));
  CHECK(level_clip(IRect{6, 0, 3, 4}, 2) == (IRect{1, 0, 1, 1}));
  Env env;
  Json snap = env.create(64, 64, "transparent");
  Doc d{env, snap["document_id"]};
  REQUIRE(d.commit({{{"op", "artboard.create"}, {"args", {{"rect", rect(5, 3, 20, 17)}, {"background", "white"}}}}}).ok());
  CHECK(near(d.at(2, 1, 1), rgba(255, 255, 255, 255)));
  CHECK(near(d.at(1, 1, 1), Px{}));
  CHECK(near(d.at(12, 1, 1), Px{}));
  CHECK(near(d.at(11, 9, 1), rgba(255, 255, 255, 255)));
  CHECK(near(d.at(11, 10, 1), Px{}));
}

TEST(artboards_grow_the_canvas_and_move_with_their_children) {
  Env env;
  Json snap = env.create(40, 30, "transparent");
  Doc d{env, snap["document_id"]};
  const std::string loose = d.add("Loose", {255, 0, 0, 255}, rect(0, 0, 4, 4));
  const std::string kid = d.add("Kid", {0, 0, 255, 255}, rect(12, 12, 4, 4));
  REQUIRE(d.commit({{{"op", "artboard.create"}, {"args", {{"layers", {kid}}, {"rect", rect(10, 10, 20, 15)}}}}}).ok());
  const std::string a = created_artboard(d);
  CHECK_EQ(d.snap()["width"].get<int>(), 40);
  REQUIRE(d.commit({{{"op", "artboard.create"}, {"args", {{"rect", rect(-10, 20, 30, 20)}}}}}).ok());
  Json s = d.snap();
  CHECK_EQ(s["width"].get<int>(), 50);
  CHECK_EQ(s["height"].get<int>(), 40);
  CHECK_EQ(d.node(a)["artboard"]["rect"]["x"].get<int>(), 20);
  CHECK(near(d.at(10, 0), rgba(255, 0, 0, 255)));
  CHECK(near(d.at(22, 12), rgba(0, 0, 255, 255)));
  const std::string b = created_artboard(d);
  CHECK_EQ(d.node(b)["artboard"]["rect"]["x"].get<int>(), 0);

  REQUIRE(d.commit({{{"op", "layer.translate"}, {"target_id", a}, {"args", {{"dx", 5}, {"dy", -2}}}}}).ok());
  CHECK_EQ(d.node(a)["artboard"]["rect"]["x"].get<int>(), 25);
  CHECK_EQ(d.node(a)["artboard"]["rect"]["y"].get<int>(), 8);
  CHECK(near(d.at(27, 10), rgba(0, 0, 255, 255)));

  REQUIRE(d.commit({{{"op", "artboard.set"}, {"target_id", a}, {"args", {{"rect", rect(25, 8, 40, 15)}, {"preset", "Web"}}}}})
              .ok());
  CHECK_EQ(d.snap()["width"].get<int>(), 65);
  CHECK_EQ(d.node(a)["artboard"]["preset"].get<std::string>(), std::string("Web"));
  CHECK(near(d.at(27, 10), rgba(0, 0, 255, 255)));

  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  CHECK_EQ(d.snap()["width"].get<int>(), 50);
  CHECK_EQ(d.node(a)["artboard"]["rect"]["w"].get<int>(), 20);
}

TEST(artboards_stay_at_the_top_level) {
  Env env;
  Json snap = env.create(40, 30, "transparent");
  Doc d{env, snap["document_id"]};
  const std::string l = d.add("L", {255, 0, 0, 255}, rect(2, 2, 10, 10));
  REQUIRE(d.commit({{{"op", "artboard.create"}, {"args", {{"rect", rect(0, 0, 20, 20)}}}}}).ok());
  const std::string a = created_artboard(d);
  REQUIRE(d.commit({{{"op", "layer.group"}, {"target_id", l}, {"args", {{"name", "G"}}}}}).ok());
  std::string g;
  for (const Json &n : d.nodes()) {
    if (n["name"] == "G") {
      g = n["id"];
    }
  }
  CHECK_EQ(d.commit({{{"op", "layer.move"}, {"target_id", a}, {"args", {{"parent", g}, {"index", 0}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({{{"op", "layer.group"}, {"target_id", a}, {"args", Json::object()}}}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({{{"op", "artboard.create"}, {"args", {{"layers", {a}}}}}}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({{{"op", "artboard.set"}, {"target_id", g}, {"args", {{"background", "black"}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({{{"op", "artboard.set"}, {"target_id", a}, {"args", {{"background", "plaid"}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  REQUIRE(d.commit({{{"op", "artboard.create"}, {"args", {{"group", g}}}}}).ok());
  const Json ng = d.node(g);
  REQUIRE(ng.contains("artboard"));
  CHECK_EQ(ng["artboard"]["rect"]["x"].get<int>(), 2);
  CHECK_EQ(ng["artboard"]["rect"]["w"].get<int>(), 10);
  CHECK_EQ(ng["blend_mode"].get<std::string>(), std::string("pass-through"));
  CHECK_EQ(d.commit({{{"op", "layer.move"}, {"target_id", l}, {"args", {{"parent", a}, {"index", 0}}}}}).code(),
           std::string(""));
  CHECK_EQ(d.node(l)["parent_id"].get<std::string>(), a);
  REQUIRE(d.commit({{{"op", "layer.ungroup"}, {"target_id", a}}}).ok());
  CHECK(d.node(l)["parent_id"].is_null());
}

TEST(artboards_export_crops_to_the_artboard) {
  Env env;
  Json snap = env.create(60, 40, "transparent");
  Doc d{env, snap["document_id"]};
  const std::string l = d.add("L", {255, 0, 0, 255});
  REQUIRE(d.commit({{{"op", "artboard.create"}, {"args", {{"layers", {l}}, {"rect", rect(10, 5, 24, 18)}}}}}).ok());
  const std::string a = created_artboard(d);
  Call png = env.call("document.export", {{"document_id", d.id}, {"format", "png"}, {"layer", a}});
  REQUIRE(png.ok());
  CHECK_EQ(png.result()["width"].get<int>(), 24);
  CHECK_EQ(png.result()["height"].get<int>(), 18);
  CHECK_EQ(png.result()["x"].get<int>(), 10);
}

TEST(artboards_round_trip_through_psd) {
  Env env;
  Json snap = env.create(120, 60, "transparent");
  Doc d{env, snap["document_id"]};
  const std::string l = d.add("Kid", {20, 160, 220, 255}, rect(0, 0, 60, 60));
  const std::string loose = d.add("Loose", {0, 0, 0, 255}, rect(100, 50, 20, 10));
  Json phone{{"layers", {l}}, {"rect", rect(5, 5, 40, 30)}, {"background", "custom"}, {"color", {18, 108, 200}},
             {"preset", "iPhone 15"}, {"name", "Phone"}};
  Json clear{{"rect", rect(60, 5, 40, 30)}, {"background", "transparent"}};
  REQUIRE(d.commit({{{"op", "artboard.create"}, {"args", phone}}, {{"op", "artboard.create"}, {"args", clear}}}).ok());
  Call exported = env.call("document.export", {{"document_id", d.id}, {"format", "psd"}});
  REQUIRE(exported.ok());
  Call opened = reopen(env, download(env, exported.result()));
  REQUIRE(opened.ok());
  CHECK(opened.result()["import_report"]["preserved"].dump().find("2 artboards") != std::string::npos);
  const Json before = d.nodes();
  const Json after = opened.result()["nodes"];
  REQUIRE(after.size() == before.size());
  int boards = 0;
  for (std::size_t i = 0; i < after.size(); ++i) {
    CHECK_EQ(after[i]["name"].get<std::string>(), before[i]["name"].get<std::string>());
    CHECK_EQ(after[i].contains("artboard"), before[i].contains("artboard"));
    if (before[i].contains("artboard")) {
      ++boards;
      CHECK_EQ(after[i]["artboard"].dump(), before[i]["artboard"].dump());
      CHECK(after[i]["parent_id"].is_null());
    }
  }
  CHECK_EQ(boards, 2);
  CHECK(env.read_composite(opened.result()["document_id"]) == env.read_composite(d.id));
}
