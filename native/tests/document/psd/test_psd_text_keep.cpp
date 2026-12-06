#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/document/psd/psd_text.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "../../../src/document/psd/psd_text_internal.hpp"

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;

ThreadPool &kpool() {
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

PsdDocument parsed(const Bytes &file) {
  PsdDocument psd;
  std::string error;
  CHECK(read_psd(file.data(), file.size(), psd, error, kpool()));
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

const PsdLayer *layer_named(const PsdDocument &psd, const std::string &name) {
  for (const PsdLayer &l : psd.layers) {
    if (l.name == name) {
      return &l;
    }
  }
  return nullptr;
}

const Json *node_named(const Json &nodes, const std::string &name) {
  for (const Json &n : nodes) {
    if (n["name"] == name) {
      return &n;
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

Json op(const std::string &name, const std::string &target, Json args = Json::object()) {
  return Json{{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

Bytes exported(Env &env, const std::string &doc, Json *report = nullptr) {
  Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  if (!out.ok()) {
    return {};
  }
  if (report) {
    *report = out.result()["export_report"];
  }
  return env.download(out.result());
}

Json path_text(const std::string &content) {
  const Json a = Json::array({10.0, 60.0, 10.0, 60.0, 10.0, 60.0});
  const Json b = Json::array({180.0, 30.0, 180.0, 30.0, 180.0, 30.0});
  return Json{{"content", content}, {"font", "\"Noto Sans\""}, {"size", 16}, {"color", {200, 0, 0}},
              {"x", 10}, {"y", 60}, {"align", "left"}, {"leading", 19.2}, {"antialias", true},
              {"path", Json{{"mode", "on"}, {"subpaths", Json::array({Json{{"closed", false}, {"anchors", {a, b}}}})}, {"start", 0}}}};
}

std::vector<Bytes> txt2_objects(const Bytes &txt2) {
  std::vector<EngineSpan> spans;
  std::size_t close = 0;
  std::vector<Bytes> out;
  if (engine_body_array(txt2.data(), txt2.size(), {"1", "1"}, spans, close)) {
    for (const EngineSpan &s : spans) {
      out.emplace_back(txt2.begin() + static_cast<std::ptrdiff_t>(s.begin), txt2.begin() + static_cast<std::ptrdiff_t>(s.end));
    }
  }
  return out;
}

struct Added {
  PsdDocument original;
  PsdDocument saved;
  Json report;
  Json reopened;
};

void add_type_on_a_path(const std::string &fixture_name, Added &out) {
  Env env;
  env.kernel.typeset().set_font_dir(fixtures() + "fonts");
  const Bytes file = fixture(fixture_name);
  out.original = parsed(file);
  Call opened = env.call("document.open", {{"asset_id", env.upload(file)}});
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  const std::uint64_t rev = opened.result()["revision"];
  REQUIRE(env.commit(doc, rev, {op("text.create", "", Json{{"name", "added path"}, {"text", path_text("Added on a path")}})}).ok());
  const Bytes saved = exported(env, doc, &out.report);
  REQUIRE(!saved.empty());
  out.saved = parsed(saved);
  Call again = env.call("document.open", {{"asset_id", env.upload(saved)}});
  REQUIRE(again.ok());
  out.reopened = again.result()["nodes"];
}

}

TEST(txt2_merge_replaces_one_object_appends_another_and_keeps_the_rest_byte_for_byte) {
  PsdTextObject first;
  first.text = "first\r";
  first.paragraphs = {6};
  first.fonts = {"ArialMT"};
  first.styles.emplace_back(Descriptor{{"Font", std::int64_t{0}}, {"FontSize", 12.0}}, 6);
  PsdTextObject second = first;
  second.text = "second\r";
  second.paragraphs = {7};
  second.styles[0].second = 7;
  second.frame.kind = 1;
  second.frame.segments = {{0, 0, 0, 0, 50, 0, 50, 0}, {50, 0, 50, 0, 50, 20, 50, 20}, {50, 20, 50, 20, 0, 20, 0, 20}, {0, 20, 0, 20, 0, 0, 0, 0}};
  const Bytes txt2 = build_txt2({first, second, first});
  const std::vector<Bytes> before = txt2_objects(txt2);
  REQUIRE(before.size() >= 2);
  CHECK_EQ(txt2_object_count(txt2), static_cast<std::int64_t>(before.size()));
  PsdTextObject replaced;
  replaced.text = "replaced\r";
  replaced.paragraphs = {9};
  replaced.fonts = {"NotoSans-Regular"};
  replaced.styles.emplace_back(Descriptor{{"Font", std::int64_t{0}}, {"FontSize", 14.0}}, 9);
  PsdTextObject appended = replaced;
  appended.text = "appended\r";
  const std::int64_t last = static_cast<std::int64_t>(before.size());
  const Bytes merged = merge_txt2(txt2, {{last, appended}, {0, replaced}});
  const std::vector<Bytes> after = txt2_objects(merged);
  REQUIRE(after.size() == before.size() + 1);
  CHECK(after[0] != before[0]);
  for (std::size_t i = 1; i < before.size(); ++i) {
    CHECK(after[i] == before[i]);
  }
  Descriptor root;
  std::string why;
  REQUIRE(parse_engine_body(merged.data(), merged.size(), root, why));
  Descriptor root0;
  REQUIRE(parse_engine_body(txt2.data(), txt2.size(), root0, why));
  CHECK_EQ(root["0"]["1"]["0"].size(), root0["0"]["1"]["0"].size() + 1);
  CHECK(root["0"]["1"]["0"][root0["0"]["1"]["0"].size()]["0"]["0"]["0"] == "NotoSans-Regular");
  CHECK(root["1"]["1"][0]["0"]["0"] == "replaced\r");
  CHECK(root["1"]["1"][before.size()]["0"]["0"] == "appended\r");
  const std::int64_t frames = static_cast<std::int64_t>(root["0"]["8"]["0"].size());
  CHECK_EQ(root["1"]["1"][before.size()]["1"]["0"][0]["0"].get<std::int64_t>(), frames - 1);
  const PsdTextFrames read = text_frames_from_psd(merged);
  REQUIRE(read.size() == after.size());
  CHECK(read[1].has_value() == text_frames_from_psd(txt2)[1].has_value());
  CHECK(merge_txt2(txt2, {{last + 1, appended}}) == txt2);
}

TEST(psd_adding_type_on_a_path_keeps_the_type_layers_and_txt2_objects_it_did_not_edit) {
  Added a;
  add_type_on_a_path("psd-tools-type-layer.psd", a);
  REQUIRE(!a.saved.layers.empty());
  CHECK(!mentions(a.report["degraded"], "rewritten"));
  const PsdLayer *before = layer_named(a.original, "A");
  const PsdLayer *after = layer_named(a.saved, "A");
  REQUIRE(before != nullptr);
  REQUIRE(after != nullptr);
  REQUIRE(block(before->kept, "TySh") != nullptr);
  REQUIRE(block(after->kept, "TySh") != nullptr);
  CHECK(block(after->kept, "TySh")->data == block(before->kept, "TySh")->data);
  const std::vector<Bytes> objects0 = txt2_objects(block(a.original.globals, "Txt2")->data);
  const std::vector<Bytes> objects1 = txt2_objects(block(a.saved.globals, "Txt2")->data);
  REQUIRE(objects1.size() == objects0.size() + 1);
  for (std::size_t i = 0; i < objects0.size(); ++i) {
    CHECK(objects1[i] == objects0[i]);
  }
  const PsdLayer *added = layer_named(a.saved, "added path");
  REQUIRE(added != nullptr);
  CHECK_EQ(tysh_text_index(block(added->kept, "TySh")->data), static_cast<std::int64_t>(objects0.size()));
  const Json *path = node_named(a.reopened, "added path");
  REQUIRE(path != nullptr);
  CHECK((*path)["text"].contains("path"));
  const Json *kept = node_named(a.reopened, "A");
  REQUIRE(kept != nullptr);
  CHECK(kept->contains("text"));
}

TEST(psd_adding_type_on_a_path_to_an_old_named_txt2_rebuilds_it_and_keeps_the_type_layers) {
  Added a;
  add_type_on_a_path("psd-tools-text.psd", a);
  REQUIRE(!a.saved.layers.empty());
  CHECK(mentions(a.report["degraded"], "Txt2) rebuilt"));
  const std::string name = "Line 1 Line 2 Line 3 and text";
  const PsdLayer *before = layer_named(a.original, name);
  const PsdLayer *after = layer_named(a.saved, name);
  REQUIRE(before != nullptr);
  REQUIRE(after != nullptr);
  CHECK(block(after->kept, "TySh")->data == block(before->kept, "TySh")->data);
  const std::int64_t index = tysh_text_index(block(after->kept, "TySh")->data);
  CHECK_EQ(index, 0);
  const Bytes &txt2 = block(a.saved.globals, "Txt2")->data;
  CHECK_EQ(txt2_object_count(txt2), std::int64_t{2});
  const PsdTextFrames frames = text_frames_from_psd(txt2);
  REQUIRE(frames.size() == 2);
  REQUIRE(frames[1].has_value());
  CHECK_EQ(frames[1]->kind, 2);
  CHECK(!frames[0].has_value() || frames[0]->kind != 2);
  const Json *path = node_named(a.reopened, "added path");
  REQUIRE(path != nullptr);
  CHECK((*path)["text"].contains("path"));
}

TEST(psd_editing_one_type_layer_replaces_only_its_txt2_object) {
  Env env;
  env.kernel.typeset().set_font_dir(fixtures() + "fonts");
  const Bytes file = fixture("psd-tools-type-layer.psd");
  const PsdDocument original = parsed(file);
  Call opened = env.call("document.open", {{"asset_id", env.upload(file)}});
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  const Json *layer = node_named(opened.result()["nodes"], "A");
  REQUIRE(layer != nullptr);
  Json t = (*layer)["text"];
  t["content"] = "AB";
  t.erase("runs");
  const std::uint64_t rev = opened.result()["revision"];
  const std::string id = (*layer)["id"];
  REQUIRE(env.commit(doc, rev, {op("text.update", id, Json{{"text", t}})}).ok());
  Json report;
  const PsdDocument saved = parsed(exported(env, doc, &report));
  CHECK(!mentions(report["degraded"], "Txt2"));
  const Bytes &txt2 = block(saved.globals, "Txt2")->data;
  CHECK_EQ(txt2_object_count(txt2), txt2_object_count(block(original.globals, "Txt2")->data));
  Descriptor root;
  std::string why;
  REQUIRE(parse_engine_body(txt2.data(), txt2.size(), root, why));
  const PsdLayer *edited = layer_named(saved, "A");
  REQUIRE(edited != nullptr);
  const std::int64_t index = tysh_text_index(block(edited->kept, "TySh")->data);
  REQUIRE(index >= 0);
  CHECK(root["1"]["1"][static_cast<std::size_t>(index)]["0"]["0"] == "AB\r");
}
