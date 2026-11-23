#include "harness.hpp"
#include "service_env.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using namespace editor;
using namespace service_env;

namespace {

using Bytes = std::vector<std::uint8_t>;

Json sel_op(const std::string &op, Json args, const std::string &target = "") {
  return Json{{"op", op}, {"target_id", target}, {"args", std::move(args)}};
}

Json rect_args(const std::string &mode, int x, int y, int w, int h) {
  return Json{{"mode", mode}, {"shape", {{"kind", "rect"}, {"x", x}, {"y", y}, {"w", w}, {"h", h}}}};
}

Bytes read_sel(Env &env, const std::string &doc, Json *result = nullptr, const Json &rect = nullptr) {
  Json payload{{"document_id", doc}};
  if (!rect.is_null()) {
    payload["rect"] = rect;
  }
  Call c = env.call("selection.read", payload);
  if (result) {
    *result = c.result();
  }
  return Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size);
}

std::vector<Json> journal_records(Env &env, const std::string &doc) {
  std::ifstream in(env.journal.path_for(doc));
  std::vector<Json> out;
  std::string line;
  while (std::getline(in, line)) {
    out.push_back(Json::parse(line));
  }
  return out;
}

Json whole(int w, int h) { return Json{{"x", 0}, {"y", 0}, {"w", w}, {"h", h}}; }

}

