#include "harness.hpp"
#include "service_env.hpp"

#include "editor/text/text_layout.hpp"

#include <cstring>
#include <string>
#include <vector>

using namespace editor;
using namespace service_env;

namespace {

using Bytes = std::vector<std::uint8_t>;

Json op(const std::string &name, const std::string &target, Json args = Json::object()) {
  return Json{{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

Json text_attr(const std::string &content, int x, int y) {
  return Json{{"content", content}, {"font", "Inter"}, {"size", 24},       {"color", {10, 20, 30}}, {"x", x}, {"y", y},
              {"align", "left"},    {"leading", 28.8}, {"antialias", true}};
}

Json rect(int x, int y, int w, int h) { return Json{{"x", x}, {"y", y}, {"w", w}, {"h", h}}; }

Bytes glyphs(int w, int h, std::uint8_t seed) {
  Bytes out(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < out.size(); i += 4) {
    out[i] = static_cast<std::uint8_t>(seed + i / 4);
    out[i + 1] = seed;
    out[i + 2] = static_cast<std::uint8_t>(255 - seed);
    out[i + 3] = static_cast<std::uint8_t>((i / 4) % 2 ? 255 : 128);
  }
  return out;
}

Json create_args(const Json &text, const Json &r) {
  return Json{{"name", "Title"}, {"text", text}, {"rect", r}, {"binary_index", 0}};
}

const Json *node(const Json &snap, const std::string &id) {
  for (const Json &n : snap["nodes"]) {
    if (n["id"] == id) {
      return &n;
    }
  }
  return nullptr;
}

std::size_t px(int w, int x, int y) { return (static_cast<std::size_t>(y) * w + x) * 4; }

struct Fixture {
  Env env;
  std::string doc;
  std::string bg;
  std::string text;
  Bytes pixels = glyphs(4, 3, 40);
  Call created;

  Fixture() {
    Json snap = env.create(20, 10, "transparent");
    doc = snap["document_id"];
    bg = snap["nodes"][0]["id"];
    created = env.commit(doc, 0, {op("text.create", "", create_args(text_attr("Hi", 3, 4), rect(2, 1, 4, 3)))},
                         Json::object(), pixels);
    if (created.ok()) {
      text = created.result()["affected"]["created"][0];
    }
  }
};

}

TEST(text_create_places_pixels_and_snapshot) {
  Fixture f;
  REQUIRE(f.created.ok());
  const Json &res = f.created.result();
  CHECK(res["affected"]["structure"].get<bool>());
  const Json *n = node(res["snapshot"], f.text);
  REQUIRE(n != nullptr);
  CHECK_EQ((*n)["kind"].get<std::string>(), std::string("text"));
  CHECK((*n)["text"] == text_attr("Hi", 3, 4));
  CHECK_EQ((*n)["name"].get<std::string>(), std::string("Title"));
  CHECK((*n)["bounds"] == rect(2, 1, 4, 3));
  const Json *base = node(res["snapshot"], f.bg);
  CHECK_EQ((*base)["kind"].get<std::string>(), std::string("raster"));
  CHECK(base->find("text") == base->end());
  Bytes layer = f.env.read_layer(f.doc, f.text);
  for (int y = 0; y < 10; ++y) {
    for (int x = 0; x < 20; ++x) {
      bool inside = x >= 2 && x < 6 && y >= 1 && y < 4;
      for (int k = 0; k < 4; ++k) {
        std::uint8_t want = inside ? f.pixels[px(4, x - 2, y - 1) + k] : 0;
        CHECK_EQ(layer[px(20, x, y) + k], want);
      }
    }
  }
}

TEST(text_create_clips_outside_canvas) {
  Env env;
  Json snap = env.create(8, 8, "transparent");
  std::string doc = snap["document_id"];
  Bytes pixels = glyphs(4, 4, 7);
  Call c = env.commit(doc, 0, {op("text.create", "", create_args(text_attr("A", -2, 6), rect(-2, 6, 4, 4)))},
                      Json::object(), pixels);
  REQUIRE(c.ok());
  std::string id = c.result()["affected"]["created"][0];
  CHECK(node(c.result()["snapshot"], id)->at("bounds") == rect(0, 6, 2, 2));
  Bytes layer = env.read_layer(doc, id);
  CHECK_EQ(layer[px(8, 0, 6)], pixels[px(4, 2, 0)]);
  CHECK_EQ(layer[px(8, 1, 7) + 3], pixels[px(4, 3, 1) + 3]);
  Json outside = {op("text.create", "", create_args(text_attr("B", 50, 50), rect(50, 50, 1, 1)))};
  Call warned = env.validate(doc, 1, outside, Bytes(4, 255));
  REQUIRE(warned.ok());
  CHECK_EQ(warned.result()["warnings"].size(), static_cast<std::size_t>(1));
  Call away = env.commit(doc, 1, outside, Json::object(), Bytes(4, 255));
  REQUIRE(away.ok());
  CHECK_EQ(away.result()["affected"]["created"].size(), static_cast<std::size_t>(1));
}

TEST(text_create_and_update_validate) {
  Fixture f;
  REQUIRE(f.created.ok());
  auto bad = [&](Json text, Json r, Bytes bin) {
    return f.env.commit(f.doc, 1, {op("text.create", "", create_args(text, r))}, Json::object(), bin).code();
  };
  const std::string inv = "INVALID_ARGUMENT";
  Bytes ok_bin = glyphs(2, 2, 1);
  CHECK_EQ(bad(text_attr("x", 0, 0), rect(0, 0, 2, 2), Bytes(15)), inv);
  CHECK_EQ(bad(text_attr("x", 0, 0), rect(0, 0, -1, 2), ok_bin), inv);
  for (const char *key : {"content", "font", "size", "color", "x", "y", "align", "leading", "antialias"}) {
    Json t = text_attr("x", 0, 0);
    t.erase(key);
    CHECK_EQ(bad(t, rect(0, 0, 2, 2), ok_bin), inv);
  }
  std::vector<std::pair<const char *, Json>> wrong = {
      {"content", 5},         {"font", nullptr}, {"size", 0},          {"size", -3},   {"color", {1, 2}},
      {"color", {1, 2, 256}}, {"x", "1"},        {"align", "justify"}, {"leading", 0}, {"antialias", 1},
      {"aa", "blurry"},       {"aa", 2}};
  for (const auto &w : wrong) {
    Json t = text_attr("x", 0, 0);
    t[w.first] = w.second;
    CHECK_EQ(bad(t, rect(0, 0, 2, 2), ok_bin), inv);
  }
  CHECK_EQ(f.env
               .commit(f.doc, 1,
                       {op("text.update", f.bg, {{"text", text_attr("x", 0, 0)}, {"rect", rect(0, 0, 2, 2)}})},
                       Json::object(), ok_bin)
               .code(),
           inv);
  CHECK_EQ(f.env.commit(f.doc, 1, {op("layer.rasterize", f.bg)}).code(), inv);
  CHECK_EQ(f.env.commit(f.doc, 1, {op("layer.rasterize", "nope")}).code(), std::string("NOT_FOUND"));
  CHECK_EQ(f.env.snapshot(f.doc)["revision"].get<int>(), 1);
  Json strong = text_attr("x", 0, 0);
  strong["aa"] = "strong";
  CHECK(f.env.commit(f.doc, 1, {op("text.create", "", create_args(strong, rect(0, 0, 2, 2)))}, Json::object(), ok_bin).ok());
}

TEST(text_warp_is_validated_and_kept) {
  Fixture f;
  REQUIRE(f.created.ok());
  Bytes bin = glyphs(2, 2, 1);
  auto with_warp = [](Json warp) {
    Json t = text_attr("x", 0, 0);
    t["warp"] = std::move(warp);
    return t;
  };
  const Json good{{"style", "flag"}, {"bend", 0.5}, {"horizontal", -0.2}, {"vertical", 0}, {"orientation", "vertical"}};
  const std::string inv = "INVALID_ARGUMENT";
  std::vector<Json> wrong = {Json(5),
                             Json{{"style", "spiral"}, {"bend", 0.5}, {"horizontal", 0}, {"vertical", 0}, {"orientation", "horizontal"}},
                             Json{{"style", "arc"}, {"bend", 2}, {"horizontal", 0}, {"vertical", 0}, {"orientation", "horizontal"}},
                             Json{{"style", "arc"}, {"bend", 0.5}, {"horizontal", 0}, {"vertical", 0}, {"orientation", "diagonal"}},
                             Json{{"style", "arc"}, {"bend", 0.5}, {"vertical", 0}, {"orientation", "horizontal"}}};
  for (const Json &w : wrong) {
    CHECK_EQ(f.env.commit(f.doc, 1, {op("text.create", "", create_args(with_warp(w), rect(0, 0, 2, 2)))}, Json::object(), bin).code(), inv);
  }
  Call made = f.env.commit(f.doc, 1, {op("text.create", "", create_args(with_warp(good), rect(0, 0, 2, 2)))}, Json::object(), bin);
  REQUIRE(made.ok());
  bool kept = false;
  for (const Json &n : made.result()["snapshot"]["nodes"]) {
    if (n.contains("text") && n["text"].contains("warp")) {
      kept = n["text"]["warp"] == good;
    }
  }
  CHECK(kept);
}

TEST(text_character_and_paragraph_attributes_are_validated_and_kept) {
  Fixture f;
  REQUIRE(f.created.ok());
  Bytes bin = glyphs(2, 2, 1);
  const std::string inv = "INVALID_ARGUMENT";
  auto commit = [&](const Json &t) {
    return f.env.commit(f.doc, 1, {op("text.create", "", create_args(t, rect(0, 0, 2, 2)))}, Json::object(), bin);
  };
  std::vector<std::pair<const char *, Json>> wrong = {
      {"kerning", "auto"}, {"kerning", -2000}, {"kerning", true}, {"h_scale", 0},       {"v_scale", 1001},
      {"caps", "title"},   {"caps", 1},        {"position", "up"}, {"ligatures", "yes"}, {"fractions", 1},
      {"indent_left", "1"}, {"space_after", 2.0e6}};
  for (const auto &w : wrong) {
    Json t = text_attr("x", 0, 0);
    t[w.first] = w.second;
    CHECK_EQ(commit(t).code(), inv);
    if (std::string(w.first).rfind("indent", 0) != 0 && std::string(w.first).rfind("space", 0) != 0) {
      Json r = text_attr("x", 0, 0);
      r["runs"] = Json::array({Json{{"length", 1}, {w.first, w.second}}});
      CHECK_EQ(commit(r).code(), inv);
    }
  }
  Json good = text_attr("xy", 0, 0);
  good["indent_left"] = 4;
  good["indent_first"] = -2;
  good["space_before"] = 6;
  good["runs"] = Json::array({Json{{"length", 1}, {"kerning", "optical"}, {"h_scale", 150}, {"caps", "small"}},
                              Json{{"length", 1}, {"kerning", -40}, {"position", "super"}, {"ligatures", false},
                                   {"dligatures", true}, {"contextual", false}, {"swash", true}, {"stylistic", true},
                                   {"titling", true}, {"ordinals", true}, {"fractions", true}, {"oldstyle", true}}});
  Call made = commit(good);
  REQUIRE(made.ok());
  bool kept = false;
  for (const Json &n : made.result()["snapshot"]["nodes"]) {
    if (n.contains("text") && n["text"].contains("runs")) {
      kept = n["text"] == good;
    }
  }
  CHECK(kept);
}

TEST(text_update_replaces_pixels_and_undoes) {
  Fixture f;
  REQUIRE(f.created.ok());
  Bytes before = f.env.read_layer(f.doc, f.text);
  Bytes next = glyphs(3, 2, 90);
  Json args{{"text", text_attr("Hello", 10, 6)}, {"rect", rect(10, 5, 3, 2)}, {"binary_index", 0}};
  Call up = f.env.commit(f.doc, 1, {op("text.update", f.text, args)}, Json::object(), next);
  REQUIRE(up.ok());
  const Json &aff = up.result()["affected"];
  CHECK(aff["structure"].get<bool>());
  REQUIRE(aff["rects"].size() == 1);
  CHECK_EQ(aff["rects"][0]["x"].get<int>(), 2);
  CHECK_EQ(aff["rects"][0]["y"].get<int>(), 1);
  CHECK_EQ(aff["rects"][0]["w"].get<int>(), 11);
  CHECK_EQ(aff["rects"][0]["h"].get<int>(), 6);
  const Json *n = node(up.result()["snapshot"], f.text);
  CHECK((*n)["text"] == text_attr("Hello", 10, 6));
  Bytes layer = f.env.read_layer(f.doc, f.text);
  CHECK_EQ(layer[px(20, 2, 1) + 3], 0);
  CHECK_EQ(layer[px(20, 11, 6)], next[px(3, 1, 1)]);
  Call same = f.env.commit(f.doc, 2, {op("text.update", f.text, args)}, Json::object(), next);
  REQUIRE(same.ok());
  CHECK(same.result()["affected"]["structure"].get<bool>());
  Call undo = f.env.call("edit.undo", {{"document_id", f.doc}, {"expected_revision", 3}});
  REQUIRE(undo.ok());
  Call undo2 = f.env.call("edit.undo", {{"document_id", f.doc}, {"expected_revision", 4}});
  REQUIRE(undo2.ok());
  CHECK(undo2.result()["affected"]["structure"].get<bool>());
  CHECK(node(undo2.result()["snapshot"], f.text)->at("text") == text_attr("Hi", 3, 4));
  CHECK(f.env.read_layer(f.doc, f.text) == before);
  Call redo = f.env.call("edit.redo", {{"document_id", f.doc}, {"expected_revision", 5}});
  REQUIRE(redo.ok());
  CHECK(node(redo.result()["snapshot"], f.text)->at("text") == text_attr("Hello", 10, 6));
  CHECK(f.env.read_layer(f.doc, f.text) == layer);
  CHECK_EQ(f.env.journal_lines(f.doc), static_cast<std::size_t>(7));
}

TEST(text_layer_refuses_pixel_ops) {
  Fixture f;
  REQUIRE(f.created.ok());
  Json stroke{{"tool", "brush"}, {"color", {0, 0, 0}}, {"size", 4}, {"dabs", {5, 5}}};
  std::vector<Json> ops = {
      op("stroke.apply", f.text, stroke),
      op("fill.apply", f.text, {{"color", {1, 2, 3, 255}}}),
      op("fill.flood", f.text, {{"x", 1}, {"y", 1}, {"color", {1, 2, 3, 255}}}),
      op("gradient.apply", f.text,
         {{"kind", "linear"},
          {"x0", 0},
          {"y0", 0},
          {"x1", 5},
          {"y1", 0},
          {"from", {0, 0, 0, 255}},
          {"to", {1, 1, 1, 0}}}),
      op("pixels.clear", f.text),
      op("adjust.apply", f.text, {{"kind", "invert"}}),
      op("layer.transform", f.text, {{"matrix", {1, 0, 0, 1, 2, 0}}, {"resample", "nearest"}}),
  };
  for (const Json &o : ops) {
    Call c = f.env.commit(f.doc, 1, {o});
    CHECK_EQ(c.code(), std::string("INVALID_ARGUMENT"));
    CHECK(c.response["error"]["message"].get<std::string>().find("rasterize the type layer first") !=
          std::string::npos);
  }
  Call sel = f.env.commit(f.doc, 1, {op("selection.set", "", {{"shape", {{"kind", "all"}}}})});
  REQUIRE(sel.ok());
  Call move = f.env.commit(f.doc, 2, {op("pixels.move", f.text, {{"dx", 1}, {"dy", 0}})});
  CHECK_EQ(move.code(), std::string("INVALID_ARGUMENT"));
  Call masked = f.env.commit(f.doc, 2, {op("mask.add", f.text, {{"from", "reveal_all"}})});
  REQUIRE(masked.ok());
  Json mstroke = stroke;
  mstroke["channel"] = "mask";
  CHECK(f.env.commit(f.doc, 3, {op("stroke.apply", f.text, mstroke)}).ok());
  CHECK(f.env.commit(f.doc, 4, {op("fill.apply", f.text, {{"color", {0, 0, 0, 255}}, {"channel", "mask"}})}).ok());
  CHECK(f.env.commit(f.doc, 5, {op("adjust.apply", f.text, {{"kind", "invert"}, {"channel", "mask"}})}).ok());
  CHECK(f.env.commit(f.doc, 6, {op("mask.enable", f.text, {{"enabled", false}})}).ok());
  CHECK_EQ(f.env.commit(f.doc, 7, {op("mask.apply", f.text)}).code(), std::string("INVALID_ARGUMENT"));
  CHECK(f.env.commit(f.doc, 7, {op("layer.opacity.set", f.text, {{"opacity", 0.5}})}).ok());
  CHECK(f.env.commit(f.doc, 8, {op("selection.from_alpha", f.text)}).ok());
}

TEST(text_rasterize_keeps_pixels) {
  Fixture f;
  REQUIRE(f.created.ok());
  Bytes before = f.env.read_layer(f.doc, f.text);
  Call r = f.env.commit(f.doc, 1, {op("layer.rasterize", f.text)});
  REQUIRE(r.ok());
  CHECK(r.result()["affected"]["structure"].get<bool>());
  CHECK(r.result()["affected"]["rects"].empty());
  const Json *n = node(r.result()["snapshot"], f.text);
  CHECK_EQ((*n)["kind"].get<std::string>(), std::string("raster"));
  CHECK(n->find("text") == n->end());
  CHECK(f.env.read_layer(f.doc, f.text) == before);
  CHECK(f.env.commit(f.doc, 2, {op("pixels.clear", f.text)}).ok());
  Call undo = f.env.call("edit.undo", {{"document_id", f.doc}, {"expected_revision", 3}});
  Call undo2 = f.env.call("edit.undo", {{"document_id", f.doc}, {"expected_revision", 4}});
  REQUIRE(undo2.ok());
  CHECK_EQ(node(undo2.result()["snapshot"], f.text)->at("kind").get<std::string>(), std::string("text"));
  CHECK(f.env.read_layer(f.doc, f.text) == before);
}

TEST(text_duplicate_translate_merge) {
  Fixture f;
  REQUIRE(f.created.ok());
  Call dup = f.env.commit(f.doc, 1, {op("layer.duplicate", f.text)});
  REQUIRE(dup.ok());
  std::string copy = dup.result()["affected"]["created"][0];
  const Json *cn = node(dup.result()["snapshot"], copy);
  CHECK_EQ((*cn)["kind"].get<std::string>(), std::string("text"));
  CHECK((*cn)["text"] == text_attr("Hi", 3, 4));
  Call moved = f.env.commit(f.doc, 2, {op("layer.translate", copy, {{"dx", 5}, {"dy", -1}})});
  REQUIRE(moved.ok());
  const Json *mn = node(moved.result()["snapshot"], copy);
  CHECK((*mn)["text"] == text_attr("Hi", 8, 3));
  CHECK((*mn)["bounds"] == rect(7, 0, 4, 3));
  CHECK(moved.result()["affected"]["structure"].get<bool>());
  Bytes upper = f.env.read_layer(f.doc, copy);
  Call merged = f.env.commit(f.doc, 3, {op("layer.merge_down", copy)});
  REQUIRE(merged.ok());
  const Json *ln = node(merged.result()["snapshot"], f.text);
  CHECK_EQ((*ln)["kind"].get<std::string>(), std::string("raster"));
  CHECK(ln->find("text") == ln->end());
  Bytes result = f.env.read_layer(f.doc, f.text);
  CHECK_EQ(result[px(20, 10, 2)], upper[px(20, 10, 2)]);
  Call undo = f.env.call("edit.undo", {{"document_id", f.doc}, {"expected_revision", 4}});
  REQUIRE(undo.ok());
  CHECK_EQ(node(undo.result()["snapshot"], f.text)->at("kind").get<std::string>(), std::string("text"));
}

TEST(text_merge_onto_raster_and_float_anchor) {
  Env env;
  Json snap = env.create(10, 10, "white");
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  Json t = text_attr("F", 0, 0);
  t["x"] = 1.25;
  Call c =
      env.commit(doc, 0, {op("text.create", "", create_args(t, rect(1, 1, 2, 2)))}, Json::object(), glyphs(2, 2, 3));
  REQUIRE(c.ok());
  std::string id = c.result()["affected"]["created"][0];
  Call m = env.commit(doc, 1, {op("layer.translate", id, {{"dx", 2}, {"dy", 0}})});
  REQUIRE(m.ok());
  CHECK_NEAR(node(m.result()["snapshot"], id)->at("text")["x"].get<double>(), 3.25, 1e-12);
  Call merged = env.commit(doc, 2, {op("layer.merge_down", id)});
  REQUIRE(merged.ok());
  CHECK_EQ(node(merged.result()["snapshot"], bg)->at("kind").get<std::string>(), std::string("raster"));
}

TEST(text_canvas_ops_move_anchor) {
  Fixture f;
  REQUIRE(f.created.ok());
  Call grown = f.env.commit(f.doc, 1, {op("canvas.resize", "", {{"width", 40}, {"height", 20}, {"anchor", {1, 0.5}}})});
  REQUIRE(grown.ok());
  const Json *n = node(grown.result()["snapshot"], f.text);
  CHECK((*n)["text"] == text_attr("Hi", 23, 9));
  CHECK((*n)["bounds"] == rect(22, 6, 4, 3));
  Call cropped = f.env.commit(f.doc, 2, {op("canvas.crop", "", rect(20, 5, 10, 10))});
  REQUIRE(cropped.ok());
  n = node(cropped.result()["snapshot"], f.text);
  CHECK((*n)["text"] == text_attr("Hi", 3, 4));
  CHECK_EQ((*n)["kind"].get<std::string>(), std::string("text"));
  Call undo = f.env.call("edit.undo", {{"document_id", f.doc}, {"expected_revision", 3}});
  REQUIRE(undo.ok());
  CHECK(node(undo.result()["snapshot"], f.text)->at("text") == text_attr("Hi", 23, 9));
}

TEST(text_image_resize_rasterizes) {
  Fixture f;
  REQUIRE(f.created.ok());
  Call r = f.env.commit(f.doc, 1, {op("image.resize", "", {{"width", 40}, {"height", 20}, {"resample", "nearest"}})});
  REQUIRE(r.ok());
  const Json *n = node(r.result()["snapshot"], f.text);
  CHECK_EQ((*n)["kind"].get<std::string>(), std::string("raster"));
  CHECK(n->find("text") == n->end());
  CHECK((*n)["bounds"] == rect(4, 2, 8, 6));
  Call undo = f.env.call("edit.undo", {{"document_id", f.doc}, {"expected_revision", 2}});
  REQUIRE(undo.ok());
  CHECK_EQ(node(undo.result()["snapshot"], f.text)->at("kind").get<std::string>(), std::string("text"));
}

TEST(text_multi_binary_framing) {
  Env env;
  Json snap = env.create(10, 10, "transparent");
  std::string doc = snap["document_id"];
  Bytes a = glyphs(2, 1, 11);
  Bytes b = glyphs(1, 2, 77);
  Bytes container;
  auto put32 = [&](std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      container.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
  };
  put32(2);
  put32(static_cast<std::uint32_t>(a.size()));
  container.insert(container.end(), a.begin(), a.end());
  put32(static_cast<std::uint32_t>(b.size()));
  container.insert(container.end(), b.begin(), b.end());
  Json first = create_args(text_attr("a", 0, 0), rect(0, 0, 1, 2));
  first["binary_index"] = 1;
  Json second = create_args(text_attr("b", 5, 5), rect(5, 5, 2, 1));
  Call c = env.commit(doc, 0, {op("text.create", "", first), op("text.create", "", second)}, Json::object(), container);
  REQUIRE(c.ok());
  REQUIRE(c.result()["affected"]["created"].size() == 2);
  std::string id1 = c.result()["affected"]["created"][0];
  std::string id2 = c.result()["affected"]["created"][1];
  CHECK_EQ(env.read_layer(doc, id1)[px(10, 0, 1)], b[4]);
  CHECK_EQ(env.read_layer(doc, id2)[px(10, 6, 5)], a[4]);
}

TEST(text_paragraph_fields_validate_and_round_trip) {
  Env env;
  Json snap = env.create(40, 30, "transparent");
  std::string doc = snap["document_id"];
  Json attr = text_attr("Wrapped words", 2, 2);
  attr["box"] = {{"w", 30}, {"h", 20}};
  attr["tracking"] = 150;
  attr["justify"] = true;
  Call c =
      env.commit(doc, 0, {op("text.create", "", create_args(attr, rect(0, 0, 4, 4)))}, Json::object(), glyphs(4, 4, 3));
  REQUIRE(c.ok());
  std::string id = c.result()["affected"]["created"][0];
  CHECK(node(c.result()["snapshot"], id)->at("text") == attr);
  for (const auto &[key, value] : std::vector<std::pair<const char *, Json>>{
           {"box", Json{{"w", 0}, {"h", 20}}}, {"box", Json::array({1, 2})}, {"tracking", 20000}, {"justify", "yes"}}) {
    Json bad = attr;
    bad[key] = value;
    CHECK_EQ(env.validate(doc, 1, {op("text.create", "", create_args(bad, rect(0, 0, 4, 4)))}, glyphs(4, 4, 3)).code(),
             std::string("INVALID_ARGUMENT"));
  }
}

namespace {

void use_test_fonts(Env &env) {
  const std::string here = __FILE__;
  env.kernel.typeset().set_font_dir(here.substr(0, here.rfind("/document/")) + "/fixtures/fonts");
}

Json noto(const std::string &content) {
  Json t = text_attr(content, 2, 30);
  t["font"] = "\"Noto Sans\"";
  return t;
}

}

TEST(text_create_without_pixels_is_shaped_by_the_worker) {
  Env env;
  use_test_fonts(env);
  Json snap = env.create(120, 50, "transparent");
  const std::string doc = snap["document_id"];
  Json t = noto(u8"Ab 中");
  t["runs"] = Json::array({Json{{"length", 1}, {"color", {255, 0, 0}}}, Json{{"length", 3}}});
  Call made = env.commit(doc, 0, {op("text.create", "", Json{{"name", "T"}, {"text", t}})});
  REQUIRE(made.ok());
  const std::string id = made.result()["affected"]["created"][0];
  const Json *n = node(made.result()["snapshot"], id);
  REQUIRE(n != nullptr);
  CHECK_EQ((*n)["text"]["runs"].size(), std::size_t{2});
  CHECK((*n)["bounds"]["w"].get<int>() > 30);
  Call laid = env.call("text.layout", {{"text", t}, {"raster", true}});
  REQUIRE(laid.ok());
  const Json &r = laid.result()["rect"];
  CHECK_EQ(laid.binary.size, static_cast<std::size_t>(r["w"].get<int>() * r["h"].get<int>() * 4));
  CHECK_EQ(laid.result()["carets"].size(), std::size_t{5});
  CHECK_EQ(laid.result()["lines"].size(), std::size_t{1});
  Call clipped = env.call("text.layout", {{"text", t}, {"raster", true}, {"clip", {{"x", 0}, {"y", 0}, {"w", 20}, {"h", 1000}}}});
  REQUIRE(clipped.ok());
  CHECK(clipped.result()["rect"]["x"].get<int>() + clipped.result()["rect"]["w"].get<int>() <= 20);
  CHECK(clipped.result()["rect"]["w"].get<int>() < r["w"].get<int>());
  Call no_pixels = env.call("text.layout", {{"text", t}});
  REQUIRE(no_pixels.ok());
  CHECK_EQ(no_pixels.binary.size, std::size_t{0});
}

TEST(text_runs_are_validated) {
  Env env;
  use_test_fonts(env);
  Json snap = env.create(40, 40, "transparent");
  const std::string doc = snap["document_id"];
  auto code = [&](Json runs) {
    Json t = noto("abc");
    t["runs"] = std::move(runs);
    return env.commit(doc, 0, {op("text.create", "", Json{{"name", "T"}, {"text", t}})}).code();
  };
  const std::string inv = "INVALID_ARGUMENT";
  CHECK_EQ(code(Json::array({Json{{"length", 2}}})), inv);
  CHECK_EQ(code(Json::array({Json{{"length", 3}, {"colour", {1, 2, 3}}}})), inv);
  CHECK_EQ(code(Json::array({Json{{"length", 3}, {"size", 0}}})), inv);
  CHECK_EQ(code(Json::array({Json{{"length", 0}}, Json{{"length", 3}}})), inv);
  CHECK_EQ(code(Json::array()), inv);
  CHECK_EQ(code(Json::array({Json{{"length", 1}}, Json{{"length", 2}, {"underline", true}}})), std::string());
  Json emoji = noto(u8"a\U0001F600");
  emoji["runs"] = Json::array({Json{{"length", 3}}});
  CHECK(env.commit(doc, 1, {op("text.create", "", Json{{"name", "E"}, {"text", emoji}})}).ok());
}

TEST(text_warped_without_pixels_is_refused) {
  Env env;
  use_test_fonts(env);
  Json snap = env.create(40, 40, "transparent");
  Json t = noto("w");
  t["warp"] = {{"style", "arc"}, {"bend", 0.5}, {"horizontal", 0}, {"vertical", 0}, {"orientation", "horizontal"}};
  CHECK_EQ(env.commit(snap["document_id"], 0, {op("text.create", "", Json{{"name", "W"}, {"text", t}})}).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(text_create_goes_inside_an_empty_group_with_parent) {
  Fixture f;
  REQUIRE(f.created.ok());
  Call g = f.env.commit(f.doc, 1, {op("layer.group", f.bg, Json{{"empty", true}})});
  REQUIRE(g.ok());
  std::string group;
  for (const Json &n : g.result()["snapshot"]["nodes"]) {
    if (n["kind"] == "group") {
      group = n["id"];
    }
  }
  REQUIRE(!group.empty());
  std::size_t at = 0;
  const Json nodes = g.result()["snapshot"]["nodes"];
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    if (nodes[i]["id"] == group) {
      at = i;
    }
  }
  Json args = create_args(text_attr("In", 3, 4), rect(2, 1, 4, 3));
  args["index"] = at;
  args["parent"] = group;
  Call c = f.env.commit(f.doc, 2, {op("text.create", "", args)}, Json::object(), f.pixels);
  REQUIRE(c.ok());
  const std::string made = c.result()["affected"]["created"][0];
  const Json *n = node(c.result()["snapshot"], made);
  REQUIRE(n != nullptr);
  CHECK_EQ((*n)["parent_id"].get<std::string>(), group);
  Json outside = create_args(text_attr("Out", 3, 4), rect(2, 1, 4, 3));
  outside["index"] = 0;
  outside["parent"] = group;
  CHECK(!f.env.commit(f.doc, 3, {op("text.create", "", outside)}, Json::object(), f.pixels).ok());
  Json bad = create_args(text_attr("Bad", 3, 4), rect(2, 1, 4, 3));
  bad["parent"] = f.text;
  CHECK(!f.env.commit(f.doc, 3, {op("text.create", "", bad)}, Json::object(), f.pixels).ok());
}

TEST(text_fonts_lists_families_with_styles_and_answers_from_the_cache) {
  Env env;
  use_test_fonts(env);
  Call first = env.call("text.fonts", Json::object());
  REQUIRE(first.ok());
  const Json &r = first.result();
  CHECK(r["source"] == "directory");
  CHECK(r["cached"] == false);
  CHECK(r["family_count"] == 3);
  CHECK(r["face_count"] == 4);
  REQUIRE(r["families"].size() == 3);
  const Json &plain = r["families"][1];
  CHECK(plain["family"] == "Noto Sans Plain");
  REQUIRE(plain["styles"].size() == 2);
  const Json &demi = plain["styles"][1];
  CHECK(demi["style"] == "Demi Bold");
  CHECK(demi["postscript"] == "NotoSansPlain-DemiBold");
  CHECK(demi["weight"] == 600);
  CHECK(demi["stretch"] == 100);
  CHECK(demi["italic"] == false);
  CHECK(demi["index"] == 0);
  const std::string file = demi["file"];
  CHECK(file.size() > 27 && file.compare(file.size() - 27, 27, "/NotoSansPlainDemi-Test.ttf") == 0);
  Call second = env.call("text.fonts", Json::object());
  REQUIRE(second.ok());
  CHECK(second.result()["cached"] == true);
  CHECK(second.result()["families"] == r["families"]);
  Call fresh = env.call("text.fonts", Json{{"refresh", true}});
  REQUIRE(fresh.ok());
  CHECK(fresh.result()["cached"] == false);
  CHECK_EQ(env.call("text.fonts", Json{{"refresh", "yes"}}).code(), std::string("INVALID_ARGUMENT"));

  Json t = noto("Hamburg");
  t["font"] = "\"Noto Sans Plain\"";
  Call regular = env.call("text.layout", {{"text", t}, {"raster", true}});
  t["font"] = "\"Noto Sans Plain\" Demi Bold";
  Call named = env.call("text.layout", {{"text", t}, {"raster", true}});
  t["font"] = "bold \"Noto Sans Plain\"";
  Call faux = env.call("text.layout", {{"text", t}, {"raster", true}});
  REQUIRE(regular.ok() && named.ok() && faux.ok());
  CHECK(named.result()["lines"] == regular.result()["lines"]);
  REQUIRE(named.binary.size == regular.binary.size);
  CHECK(std::memcmp(named.binary.bytes(), regular.binary.bytes(), named.binary.size) == 0);
  CHECK(faux.result()["rect"] != regular.result()["rect"] || faux.binary.size != regular.binary.size ||
        std::memcmp(faux.binary.bytes(), regular.binary.bytes(), faux.binary.size) != 0);
}
