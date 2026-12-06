#include "harness.hpp"
#include "service_env.hpp"

#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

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

  std::array<int, 4> at(int x, int y) {
    Call c = env.call("composite.read", {{"document_id", id}, {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    const std::uint8_t *p = c.binary.bytes();
    return {p[0], p[1], p[2], p[3]};
  }
};

Json op(const char *name, const std::string &target, Json args) {
  return {{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

}

TEST(fill_layers_solid_gradient_mask_and_rasterize) {
  Env env;
  Json snap = env.create(100, 80);
  Doc d{env, snap["document_id"]};

  REQUIRE(d.commit({op("fill_layer.create", "", {{"fill", {{"kind", "solid"}, {"color", {200, 30, 10}}}}})}).ok());
  Json n = d.nodes()[1];
  const std::string solid = n["id"];
  CHECK_EQ(n["kind"].get<std::string>(), std::string("fill"));
  CHECK_EQ(n["name"].get<std::string>(), std::string("Color Fill"));
  CHECK(n["fill_layer"] == (Json{{"kind", "solid"}, {"color", {200, 30, 10}}}));
  CHECK(n["bounds"] == (Json{{"x", 0}, {"y", 0}, {"w", 100}, {"h", 80}}));
  CHECK(d.at(0, 0) == (std::array<int, 4>{200, 30, 10, 255}));
  CHECK(d.at(99, 79) == (std::array<int, 4>{200, 30, 10, 255}));

  REQUIRE(d.commit({op("fill_layer.update", solid, {{"fill", {{"kind", "solid"}, {"color", {0, 0, 255}}}}})}).ok());
  CHECK(d.at(50, 40) == (std::array<int, 4>{0, 0, 255, 255}));
  Call paint = d.commit({op("fill.apply", solid, {{"color", {0, 0, 0, 255}}})});
  CHECK_EQ(paint.code(), std::string("INVALID_ARGUMENT"));
  REQUIRE(d.commit({op("layer.translate", solid, {{"dx", 30}, {"dy", 0}})}).ok());
  CHECK(d.at(0, 0) == (std::array<int, 4>{0, 0, 255, 255}));
  CHECK_EQ(d.commit({op("fill_layer.update", snap["nodes"][0]["id"], {{"fill", {{"kind", "solid"}}}})}).code(),
           std::string("INVALID_ARGUMENT"));

  REQUIRE(d.commit({op("selection.set", "",
                       {{"mode", "replace"},
                        {"shape", {{"kind", "rect"}, {"x", 0}, {"y", 0}, {"w", 50}, {"h", 80}}},
                        {"antialias", false},
                        {"feather", 0}})})
              .ok());
  REQUIRE(d.commit({op("fill_layer.create", "", {{"fill", {{"kind", "gradient"}, {"angle", 0}}}})}).ok());
  n = d.nodes()[2];
  const std::string grad = n["id"];
  CHECK_EQ(n["name"].get<std::string>(), std::string("Gradient Fill"));
  CHECK(n.contains("mask"));
  CHECK(d.at(0, 40)[0] <= 2);
  CHECK(std::abs(d.at(49, 40)[0] - 126) <= 2);
  CHECK(d.at(60, 40) == (std::array<int, 4>{0, 0, 255, 255}));

  REQUIRE(d.commit({op("selection.clear", "", Json::object())}).ok());
  REQUIRE(d.commit({op("canvas.resize", "", {{"width", 200}, {"height", 80}, {"anchor", {0, 0}}})}).ok());
  n = d.nodes()[1];
  CHECK(n["bounds"] == (Json{{"x", 0}, {"y", 0}, {"w", 200}, {"h", 80}}));
  CHECK(d.at(150, 40) == (std::array<int, 4>{0, 0, 255, 255}));

  REQUIRE(d.commit({op("layer.rasterize", solid, Json::object())}).ok());
  CHECK_EQ(d.nodes()[1]["kind"].get<std::string>(), std::string("raster"));
  CHECK(d.commit({op("fill.apply", solid, {{"color", {0, 0, 0, 255}}})}).ok());

  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  CHECK_EQ(d.nodes()[1]["kind"].get<std::string>(), std::string("fill"));
  CHECK_EQ(d.commit({op("fill_layer.create", "", {{"fill", {{"kind", "pattern"}}}})}).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(fill_layer_gradient_styles_round_trip_through_the_snapshot) {
  Env env;
  Json snap = env.create(64, 48);
  Doc d{env, snap["document_id"]};
  std::vector<std::array<int, 4>> seen;
  for (const char *style : {"linear", "radial", "angle", "reflected", "diamond"}) {
    REQUIRE(d.commit({op("fill_layer.create", "", {{"fill", {{"kind", "gradient"}, {"style", style}, {"angle", 30}}}})}).ok());
    const Json n = d.nodes().back();
    CHECK_EQ(n["fill_layer"]["style"].get<std::string>(), std::string(style));
    const std::array<int, 4> before = d.at(10, 9);
    // Re-applying the reported fill must render the same gradient, not fall back to another style.
    REQUIRE(d.commit({op("fill_layer.update", n["id"], {{"fill", n["fill_layer"]}})}).ok());
    CHECK(d.at(10, 9) == before);
    CHECK_EQ(d.nodes().back()["fill_layer"]["style"].get<std::string>(), std::string(style));
    seen.push_back(before);
  }
  for (std::size_t i = 1; i < seen.size(); ++i) {
    CHECK(seen[i] != seen[i - 1]);
  }
}
