#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/document/args/text_args.hpp"
#include "editor/document/psd/psd_text.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "editor/text/text_layout.hpp"
#include "editor/text/text_path.hpp"
#include "../../../src/document/psd/psd_text_internal.hpp"

#include <cmath>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;

ThreadPool &ppool() {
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

Bytes bytes_of(const std::string &s) { return Bytes(s.begin(), s.end()); }

PsdDocument parsed(const Bytes &file) {
  PsdDocument psd;
  std::string error;
  CHECK(read_psd(file.data(), file.size(), psd, error, ppool()));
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

TextSubpath subpath(const Json &sp) {
  TextSubpath out;
  out.closed = sp["closed"].get<bool>();
  for (const Json &a : sp["anchors"]) {
    out.anchors.push_back({a[0].get<double>(), a[1].get<double>(), a[2].get<double>(), a[3].get<double>(),
                           a[4].get<double>(), a[5].get<double>()});
  }
  return out;
}

bool same_anchors(const Json &a, const Json &b, double tol = 1e-3) {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    for (std::size_t k = 0; k < 6; ++k) {
      if (std::fabs(a[i][k].get<double>() - b[i][k].get<double>()) > tol) {
        return false;
      }
    }
  }
  return true;
}

double worst_glyph_gap(TextEngine &typeset, const Json &a, const Json &b) {
  const TextLayout la = typeset.layout(text_spec_from_json(a), 1.0);
  const TextLayout lb = typeset.layout(text_spec_from_json(b), 1.0);
  if (la.glyphs.size() != lb.glyphs.size() || la.glyphs.empty()) {
    return 1e9;
  }
  double worst = 0.0;
  for (std::size_t i = 0; i < la.glyphs.size(); ++i) {
    worst = std::max(worst, std::hypot(la.glyphs[i].x - lb.glyphs[i].x, la.glyphs[i].y - lb.glyphs[i].y));
    worst = std::max(worst, std::fabs(std::remainder(la.glyphs[i].angle - lb.glyphs[i].angle, 2.0 * M_PI)) * 100.0);
  }
  return worst;
}

const char *const kCircleTxt2 =
    " /0 << /8 << /0 [ << /0 << /1 << /0 [ 32.0 128.0 32.0 74.98067 74.98067 32.0 128.0 32.0 128.0 32.0 181.01933 32.0"
    " 224.0 74.98067 224.0 128.0 224.0 128.0 224.0 181.01933 181.01933 224.0 128.0 224.0 128.0 224.0 74.98067 224.0"
    " 32.0 181.01933 32.0 128.0 ] >> /2 << /0 2 /2 [ 1.0 .0 .0 1.0 -32.0 -32.0 ] /6 [ -1.0 -1.0 ] >> >> >>"
    " << /0 << /1 << /0 [ .0 .0 .0 .0 90.0 .0 90.0 .0 90.0 .0 90.0 .0 90.0 40.0 90.0 40.0 90.0 40.0 90.0 40.0 .0 40.0"
    " .0 40.0 .0 40.0 .0 40.0 .0 .0 .0 .0 ] >> /2 << /0 1 /6 [ -2.0 -2.0 ] >> >> >>"
    " << /0 << /1 << /0 [ .0 .0 .0 .0 50.0 .0 50.0 .0 50.0 .0 50.0 .0 25.0 40.0 25.0 40.0 25.0 40.0 25.0 40.0 .0 .0"
    " .0 .0 ] >> /2 << /0 1 >> >> >>"
    " << /0 << /1 << /0 [ .0 .0 .0 .0 50.0 .0 50.0 .0 ] >> /2 << /0 2 /6 [ .5 -1.0 ] /11 << /0 true >> >> >> >>"
    " << /0 << /1 << /0 [ 1.0 2.0 3.0 ] >> /2 << /0 2 >> >> >> ] >> >>"
    " /1 << /1 [ << /0 << /0 (x) >> /1 << /0 [ << /0 0 >> ] >> >> << /1 << /0 [ << /0 1 >> ] >> >>"
    " << /1 << /0 [ << /0 2 >> ] >> >> << /1 << /0 [ << /0 3 >> ] >> >> << /1 << /0 [ << /0 4 >> ] >> >> << >> ] >>";

}

