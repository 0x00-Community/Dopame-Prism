#include "harness.hpp"
#include "service_env.hpp"

#include <array>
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
  std::string layer = "";

  Call commit(Json ops) {
    Call c = env.commit(id, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  }

  std::vector<std::uint8_t> sel() {
    std::vector<std::uint8_t> out(100 * 80, 0);
    Call c = env.call("selection.read", {{"document_id", id}, {"rect", {{"x", 0}, {"y", 0}, {"w", 100}, {"h", 80}}}});
    if (c.binary.size == out.size()) {
      out.assign(c.binary.bytes(), c.binary.bytes() + c.binary.size);
    }
    return out;
  }

  int at(int x, int y) { return sel()[static_cast<std::size_t>(y * 100 + x)]; }

  int alpha(int x, int y) {
    Call c = env.call("layer.read",
                      {{"document_id", id}, {"layer_id", layer}, {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    return c.binary.bytes()[3];
  }
};

Json rect(const char *mode, int x, int y, int w, int h) {
  return {{"op", "selection.set"},
          {"target_id", ""},
          {"args",
           {{"mode", mode},
            {"shape", {{"kind", "rect"}, {"x", x}, {"y", y}, {"w", w}, {"h", h}}},
            {"antialias", false},
            {"feather", 0}}}};
}

Json modify(const char *kind, int radius) {
  return {{"op", "selection.modify"}, {"target_id", ""}, {"args", {{"kind", kind}, {"radius", radius}}}};
}

}

TEST(select_modify_expand_contract_border_smooth) {
  Env env;
  Json snap = env.create(100, 80);
  Doc d{env, snap["document_id"]};
  auto reset = [&] { REQUIRE(d.commit({rect("replace", 20, 20, 40, 30)}).ok()); };

  reset();
  REQUIRE(d.commit({modify("expand", 5)}).ok());
  CHECK_EQ(d.at(15, 30), 255);
  CHECK_EQ(d.at(14, 30), 0);
  CHECK_EQ(d.at(64, 30), 255);
  CHECK_EQ(d.at(15, 15), 0); // corners are round: (15, 15) is 7.07 px from the rect
  CHECK_EQ(d.at(17, 17), 255);

  reset();
  REQUIRE(d.commit({modify("contract", 5)}).ok());
  CHECK_EQ(d.at(25, 30), 255);
  CHECK_EQ(d.at(24, 30), 0);
  CHECK_EQ(d.at(54, 30), 255);
  CHECK_EQ(d.at(55, 30), 0);

  reset();
  REQUIRE(d.commit({modify("border", 4)}).ok());
  CHECK_EQ(d.at(20, 30), 255);
  CHECK_EQ(d.at(17, 30), 255);
  CHECK_EQ(d.at(23, 30), 255);
  CHECK_EQ(d.at(40, 35), 0);
  CHECK_EQ(d.at(10, 30), 0);

  // A one-pixel spike goes; the body stays.
  reset();
  REQUIRE(d.commit({rect("add", 60, 35, 6, 1)}).ok());
  CHECK_EQ(d.at(63, 35), 255);
  REQUIRE(d.commit({modify("smooth", 2)}).ok());
  CHECK_EQ(d.at(63, 35), 0);
  CHECK_EQ(d.at(40, 35), 255);

  // Contracting everything keeps the canvas edges ("Apply effect at canvas bounds" off).
  REQUIRE(d.commit({{{"op", "selection.set"},
                     {"target_id", ""},
                     {"args", {{"mode", "replace"}, {"shape", {{"kind", "all"}}}}}}})
              .ok());
  REQUIRE(d.commit({modify("contract", 10)}).ok());
  CHECK_EQ(d.at(0, 0), 255);
  CHECK_EQ(d.at(99, 79), 255);

  CHECK_EQ(d.commit({modify("grow", 3)}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({modify("border", 201)}).code(), std::string("INVALID_ARGUMENT"));
  REQUIRE(d.commit({{{"op", "selection.clear"}, {"target_id", ""}, {"args", Json::object()}}}).ok());
  CHECK_EQ(d.commit({modify("expand", 3)}).code(), std::string("INVALID_ARGUMENT"));
}

TEST(select_modify_edit_stroke_locations) {
  Env env;
  Json snap = env.create(100, 80);
  Doc d{env, snap["document_id"]};
  REQUIRE(d.commit({{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "S"}}}}}).ok());
  d.layer = env.call("document.snapshot", {{"document_id", d.id}}).result()["nodes"][1]["id"];
  REQUIRE(d.commit({rect("replace", 20, 20, 40, 30)}).ok());
  auto stroke = [&](const char *where) {
    return d.commit({{{"op", "stroke.selection"},
                      {"target_id", d.layer},
                      {"args", {{"width", 4}, {"color", {200, 0, 0}}, {"location", where}}}}});
  };
  REQUIRE(stroke("inside").ok());
  CHECK_EQ(d.alpha(20, 35), 255);
  CHECK_EQ(d.alpha(23, 35), 255);
  CHECK_EQ(d.alpha(24, 35), 0);
  CHECK_EQ(d.alpha(19, 35), 0);
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  REQUIRE(stroke("outside").ok());
  CHECK_EQ(d.alpha(16, 35), 255);
  CHECK_EQ(d.alpha(19, 35), 255);
  CHECK_EQ(d.alpha(20, 35), 0);
  CHECK_EQ(d.alpha(15, 35), 0);
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  REQUIRE(stroke("center").ok());
  CHECK_EQ(d.alpha(18, 35), 255);
  CHECK_EQ(d.alpha(21, 35), 255);
  CHECK_EQ(d.alpha(17, 35), 0);
  CHECK_EQ(d.alpha(22, 35), 0);
  CHECK_EQ(stroke("middle").code(), std::string("INVALID_ARGUMENT"));
}

