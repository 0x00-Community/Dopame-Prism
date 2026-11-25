#include "harness.hpp"
#include "service_env.hpp"

#include "editor/operators/seam_carve.hpp"

#include <tuple>

using namespace editor;
using namespace service_env;

namespace {

RgbaImage squares() {
  RgbaImage a;
  a.w = 60;
  a.h = 20;
  a.px.assign(static_cast<std::size_t>(a.w) * a.h * 4, 0);
  for (int y = 0; y < a.h; ++y) {
    for (int x = 0; x < a.w; ++x) {
      std::uint8_t *p = a.px.data() + (static_cast<std::size_t>(y) * a.w + x) * 4;
      const bool red = y >= 8 && y < 13 && ((x >= 10 && x < 15) || (x >= 45 && x < 50));
      p[0] = red ? 220 : 128;
      p[1] = red ? 20 : 128;
      p[2] = red ? 20 : 128;
      p[3] = 255;
    }
  }
  return a;
}

int reds(const RgbaImage &a) {
  int n = 0;
  for (std::size_t i = 0; i < a.px.size(); i += 4) {
    n += a.px[i] > 200 && a.px[i + 1] < 40;
  }
  return n;
}

}

TEST(seam_carving_keeps_objects_when_shrinking_and_growing) {
  const RgbaImage a = squares();
  CHECK_EQ(reds(a), 50);
  const RgbaImage narrow = seam_carve(a, 40, 20);
  CHECK_EQ(narrow.w, 40);
  CHECK_EQ(narrow.h, 20);
  CHECK_EQ(reds(narrow), 50);
  const RgbaImage wide = seam_carve(a, 90, 20);
  CHECK_EQ(wide.w, 90);
  CHECK_EQ(reds(wide), 50);
  const RgbaImage both = seam_carve(a, 50, 14);
  CHECK_EQ(both.w, 50);
  CHECK_EQ(both.h, 14);
  CHECK_EQ(reds(both), 50);
}

TEST(content_aware_scale_op_moves_the_carved_box) {
  Env env;
  Json snap = env.create(64, 32, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  REQUIRE(env.commit(doc, rev++,
                     Json::array(
                         {{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args",
                            {{"color", {90, 90, 90, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 40}, {"h", 20}}}}}}}))
              .ok());
  Call scaled = env.commit(doc, rev++,
                           Json::array({{{"op", "layer.content_aware_scale"},
                                         {"target_id", layer},
                                         {"args",
                                          {{"box", {{"x", 0}, {"y", 0}, {"w", 40}, {"h", 20}}},
                                           {"target", {{"x", 4}, {"y", 2}, {"w", 30}, {"h", 25}}}}}}}));
  REQUIRE(scaled.ok());
  const auto px = env.read_layer(doc, layer);
  auto alpha = [&](int x, int y) { return +px[(static_cast<std::size_t>(y) * 64 + x) * 4 + 3]; };
  CHECK_EQ(alpha(0, 0), 0);
  CHECK_EQ(alpha(4, 2), 255);
  CHECK_EQ(alpha(33, 26), 255);
  CHECK_EQ(alpha(34, 26), 0);
  CHECK_EQ(alpha(33, 27), 0);
}

