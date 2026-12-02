#include "harness.hpp"
#include "service_env.hpp"

#include "editor/operators/paint/content_aware.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

constexpr int kW = 240;
constexpr int kH = 160;
constexpr int kCx = 120;
constexpr int kCy = 80;
constexpr int kObject = 20;

std::vector<std::uint8_t> backdrop() {
  std::vector<std::uint8_t> px(static_cast<std::size_t>(kW) * kH * 4);
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * kW + x) * 4;
      const double stripe = 35.0 * std::sin((x + 0.5 * y) * 0.45);
      p[0] = static_cast<std::uint8_t>(std::clamp(70.0 + x * 0.3 + stripe, 0.0, 255.0));
      p[1] = static_cast<std::uint8_t>(std::clamp(110.0 + stripe, 0.0, 255.0));
      p[2] = static_cast<std::uint8_t>(std::clamp(60.0 + y * 0.5 + stripe, 0.0, 255.0));
      p[3] = 255;
    }
  }
  return px;
}

std::vector<std::uint8_t> with_object(std::vector<std::uint8_t> px) {
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      if (std::hypot(x + 0.5 - kCx, y + 0.5 - kCy) < kObject) {
        std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * kW + x) * 4;
        p[0] = 250;
        p[1] = 10;
        p[2] = 200;
      }
    }
  }
  return px;
}

Json loop_stroke(double radius, double size) {
  Json dabs = Json::array();
  for (int k = 0; k <= 40; ++k) {
    const double a = k * 2.0 * 3.14159265358979323846 / 40.0 * 0.97;
    dabs.push_back(kCx + radius * std::cos(a));
    dabs.push_back(kCy + radius * std::sin(a));
  }
  return Json{{"size", size}, {"dabs", dabs}};
}

struct Opened {
  std::string doc;
  std::string layer;
  std::uint64_t rev = 0;
};

Opened open_object(Env &env) {
  Json snap = env.create(kW, kH);
  Opened o;
  o.doc = snap["document_id"];
  const Json rect{{"x", 0}, {"y", 0}, {"w", kW}, {"h", kH}};
  const Json paste{{"op", "pixels.paste"}, {"target_id", ""}, {"args", {{"rect", rect}, {"name", "P"}}}};
  CHECK(env.commit(o.doc, 0, Json::array({paste}), Json::object(), with_object(backdrop())).ok());
  const Json now = env.snapshot(o.doc);
  for (const Json &n : now["nodes"]) {
    if (n["name"] == "P") {
      o.layer = n["id"];
    }
  }
  o.rev = 1;
  return o;
}

int px(const std::vector<std::uint8_t> &p, int x, int y, int c) {
  return p[(static_cast<std::size_t>(y) * kW + x) * 4 + static_cast<std::size_t>(c)];
}

int magenta_left(const std::vector<std::uint8_t> &p) {
  int n = 0;
  for (int y = kCy - kObject; y < kCy + kObject; ++y) {
    for (int x = kCx - kObject; x < kCx + kObject; ++x) {
      n += px(p, x, y, 0) > 200 && px(p, x, y, 1) < 60 && px(p, x, y, 2) > 150 ? 1 : 0;
    }
  }
  return n;
}

double band_error(const std::vector<std::uint8_t> &p, const std::vector<std::uint8_t> &truth, double r0, double r1) {
  double sum = 0;
  int n = 0;
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      const double d = std::hypot(x + 0.5 - kCx, y + 0.5 - kCy);
      if (d < r0 || d >= r1) {
        continue;
      }
      for (int c = 0; c < 3; ++c) {
        sum += std::abs(px(p, x, y, c) - px(truth, x, y, c));
        ++n;
      }
    }
  }
  return sum / std::max(n, 1);
}

}

TEST(remove_hole_closes_a_loop_fills_it_and_dilates) {
  std::vector<RemoveStroke> strokes(1);
  strokes[0].size = 10;
  for (int k = 0; k <= 40; ++k) {
    const double a = k * 2.0 * 3.14159265358979323846 / 40.0 * 0.95;
    strokes[0].dabs.push_back(static_cast<float>(100 + 40 * std::cos(a)));
    strokes[0].dabs.push_back(static_cast<float>(100 + 40 * std::sin(a)));
  }
  IRect box;
  const std::vector<std::uint8_t> hole = remove_hole(strokes, IRect{0, 0, 300, 300}, box);
  REQUIRE(!box.empty());
  const auto at = [&](int x, int y) { return hole[static_cast<std::size_t>(y - box.y) * box.w + (x - box.x)]; };
  CHECK_EQ(+at(100, 100), 255);
  CHECK_EQ(+at(100 + 40 + 5 + remove_dilation(10) - 1, 100), 255);
  CHECK(box.right() <= 100 + 40 + 5 + remove_dilation(10) + 3);

  std::vector<RemoveStroke> line(1);
  line[0].size = 10;
  line[0].dabs = {20, 50, 60, 50, 100, 50, 140, 50};
  const std::vector<std::uint8_t> open = remove_hole(line, IRect{0, 0, 300, 300}, box);
  CHECK_EQ(+open[static_cast<std::size_t>(50 - box.y) * box.w + (80 - box.x)], 255);
  CHECK(box.h < 10 + 2 * remove_dilation(10) + 6);
  CHECK(remove_hole(line, IRect{200, 200, 50, 50}, box).empty());
  CHECK(box.empty());
}