TEST(txt2_frames_written_like_photoshop_read_as_paths_boxes_and_shapes) {
  const PsdTextFrames frames = text_frames_from_psd(bytes_of(kCircleTxt2));
  REQUIRE(frames.size() == 6);
  REQUIRE(frames[0].has_value());
  CHECK_EQ(frames[0]->kind, 2);
  CHECK_EQ(frames[0]->segments.size(), std::size_t{4});
  CHECK(!frames[5].has_value());
  const double t[6] = {1.0, 0.0, 0.0, 1.0, 32.0, 32.0};

  Json circle;
  std::string why;
  REQUIRE(text_frame_path(*frames[0], t, circle, why));
  CHECK(circle["mode"] == "on");
  const Json &sp = circle["subpaths"][0];
  CHECK(sp["closed"] == true);
  REQUIRE(sp["anchors"].size() == 4);
  CHECK(same_anchors(Json::array({sp["anchors"][0]}), Json::array({Json::array({32.0, 128.0, 32.0, 181.01933, 32.0, 74.98067})})));
  const double length = text_path_length(subpath(sp));
  CHECK(std::fabs(length - 2.0 * M_PI * 96.0) < 0.2);
  CHECK(near(circle["start"], text_path_arc_at(subpath(sp), 3.0), 1e-3));
  CHECK(std::fabs(circle["start"].get<double>() - 0.75 * length) < 0.1);
  CHECK(!circle.contains("end"));
  CHECK(circle["flip"] == false);

  Json box;
  CHECK(!text_frame_path(*frames[1], t, box, why));
  CHECK(why.empty());

  Json shape;
  REQUIRE(text_frame_path(*frames[2], t, shape, why));
  CHECK(shape["mode"] == "in");
  CHECK(shape["subpaths"][0]["closed"] == true);
  CHECK_EQ(shape["subpaths"][0]["anchors"].size(), std::size_t{3});
  CHECK(near(shape["subpaths"][0]["anchors"][2][0], 57.0));

  Json line;
  REQUIRE(text_frame_path(*frames[3], t, line, why));
  CHECK(line["flip"] == true);
  CHECK(near(line["start"], 25.0, 1e-6));
  CHECK(!line.contains("end"));

  Json broken;
  CHECK(!text_frame_path(*frames[4], t, broken, why));
  CHECK(!why.empty());

  CHECK(text_frames_from_psd(bytes_of("<< /0 1 >>")).empty());
  CHECK(text_frames_from_psd(bytes_of(" /0 << /8 << /0 [ << /0 << /1 << /0 [ 1.0 ")).empty());
}