TEST(service_selection_set_read_undo_redo) {
  Env env;
  Json snap = env.create(300, 200);
  std::string doc = snap["document_id"];
  CHECK(snap["selection"].is_null());
  Json r;
  Bytes none = read_sel(env, doc, &r);
  CHECK(none.empty());
  CHECK(r["rect"] == whole(0, 0));
  CHECK_EQ(r["format"].get<std::string>(), std::string("r8"));
  CHECK_EQ(r["stride"].get<int>(), 0);
  CHECK(read_sel(env, doc, &r, whole(300, 200)).empty());
  CHECK_EQ(r["rect"]["w"].get<int>(), 0);

  Call layer = env.commit(doc, 0, {{{"op", "layer.create"}, {"args", {{"name", "Ink"}}}}});
  REQUIRE(layer.ok());
  CHECK_EQ(layer.result()["affected"]["selection"].get<bool>(), false);
  std::string ink = layer.result()["affected"]["created"][0];

  Call set = env.commit(doc, 1, {sel_op("selection.set", rect_args("replace", 10, 20, 100, 50))});
  REQUIRE(set.ok());
  const Json &a1 = set.result()["affected"];
  CHECK_EQ(a1["selection"].get<bool>(), true);
  CHECK(a1["objects"].empty());
  CHECK(a1["rects"].empty());
  CHECK_EQ(a1["structure"].get<bool>(), false);
  const Json s1 = set.result()["snapshot"]["selection"];
  REQUIRE(s1.is_object());
  CHECK(s1["bounds"] == (Json{{"x", 10}, {"y", 20}, {"w", 100}, {"h", 50}}));
  std::uint64_t g1 = s1["generation"];
  CHECK(g1 > 0);
  Bytes b1 = read_sel(env, doc, &r);
  CHECK(r["rect"] == s1["bounds"]);
  CHECK_EQ(r["stride"].get<int>(), 100);
  CHECK_EQ(r["generation"].get<std::uint64_t>(), g1);
  CHECK_EQ(b1.size(), static_cast<std::size_t>(5000));
  CHECK(std::all_of(b1.begin(), b1.end(), [](std::uint8_t v) { return v == 255; }));
  Bytes part = read_sel(env, doc, &r, Json{{"x", -5}, {"y", 0}, {"w", 25}, {"h", 30}});
  CHECK(r["rect"] == whole(20, 30));
  CHECK_EQ(r["stride"].get<int>(), 20);
  REQUIRE(part.size() == 600);
  CHECK_EQ(static_cast<int>(part[19 * 20 + 15]), 0);
  CHECK_EQ(static_cast<int>(part[20 * 20 + 9]), 0);
  CHECK_EQ(static_cast<int>(part[20 * 20 + 10]), 255);
  CHECK_EQ(static_cast<int>(part[29 * 20 + 19]), 255);
  CHECK(read_sel(env, doc, &r, Json{{"x", 400}, {"y", 0}, {"w", 5}, {"h", 5}}).empty());
  CHECK_EQ(r["rect"]["w"].get<int>(), 0);

  Json ellipse{{"mode", "add"},
               {"shape", {{"kind", "ellipse"}, {"x", 90.5}, {"y", 30.25}, {"w", 80}, {"h", 60}}},
               {"antialias", true},
               {"feather", 4}};
  Call add = env.commit(doc, 2, {sel_op("selection.set", ellipse)});
  REQUIRE(add.ok());
  std::uint64_t g2 = add.result()["snapshot"]["selection"]["generation"];
  CHECK(g2 > g1);
  Bytes b2 = read_sel(env, doc, &r);
  Json bounds2 = r["rect"];
  CHECK(bounds2["w"].get<int>() > 100);

  Call fill = env.commit(doc, 3, {{{"op", "fill.apply"}, {"target_id", ink}, {"args", {{"color", {255, 0, 0, 255}}}}}});
  REQUIRE(fill.ok());
  CHECK_EQ(fill.result()["affected"]["selection"].get<bool>(), false);
  CHECK_EQ(fill.result()["snapshot"]["selection"]["generation"].get<std::uint64_t>(), g2);
  const Json &fr = fill.result()["affected"]["rects"][0];
  CHECK(fr["x"] == bounds2["x"] && fr["y"] == bounds2["y"] && fr["w"] == bounds2["w"] && fr["h"] == bounds2["h"]);
  Bytes inkpx = env.read_layer(doc, ink);
  Bytes full = read_sel(env, doc, nullptr, whole(300, 200));
  REQUIRE(full.size() == 60000);
  int wrong = 0;
  for (std::size_t i = 0; i < full.size(); ++i) {
    wrong += inkpx[i * 4 + 3] != full[i] ? 1 : 0;
    wrong += full[i] != 0 && inkpx[i * 4] != 255 ? 1 : 0;
  }
  CHECK_EQ(wrong, 0);

  Call u1 = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 4}});
  REQUIRE(u1.ok());
  CHECK_EQ(u1.result()["affected"]["selection"].get<bool>(), false);
  Call u2 = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 5}});
  REQUIRE(u2.ok());
  CHECK_EQ(u2.result()["affected"]["selection"].get<bool>(), true);
  std::uint64_t g3 = u2.result()["snapshot"]["selection"]["generation"];
  CHECK(g3 > g2);
  CHECK(u2.result()["snapshot"]["selection"]["bounds"] == s1["bounds"]);
  CHECK(read_sel(env, doc, &r) == b1);
  CHECK_EQ(r["generation"].get<std::uint64_t>(), g3);
  Call r1 = env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 6}});
  REQUIRE(r1.ok());
  CHECK_EQ(r1.result()["affected"]["selection"].get<bool>(), true);
  std::uint64_t g4 = r1.result()["snapshot"]["selection"]["generation"];
  CHECK(g4 > g3);
  CHECK(read_sel(env, doc) == b2);

  Call clear = env.commit(doc, 7, {sel_op("selection.clear", Json::object())});
  REQUIRE(clear.ok());
  CHECK(clear.result()["snapshot"]["selection"].is_null());
  CHECK_EQ(clear.result()["affected"]["selection"].get<bool>(), true);
  CHECK(read_sel(env, doc, &r).empty());
  CHECK(r["generation"].get<std::uint64_t>() > g4);
  Call back = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 8}});
  REQUIRE(back.ok());
  CHECK(read_sel(env, doc) == b2);

  std::vector<Json> records = journal_records(env, doc);
  REQUIRE(records.size() == 10);
  CHECK(records[0]["snapshot"]["selection"].is_null());
  CHECK(!records[1].contains("selection"));
  const Json &js = records[2]["selection"];
  CHECK_EQ(js["generation"].get<std::uint64_t>(), g1);
  CHECK(js["bounds"] == s1["bounds"]);
  CHECK_EQ(js["tiles"].size(), static_cast<std::size_t>(1));
  CHECK(js["tiles"][0]["sha256"].is_string());
  CHECK_EQ(js["tiles"][0]["sha256"].get<std::string>().size(), static_cast<std::size_t>(64));
  CHECK(!records[4].contains("selection"));
  CHECK_EQ(records[6]["kind"].get<std::string>(), std::string("undo"));
  CHECK(records[6]["selection"].is_object());
  CHECK(records[8].contains("selection") && records[8]["selection"].is_null());
  CHECK(records[9]["selection"].is_object());
}

