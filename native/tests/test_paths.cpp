#include "harness.hpp"
#include "service_env.hpp"
#include <cstdio>

#include <cmath>
#include <set>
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

  Json snapshot() { return env.call("document.snapshot", {{"document_id", id}}).result(); }

  std::vector<std::uint8_t> selection(int w, int h) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(w * h), 0);
    Call c = env.call("selection.read", {{"document_id", id}, {"rect", {{"x", 0}, {"y", 0}, {"w", w}, {"h", h}}}});
    if (c.binary.size == out.size()) {
      out.assign(c.binary.bytes(), c.binary.bytes() + c.binary.size);
    }
    return out;
  }

  std::array<int, 4> px(int x, int y) {
    Call c = env.call("layer.read",
                      {{"document_id", id}, {"layer_id", layer}, {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    const std::uint8_t *p = c.binary.bytes();
    return {p[0], p[1], p[2], p[3]};
  }
};

Json corner(double x, double y) { return Json::array({x, y, x, y, x, y}); }

Json square(double x, double y, double s) {
  return Json::array(
      {Json{{"closed", true}, {"anchors", {corner(x, y), corner(x + s, y), corner(x + s, y + s), corner(x, y + s)}}}});
}

// A circle from four smooth anchors (handle length k * r).
Json circle(double cx, double cy, double r) {
  const double k = 0.5522847498 * r;
  Json anchors = Json::array({Json::array({cx + r, cy, cx + r, cy - k, cx + r, cy + k}),
                              Json::array({cx, cy + r, cx + k, cy + r, cx - k, cy + r}),
                              Json::array({cx - r, cy, cx - r, cy + k, cx - r, cy - k}),
                              Json::array({cx, cy - r, cx - k, cy - r, cx + k, cy - r})});
  return Json::array({Json{{"closed", true}, {"anchors", anchors}}});
}

Json op(const char *name, Json args, const std::string &target = "") {
  return {{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

}

TEST(paths_set_select_fill_rename_delete) {
  Env env;
  Json snap = env.create(100, 80);
  Doc d{env, snap["document_id"]};
  d.layer = snap["nodes"][0]["id"];

  Call made = d.commit({op("path.set", {{"subpaths", square(10, 10, 20)}})});
  REQUIRE(made.ok());
  CHECK(made.result()["affected"]["paths"].get<bool>());
  Json paths = d.snapshot()["paths"];
  REQUIRE(paths.size() == 1);
  CHECK_EQ(paths[0]["name"].get<std::string>(), std::string("Work Path"));
  const std::string p1 = paths[0]["id"];

  // A square path on whole pixels selects exactly those pixels.
  REQUIRE(d.commit({op("selection.from_path", {{"path_id", p1}, {"antialias", false}})}).ok());
  std::vector<std::uint8_t> sel = d.selection(100, 80);
  int on = 0;
  for (std::uint8_t v : sel) {
    on += v == 255 ? 1 : 0;
  }
  CHECK_EQ(on, 400);
  CHECK_EQ(sel[10 * 100 + 10], 255);
  CHECK_EQ(sel[9 * 100 + 10], 0);
  CHECK_EQ(sel[30 * 100 + 30], 0);

  // Reshape it into a circle: the selected area matches pi r^2 within 1 %.
  REQUIRE(d.commit({op("path.set", {{"path_id", p1}, {"subpaths", circle(50, 40, 25)}})}).ok());
  REQUIRE(d.commit({op("selection.from_path", {{"path_id", p1}})}).ok());
  sel = d.selection(100, 80);
  double area = 0;
  for (std::uint8_t v : sel) {
    area += v / 255.0;
  }
  CHECK(std::fabs(area - 3.14159265 * 625) < 0.01 * 3.14159265 * 625);

  // Fill ignores the selection and fills the path's area.
  REQUIRE(d.commit({op("selection.clear", Json::object())}).ok());
  REQUIRE(d.commit({op("selection.set", {{"mode", "replace"},
                                         {"shape", {{"kind", "rect"}, {"x", 0}, {"y", 0}, {"w", 5}, {"h", 5}}},
                                         {"antialias", false},
                                         {"feather", 0}})})
              .ok());
  REQUIRE(d.commit({op("path.fill", {{"path_id", p1}, {"color", {200, 0, 0, 255}}}, d.layer)}).ok());
  CHECK(d.px(50, 40) == (std::array<int, 4>{200, 0, 0, 255}));
  CHECK(d.px(50, 10) == (std::array<int, 4>{255, 255, 255, 255}));

  REQUIRE(d.commit({op("path.rename", {{"path_id", p1}, {"name", "Path 1"}})}).ok());
  CHECK_EQ(d.snapshot()["paths"][0]["name"].get<std::string>(), std::string("Path 1"));
  REQUIRE(d.commit({op("path.set", {{"subpaths", square(0, 0, 4)}})}).ok());
  CHECK_EQ(d.snapshot()["paths"][1]["id"].get<std::string>(), std::string("P2"));
  REQUIRE(d.commit({op("path.delete", {{"path_id", p1}})}).ok());
  CHECK_EQ(d.snapshot()["paths"].size(), static_cast<std::size_t>(1));
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  CHECK_EQ(d.snapshot()["paths"].size(), static_cast<std::size_t>(2));

  // Bad input.
  CHECK_EQ(d.commit({op("path.set", {{"subpaths", Json::array({Json{{"anchors", {{1, 2, 3}}}}})}})}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({op("selection.from_path", {{"path_id", "P9"}})}).code(), std::string("NOT_FOUND"));
  CHECK_EQ(d.commit({op("path.rename", {{"path_id", p1}, {"name", ""}})}).code(), std::string("INVALID_ARGUMENT"));
}

TEST(paths_open_paths_fill_as_closed_and_short_ones_select_nothing) {
  Env env;
  Json snap = env.create(40, 40);
  Doc d{env, snap["document_id"]};
  Json open = Json::array({Json{{"closed", false}, {"anchors", {corner(0, 0), corner(20, 0), corner(20, 20)}}}});
  REQUIRE(d.commit({op("path.set", {{"subpaths", open}})}).ok());
  const std::string p = d.snapshot()["paths"][0]["id"];
  REQUIRE(d.commit({op("selection.from_path", {{"path_id", p}, {"antialias", false}})}).ok());
  CHECK(d.snapshot()["selection"].is_object());
  Json line = Json::array({Json{{"closed", false}, {"anchors", {corner(0, 0), corner(20, 0)}}}});
  REQUIRE(d.commit({op("path.set", {{"path_id", p}, {"subpaths", line}})}).ok());
  REQUIRE(d.commit({op("selection.from_path", {{"path_id", p}})}).ok());
  CHECK(d.snapshot()["selection"].is_null());
}

TEST(paths_make_work_path_from_selection) {
  Env env;
  Json snap = env.create(100, 80);
  Doc d{env, snap["document_id"]};
  auto select = [&](const char *kind, int x, int y, int w, int h, const char *mode = "replace") {
    return d.commit({op("selection.set", {{"mode", mode},
                                          {"shape", {{"kind", kind}, {"x", x}, {"y", y}, {"w", w}, {"h", h}}},
                                          {"antialias", false},
                                          {"feather", 0}})});
  };
  CHECK_EQ(d.commit({op("path.from_selection", Json::object())}).code(), std::string("INVALID_ARGUMENT"));
  REQUIRE(select("rect", 20, 20, 40, 30).ok());
  REQUIRE(d.commit({op("path.from_selection", Json::object())}).ok());
  Json p = d.snapshot()["paths"][0];
  CHECK_EQ(p["name"].get<std::string>(), std::string("Work Path"));
  REQUIRE(p["subpaths"].size() == 1);
  Json anchors = p["subpaths"][0]["anchors"];
  REQUIRE(anchors.size() == 4);
  std::set<std::pair<int, int>> pts;
  for (const Json &a : anchors) {
    CHECK(a[0] == a[2] && a[1] == a[3]); // corners
    pts.insert({a[0].get<int>(), a[1].get<int>()});
  }
  CHECK(pts == (std::set<std::pair<int, int>>{{20, 20}, {60, 20}, {60, 50}, {20, 50}}));

  // An ellipse traces to mostly smooth anchors; the path selects about the same area.
  REQUIRE(select("ellipse", 10, 10, 70, 50).ok());
  const std::vector<std::uint8_t> before = d.selection(100, 80);
  REQUIRE(d.commit({op("path.from_selection", {{"tolerance", 1.0}})}).ok());
  Json e = d.snapshot()["paths"][1];
  int smooth = 0;
  for (const Json &a : e["subpaths"][0]["anchors"]) {
    smooth += a[0] != a[2] ? 1 : 0;
  }
  CHECK(smooth >= static_cast<int>(e["subpaths"][0]["anchors"].size()) / 2);
  REQUIRE(d.commit({op("selection.from_path", {{"path_id", e["id"]}})}).ok());
  const std::vector<std::uint8_t> after = d.selection(100, 80);
  double a0 = 0, a1 = 0, overlap = 0;
  for (std::size_t i = 0; i < before.size(); ++i) {
    a0 += before[i] / 255.0;
    a1 += after[i] / 255.0;
    overlap += std::min(before[i], after[i]) / 255.0;
  }
  CHECK(std::fabs(a1 - a0) < 0.03 * a0);
  CHECK(overlap > 0.96 * a0);

  // Two separate shapes give two subpaths.
  REQUIRE(select("rect", 5, 5, 10, 10).ok());
  REQUIRE(select("rect", 50, 40, 20, 20, "add").ok());
  REQUIRE(d.commit({op("path.from_selection", Json::object())}).ok());
  CHECK_EQ(d.snapshot()["paths"][2]["subpaths"].size(), static_cast<std::size_t>(2));
  CHECK_EQ(d.commit({op("path.from_selection", {{"tolerance", 20}})}).code(), std::string("INVALID_ARGUMENT"));

  // A rectangle with an ellipse added: exact corners plus a few curve anchors, and
  // the path selects about the same area.
  REQUIRE(select("rect", 10, 30, 40, 40).ok());
  REQUIRE(select("ellipse", 30, 10, 50, 40, "add").ok());
  const std::vector<std::uint8_t> mixed = d.selection(100, 80);
  REQUIRE(d.commit({op("path.from_selection", Json::object())}).ok());
  Json mp = d.snapshot()["paths"].back();
  const Json &ma = mp["subpaths"][0]["anchors"];
  CHECK(ma.size() >= 5 && ma.size() <= 14);
  bool corner = false;
  for (const Json &a : ma) {
    corner = corner || (a[0] == 10 && a[1] == 70 && a[2] == 10 && a[3] == 70);
  }
  CHECK(corner); // the bottom-left corner of the rectangle stays exact
  REQUIRE(d.commit({op("selection.from_path", {{"path_id", mp["id"]}})}).ok());
  const std::vector<std::uint8_t> back = d.selection(100, 80);
  double m0 = 0, m1 = 0;
  for (std::size_t i = 0; i < mixed.size(); ++i) {
    m0 += mixed[i] / 255.0;
    m1 += back[i] / 255.0;
  }
  CHECK(std::fabs(m1 - m0) < 0.03 * m0);

  // Curve fitting keeps the anchor count near Photoshop's (4-8 for an ellipse).
  for (int size : {20, 50, 70}) {
    REQUIRE(select("ellipse", 5, 5, size + 20, size).ok());
    REQUIRE(d.commit({op("path.from_selection", Json::object())}).ok());
    Json last = d.snapshot()["paths"].back();
    const Json &a4 = last["subpaths"][0]["anchors"];
    CHECK_EQ(a4.size(), static_cast<std::size_t>(4));
    if (a4.size() == 4) { // the first anchor is the top extreme, then right, bottom, left
      CHECK(std::fabs(a4[0][0].get<double>() - (15.0 + size / 2.0)) <= 1.5 &&
            std::fabs(a4[0][1].get<double>() - 5.0) <= 1.0);
      CHECK(std::fabs(a4[2][1].get<double>() - (5.0 + size)) <= 1.0);
    }
    REQUIRE(d.commit({op("path.from_selection", {{"tolerance", 0.5}})}).ok());
    last = d.snapshot()["paths"].back();
    CHECK(last["subpaths"][0]["anchors"].size() >= 4 && last["subpaths"][0]["anchors"].size() <= 8);
  }
}

// Guides are document state: canvas operations move them like path anchors, undo puts them back, a quarter turn
// swaps their axis and an arbitrary rotation leaves them where they were.
TEST(guides_follow_canvas_operations) {
  Env env;
  Json snap = env.create(100, 80);
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  };
  auto guides = [&]() { return env.call("document.snapshot", {{"document_id", doc}}).result()["guides"]; };
  auto op = [](const char *name, Json args) { return Json{{"op", name}, {"target_id", ""}, {"args", std::move(args)}}; };
  CHECK_EQ(guides(), Json({{"h", Json::array()}, {"v", Json::array()}}));
  REQUIRE(commit({op("document.guides.set", {{"h", {10}}, {"v", {30}}})}).ok());
  CHECK_EQ(commit({op("document.guides.set", {{"h", {"x"}}})}).code(), std::string("INVALID_ARGUMENT"));
  REQUIRE(commit({op("canvas.resize", {{"width", 200}, {"height", 80}, {"anchor", {0.5, 0.5}}})}).ok());
  CHECK_EQ(guides(), Json({{"h", {10}}, {"v", {80}}}));
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}}).ok());
  rev += 1;
  CHECK_EQ(guides(), Json({{"h", {10}}, {"v", {30}}}));
  REQUIRE(commit({op("image.rotate", {{"rotation", "cw90"}})}).ok());
  CHECK_EQ(guides(), Json({{"h", {30}}, {"v", {70}}}));
  REQUIRE(commit({op("image.resize", {{"width", 160}, {"height", 200}, {"resample", "nearest"}})}).ok());
  CHECK_EQ(guides(), Json({{"h", {60}}, {"v", {140}}}));
  REQUIRE(commit({op("canvas.crop", {{"x", 20}, {"y", 10}, {"w", 100}, {"h", 100}})}).ok());
  CHECK_EQ(guides(), Json({{"h", {50}}, {"v", {120}}}));
  REQUIRE(commit({op("image.rotate", {{"rotation", "arbitrary"}, {"angle", 30}})}).ok());
  CHECK_EQ(guides(), Json({{"h", {50}}, {"v", {120}}}));
}
