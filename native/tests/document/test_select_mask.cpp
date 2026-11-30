#include "service_env.hpp"

using namespace service_env;

namespace {

std::uint8_t sel_at(Env &env, const std::string &doc, int x, int y) {
  Call c = env.call("selection.read", {{"document_id", doc}, {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
  return c.ok() && c.binary.size > 0 ? c.binary.bytes()[0] : 0;
}

}

TEST(select_and_mask_snaps_the_edge_to_the_image) {
  Env env;
  Json snap = env.create(100, 60, Json::array({240, 240, 240, 255}));
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  REQUIRE(env.commit(doc, rev++,
                     Json::array(
                         {{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args",
                            {{"color", {20, 30, 40, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 50}, {"h", 60}}}}}}}))
              .ok());
  REQUIRE(env.commit(doc, rev++,
                     Json::array({{{"op", "selection.set"},
                                   {"args",
                                    {{"mode", "replace"},
                                     {"shape", {{"kind", "rect"}, {"x", 0}, {"y", 0}, {"w", 44}, {"h", 60}}},
                                     {"antialias", false},
                                     {"feather", 0}}}}}))
              .ok());
  CHECK_EQ(+sel_at(env, doc, 47, 30), 0);
  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "selection.refine"}, {"args", {{"radius", 12}}}}})).ok());
  CHECK(sel_at(env, doc, 47, 30) > 200);
  CHECK(sel_at(env, doc, 53, 30) < 50);
  CHECK(sel_at(env, doc, 10, 30) > 250);
  CHECK(sel_at(env, doc, 90, 30) < 5);

  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "selection.refine"}, {"args", {{"feather", 4}}}}})).ok());
  const int soft = sel_at(env, doc, 50, 30);
  CHECK(soft > 20 && soft < 235);
  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "selection.refine"}, {"args", {{"contrast", 90}}}}})).ok());
  const int hard = sel_at(env, doc, 48, 30);
  CHECK(hard == 0 || hard == 255 || hard > 230 || hard < 25);

  REQUIRE(env.commit(doc, rev++,
                     Json::array(
                         {{{"op", "selection.refine"}, {"target_id", layer}, {"args", {{"output", "layer_mask"}}}}}))
              .ok());
  Json after = env.snapshot(doc);
  CHECK(after["selection"].is_null());
  CHECK(after["nodes"][0].contains("mask"));
  CHECK_EQ(env.commit(doc, rev, Json::array({{{"op", "selection.refine"}, {"args", {{"radius", 4}}}}})).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(select_and_mask_outputs_new_layers_and_paints_strokes) {
  Env env;
  Json snap = env.create(300, 200, Json::array({40, 160, 90, 255}));
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  REQUIRE(env.commit(doc, rev++,
                     Json::array({{{"op", "fill.apply"},
                                   {"target_id", layer},
                                   {"args",
                                    {{"color", {200, 120, 60, 255}},
                                     {"rect", {{"x", 0}, {"y", 0}, {"w", 150}, {"h", 200}}}}}}}))
              .ok());
  const Json no_selection = Json::array(
      {{{"op", "selection.refine"},
        {"args", {{"strokes", Json::array({{{"kind", "add"}, {"size", 30}, {"points", {60, 100, 100, 100}}}})}}}}});
  REQUIRE(env.commit(doc, rev++, no_selection).ok());
  CHECK_EQ(+sel_at(env, doc, 80, 100), 255);
  CHECK_EQ(+sel_at(env, doc, 80, 130), 0);
  REQUIRE(env.commit(doc, rev++,
                     Json::array({{{"op", "selection.set"},
                                   {"args",
                                    {{"mode", "replace"},
                                     {"shape", {{"kind", "rect"}, {"x", 0}, {"y", 0}, {"w", 146}, {"h", 200}}},
                                     {"antialias", false},
                                     {"feather", 0}}}}}))
              .ok());
  CHECK_EQ(env.commit(doc, rev,
                      Json::array({{{"op", "selection.refine"}, {"args", {{"radius", 8}, {"decontaminate", 50}}}}}))
               .code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.commit(doc, rev, Json::array({{{"op", "selection.refine"}, {"args", {{"smart", true}}}}})).code(),
           std::string("INVALID_ARGUMENT"));
  REQUIRE(env.commit(doc, rev++,
                     Json::array({{{"op", "selection.refine"},
                                   {"target_id", layer},
                                   {"args",
                                    {{"radius", 10},
                                     {"smart_radius", true},
                                     {"decontaminate", 100},
                                     {"output", "new_layer_mask"}}}}}))
              .ok());
  Json after = env.snapshot(doc);
  CHECK(after["selection"].is_null());
  REQUIRE(after["nodes"].size() == 2);
  CHECK_EQ(after["nodes"][0]["visible"], Json(false));
  CHECK(after["nodes"][1].contains("mask"));
  CHECK_EQ(after["nodes"][1]["name"], Json("Background copy"));
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}}).ok());
  rev = env.snapshot(doc)["revision"].get<std::uint64_t>();
  REQUIRE(env.commit(doc, rev++,
                     Json::array({{{"op", "selection.refine"},
                                   {"target_id", layer},
                                   {"args", {{"radius", 10}, {"output", "new_layer"}}}}}))
              .ok());
  after = env.snapshot(doc);
  REQUIRE(after["nodes"].size() == 2);
  CHECK(!after["nodes"][1].contains("mask") || after["nodes"][1]["mask"].is_null());
  const std::string copy = after["nodes"][1]["id"];
  Call px = env.call("layer.read", {{"document_id", doc}, {"layer_id", copy}, {"rect", {{"x", 0}, {"y", 100}, {"w", 300}, {"h", 1}}}});
  REQUIRE(px.ok());
  REQUIRE(px.binary.size >= 300 * 4);
  CHECK_EQ(+px.binary.bytes()[20 * 4 + 3], 255);
  CHECK_EQ(+px.binary.bytes()[250 * 4 + 3], 0);
}