TEST(service_selection_ops_masking_and_resize) {
  Env env;
  Json snap = env.create(300, 300);
  std::string doc = snap["document_id"];
  Call layer = env.commit(doc, 0, {{{"op", "layer.create"}, {"args", {{"name", "Ink"}}}}});
  std::string ink = layer.result()["affected"]["created"][0];
  REQUIRE(env.commit(doc, 1, {sel_op("selection.set", rect_args("replace", 0, 0, 150, 300))}).ok());
  Bytes before = env.read_layer(doc, ink);
  Json stroke{{"op", "stroke.apply"},
              {"target_id", ink},
              {"args",
               {{"tool", "brush"},
                {"color", {0, 0, 255}},
                {"size", 60},
                {"hardness", 0.5},
                {"dabs", {20.0, 150.0, 280.0, 150.0}}}}};
  Call painted = env.commit(doc, 2, {stroke});
  REQUIRE(painted.ok());
  const Json &pr = painted.result()["affected"]["rects"][0];
  CHECK(pr["x"] == 0 && pr["w"] == 51);
  Bytes after = env.read_layer(doc, ink);
  int right_changed = 0;
  int left_changed = 0;
  for (int y = 0; y < 300; ++y) {
    for (int x = 0; x < 300; ++x) {
      std::size_t i = (static_cast<std::size_t>(y) * 300 + x) * 4;
      bool diff = std::memcmp(before.data() + i, after.data() + i, 4) != 0;
      (x < 150 ? left_changed : right_changed) += diff ? 1 : 0;
    }
  }
  CHECK_EQ(right_changed, 0);
  CHECK(left_changed > 1000);

  Call from_alpha = env.commit(doc, 3, {sel_op("selection.from_alpha", {{"mode", "replace"}}, ink)});
  REQUIRE(from_alpha.ok());
  CHECK(from_alpha.result()["affected"]["objects"].empty());
  Bytes alpha_sel = read_sel(env, doc, nullptr, whole(300, 300));
  int mism = 0;
  for (std::size_t i = 0; i < alpha_sel.size(); ++i) {
    mism += alpha_sel[i] != after[i * 4 + 3] ? 1 : 0;
  }
  CHECK_EQ(mism, 0);

  Json wand{{"x", 5}, {"y", 5}, {"tolerance", 0}, {"contiguous", true}, {"sample", "composite"}, {"mode", "replace"}};
  Call w = env.commit(doc, 4, {sel_op("selection.wand", wand, ink)});
  REQUIRE(w.ok());
  CHECK(w.result()["affected"]["objects"].empty());
  Json r;
  Bytes wb = read_sel(env, doc, &r);
  CHECK(r["rect"] == whole(300, 300));
  CHECK_EQ(static_cast<int>(wb[150 * 300 + 20]), 0);
  CHECK_EQ(static_cast<int>(wb[150 * 300 + 280]), 255);

  REQUIRE(env.commit(doc, 5,
                     {sel_op("selection.set", rect_args("replace", 10, 10, 20, 20)),
                      sel_op("selection.translate", {{"dx", 100}, {"dy", -5}}),
                      sel_op("selection.invert", Json::object()), sel_op("selection.invert", Json::object())})
              .ok());
  read_sel(env, doc, &r);
  CHECK(r["rect"] == (Json{{"x", 110}, {"y", 5}, {"w", 20}, {"h", 20}}));
  REQUIRE(env.commit(doc, 6, {sel_op("selection.feather", {{"radius", 6}})}).ok());
  read_sel(env, doc, &r);
  CHECK(r["rect"]["w"].get<int>() > 20);

  Json grow{
      {"op", "canvas.resize"}, {"target_id", ""}, {"args", {{"width", 400}, {"height", 300}, {"anchor", {0, 0}}}}};
  Call grown = env.commit(doc, 7, {grow});
  REQUIRE(grown.ok());
  // The selection follows the canvas (anchored top-left: same place, larger grid).
  CHECK(grown.result()["snapshot"]["selection"].is_object());
  CHECK_EQ(grown.result()["affected"]["selection"].get<bool>(), true);
  Json kept_rect = r["rect"];
  read_sel(env, doc, &r);
  CHECK(r["rect"] == kept_rect);
  Call undo = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 8}});
  REQUIRE(undo.ok());
  CHECK(undo.result()["snapshot"]["selection"].is_object());
  CHECK_EQ(undo.result()["affected"]["selection"].get<bool>(), true);
  Json same{
      {"op", "canvas.resize"}, {"target_id", ""}, {"args", {{"width", 300}, {"height", 300}, {"anchor", {0, 0}}}}};
  Call kept = env.commit(doc, 9, {same});
  REQUIRE(kept.ok());
  CHECK(kept.result()["snapshot"]["selection"].is_object());
  CHECK_EQ(kept.result()["affected"]["selection"].get<bool>(), false);
  Json shrink{
      {"op", "image.resize"}, {"target_id", ""}, {"args", {{"width", 150}, {"height", 150}, {"resample", "bilinear"}}}};
  Call shrunk = env.commit(doc, 10, {shrink});
  REQUIRE(shrunk.ok());
  // Image Size scales the selection with the pixels.
  CHECK(shrunk.result()["snapshot"]["selection"].is_object());
  read_sel(env, doc, &r);
  CHECK(r["rect"]["x"].get<int>() < kept_rect["x"].get<int>());
  REQUIRE(env.commit(doc, 11, {sel_op("selection.clear", Json::object())}).ok());
  std::uint64_t rev = 12;

  auto rejected = [&](Json ops, const std::string &code) {
    Call c = env.commit(doc, rev, std::move(ops));
    CHECK_EQ(c.code(), code);
  };
  rejected({sel_op("selection.feather", {{"radius", 5}})}, "INVALID_ARGUMENT");
  REQUIRE(env.commit(doc, rev, {sel_op("selection.set", {{"shape", {{"kind", "all"}}}})}).ok());
  ++rev;
  std::size_t lines = env.journal_lines(doc);
  Bytes all_bytes = read_sel(env, doc);
  CHECK_EQ(all_bytes.size(), static_cast<std::size_t>(150 * 150));
  rejected({sel_op("selection.clear", Json::object()), sel_op("selection.feather", {{"radius", 0}})},
           "INVALID_ARGUMENT");
  rejected({sel_op("selection.feather", {{"radius", 251}})}, "INVALID_ARGUMENT");
  rejected({sel_op("selection.set", {{"shape", {{"kind", "polygon"}, {"points", {0, 0, 5, 5}}}}})}, "INVALID_ARGUMENT");
  rejected({sel_op("selection.set", rect_args("replace", 0, 0, 0, 5))}, "INVALID_ARGUMENT");
  rejected({sel_op("selection.set", rect_args("xor", 0, 0, 5, 5))}, "INVALID_ARGUMENT");
  rejected({sel_op("selection.set", {{"shape", {{"kind", "star"}}}})}, "INVALID_ARGUMENT");
  rejected({sel_op("selection.set", {{"shape", {{"kind", "all"}}}, {"feather", 300}})}, "INVALID_ARGUMENT");
  rejected({sel_op("selection.wand", {{"x", 150}, {"y", 0}}, ink)}, "INVALID_ARGUMENT");
  rejected({sel_op("selection.from_alpha", Json::object(), "L999")}, "NOT_FOUND");
  CHECK_EQ(env.journal_lines(doc), lines);
  CHECK(read_sel(env, doc) == all_bytes);
  CHECK_EQ(env.snapshot(doc)["revision"].get<std::uint64_t>(), rev);

  Json tx{{"transaction_id", "v1"},
          {"expected_revision", rev},
          {"origin", "human"},
          {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
          {"operations",
           {sel_op("selection.clear", Json::object()), sel_op("selection.clear", Json::object()),
            sel_op("selection.translate", {{"dx", 1}, {"dy", 0}})}}};
  Call v = env.call("edit.validate", {{"document_id", doc}, {"transaction", tx}});
  REQUIRE(v.ok());
  CHECK_EQ(v.result()["warnings"].size(), static_cast<std::size_t>(2));
  CHECK(read_sel(env, doc) == all_bytes);

  Call caps = env.call("capabilities.list", Json::object());
  int ops = 0;
  for (const Json &op : caps.result()["ops"]) {
    std::string name = op;
    ops += name.rfind("selection.", 0) == 0 ? 1 : 0;
  }
  CHECK_EQ(ops, 14);
  bool method = false;
  for (const Json &m : caps.result()["methods"]) {
    method = method || m == "selection.read";
  }
  CHECK(method);
  Call hs = env.call("session.handshake", {{"protocol_versions", {"1.0"}}});
  bool feature = false;
  for (const Json &f : hs.result()["capabilities"]) {
    feature = feature || f == "selection";
  }
  CHECK(feature);
}

TEST(selection_commit_hashes_shared_uniform_tiles_once) {
  Env env;
  Json snap = env.create(1024, 1024, "transparent");
  std::string doc = snap["document_id"];
  Json all{{"mode", "replace"}, {"shape", {{"kind", "all"}}}, {"antialias", false}, {"feather", 0}};
  Call sel = env.commit(doc, 0, {{{"op", "selection.set"}, {"target_id", ""}, {"args", all}}});
  REQUIRE(sel.ok());
  CHECK_EQ(sel.result()["snapshot"]["selection"]["bounds"]["w"].get<int>(), 1024);
}
