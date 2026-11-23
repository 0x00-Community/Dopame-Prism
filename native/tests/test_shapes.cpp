#include "harness.hpp"
#include "service_env.hpp"

#include <cmath>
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

  Call commit(Json ops) {
    Call c = env.commit(id, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  }

  Json nodes() { return env.call("document.snapshot", {{"document_id", id}}).result()["nodes"]; }

  std::array<int, 4> layer_px(const std::string &layer, int x, int y) {
    Call c = env.call("layer.read",
                      {{"document_id", id}, {"layer_id", layer}, {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    const std::uint8_t *p = c.binary.bytes();
    return {p[0], p[1], p[2], p[3]};
  }
};

Json shape(const char *kind, double x, double y, double w, double h, double radius = 0) {
  Json s{{"kind", kind}, {"x", x}, {"y", y}, {"w", w}, {"h", h}, {"fill", {200, 40, 10}}};
  if (radius > 0) {
    s["radius"] = radius;
  }
  return s;
}

}

TEST(shapes_render_edit_and_follow_geometry_ops) {
  Env env;
  Json snap = env.create(120, 80);
  Doc d{env, snap["document_id"]};

  REQUIRE(d.commit({{{"op", "shape.create"}, {"args", {{"shape", shape("rect", 10, 10, 30, 20)}}}}}).ok());
  std::string rect = d.nodes().back()["id"];
  Json n = d.nodes().back();
  CHECK_EQ(n["kind"].get<std::string>(), std::string("shape"));
  CHECK_EQ(n["name"].get<std::string>(), std::string("Rectangle"));
  CHECK_EQ(n["bounds"], Json({{"x", 10}, {"y", 10}, {"w", 30}, {"h", 20}}));
  CHECK(d.layer_px(rect, 10, 10) == (std::array<int, 4>{200, 40, 10, 255}));
  CHECK_EQ(d.layer_px(rect, 9, 10)[3], 0);

  // Ellipse: anti-aliased rim, solid centre.
  REQUIRE(d.commit({{{"op", "shape.create"}, {"args", {{"shape", shape("ellipse", 50, 10, 40, 40)}}}}}).ok());
  std::string ell = d.nodes().back()["id"];
  CHECK_EQ(d.layer_px(ell, 70, 30)[3], 255);
  CHECK_EQ(d.layer_px(ell, 51, 11)[3], 0);
  bool soft = false;
  for (int x = 50; x < 75; ++x) {
    const int a = d.layer_px(ell, x, 14)[3];
    soft = soft || (a > 0 && a < 255);
  }
  CHECK(soft);

  // Rounded rectangle: corners cut, edges solid.
  REQUIRE(d.commit({{{"op", "shape.create"}, {"args", {{"shape", shape("rounded_rect", 10, 40, 40, 30, 10)}}}}}).ok());
  std::string rr = d.nodes().back()["id"];
  CHECK_EQ(d.layer_px(rr, 10, 40)[3], 0);
  CHECK_EQ(d.layer_px(rr, 30, 40)[3], 255);
  CHECK_EQ(d.nodes().back()["shape"]["radius"].get<double>(), 10.0);

  // Update: new geometry and colour, a structure change, undoable.
  Json changed = shape("rect", 20, 15, 10, 10);
  changed["fill"] = {0, 0, 255};
  Call up = d.commit({{{"op", "shape.update"}, {"target_id", rect}, {"args", {{"shape", changed}}}}});
  REQUIRE(up.ok());
  CHECK(up.result()["affected"]["structure"].get<bool>());
  CHECK_EQ(d.layer_px(rect, 10, 10)[3], 0);
  CHECK(d.layer_px(rect, 25, 20) == (std::array<int, 4>{0, 0, 255, 255}));
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  CHECK(d.layer_px(rect, 10, 10) == (std::array<int, 4>{200, 40, 10, 255}));

  // Translate moves the geometry with the pixels.
  REQUIRE(d.commit({{{"op", "layer.translate"}, {"target_id", rect}, {"args", {{"dx", 5}, {"dy", -3}}}}}).ok());
  CHECK_EQ(d.nodes()[1]["shape"]["x"].get<double>(), 15.0);
  CHECK_EQ(d.nodes()[1]["shape"]["y"].get<double>(), 7.0);
  CHECK_EQ(d.layer_px(rect, 15, 7)[3], 255);

  // Axis-aligned transform scales the geometry and renders crisp; rotation is refused.
  REQUIRE(d.commit({{{"op", "layer.transform"},
                     {"target_id", rect},
                     {"args", {{"matrix", {2, 0, 0, 2, -15, -7}}, {"resample", "bilinear"}}}}})
              .ok());
  CHECK_EQ(d.nodes()[1]["shape"]["w"].get<double>(), 60.0);
  CHECK_EQ(d.layer_px(rect, 15, 7)[3], 255);
  CHECK_EQ(d.layer_px(rect, 74, 46)[3], 255);
  CHECK_EQ(d.layer_px(rect, 75, 46)[3], 0);
  Call rot = d.commit({{{"op", "layer.transform"},
                        {"target_id", rect},
                        {"args", {{"matrix", {0.7071, 0.7071, -0.7071, 0.7071, 0, 0}}, {"resample", "bilinear"}}}}});
  CHECK_EQ(rot.code(), std::string("INVALID_ARGUMENT"));
  CHECK(rot.response.dump().find("rasterize the shape layer first") != std::string::npos);

  // Pixel ops need rasterizing; afterwards they work and the layer is raster.
  CHECK_EQ(d.commit({{{"op", "fill.apply"}, {"target_id", ell}, {"args", {{"color", {1, 2, 3, 255}}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  REQUIRE(d.commit({{{"op", "layer.rasterize"}, {"target_id", ell}}}).ok());
  CHECK_EQ(d.nodes()[2]["kind"].get<std::string>(), std::string("raster"));
  CHECK(d.commit({{{"op", "fill.apply"}, {"target_id", ell}, {"args", {{"color", {1, 2, 3, 255}}}}}}).ok());

  // Image size scales the geometry and renders it again: edges stay hard.
  REQUIRE(
      d.commit({{{"op", "image.resize"}, {"args", {{"width", 240}, {"height", 160}, {"resample", "bicubic"}}}}}).ok());
  Json rrn = d.nodes()[3];
  CHECK_EQ(rrn["shape"]["w"].get<double>(), 80.0);
  CHECK_EQ(rrn["shape"]["radius"].get<double>(), 20.0);
  CHECK_EQ(d.layer_px(rr, 60, 80)[3], 255);
  CHECK_EQ(d.layer_px(rr, 60, 79)[3], 0);

  CHECK_EQ(d.commit({{{"op", "shape.create"}, {"args", {{"shape", shape("star", 0, 0, 1, 1)}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(
      d.commit({{{"op", "shape.update"}, {"target_id", ell}, {"args", {{"shape", shape("rect", 0, 0, 1, 1)}}}}}).code(),
      std::string("INVALID_ARGUMENT"));
  Call exported = env.call("document.export", {{"document_id", d.id}, {"format", "psd"}});
  REQUIRE(exported.ok());
  CHECK(exported.result()["export_report"]["degraded"].dump().find("shape layer") != std::string::npos);
}

TEST(shapes_polygon_star_and_line) {
  ThreadPool pool{2};
  ShapeSpec tri;
  tri.kind = ShapeLayerKind::Polygon;
  tri.sides = 3;
  tri.x = 0;
  tri.y = 0;
  tri.w = 100;
  tri.h = 100;
  tri.fill = {255, 0, 0};
  Raster t = render_shape(tri, 100, 100, pool);
  CHECK(t.pixel(50, 10)[3] == 255);
  CHECK(t.pixel(50, 70)[3] == 255);
  CHECK(t.pixel(5, 10)[3] == 0);
  CHECK(t.pixel(95, 10)[3] == 0);
  ShapeSpec star = tri;
  star.sides = 5;
  star.star = 0.6;
  Raster s = render_shape(star, 100, 100, pool);
  CHECK(s.pixel(50, 50)[3] == 255);
  CHECK(s.pixel(50, 3)[3] > 0);
  CHECK(s.pixel(30, 15)[3] == 0);
  ShapeSpec line;
  line.kind = ShapeLayerKind::Line;
  line.x = 90;
  line.y = 10;
  line.w = -80;
  line.h = 80;
  line.weight = 6;
  line.fill = {0, 0, 255};
  Raster l = render_shape(line, 100, 100, pool);
  CHECK(l.pixel(50, 50)[3] == 255);
  CHECK(l.pixel(51, 48)[3] == 255);
  CHECK(l.pixel(60, 60)[3] == 0);
  CHECK(l.pixel(10, 10)[3] == 0);
}