TEST(remove_hole_matches_the_shared_fixture_the_page_also_checks) {
  const std::string here = __FILE__;
  const std::string path = here.substr(0, here.rfind("/operators/")) + "/fixtures/remove-hole.json";
  std::ifstream in(path);
  REQUIRE(in.good());
  std::stringstream text;
  text << in.rdbuf();
  const Json fixture = Json::parse(text.str());
  int checked = 0;
  for (const Json &c : fixture["cases"]) {
    std::vector<RemoveStroke> strokes;
    for (const Json &s : c["strokes"]) {
      RemoveStroke stroke;
      stroke.size = static_cast<float>(s["size"].get<double>());
      for (const Json &v : s["dabs"]) {
        stroke.dabs.push_back(static_cast<float>(v.get<double>()));
      }
      strokes.push_back(std::move(stroke));
    }
    IRect box;
    const std::vector<std::uint8_t> hole =
        remove_hole(strokes, IRect{0, 0, c["canvas"][0].get<int>(), c["canvas"][1].get<int>()}, box);
    std::uint32_t fnv = 2166136261u;
    long area = 0;
    for (std::uint8_t v : hole) {
      fnv = (fnv ^ v) * 16777619u;
      area += v == 255 ? 1 : 0;
    }
    const bool same = box.x == c["box"][0].get<int>() && box.y == c["box"][1].get<int>() &&
                      box.w == c["box"][2].get<int>() && box.h == c["box"][3].get<int>() &&
                      area == c["area"].get<long>() && fnv == c["fnv"].get<std::uint32_t>();
    if (!same) {
      std::printf("  %s: box [%d, %d, %d, %d], area %ld, fnv %u\n", c["name"].get<std::string>().c_str(), box.x, box.y,
                  box.w, box.h, area, fnv);
    }
    CHECK(same);
    ++checked;
  }
  CHECK(checked >= 9);
}

TEST(stroke_remove_fills_an_object_seamlessly_and_deterministically) {
  Env env;
  std::vector<std::vector<std::uint8_t>> results;
  for (int run = 0; run < 2; ++run) {
    Opened o = open_object(env);
    const Json remove{{"op", "stroke.remove"},
                      {"target_id", o.layer},
                      {"args", {{"strokes", Json::array({loop_stroke(kObject + 4, 8)})}, {"seed", 5}}}};
    Call done = env.commit(o.doc, o.rev, Json::array({remove}));
    REQUIRE(done.ok());
    results.push_back(env.read_layer(o.doc, o.layer));
  }
  const std::vector<std::uint8_t> truth = backdrop();
  const std::vector<std::uint8_t> &p = results[0];
  CHECK_EQ(magenta_left(p), 0);
  CHECK(band_error(p, truth, kObject + 4, kObject + 10) < 14.0);
  CHECK_EQ(px(p, 10, 10, 0), px(truth, 10, 10, 0));
  CHECK(results[0] == results[1]);
}

