#include "harness.hpp"
#include "service_env.hpp"

#include <string>
#include <vector>

using namespace editor;
using namespace service_env;

namespace {

Json op_of(const std::string &op, Json args, const std::string &target) {
  return Json{{"op", op}, {"target_id", target}, {"args", std::move(args)}};
}

std::vector<std::uint8_t> selection_bytes(Env &env, const std::string &doc) {
  Call c = env.call("selection.read", {{"document_id", doc}, {"rect", {{"x", 0}, {"y", 0}, {"w", 300}, {"h", 300}}}});
  return std::vector<std::uint8_t>(c.binary.bytes(), c.binary.bytes() + c.binary.size);
}

}

TEST(object_selection_ops_select_one_object_per_history_step) {
  Env env;
  Json snap = env.create(300, 300, "white");
  const std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  Json square{{"mode", "replace"}, {"shape", {{"kind", "rect"}, {"x", 100}, {"y", 100}, {"w", 100}, {"h", 100}}}};
  REQUIRE(env.commit(doc, 0, {op_of("selection.set", square, ""), op_of("fill.apply", {{"color", {200, 40, 40, 255}}}, bg),
                              op_of("selection.clear", Json::object(), "")})
              .ok());
  const std::size_t lines = env.journal_lines(doc);
  Json box{{"mode", "replace"}, {"sample", "layer"}, {"shape", {{"kind", "rect"}, {"x", 80}, {"y", 80}, {"w", 140}, {"h", 140}}}};
  Call obj = env.commit(doc, 1, {op_of("selection.object", box, bg)});
  REQUIRE(obj.ok());
  CHECK_EQ(env.journal_lines(doc), lines + 1);
  std::vector<std::uint8_t> sel = selection_bytes(env, doc);
  REQUIRE(sel.size() == static_cast<std::size_t>(300 * 300));
  int wrong = 0;
  for (int y = 0; y < 300; ++y) {
    for (int x = 0; x < 300; ++x) {
      const bool in = x >= 100 && x < 200 && y >= 100 && y < 200;
      const bool rim = x == 99 || x == 100 || x == 199 || x == 200 || y == 99 || y == 100 || y == 199 || y == 200;
      wrong += !rim && (sel[static_cast<std::size_t>(y) * 300 + x] >= 128) != in ? 1 : 0;
    }
  }
  CHECK_EQ(wrong, 0);
  Json sub{{"mode", "subtract"}, {"object_subtract", false}, {"shape", {{"kind", "rect"}, {"x", 0}, {"y", 0}, {"w", 150}, {"h", 300}}}};
  REQUIRE(env.commit(doc, 2, {op_of("selection.object", sub, bg)}).ok());
  sel = selection_bytes(env, doc);
  CHECK_EQ(static_cast<int>(sel[150 * 300 + 120]), 0);
  CHECK_EQ(static_cast<int>(sel[150 * 300 + 180]), 255);
  Call subject = env.commit(doc, 3, {op_of("selection.subject", {{"mode", "replace"}, {"hard_edge", true}}, bg)});
  REQUIRE(subject.ok());
  sel = selection_bytes(env, doc);
  CHECK_EQ(static_cast<int>(sel[150 * 300 + 150]), 255);
  CHECK_EQ(static_cast<int>(sel[20 * 300 + 20]), 0);
  CHECK_EQ(env.commit(doc, 4, {op_of("selection.subject", {{"backend", "model"}}, bg)}).code(), std::string("UNSUPPORTED"));
  Json ellipse{{"shape", {{"kind", "ellipse"}, {"x", 0}, {"y", 0}, {"w", 10}, {"h", 10}}}};
  CHECK_EQ(env.commit(doc, 4, {op_of("selection.object", ellipse, bg)}).code(), std::string("INVALID_ARGUMENT"));
  Call blank = env.commit(doc, 4, {op_of("layer.create", {{"name", "Empty"}}, "")});
  REQUIRE(blank.ok());
  const std::string empty = blank.result()["affected"]["created"][0];
  Call none = env.validate(doc, 5, {op_of("selection.object", box, empty)});
  REQUIRE(none.ok());
  CHECK_EQ(none.result()["warnings"].size(), static_cast<std::size_t>(1));
}