TEST(txt2_path_frame_round_trips_ranges_flips_and_closed_starts) {
  const double k = 0.5522847498 * 50.0;
  const Json circle = Json{{"closed", true},
                           {"anchors", Json::array({Json::array({150.0, 100.0, 150.0, 100.0 - k, 150.0, 100.0 + k}),
                                                    Json::array({100.0, 150.0, 100.0 + k, 150.0, 100.0 - k, 150.0}),
                                                    Json::array({50.0, 100.0, 50.0, 100.0 + k, 50.0, 100.0 - k}),
                                                    Json::array({100.0, 50.0, 100.0 - k, 50.0, 100.0 + k, 50.0})})}};
  const Json wave = Json{{"closed", false},
                         {"anchors", Json::array({Json::array({10.0, 80.0, 10.0, 80.0, 60.0, 20.0}),
                                                  Json::array({160.0, 80.0, 110.0, 140.0, 210.0, 20.0}),
                                                  Json::array({310.0, 80.0, 260.0, 140.0, 310.0, 80.0})})}};
  const double t[6] = {1.0, 0.0, 0.0, 1.0, 7.0, 9.0};
  const Json cases[] = {
      Json{{"mode", "on"}, {"subpaths", {circle}}, {"start", 0.0}, {"flip", false}},
      Json{{"mode", "on"}, {"subpaths", {circle}}, {"start", 40.0}, {"end", 200.0}, {"flip", false}},
      Json{{"mode", "on"}, {"subpaths", {circle}}, {"start", 250.0}, {"end", 400.0}, {"flip", false}},
      Json{{"mode", "on"}, {"subpaths", {wave}}, {"start", 0.0}, {"flip", false}},
      Json{{"mode", "on"}, {"subpaths", {wave}}, {"start", 35.5}, {"flip", false}},
      Json{{"mode", "on"}, {"subpaths", {wave}}, {"start", 35.5}, {"end", 300.0}, {"flip", false}},
      Json{{"mode", "on"}, {"subpaths", {wave}}, {"start", 35.5}, {"end", 300.0}, {"flip", true}},
      Json{{"mode", "on"}, {"subpaths", {circle}}, {"start", 40.0}, {"end", 200.0}, {"flip", true}},
      Json{{"mode", "in"}, {"subpaths", {circle}}},
  };
  for (const Json &c : cases) {
    PsdTextFrame f = text_path_frame(c, 7.0, 9.0);
    Json back;
    std::string why;
    REQUIRE(text_frame_path(f, t, back, why));
    CHECK(back["mode"] == c["mode"]);
    if (c["mode"] == "in") {
      CHECK(same_anchors(back["subpaths"][0]["anchors"], c["subpaths"][0]["anchors"]));
      continue;
    }
    const TextSubpath sp = subpath(c["subpaths"][0]);
    const double length = text_path_length(sp);
    const bool flip = c["flip"].get<bool>();
    CHECK(back["flip"] == false);
    if (!flip) {
      CHECK(same_anchors(back["subpaths"][0]["anchors"], c["subpaths"][0]["anchors"]));
      CHECK(near(back["start"], std::fmod(c["start"].get<double>(), length), 1e-2));
      CHECK(back.contains("end") == c.contains("end"));
      if (c.contains("end")) {
        CHECK(near(back["end"], c["end"].get<double>(), 1e-2));
      }
    } else {
      const Json &first = back["subpaths"][0]["anchors"][0];
      const Json &want = c["subpaths"][0]["anchors"][c["subpaths"][0]["closed"] == true ? 0 : 2];
      CHECK(near(first[0], want[0].get<double>()) && near(first[1], want[1].get<double>()));
      CHECK(near(first[2], want[4].get<double>()) && near(first[3], want[5].get<double>()));
      const double span = c["end"].get<double>() - c["start"].get<double>();
      CHECK(near(back["end"].get<double>() - back["start"].get<double>(), span, 1e-2));
      if (c["subpaths"][0]["closed"] == false) {
        CHECK(near(back["start"], length - c["end"].get<double>(), 1e-2));
      }
    }
  }
  CHECK_EQ(text_path_frame(cases[0], 0.0, 0.0).start, 0.0);
  const Json from_last = Json{{"mode", "on"}, {"subpaths", {circle}}, {"start", text_path_arc_at(subpath(circle), 3.0)}};
  const PsdTextFrame d = text_path_frame(from_last, 0.0, 0.0);
  CHECK_EQ(d.start, -1.0);
  CHECK_EQ(d.end, -1.0);
}

