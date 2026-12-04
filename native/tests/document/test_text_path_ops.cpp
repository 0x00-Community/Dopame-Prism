#include "harness.hpp"
#include "service_env.hpp"

#include <string>

using namespace editor;
using namespace service_env;

namespace {

Json op(const std::string &name, const std::string &target, Json args = Json::object()) {
  return Json{{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

void use_test_fonts(Env &env) {
  const std::string here = __FILE__;
  env.kernel.typeset().set_font_dir(here.substr(0, here.rfind("/document/")) + "/fixtures/fonts");
}

Json corner(double x, double y) { return Json::array({x, y, x, y, x, y}); }

Json line(double x0, double y0, double x1, double y1) {
  return Json::array({Json{{"closed", false}, {"anchors", Json::array({corner(x0, y0), corner(x1, y1)})}}});
}

Json square(double x, double y, double w) {
  return Json::array({Json{{"closed", true},
                           {"anchors", Json::array({corner(x, y), corner(x + w, y), corner(x + w, y + w), corner(x, y + w)})}}});
}

Json path_text(const std::string &content, const std::string &mode, Json subpaths) {
  return Json{{"content", content}, {"font", "\"Noto Sans\""}, {"size", 16},  {"color", {0, 0, 0}},
              {"x", 10},            {"y", 40},                 {"align", "left"}, {"leading", 19.2},
              {"antialias", true},  {"path", Json{{"mode", mode}, {"subpaths", std::move(subpaths)}, {"start", 0}}}};
}

const Json *node(const Json &snap, const std::string &id) {
  for (const Json &n : snap["nodes"]) {
    if (n["id"] == id) {
      return &n;
    }
  }
  return nullptr;
}

const Json *path_of(const Json &snap, const std::string &id) {
  for (const Json &p : snap["paths"]) {
    if (p["id"] == id) {
      return &p;
    }
  }
  return nullptr;
}

}

TEST(text_path_layer_lists_its_type_path_and_reflows_when_it_is_edited) {
  Env env;
  use_test_fonts(env);
  const Json snap = env.create(200, 120, "transparent");
  const std::string doc = snap["document_id"];
  Call made = env.commit(doc, 0, {op("text.create", "", Json{{"name", "On"}, {"text", path_text("Along", "on", line(10, 40, 190, 40))}})});
  REQUIRE(made.ok());
  const std::string id = made.result()["affected"]["created"][0];
  const Json *tp = path_of(made.result()["snapshot"], "tp:" + id);
  REQUIRE(tp != nullptr);
  CHECK_EQ((*tp)["type_path"].get<std::string>(), id);
  CHECK_EQ((*tp)["name"].get<std::string>(), std::string("On Type Path"));
  const Json before = node(made.result()["snapshot"], id)->at("bounds");
  CHECK(before["y"].get<int>() < 40 && before["y"].get<int>() + before["h"].get<int>() >= 40);
  Call edited = env.commit(doc, 1, {op("path.set", "", Json{{"path_id", "tp:" + id}, {"subpaths", line(10, 90, 190, 90)}})});
  REQUIRE(edited.ok());
  const Json *n = node(edited.result()["snapshot"], id);
  CHECK_EQ((*n)["text"]["path"]["subpaths"][0]["anchors"][0][1].get<double>(), 90.0);
  CHECK((*n)["bounds"]["y"].get<int>() > 60);
  CHECK_EQ(env.commit(doc, 2, {op("path.delete", "", Json{{"path_id", "tp:" + id}})}).code(), std::string("INVALID_ARGUMENT"));
  Call moved = env.commit(doc, 2, {op("layer.translate", id, {{"dx", 5}, {"dy", -10}})});
  REQUIRE(moved.ok());
  const Json &anchor = node(moved.result()["snapshot"], id)->at("text")["path"]["subpaths"][0]["anchors"][0];
  CHECK_EQ(anchor[0].get<double>(), 15.0);
  CHECK_EQ(anchor[1].get<double>(), 80.0);
  CHECK_EQ(anchor[5].get<double>(), 80.0);
  Call undo = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 3}});
  REQUIRE(undo.ok());
  CHECK_EQ(node(undo.result()["snapshot"], id)->at("text")["path"]["subpaths"][0]["anchors"][0][1].get<double>(), 90.0);
}

TEST(text_path_specs_are_validated) {
  Env env;
  use_test_fonts(env);
  const Json snap = env.create(100, 100, "transparent");
  const std::string doc = snap["document_id"];
  auto code = [&](Json text) {
    return env.commit(doc, 0, {op("text.create", "", Json{{"name", "T"}, {"text", std::move(text)}})}).code();
  };
  const std::string inv = "INVALID_ARGUMENT";
  Json open_in = path_text("x", "in", line(0, 0, 50, 50));
  CHECK_EQ(code(open_in), inv);
  Json two = path_text("x", "on", line(0, 0, 50, 50));
  two["path"]["subpaths"].push_back(two["path"]["subpaths"][0]);
  CHECK_EQ(code(two), inv);
  Json bad_mode = path_text("x", "around", line(0, 0, 50, 50));
  CHECK_EQ(code(bad_mode), inv);
  Json extra = path_text("x", "on", line(0, 0, 50, 50));
  extra["path"]["offset"] = 3;
  CHECK_EQ(code(extra), inv);
  Json boxed = path_text("x", "in", square(0, 0, 50));
  boxed["box"] = {{"w", 10}, {"h", 10}};
  CHECK_EQ(code(boxed), inv);
  Json warped = path_text("x", "on", line(0, 0, 50, 50));
  warped["warp"] = {{"style", "arc"}, {"bend", 0.5}, {"horizontal", 0}, {"vertical", 0}, {"orientation", "horizontal"}};
  CHECK_EQ(code(warped), inv);
  Json vertical_in = path_text("x", "in", square(0, 0, 50));
  vertical_in["vertical"] = true;
  CHECK_EQ(code(vertical_in), std::string("UNSUPPORTED"));
  Json negative = path_text("x", "on", line(0, 0, 50, 50));
  negative["path"]["start"] = -1;
  CHECK_EQ(code(negative), inv);
  Json fine = path_text("Inside", "in", square(10, 10, 80));
  fine["path"]["flip"] = true;
  Call ok = env.commit(doc, 0, {op("text.create", "", Json{{"name", "In"}, {"text", fine}})});
  REQUIRE(ok.ok());
  const std::string id = ok.result()["affected"]["created"][0];
  const Json &kept = node(ok.result()["snapshot"], id)->at("text")["path"];
  CHECK_EQ(kept["mode"].get<std::string>(), std::string("in"));
  CHECK(kept["flip"].get<bool>());
  CHECK(node(ok.result()["snapshot"], id)->at("bounds")["w"].get<int>() > 20);
  Call laid = env.call("text.layout", {{"text", fine}});
  REQUIRE(laid.ok());
  CHECK(!laid.result()["overflow"].get<bool>());
  CHECK(laid.result().find("path_carets") == laid.result().end());
  Call on = env.call("text.layout", {{"text", path_text("On", "on", line(0, 50, 100, 50))}});
  REQUIRE(on.ok());
  CHECK_EQ(on.result()["path_carets"].size(), std::size_t{9});
  CHECK_EQ(on.result()["path_length"].get<double>(), 100.0);
}