TEST(select_color_range_sampled_and_tonal) {
  Env env;
  Json snap = env.create(100, 80);
  Doc d{env, snap["document_id"]};
  REQUIRE(d.commit({{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "C"}}}}}).ok());
  d.layer = env.call("document.snapshot", {{"document_id", d.id}}).result()["nodes"][1]["id"];
  auto fill = [&](std::array<int, 3> c, int x, int y) {
    return Json{{"op", "fill.apply"},
                {"target_id", d.layer},
                {"args", {{"color", {c[0], c[1], c[2], 255}}, {"rect", {{"x", x}, {"y", y}, {"w", 10}, {"h", 10}}}}}};
  };
  REQUIRE(d.commit({fill({200, 30, 30}, 0, 0), fill({210, 40, 40}, 20, 0), fill({30, 30, 200}, 40, 0),
                    fill({0, 0, 0}, 60, 0)})
              .ok());
  auto range = [&](Json args) {
    return d.commit({{{"op", "selection.color_range"}, {"target_id", d.layer}, {"args", args}}});
  };
  REQUIRE(range({{"colors", {{200, 30, 30}}}, {"fuzziness", 40}}).ok());
  CHECK_EQ(d.at(5, 5), 255);
  CHECK_EQ(d.at(25, 5), 255);
  CHECK_EQ(d.at(45, 5), 0);
  CHECK_EQ(d.at(90, 70), 0); // the white background is far from red
  REQUIRE(range({{"colors", {{200, 30, 30}}}, {"fuzziness", 20}}).ok());
  CHECK(std::abs(d.at(25, 5) - 69) <= 2);
  // Two samples: red and blue.
  REQUIRE(range({{"colors", {{200, 30, 30}, {30, 30, 200}}}, {"fuzziness", 10}}).ok());
  CHECK_EQ(d.at(45, 5), 255);
  CHECK_EQ(d.at(5, 5), 255);
  // Tonal ranges on the composite: white is a highlight, black a shadow.
  REQUIRE(range({{"range", "highlights"}}).ok());
  CHECK_EQ(d.at(90, 70), 255);
  CHECK_EQ(d.at(65, 5), 0);
  REQUIRE(range({{"range", "shadows"}}).ok());
  CHECK_EQ(d.at(65, 5), 255);
  CHECK_EQ(d.at(90, 70), 0);
  // The layer alone: transparent pixels are not selected even when white is sampled.
  Call layer_only = range({{"colors", {{0, 0, 0}}}, {"sample", "layer"}, {"fuzziness", 0}});
  REQUIRE(layer_only.ok());
  CHECK_EQ(d.at(65, 5), 255);
  CHECK_EQ(d.at(90, 70), 0);
  CHECK_EQ(range({{"range", "reds"}}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(range({{"colors", Json::array()}}).code(), std::string("INVALID_ARGUMENT"));
}