TEST(psd_type_on_a_path_from_photoshop_opens_with_its_path_and_range_and_saves_unchanged) {
  Env env;
  const Bytes file = fixture("ag-psd-text-path.psd");
  REQUIRE(!file.empty());
  Call opened = env.call("document.open", {{"asset_id", env.upload(file)}});
  REQUIRE(opened.ok());
  CHECK(!mentions(opened.result()["import_report"]["degraded"], "imported as pixels"));
  const Json *n = node_named(opened.result()["nodes"], "some text");
  REQUIRE(n != nullptr);
  const Json &text = (*n)["text"];
  CHECK(text["content"] == "some text");
  CHECK(!text.contains("box"));
  REQUIRE(text.contains("path"));
  const Json &path = text["path"];
  CHECK(path["mode"] == "on");
  CHECK(path["flip"] == false);
  const Json &sp = path["subpaths"][0];
  CHECK(sp["closed"] == false);
  REQUIRE(sp["anchors"].size() >= 2);
  CHECK(near(sp["anchors"][0][0], 16.0));
  CHECK(near(sp["anchors"][0][1], 10.17448 + 67.82552, 1e-3));
  CHECK(near(sp["anchors"][0][4], 46.0));
  CHECK(near(path["start"], 0.0));
  REQUIRE(path.contains("end"));
  CHECK(near(path["end"], text_path_arc_at(subpath(sp), 0.32983), 1e-3));

  Call laid = env.call("text.layout", {{"text", text}});
  REQUIRE(laid.ok());
  CHECK(laid.result()["overflow"] == true);

  const std::string doc = opened.result()["document_id"];
  const Bytes again = exported(env, doc);
  const PsdDocument a = parsed(file);
  const PsdDocument b = parsed(again);
  REQUIRE(block(a.globals, "Txt2") != nullptr);
  REQUIRE(block(b.globals, "Txt2") != nullptr);
  CHECK(block(a.globals, "Txt2")->data == block(b.globals, "Txt2")->data);
}

