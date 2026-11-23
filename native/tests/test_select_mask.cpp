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