TEST(image_rotate_arbitrary_grows_the_canvas_and_fills_the_corners) {
  auto run = [](bool fill, double angle) {
    Env env;
    Json snap = env.create(100, 50, Json::array({0, 0, 255, 255}));
    const std::string doc = snap["document_id"];
    const std::string layer = snap["nodes"][0]["id"];
    Json args = {{"rotation", "arbitrary"}, {"angle", angle}};
    if (fill) {
      args["fill"] = {255, 255, 255, 255};
    }
    Call c = env.commit(doc, 0, Json::array({{{"op", "image.rotate"}, {"target_id", ""}, {"args", args}}}));
    CHECK(c.ok());
    Json s = env.snapshot(doc);
    return std::make_tuple(s["width"].get<int>(), s["height"].get<int>(), env.read_layer(doc, layer));
  };
  const auto first = run(true, 30.0);
  const int w = std::get<0>(first);
  const int h = std::get<1>(first);
  const std::vector<std::uint8_t> &filled = std::get<2>(first);
  CHECK_EQ(w, 112);
  CHECK_EQ(h, 94);
  auto at = [&](const std::vector<std::uint8_t> &px, int x, int y, int c) {
    return +px[(static_cast<std::size_t>(y) * w + x) * 4 + c];
  };
  CHECK_EQ(at(filled, 1, 1, 0), 255);
  CHECK_EQ(at(filled, 1, 1, 3), 255);
  CHECK_EQ(at(filled, 56, 47, 2), 255);
  CHECK_EQ(at(filled, 56, 47, 0), 0);
  auto [w2, h2, bare] = run(false, 30.0);
  CHECK_EQ(w2, 112);
  CHECK_EQ(at(bare, 1, 1, 3), 0);
  CHECK_EQ(at(bare, 56, 47, 3), 255);
  auto [w3, h3, quarter] = run(false, 90.0);
  CHECK_EQ(w3, 50);
  CHECK_EQ(h3, 100);
  CHECK_EQ(quarter.size(), static_cast<std::size_t>(50 * 100 * 4));
  (void)h2;
}

TEST(history_snapshots_restore_an_earlier_state_as_a_step) {
  Env env;
  Json snap = env.create(16, 16, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  auto fill = [&](int r) {
    return env.commit(
        doc, rev++, Json::array({{{"op", "fill.apply"}, {"target_id", layer}, {"args", {{"color", {r, 0, 0, 255}}}}}}));
  };
  REQUIRE(fill(100).ok());
  const auto first = env.read_layer(doc, layer);
  Call taken = env.call("history.snapshot", {{"document_id", doc}});
  REQUIRE(taken.ok());
  CHECK_EQ(taken.result()["snapshots"][0]["name"].get<std::string>(), std::string("Snapshot 1"));
  REQUIRE(fill(200).ok());
  REQUIRE(
      env.commit(doc, rev++, Json::array({{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Extra"}}}}}))
          .ok());
  CHECK_EQ(env.snapshot(doc)["nodes"].size(), 2u);
  Call back = env.commit(
      doc, rev++, Json::array({{{"op", "history.snapshot.restore"}, {"target_id", ""}, {"args", {{"index", 0}}}}}));
  REQUIRE(back.ok());
  CHECK_EQ(env.snapshot(doc)["nodes"].size(), 1u);
  CHECK(env.read_layer(doc, layer) == first);
  CHECK(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}}).ok());
  CHECK_EQ(env.snapshot(doc)["nodes"].size(), 2u);
  CHECK_EQ(env.commit(doc, env.snapshot(doc)["revision"].get<std::uint64_t>(),
                      Json::array({{{"op", "history.snapshot.restore"}, {"target_id", ""}, {"args", {{"index", 3}}}}}))
               .code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(content_aware_scale_keeps_pixels_past_the_canvas_and_refuses_masks) {
  Env env;
  Json snap = env.create(64, 32, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "layer.create"}, {"args", {{"name", "Block"}}}}})).ok());
  const std::string layer = env.snapshot(doc)["nodes"][1]["id"];
  REQUIRE(env.commit(doc, rev++,
                     Json::array(
                         {{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args",
                            {{"color", {90, 90, 90, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 40}, {"h", 20}}}}}}}))
              .ok());
  auto scale = [&](int x) {
    return env.commit(doc, rev,
                      Json::array({{{"op", "layer.content_aware_scale"},
                                    {"target_id", layer},
                                    {"args",
                                     {{"box", {{"x", 0}, {"y", 0}, {"w", 40}, {"h", 20}}},
                                      {"target", {{"x", x}, {"y", 2}, {"w", 30}, {"h", 20}}}}}}}));
  };
  REQUIRE(scale(50).ok());
  ++rev;
  const Json node = env.snapshot(doc)["nodes"][1];
  CHECK_EQ(node["content_bounds"]["x"].get<int>(), 50);
  CHECK_EQ(node["content_bounds"]["w"].get<int>(), 30);
  REQUIRE(env.commit(doc, rev++,
                     Json::array({{{"op", "mask.add"}, {"target_id", layer}, {"args", {{"from", "reveal_all"}}}}}))
              .ok());
  CHECK_EQ(scale(0).code(), std::string("INVALID_ARGUMENT"));
}