TEST(psd_type_on_a_path_and_in_a_shape_save_txt2_frames_and_reopen_as_the_same_type) {
  Env env;
  env.kernel.typeset().set_font_dir(fixtures() + "fonts");
  Json snap = env.create(400, 300, "white");
  const std::string doc = snap["document_id"];
  const double k = 0.5522847498 * 80.0;
  const Json circle = Json{{"closed", true},
                           {"anchors", Json::array({Json::array({280.0, 150.0, 280.0, 150.0 - k, 280.0, 150.0 + k}),
                                                    Json::array({200.0, 230.0, 200.0 + k, 230.0, 200.0 - k, 230.0}),
                                                    Json::array({120.0, 150.0, 120.0, 150.0 + k, 120.0, 150.0 - k}),
                                                    Json::array({200.0, 70.0, 200.0 - k, 70.0, 200.0 + k, 70.0})})}};
  const Json wave = Json{{"closed", false},
                         {"anchors", Json::array({Json::array({20.0, 200.0, 20.0, 200.0, 80.0, 120.0}),
                                                  Json::array({200.0, 200.0, 120.0, 280.0, 280.0, 120.0}),
                                                  Json::array({380.0, 200.0, 320.0, 280.0, 380.0, 200.0})})}};
  const Json triangle = Json{{"closed", true},
                             {"anchors", Json::array({Json::array({200.0, 20.0, 200.0, 20.0, 200.0, 20.0}),
                                                      Json::array({380.0, 280.0, 380.0, 280.0, 380.0, 280.0}),
                                                      Json::array({20.0, 280.0, 20.0, 280.0, 20.0, 280.0})})}};
  const Json base = Json{{"font", "\"Noto Sans\""}, {"size", 18}, {"color", {20, 40, 60}}, {"x", 0}, {"y", 0}, {"leading", 22}, {"antialias", true}, {"align", "left"}};
  Json round = base;
  round["content"] = "Round and round the circle we go";
  round["align"] = "center";
  round["path"] = Json{{"mode", "on"}, {"subpaths", {circle}}, {"start", 30.0}, {"flip", false}};
  Json flipped = base;
  flipped["content"] = "Flipped along a wave";
  flipped["tracking"] = 40;
  flipped["path"] = Json{{"mode", "on"}, {"subpaths", {wave}}, {"start", 10.0}, {"end", 330.0}, {"flip", true}};
  Json area = base;
  area["content"] = "Words fill the triangle from its narrow top down to its wide base line by line";
  area["align"] = "center";
  area["path"] = Json{{"mode", "in"}, {"subpaths", {triangle}}};
  Json point = base;
  point["content"] = "plain";
  point["x"] = 30;
  point["y"] = 40;
  const Json layers[][2] = {{"Round", round}, {"Flipped", flipped}, {"Area", area}, {"Point", point}};
  std::uint64_t rev = 0;
  for (const auto &l : layers) {
    Call made = env.commit(doc, rev++, {op("text.create", "", Json{{"name", l[0]}, {"text", l[1]}})});
    REQUIRE(made.ok());
  }

  Json report;
  const Bytes file = exported(env, doc, &report);
  REQUIRE(!file.empty());
  CHECK(mentions(report["degraded"], "not been checked in Photoshop"));
  const PsdDocument out = parsed(file);
  REQUIRE(block(out.globals, "Txt2") != nullptr);
  const PsdTextFrames frames = text_frames_from_psd(block(out.globals, "Txt2")->data);
  CHECK_EQ(frames.size(), std::size_t{4});
  int paths = 0;
  int boxes = 0;
  int points = 0;
  for (const auto &f : frames) {
    REQUIRE(f.has_value());
    paths += f->kind == 2 ? 1 : 0;
    boxes += f->kind == 1 ? 1 : 0;
    points += f->kind == 0 ? 1 : 0;
  }
  CHECK_EQ(paths, 2);
  CHECK_EQ(boxes, 1);
  CHECK_EQ(points, 1);

  Env env2;
  env2.kernel.typeset().set_font_dir(fixtures() + "fonts");
  Call reopened = env2.call("document.open", {{"asset_id", env2.upload(file)}});
  REQUIRE(reopened.ok());
  CHECK(!mentions(reopened.result()["import_report"]["degraded"], "edited as a text box"));
  const Json &nodes = reopened.result()["nodes"];
  const Json *r = node_named(nodes, "Round");
  const Json *f = node_named(nodes, "Flipped");
  const Json *a = node_named(nodes, "Area");
  const Json *p = node_named(nodes, "Point");
  REQUIRE(r && f && a && p);
  const Json &rt = (*r)["text"];
  REQUIRE(rt.contains("path"));
  CHECK(rt["path"]["mode"] == "on");
  CHECK(same_anchors(rt["path"]["subpaths"][0]["anchors"], circle["anchors"]));
  CHECK(near(rt["path"]["start"], 30.0, 1e-2));
  CHECK(!rt["path"].contains("end"));
  CHECK(rt["align"] == "center");
  CHECK(worst_glyph_gap(env2.kernel.typeset(), round, rt) < 0.01);
  const Json &ft = (*f)["text"];
  REQUIRE(ft.contains("path"));
  CHECK(text_effective_runs(ft) == text_effective_runs(flipped));
  CHECK(worst_glyph_gap(env2.kernel.typeset(), flipped, ft) < 0.01);
  const Json &at = (*a)["text"];
  REQUIRE(at.contains("path"));
  CHECK(at["path"]["mode"] == "in");
  CHECK(same_anchors(at["path"]["subpaths"][0]["anchors"], triangle["anchors"]));
  CHECK(worst_glyph_gap(env2.kernel.typeset(), area, at) < 0.01);
  const Json &pt = (*p)["text"];
  CHECK(!pt.contains("path"));
  CHECK(near(pt["x"], 30.0) && near(pt["y"], 40.0));

  const std::string doc2 = reopened.result()["document_id"];
  const Bytes same = exported(env2, doc2);
  REQUIRE(block(parsed(same).globals, "Txt2") != nullptr);
  CHECK(block(parsed(same).globals, "Txt2")->data == block(out.globals, "Txt2")->data);

  Json edited = pt;
  edited["content"] = "plain, edited";
  Call changed = env2.commit(doc2, env2.snapshot(doc2)["revision"].get<std::uint64_t>(),
                             {op("text.update", (*p)["id"], Json{{"text", edited}})});
  REQUIRE(changed.ok());
  const Bytes rewritten = exported(env2, doc2);
  Env env3;
  env3.kernel.typeset().set_font_dir(fixtures() + "fonts");
  Call third = env3.call("document.open", {{"asset_id", env3.upload(rewritten)}});
  REQUIRE(third.ok());
  const Json *r3 = node_named(third.result()["nodes"], "Round");
  const Json *p3 = node_named(third.result()["nodes"], "Point");
  REQUIRE(r3 && p3);
  CHECK((*r3)["text"].contains("path"));
  CHECK((*p3)["text"]["content"] == "plain, edited");
}
