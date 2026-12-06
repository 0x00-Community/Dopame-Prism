#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/hex.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/psd/psd_text.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "editor/text/text_layout.hpp"
#include "../../../src/document/psd/psd_text_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;

ThreadPool &tpool() {
  static ThreadPool p(4);
  return p;
}

std::string fixtures() {
  const std::string here = __FILE__;
  return here.substr(0, here.rfind("/document/")) + "/fixtures/";
}

Bytes fixture(const std::string &name) {
  std::ifstream in(fixtures() + name, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void use_test_fonts(Env &env) { env.kernel.typeset().set_font_dir(fixtures() + "fonts"); }

template <typename Caller>
std::string upload(Caller &env, const Bytes &bytes) {
  Call b = env.call("asset.begin", {{"name", "in.psd"}, {"size", bytes.size()}, {"chunk_bytes", kMinChunkBytes}});
  if (!b.ok()) {
    return "";
  }
  std::string id = b.result()["asset_id"];
  for (std::size_t at = 0; at < bytes.size(); at += kMinChunkBytes) {
    const Bytes part(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                     bytes.begin() + static_cast<std::ptrdiff_t>(std::min(bytes.size(), at + kMinChunkBytes)));
    env.call("asset.chunk", {{"asset_id", id}, {"offset", at}, {"sha256", to_hex(sha256(part.data(), part.size()))}},
             part);
  }
  env.call("asset.commit", {{"asset_id", id}});
  return id;
}

template <typename Caller>
Bytes exported(Caller &env, const std::string &doc, Json *report = nullptr) {
  Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  Bytes file;
  if (!out.ok()) {
    return file;
  }
  if (report) {
    *report = out.result()["export_report"];
  }
  const std::size_t size = out.result()["size"];
  for (std::size_t at = 0; at < size; at += 300000) {
    Call r = env.call("asset.read", {{"asset_id", out.result()["asset_id"]}, {"offset", at}, {"length", 300000}});
    file.insert(file.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
  }
  return file;
}

PsdDocument parsed(const Bytes &file) {
  PsdDocument psd;
  std::string error;
  CHECK(read_psd(file.data(), file.size(), psd, error, tpool()));
  return psd;
}

const PsdBlock *block(const std::vector<PsdBlock> &blocks, const std::string &key) {
  for (const PsdBlock &b : blocks) {
    if (b.key == key) {
      return &b;
    }
  }
  return nullptr;
}

bool mentions(const Json &list, const std::string &text) {
  for (const Json &line : list) {
    if (line.get<std::string>().find(text) != std::string::npos) {
      return true;
    }
  }
  return false;
}

const Json *node_named(const Json &nodes, const std::string &name) {
  for (const Json &n : nodes) {
    if (n["name"] == name) {
      return &n;
    }
  }
  return nullptr;
}

bool near(const Json &v, double want, double tol = 1e-3) { return v.is_number() && std::fabs(v.get<double>() - want) <= tol; }

Json op(const std::string &name, const std::string &target, Json args = Json::object()) {
  return Json{{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

Bytes layer_bytes(const PsdLayer &l, int w, int h) {
  Bytes want(static_cast<std::size_t>(w) * h * 4, 0);
  for (int y = 0; y < l.pixels.h; ++y) {
    std::copy(l.rgba.begin() + static_cast<std::ptrdiff_t>(y) * l.pixels.w * 4,
              l.rgba.begin() + static_cast<std::ptrdiff_t>(y + 1) * l.pixels.w * 4,
              want.begin() + (static_cast<std::ptrdiff_t>(l.pixels.y + y) * w + l.pixels.x) * 4);
  }
  return want;
}

Bytes engine_bytes(const PsdBlock &tysh) {
  std::size_t pos = 2 + 48 + 2 + 4;
  Descriptor d;
  std::string error;
  CHECK(read_descriptor(tysh.data.data(), tysh.data.size(), pos, d, error));
  return hex_decode(d["EngineData"]["_hex"].get<std::string>());
}

}

TEST(engine_data_parses_every_value_kind_and_writes_back_the_same_tree) {
  static const char raw[] = "\n\n<<\n\t/A 12\n\t/B -.5\n\t/C true\n\t/D false\n\t/E [ 1 2.0 /Nm ]\n\t/F (\xFE\xFF\x00H\x00\\(\x00\\)\x00\\\\)"
                           "\n\t/G\n\t<<\n\t\t/0 (raw)\n\t\t/H [\n\t\t\t<<\n\t\t\t\t/I 3\n\t\t\t>>\n\t\t]\n\t>>\n>>\n";
  const std::string text(raw, sizeof raw - 1);
  Descriptor d;
  std::string error;
  REQUIRE(parse_engine_data(reinterpret_cast<const std::uint8_t *>(text.data()), text.size(), d, error));
  CHECK(d["A"].is_number_integer() && d["A"] == 12);
  CHECK(d["B"].is_number_float() && d["B"].get<double>() == -0.5);
  CHECK(d["C"] == true);
  CHECK(d["D"] == false);
  CHECK(d["E"][1].is_number_float());
  CHECK(d["E"][2]["_name"] == "Nm");
  CHECK(d["F"] == "H()\\");
  CHECK(d["G"]["0"]["_bytes"] == "726177");
  CHECK(d["G"]["H"][0]["I"] == 3);
  const Bytes written = write_engine_data(d);
  CHECK(std::string(written.begin(), written.end()) == text);
  Descriptor again;
  REQUIRE(parse_engine_data(written.data(), written.size(), again, error));
  CHECK(again == d);
  const std::string broken = "<< /A (unterminated";
  CHECK(!parse_engine_data(reinterpret_cast<const std::uint8_t *>(broken.data()), broken.size(), d, error));
  CHECK(error.find("unterminated") != std::string::npos);
}

TEST(engine_data_from_photoshop_reads_and_rewrites_to_the_same_tree) {
  for (const char *name : {"psd-tools-type-layer.psd", "psd-tools-text.psd"}) {
    const PsdDocument psd = parsed(fixture(name));
    const PsdBlock *tysh = nullptr;
    for (const PsdLayer &l : psd.layers) {
      tysh = tysh ? tysh : block(l.kept, "TySh");
    }
    REQUIRE(tysh != nullptr);
    const Bytes engine = engine_bytes(*tysh);
    Descriptor d;
    std::string error;
    REQUIRE(parse_engine_data(engine.data(), engine.size(), d, error));
    CHECK(d["EngineDict"]["StyleRun"]["RunArray"].is_array());
    CHECK(d["ResourceDict"]["FontSet"][0]["Name"] == "ArialMT");
    const Bytes rewritten = write_engine_data(d);
    Descriptor again;
    REQUIRE(parse_engine_data(rewritten.data(), rewritten.size(), again, error));
    CHECK(again == d);
  }
}

TEST(psd_type_layer_from_photoshop_opens_as_editable_text_with_its_pixels_and_saves_unchanged) {
  Env env;
  use_test_fonts(env);
  const Bytes file = fixture("psd-tools-type-layer.psd");
  REQUIRE(!file.empty());
  const PsdDocument original = parsed(file);
  Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
  REQUIRE(opened.ok());
  const Json &report = opened.result()["import_report"];
  CHECK(mentions(report["preserved"], "1 type layers with their text"));
  CHECK(!mentions(report["degraded"], "imported as pixels"));
  const Json *layer = node_named(opened.result()["nodes"], "A");
  REQUIRE(layer != nullptr);
  CHECK((*layer)["kind"] == "text");
  const Json &t = (*layer)["text"];
  CHECK(t["content"] == "A");
  CHECK(t["font"] == "\"Arial\"");
  CHECK(near(t["size"], 30.0));
  CHECK(t["color"] == Json::array({255, 0, 0}));
  CHECK(near(t["tracking"], 15.0));
  CHECK(t["align"] == "center");
  CHECK(t["aa"] == "strong");
  CHECK(near(t["x"], 0.0));
  CHECK(near(t["y"], 4.978787878787878, 1e-9));
  CHECK(near(t["box"]["w"], 32.0));
  CHECK(near(t["box"]["h"], 28.02122));
  CHECK(near(t["leading"], 52.5));
  REQUIRE(t.contains("runs"));
  CHECK_EQ(t["runs"].size(), std::size_t{1});
  CHECK(t["runs"][0]["length"] == 1);
  CHECK(near(t["runs"][0]["baseline_shift"], -0.59346));
  CHECK(mentions(report["degraded"], "font ArialMT is not installed"));

  const std::string doc = opened.result()["document_id"];
  const PsdLayer *pl = nullptr;
  for (const PsdLayer &l : original.layers) {
    pl = l.name == "A" ? &l : pl;
  }
  REQUIRE(pl != nullptr);
  CHECK(env.read_layer(doc, (*layer)["id"]) == layer_bytes(*pl, original.width, original.height));

  Json saved;
  const PsdDocument back = parsed(exported(env, doc, &saved));
  CHECK(!mentions(saved["degraded"], "type layer"));
  const PsdLayer *bl = nullptr;
  for (const PsdLayer &l : back.layers) {
    bl = l.name == "A" ? &l : bl;
  }
  REQUIRE(bl != nullptr);
  REQUIRE(block(bl->kept, "TySh") != nullptr);
  CHECK(block(bl->kept, "TySh")->data == block(pl->kept, "TySh")->data);
  REQUIRE(block(back.globals, "Txt2") != nullptr);
  CHECK(block(back.globals, "Txt2")->data == block(original.globals, "Txt2")->data);
}

TEST(psd_point_text_with_paragraphs_opens_with_its_lines_and_position) {
  Env env;
  use_test_fonts(env);
  Call opened = env.call("document.open", {{"asset_id", upload(env, fixture("psd-tools-text.psd"))}});
  REQUIRE(opened.ok());
  const Json *layer = nullptr;
  for (const Json &n : opened.result()["nodes"]) {
    layer = n.value("kind", std::string()) == "text" ? &n : layer;
  }
  REQUIRE(layer != nullptr);
  const Json &t = (*layer)["text"];
  CHECK(t["content"] == "Line 1\nLine 2\nLine 3 and text");
  CHECK(!t.contains("box"));
  CHECK(t["align"] == "left");
  CHECK(t["aa"] == "smooth");
  CHECK(near(t["size"], 13.0));
  CHECK(t["color"] == Json::array({0, 0, 0}));
  CHECK(near(t["x"], 83.812, 1e-3));
  CHECK(near(t["y"], 119.723, 1e-3));
}

TEST(psd_type_layers_made_in_the_editor_save_their_runs_and_reopen_as_the_same_text) {
  Env env;
  use_test_fonts(env);
  Json snap = env.create(200, 120, "white");
  const std::string doc = snap["document_id"];
  Json t = Json{{"content", u8"Ab 中\nsecond"},
                {"font", "\"Noto Sans\""},
                {"size", 24},
                {"color", {10, 20, 30}},
                {"x", 12.5},
                {"y", 40},
                {"align", "center"},
                {"leading", 33},
                {"antialias", true},
                {"aa", "crisp"},
                {"tracking", 20}};
  t["runs"] = Json::array({Json{{"length", 1}, {"color", {255, 0, 0}}, {"size", 30}},
                           Json{{"length", 2}, {"faux_bold", true}, {"underline", true}},
                           Json{{"length", 1}, {"font", "\"Noto Sans SC\""}, {"baseline_shift", 3.5}},
                           Json{{"length", 7}, {"strike", true}, {"faux_italic", true}, {"tracking", -50}}});
  Json box = t;
  box["content"] = "boxed words here";
  box.erase("runs");
  box["box"] = Json{{"w", 90.25}, {"h", 50}};
  box["justify"] = true;
  box["align"] = "right";
  box["vertical"] = false;
  box["warp"] = Json{{"style", "arcLower"}, {"bend", 0.25}, {"horizontal", -0.1}, {"vertical", 0.0}, {"orientation", "horizontal"}};
  Call made = env.commit(doc, 0, {op("text.create", "", Json{{"name", "T"}, {"text", t}})});
  REQUIRE(made.ok());
  Json warped_pixels = Json{{"name", "B"}, {"text", box}, {"rect", Json{{"x", 100}, {"y", 60}, {"w", 2}, {"h", 2}}}, {"binary_index", 0}};
  Call made2 = env.commit(doc, 1, {op("text.create", "", warped_pixels)}, Json::object(), Bytes(16, 200));
  REQUIRE(made2.ok());

  Json saved;
  const Bytes file = exported(env, doc, &saved);
  CHECK(mentions(saved["preserved"], "2 type layers"));
  CHECK(!mentions(saved["degraded"], "type layer"));
  const PsdDocument back = parsed(file);
  int with_tysh = 0;
  for (const PsdLayer &l : back.layers) {
    with_tysh += block(l.kept, "TySh") ? 1 : 0;
  }
  CHECK_EQ(with_tysh, 2);

  Env env2;
  use_test_fonts(env2);
  Call reopened = env2.call("document.open", {{"asset_id", upload(env2, file)}});
  REQUIRE(reopened.ok());
  CHECK(!mentions(reopened.result()["import_report"]["degraded"], "type layer"));
  const Json *a = node_named(reopened.result()["nodes"], "T");
  const Json *b = node_named(reopened.result()["nodes"], "B");
  REQUIRE(a != nullptr);
  REQUIRE(b != nullptr);
  const Json &ta = (*a)["text"];
  CHECK(ta["content"] == t["content"]);
  CHECK(text_effective_runs(ta) == text_effective_runs(t));
  CHECK(near(ta["x"], 12.5, 1e-9));
  CHECK(near(ta["y"], 40, 1e-9));
  CHECK(ta["align"] == "center");
  CHECK(near(ta["leading"], 33));
  CHECK(ta["aa"] == "crisp");
  CHECK(!ta.contains("box"));
  const Json &tb = (*b)["text"];
  CHECK(tb["content"] == box["content"]);
  CHECK(text_effective_runs(tb) == text_effective_runs(box));
  CHECK(near(tb["box"]["w"], 90.25, 1e-6));
  CHECK(near(tb["box"]["h"], 50, 1e-6));
  CHECK(tb["justify"] == true);
  CHECK(tb["align"] == "right");
  CHECK(tb["warp"]["style"] == "arcLower");
  CHECK(near(tb["warp"]["bend"], 0.25, 1e-9));
  CHECK(near(tb["warp"]["horizontal"], -0.1, 1e-9));
  CHECK(near(tb["leading"], 33));

  const Bytes again = exported(env2, reopened.result()["document_id"]);
  const PsdDocument back2 = parsed(again);
  for (std::size_t k = 0; k < back.layers.size(); ++k) {
    const PsdBlock *x = block(back.layers[k].kept, "TySh");
    const PsdBlock *y = block(back2.layers[k].kept, "TySh");
    CHECK((x == nullptr) == (y == nullptr));
    if (x && y) {
      CHECK(x->data == y->data);
    }
  }
}

TEST(psd_vertical_type_layers_save_vertical_orientation_and_reopen_as_vertical_point_and_box_text) {
  Env env;
  use_test_fonts(env);
  Json snap = env.create(300, 300, "white");
  const std::string doc = snap["document_id"];
  Json point = Json{{"content", u8"中文，测试。\nAbc12"}, {"font", "\"Noto Sans SC\""}, {"size", 30},
                    {"color", {0, 0, 0}},           {"x", 250},               {"y", 20},
                    {"align", "left"},              {"leading", 36},          {"antialias", true},
                    {"aa", "smooth"},               {"vertical", true}};
  point["runs"] = Json::array({Json{{"length", 7}}, Json{{"length", 3}, {"upright_roman", true}}, Json{{"length", 2}, {"tcy", true}}});
  Json boxed = point;
  boxed.erase("runs");
  boxed["content"] = u8"中文测试。中文";
  boxed["x"] = 40;
  boxed["box"] = Json{{"w", 80}, {"h", 120}};
  REQUIRE(env.commit(doc, 0, {op("text.create", "", Json{{"name", "P"}, {"text", point}})}).ok());
  REQUIRE(env.commit(doc, 1, {op("text.create", "", Json{{"name", "Q"}, {"text", boxed}})}).ok());
  Json saved;
  const Bytes file = exported(env, doc, &saved);
  CHECK(mentions(saved["preserved"], "2 type layers"));
  CHECK(!mentions(saved["degraded"], "type layer"));
  const PsdDocument back = parsed(file);
  int vertical = 0;
  for (const PsdLayer &l : back.layers) {
    const PsdBlock *ty = block(l.kept, "TySh");
    if (!ty) {
      continue;
    }
    CHECK(l.pixels.h > l.pixels.w);
    std::size_t pos = 2 + 48 + 2 + 4;
    Descriptor d;
    std::string error;
    REQUIRE(read_descriptor(ty->data.data(), ty->data.size(), pos, d, error));
    CHECK(d["Ornt"]["_value"] == "Vrtc");
    const Bytes engine = engine_bytes(*ty);
    Descriptor e;
    REQUIRE(parse_engine_data(engine.data(), engine.size(), e, error));
    CHECK(e["EngineDict"]["Rendered"]["Shapes"]["WritingDirection"] == 2);
    CHECK(e["EngineDict"]["Rendered"]["Shapes"]["Children"][0]["Lines"]["WritingDirection"] == 2);
    std::vector<std::int64_t> directions;
    for (const Descriptor &run : e["EngineDict"]["StyleRun"]["RunArray"]) {
      const Descriptor &data = run["StyleSheet"]["StyleSheetData"];
      directions.push_back(data.contains("BaselineDirection") ? data["BaselineDirection"].get<std::int64_t>() : 0);
    }
    CHECK(directions == (l.name == "P" ? std::vector<std::int64_t>{0, 1, 3} : std::vector<std::int64_t>{0}));
    ++vertical;
  }
  CHECK_EQ(vertical, 2);

  Env env2;
  use_test_fonts(env2);
  Call reopened = env2.call("document.open", {{"asset_id", upload(env2, file)}});
  REQUIRE(reopened.ok());
  CHECK(!mentions(reopened.result()["import_report"]["degraded"], "type layer"));
  const Json *p = node_named(reopened.result()["nodes"], "P");
  const Json *q = node_named(reopened.result()["nodes"], "Q");
  REQUIRE(p != nullptr);
  REQUIRE(q != nullptr);
  CHECK((*p)["text"]["vertical"] == true);
  CHECK(text_effective_runs((*p)["text"]) == text_effective_runs(point));
  CHECK(!(*p)["text"].contains("box"));
  CHECK(near((*p)["text"]["x"], 250, 1e-9));
  CHECK(near((*p)["text"]["y"], 20, 1e-9));
  CHECK((*q)["text"]["vertical"] == true);
  CHECK(near((*q)["text"]["box"]["w"], 80, 1e-6));
  CHECK(near((*q)["text"]["box"]["h"], 120, 1e-6));
  CHECK((*q)["text"]["content"] == boxed["content"]);

  const Bytes again = exported(env2, reopened.result()["document_id"]);
  const PsdDocument back2 = parsed(again);
  for (std::size_t k = 0; k < back.layers.size(); ++k) {
    const PsdBlock *x = block(back.layers[k].kept, "TySh");
    const PsdBlock *y = block(back2.layers[k].kept, "TySh");
    CHECK((x == nullptr) == (y == nullptr));
    if (x && y) {
      CHECK(x->data == y->data);
    }
    CHECK(back.layers[k].rgba == back2.layers[k].rgba);
  }
}

TEST(psd_type_layer_edited_after_opening_writes_new_type_data_and_rasterized_writes_none) {
  Env env;
  use_test_fonts(env);
  const Bytes file = fixture("psd-tools-type-layer.psd");
  const PsdDocument original = parsed(file);
  Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  const Json *layer = node_named(opened.result()["nodes"], "A");
  REQUIRE(layer != nullptr);
  const std::string id = (*layer)["id"];
  Json t = (*layer)["text"];
  t["content"] = "AB";
  t["runs"] = Json::array({Json{{"length", 1}}, Json{{"length", 1}, {"color", {0, 0, 255}}, {"size", 20}}});
  Call up = env.commit(doc, 0, {op("text.update", id, Json{{"text", t}})});
  REQUIRE(up.ok());
  Json saved;
  const Bytes out = exported(env, doc, &saved);
  CHECK(!mentions(saved["degraded"], "Txt2"));
  const PsdDocument back = parsed(out);
  REQUIRE(block(back.globals, "Txt2") != nullptr);
  CHECK(block(back.globals, "Txt2")->data != block(original.globals, "Txt2")->data);
  const PsdLayer *bl = nullptr;
  for (const PsdLayer &l : back.layers) {
    bl = l.name == "A" || l.name == "AB" ? &l : bl;
  }
  REQUIRE(bl != nullptr);
  const PsdBlock *ty = block(bl->kept, "TySh");
  REQUIRE(ty != nullptr);
  CHECK(ty->data != block(original.layers.back().kept, "TySh")->data);
  const PsdTextImport again = text_from_psd(*bl, env.kernel.typeset());
  REQUIRE(again.ok);
  CHECK(again.spec["content"] == "AB");
  CHECK(text_effective_runs(again.spec) == text_effective_runs(t));

  Call raster = env.commit(doc, 1, {op("layer.rasterize", id)});
  REQUIRE(raster.ok());
  const PsdDocument flat = parsed(exported(env, doc));
  for (const PsdLayer &l : flat.layers) {
    CHECK(block(l.kept, "TySh") == nullptr);
  }
}

TEST(psd_type_layer_rasterized_right_after_opening_drops_its_type_data) {
  Env env;
  use_test_fonts(env);
  Call opened = env.call("document.open", {{"asset_id", upload(env, fixture("psd-tools-type-layer.psd"))}});
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  const Json *layer = node_named(opened.result()["nodes"], "A");
  REQUIRE(layer != nullptr);
  REQUIRE(env.commit(doc, 0, {op("layer.rasterize", (*layer)["id"])}).ok());
  Json saved;
  const PsdDocument flat = parsed(exported(env, doc, &saved));
  for (const PsdLayer &l : flat.layers) {
    CHECK(block(l.kept, "TySh") == nullptr);
  }
  CHECK(block(flat.globals, "Txt2") == nullptr);
  CHECK(!mentions(saved["preserved"], "type layers"));
}

TEST(psd_type_transform_scale_multiplies_sizes_and_rotation_keeps_pixels) {
  TextEngine typeset;
  const PsdDocument psd = parsed(fixture("psd-tools-type-layer.psd"));
  PsdLayer l;
  for (const PsdLayer &x : psd.layers) {
    if (block(x.kept, "TySh")) {
      l = x;
    }
  }
  REQUIRE(block(l.kept, "TySh") != nullptr);
  PsdBlock *ty = nullptr;
  for (PsdBlock &b : l.kept) {
    ty = b.key == "TySh" ? &b : ty;
  }
  auto put = [&](int index, double v) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &v, 8);
    for (int k = 0; k < 8; ++k) {
      ty->data[2 + index * 8 + k] = static_cast<std::uint8_t>(bits >> (56 - 8 * k));
    }
  };
  put(0, 2.0);
  put(3, 2.0);
  put(4, 10.0);
  const PsdTextImport scaled = text_from_psd(l, typeset);
  REQUIRE(scaled.ok);
  CHECK(near(scaled.spec["size"], 60.0));
  CHECK(near(scaled.spec["leading"], 105.0));
  CHECK(near(scaled.spec["box"]["w"], 64.0));
  CHECK(near(scaled.spec["x"], 10.0));
  CHECK(near(scaled.spec["runs"][0]["baseline_shift"], -1.18692));
  put(1, 0.5);
  const PsdTextImport rotated = text_from_psd(l, typeset);
  CHECK(rotated.found);
  CHECK(!rotated.ok);
  CHECK(rotated.why.find("rotated") != std::string::npos);
}

TEST(psd_type_character_and_paragraph_attributes_save_as_engine_data_and_reopen) {
  Env env;
  use_test_fonts(env);
  Json snap = env.create(320, 160, "white");
  const std::string doc = snap["document_id"];
  Json t = Json{{"content", "Office 1/2 AV 1st\nsecond line"},
                {"font", "\"Noto Sans\""},
                {"size", 24},
                {"color", {0, 0, 0}},
                {"x", 10},
                {"y", 10},
                {"align", "left"},
                {"leading", 30},
                {"antialias", true},
                {"box", {{"w", 300}, {"h", 140}}},
                {"indent_left", 6},
                {"indent_right", 4},
                {"indent_first", 12},
                {"space_before", 3},
                {"space_after", 5}};
  t["runs"] = Json::array({Json{{"length", 6}, {"caps", "small"}, {"ligatures", false}, {"h_scale", 150}},
                           Json{{"length", 4}, {"fractions", true}, {"v_scale", 80}, {"dligatures", true}},
                           Json{{"length", 3}, {"kerning", -40}, {"position", "super"}, {"contextual", false}},
                           Json{{"length", 4}, {"ordinals", true}, {"swash", true}, {"stylistic", true}, {"titling", true},
                                {"oldstyle", true}, {"caps", "all"}, {"position", "sub"}},
                           Json{{"length", 12}, {"kerning", "optical"}}});
  REQUIRE(env.commit(doc, 0, {op("text.create", "", Json{{"name", "T"}, {"text", t}})}).ok());

  Json saved;
  const Bytes file = exported(env, doc, &saved);
  CHECK(mentions(saved["degraded"], "optical kerning saved as Metrics kerning"));
  const PsdDocument back = parsed(file);
  const PsdBlock *tysh = nullptr;
  for (const PsdLayer &l : back.layers) {
    tysh = block(l.kept, "TySh") ? block(l.kept, "TySh") : tysh;
  }
  REQUIRE(tysh != nullptr);
  const Bytes engine = engine_bytes(*tysh);
  Descriptor root;
  std::string error;
  REQUIRE(parse_engine_data(engine.data(), engine.size(), root, error));
  const Descriptor &runs = root["EngineDict"]["StyleRun"]["RunArray"];
  REQUIRE(runs.size() == 5);
  auto run = [&](std::size_t k) -> const Descriptor & { return runs[k]["StyleSheet"]["StyleSheetData"]; };
  CHECK(run(0)["FontCaps"] == 1);
  CHECK(run(0)["Ligatures"] == false);
  CHECK(near(run(0)["HorizontalScale"], 1.5));
  CHECK(run(1)["Fractions"] == true);
  CHECK(run(1)["DLigatures"] == true);
  CHECK(near(run(1)["VerticalScale"], 0.8));
  CHECK(run(2)["AutoKerning"] == false);
  CHECK(run(2)["Kerning"] == -40);
  CHECK(run(2)["FontBaseline"] == 1);
  CHECK(run(2)["ContextualLigatures"] == false);
  CHECK(run(3)["FontCaps"] == 2);
  CHECK(run(3)["FontBaseline"] == 2);
  for (const char *k : {"Ordinals", "Swash", "StylisticAlternates", "Titling", "OldStyle"}) {
    CHECK(run(3)[k] == true);
  }
  CHECK(run(4)["AutoKerning"] == true);
  CHECK(run(4)["Kerning"] == 0);
  CHECK(!run(4).contains("Fractions"));
  const Descriptor &para = root["EngineDict"]["ParagraphRun"]["RunArray"][0]["ParagraphSheet"]["Properties"];
  CHECK(near(para["StartIndent"], 6.0));
  CHECK(near(para["EndIndent"], 4.0));
  CHECK(near(para["FirstLineIndent"], 12.0));
  CHECK(near(para["SpaceBefore"], 3.0));
  CHECK(near(para["SpaceAfter"], 5.0));

  Env env2;
  use_test_fonts(env2);
  Call reopened = env2.call("document.open", {{"asset_id", upload(env2, file)}});
  REQUIRE(reopened.ok());
  CHECK(!mentions(reopened.result()["import_report"]["degraded"], "type layer"));
  const Json *a = node_named(reopened.result()["nodes"], "T");
  REQUIRE(a != nullptr);
  const Json &ta = (*a)["text"];
  Json want = t;
  want["runs"][4]["kerning"] = "metrics";
  CHECK(text_effective_runs(ta) == text_effective_runs(want));
  for (const char *k : {"indent_left", "indent_right", "indent_first", "space_before", "space_after"}) {
    CHECK(near(ta[k], t[k].get<double>(), 1e-9));
  }
  const Bytes again = exported(env2, reopened.result()["document_id"]);
  const PsdDocument back2 = parsed(again);
  const PsdBlock *tysh2 = nullptr;
  for (const PsdLayer &l : back2.layers) {
    tysh2 = block(l.kept, "TySh") ? block(l.kept, "TySh") : tysh2;
  }
  REQUIRE(tysh2 != nullptr);
  CHECK(tysh2->data == tysh->data);
}

TEST(psd_type_character_and_paragraph_keys_written_by_photoshop_open_as_attributes) {
  TextEngine typeset;
  const PsdDocument psd = parsed(fixture("psd-tools-type-layer.psd"));
  PsdLayer l;
  for (const PsdLayer &x : psd.layers) {
    if (block(x.kept, "TySh")) {
      l = x;
    }
  }
  PsdBlock *ty = nullptr;
  for (PsdBlock &b : l.kept) {
    ty = b.key == "TySh" ? &b : ty;
  }
  REQUIRE(ty != nullptr);
  const PsdTextImport before = text_from_psd(l, typeset);
  REQUIRE(before.ok);
  std::size_t pos = 2 + 48 + 2 + 4;
  Descriptor d;
  std::string error;
  REQUIRE(read_descriptor(ty->data.data(), ty->data.size(), pos, d, error));
  const Bytes engine = hex_decode(d["EngineData"]["_hex"].get<std::string>());
  Descriptor root;
  REQUIRE(parse_engine_data(engine.data(), engine.size(), root, error));
  Descriptor &data = root["EngineDict"]["StyleRun"]["RunArray"][0]["StyleSheet"]["StyleSheetData"];
  data["FontCaps"] = 2;
  data["FontBaseline"] = 2;
  data["HorizontalScale"] = 0.8;
  data["VerticalScale"] = 1.25;
  data["AutoKerning"] = false;
  data["Kerning"] = 25;
  data["Ligatures"] = false;
  data["DLigatures"] = true;
  data["ContextualLigatures"] = false;
  for (const char *k : {"Fractions", "Ordinals", "Swash", "Titling", "StylisticAlternates", "OldStyle"}) {
    data[k] = true;
  }
  for (Descriptor &p : root["EngineDict"]["ParagraphRun"]["RunArray"]) {
    Descriptor &props = p["ParagraphSheet"]["Properties"];
    props["StartIndent"] = 3.0;
    props["EndIndent"] = 4.0;
    props["FirstLineIndent"] = -5.0;
    props["SpaceBefore"] = 6.0;
    props["SpaceAfter"] = 7.0;
  }
  const std::vector<std::uint8_t> written = write_engine_data(root);
  d["EngineData"]["_hex"] = to_hex(written.data(), written.size());
  Bytes data2(ty->data.begin(), ty->data.begin() + 2 + 48 + 2 + 4);
  write_descriptor(data2, d);
  data2.insert(data2.end(), ty->data.begin() + static_cast<std::ptrdiff_t>(pos), ty->data.end());
  ty->data = data2;
  const PsdTextImport after = text_from_psd(l, typeset);
  REQUIRE(after.ok);
  for (const std::string &note : after.notes) {
    CHECK(note.find("kept only in the pixels") == std::string::npos);
    CHECK(note.find("indents") == std::string::npos);
  }
  REQUIRE(after.spec.contains("runs"));
  const Json &r = after.spec["runs"][0];
  CHECK(r["caps"] == "all");
  CHECK(r["position"] == "sub");
  CHECK(near(r["h_scale"], 80.0));
  CHECK(near(r["v_scale"], 125.0));
  CHECK(near(r["kerning"], 25.0));
  CHECK(r["ligatures"] == false);
  CHECK(r["contextual"] == false);
  for (const char *k : {"dligatures", "fractions", "ordinals", "swash", "titling", "stylistic", "oldstyle"}) {
    CHECK(r[k] == true);
  }
  CHECK(near(after.spec["indent_left"], 3.0));
  CHECK(near(after.spec["indent_right"], 4.0));
  CHECK(near(after.spec["indent_first"], -5.0));
  CHECK(near(after.spec["space_before"], 6.0));
  CHECK(near(after.spec["space_after"], 7.0));
  CHECK(!before.spec.contains("indent_left"));
}

TEST(psd_type_named_styles_save_their_postscript_name_and_reopen_as_the_same_style) {
  Env env;
  use_test_fonts(env);
  Json snap = env.create(200, 80, "white");
  const std::string doc = snap["document_id"];
  Json t = Json{{"content", "Demi Missing"}, {"font", "\"Noto Sans Plain\" Demi Bold"}, {"size", 24}, {"color", {0, 0, 0}},
                {"x", 10},                  {"y", 40},                                  {"align", "left"}, {"leading", 30},
                {"antialias", true}};
  t["runs"] = Json::array({Json{{"length", 5}}, Json{{"length", 7}, {"font", "\"Missing Family\" Heavy"}}});
  Call made = env.commit(doc, 0, {op("text.create", "", Json{{"name", "N"}, {"text", t}})});
  REQUIRE(made.ok());
  const Bytes file = exported(env, doc);

  Env env2;
  use_test_fonts(env2);
  Call reopened = env2.call("document.open", {{"asset_id", upload(env2, file)}});
  REQUIRE(reopened.ok());
  const Json *n = node_named(reopened.result()["nodes"], "N");
  REQUIRE(n != nullptr);
  const Json runs = text_effective_runs((*n)["text"]);
  REQUIRE(runs.size() == 2);
  CHECK(runs[0]["font"] == "\"Noto Sans Plain\" Demi Bold");
  CHECK(runs[1]["font"] == "bold \"Missing Family\"");
  CHECK(mentions(reopened.result()["import_report"]["degraded"], "font MissingFamily-Heavy is not installed"));
}