TEST(stroke_remove_samples_all_layers_into_an_empty_layer) {
  Env env;
  Opened o = open_object(env);
  const Json create{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Fix"}}}};
  REQUIRE(env.commit(o.doc, o.rev, Json::array({create})).ok());
  std::string fix;
  const Json now = env.snapshot(o.doc);
  for (const Json &n : now["nodes"]) {
    if (n["name"] == "Fix") {
      fix = n["id"];
    }
  }
  REQUIRE(!fix.empty());
  const Json remove{{"op", "stroke.remove"},
                    {"target_id", fix},
                    {"args", {{"strokes", Json::array({loop_stroke(kObject + 4, 8)})}, {"sample_all", true}}}};
  Call done = env.commit(o.doc, o.rev + 1, Json::array({remove}));
  REQUIRE(done.ok());
  const std::vector<std::uint8_t> layer = env.read_layer(o.doc, fix);
  CHECK_EQ(px(layer, kCx, kCy, 3), 255);
  CHECK_EQ(px(layer, 10, 10, 3), 0);
  CHECK_EQ(magenta_left(env.read_composite(o.doc)), 0);
  CHECK(magenta_left(env.read_layer(o.doc, o.layer)) > 900);
}

TEST(stroke_remove_and_spot_type_keys_are_checked) {
  Env env;
  Opened o = open_object(env);
  const Json typo{{"op", "stroke.remove"},
                  {"target_id", o.layer},
                  {"args", {{"strokes", Json::array({loop_stroke(24, 8)})}, {"sampleall", true}}}};
  Call bad = env.validate(o.doc, o.rev, Json::array({typo}));
  CHECK_EQ(bad.code(), std::string("INVALID_ARGUMENT"));
  CHECK(bad.response["error"]["message"].get<std::string>().find("args.sampleall: unknown key") != std::string::npos);
  const Json empty{{"op", "stroke.remove"}, {"target_id", o.layer}, {"args", {{"strokes", Json::array()}}}};
  CHECK_EQ(env.validate(o.doc, o.rev, Json::array({empty})).code(), std::string("INVALID_ARGUMENT"));
  const Json outside{{"op", "stroke.remove"},
                     {"target_id", o.layer},
                     {"args", {{"strokes", Json::array({Json{{"size", 4}, {"dabs", {-500, -500}}}})}}}};
  CHECK_EQ(env.validate(o.doc, o.rev, Json::array({outside})).code(), std::string("INVALID_ARGUMENT"));
  const Json spot{{"op", "stroke.apply"},
                  {"target_id", o.layer},
                  {"args", {{"tool", "spot_heal"}, {"type", "bogus"}, {"size", 10}, {"dabs", {kCx, kCy}}}}};
  CHECK_EQ(env.validate(o.doc, o.rev, Json::array({spot})).code(), std::string("INVALID_ARGUMENT"));
}

TEST(spot_healing_types_replace_a_blemish) {
  Env env;
  for (const char *type : {"content_aware", "texture", "proximity"}) {
    Opened o = open_object(env);
    Json dabs = Json::array();
    for (int k = -3; k <= 3; ++k) {
      dabs.push_back(kCx + k * 6);
      dabs.push_back(kCy);
    }
    const Json spot{{"op", "stroke.apply"},
                    {"target_id", o.layer},
                    {"args",
                     {{"tool", "spot_heal"},
                      {"type", type},
                      {"size", 2 * kObject + 14},
                      {"hardness", 1.0},
                      {"dabs", dabs}}}};
    REQUIRE(env.commit(o.doc, o.rev, Json::array({spot})).ok());
    const std::vector<std::uint8_t> p = env.read_layer(o.doc, o.layer);
    CHECK_EQ(magenta_left(p), 0);
    CHECK_EQ(px(p, 5, 5, 1), px(backdrop(), 5, 5, 1));
  }
}

TEST(spot_healing_samples_all_layers_into_an_empty_layer) {
  Env env;
  for (const char *type : {"content_aware", "texture", "proximity"}) {
    Opened o = open_object(env);
    const Json create{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Fix"}}}};
    REQUIRE(env.commit(o.doc, o.rev, Json::array({create})).ok());
    std::string fix;
    const Json now = env.snapshot(o.doc);
    for (const Json &n : now["nodes"]) {
      if (n["name"] == "Fix") {
        fix = n["id"];
      }
    }
    REQUIRE(!fix.empty());
    Json dabs = Json::array();
    for (int k = -3; k <= 3; ++k) {
      dabs.push_back(kCx + k * 6);
      dabs.push_back(kCy);
    }
    Json args{{"tool", "spot_heal"}, {"type", type}, {"size", 2 * kObject + 14}, {"hardness", 1.0}, {"dabs", dabs}};
    const Json without{{"op", "stroke.apply"}, {"target_id", fix}, {"args", args}};
    REQUIRE(env.commit(o.doc, o.rev + 1, Json::array({without})).ok());
    CHECK_EQ(px(env.read_layer(o.doc, fix), kCx, kCy, 3), 0);
    args["sample_all"] = true;
    const Json with{{"op", "stroke.apply"}, {"target_id", fix}, {"args", args}};
    REQUIRE(env.commit(o.doc, o.rev + 2, Json::array({with})).ok());
    const std::vector<std::uint8_t> layer = env.read_layer(o.doc, fix);
    CHECK_EQ(px(layer, kCx, kCy, 3), 255);
    CHECK_EQ(px(layer, 5, 5, 3), 0);
    CHECK_EQ(magenta_left(env.read_composite(o.doc)), 0);
    CHECK(magenta_left(env.read_layer(o.doc, o.layer)) > 900);
  }
}
