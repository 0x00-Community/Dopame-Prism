#include "harness.hpp"
#include "service_env.hpp"

#include "editor/operators/style/shape.hpp"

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

  REQUIRE(d.commit({{{"op", "shape.create"}, {"args", {{"shape", shape("rounded_rect", 10, 40, 40, 30, 10)}}}}}).ok());
  std::string rr = d.nodes().back()["id"];
  CHECK_EQ(d.layer_px(rr, 10, 40)[3], 0);
  CHECK_EQ(d.layer_px(rr, 30, 40)[3], 255);
  CHECK_EQ(d.nodes().back()["shape"]["radius"].get<double>(), 10.0);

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

  REQUIRE(d.commit({{{"op", "layer.translate"}, {"target_id", rect}, {"args", {{"dx", 5}, {"dy", -3}}}}}).ok());
  CHECK_EQ(d.nodes()[1]["shape"]["x"].get<double>(), 15.0);
  CHECK_EQ(d.nodes()[1]["shape"]["y"].get<double>(), 7.0);
  CHECK_EQ(d.layer_px(rect, 15, 7)[3], 255);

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
  REQUIRE(rot.ok());
  CHECK(std::fabs(d.nodes()[1]["shape"]["angle"].get<double>() - 45.0) < 0.01);
  CHECK_EQ(d.nodes()[1]["kind"].get<std::string>(), std::string("shape"));
  Call skew = d.commit({{{"op", "layer.transform"},
                         {"target_id", rect},
                         {"args", {{"matrix", {1, 0, 0.5, 1, 0, 0}}, {"resample", "bilinear"}}}}});
  CHECK_EQ(skew.code(), std::string("INVALID_ARGUMENT"));

  CHECK_EQ(d.commit({{{"op", "fill.apply"}, {"target_id", ell}, {"args", {{"color", {1, 2, 3, 255}}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  REQUIRE(d.commit({{{"op", "layer.rasterize"}, {"target_id", ell}}}).ok());
  CHECK_EQ(d.nodes()[2]["kind"].get<std::string>(), std::string("raster"));
  CHECK(d.commit({{{"op", "fill.apply"}, {"target_id", ell}, {"args", {{"color", {1, 2, 3, 255}}}}}}).ok());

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

TEST(shapes_triangle_outline_matches_the_page_and_renders) {
  struct Ref {
    double r;
    double d;
    std::size_t n;
    double a[4];
  };
  const Ref refs[] = {{12, 0, 42, {49.824020, 36.281567, 93.817222, 96.169200}},
                      {12, 3, 54, {47.280025, 34.691571, 95.271528, 99.093926}},
                      {0, 2, 6, {60.0, 16.226408, 102.0, 6.391505}},
                      {100, 0, 90, {36.499947, 57.600085, 85.721709, 81.923145}}};
  for (const Ref &ref : refs) {
    std::vector<double> pts;
    triangle_outline(pts, 10, 20, 100, 80, ref.r, ref.d);
    REQUIRE(pts.size() == ref.n);
    const std::size_t h = pts.size() / 2;
    const double got[4] = {pts[0], pts[1], pts[h], pts[h + 1]};
    for (int i = 0; i < 4; ++i) {
      CHECK(std::fabs(got[i] - ref.a[i]) < 1e-5);
    }
  }
  std::vector<double> circle;
  triangle_outline(circle, 10, 20, 100, 80, 1000, 0);
  const double side = std::hypot(50.0, 80.0);
  const double per = 100 + 2 * side;
  const double ix = (100 * 60 + side * 110 + side * 10) / per;
  const double iy = (100 * 20 + side * 100 + side * 100) / per;
  for (std::size_t i = 0; i + 1 < circle.size(); i += 2) {
    CHECK(std::fabs(std::hypot(circle[i] - ix, circle[i + 1] - iy) - 100 * 80 / per) < 1e-6);
  }

  Env env;
  Json snap = env.create(120, 100);
  Doc d{env, snap["document_id"]};
  REQUIRE(d.commit({{{"op", "shape.create"}, {"args", {{"shape", shape("triangle", 10, 10, 100, 80)}}}}}).ok());
  Json n = d.nodes().back();
  const std::string sharp = n["id"];
  CHECK_EQ(n["name"].get<std::string>(), std::string("Triangle"));
  CHECK(!n["shape"].contains("radius"));
  CHECK_EQ(d.layer_px(sharp, 60, 60)[3], 255);
  CHECK_EQ(d.layer_px(sharp, 60, 11)[3] > 0, true);
  CHECK_EQ(d.layer_px(sharp, 15, 15)[3], 0);
  CHECK_EQ(d.layer_px(sharp, 105, 15)[3], 0);
  CHECK_EQ(d.layer_px(sharp, 11, 89)[3], 255);
  REQUIRE(d.commit({{{"op", "shape.create"}, {"args", {{"shape", shape("triangle", 10, 10, 100, 80, 15)}}}}}).ok());
  n = d.nodes().back();
  const std::string round = n["id"];
  CHECK_EQ(n["shape"]["radius"].get<double>(), 15.0);
  CHECK_EQ(d.layer_px(round, 11, 89)[3], 0);
  CHECK_EQ(d.layer_px(round, 60, 11)[3], 0);
  CHECK_EQ(d.layer_px(round, 60, 60)[3], 255);
  Json flipped = n["shape"];
  flipped["angle"] = 180;
  REQUIRE(d.commit({{{"op", "shape.update"}, {"target_id", round}, {"args", {{"shape", flipped}}}}}).ok());
  CHECK_EQ(d.nodes().back()["shape"]["angle"].get<double>(), 180.0);
  CHECK_EQ(d.layer_px(round, 60, 85)[3], 0);
  CHECK_EQ(d.layer_px(round, 60, 40)[3], 255);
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

TEST(canvas_trim_based_on_corner_and_sides) {
  Env env;
  Json snap = env.create(64, 48);
  const std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  Json fill{{"op", "fill.apply"},
            {"target_id", bg},
            {"args", {{"color", {255, 0, 0, 255}}, {"rect", {{"x", 10}, {"y", 8}, {"w", 20}, {"h", 12}}}}}};
  REQUIRE(env.commit(doc, 0, Json::array({fill})).ok());
  REQUIRE(env.commit(doc, 1, Json::array({{{"op", "canvas.trim"}, {"args", {{"based_on", "top_left"}}}}})).ok());
  Json s = env.snapshot(doc);
  CHECK_EQ(s["width"].get<int>(), 20);
  CHECK_EQ(s["height"].get<int>(), 12);
  Json snap2 = env.create(64, 48);
  const std::string doc2 = snap2["document_id"];
  const std::string bg2 = snap2["nodes"][0]["id"];
  fill["target_id"] = bg2;
  REQUIRE(env.commit(doc2, 0, Json::array({fill})).ok());
  REQUIRE(env.commit(doc2, 1,
                     Json::array(
                         {{{"op", "canvas.trim"},
                           {"args", {{"based_on", "top_left"}, {"top", false}, {"bottom", false}, {"right", false}}}}}))
              .ok());
  Json s2 = env.snapshot(doc2);
  CHECK_EQ(s2["width"].get<int>(), 54);
  CHECK_EQ(s2["height"].get<int>(), 48);
  CHECK(!env.commit(doc2, 2, Json::array({{{"op", "canvas.trim"}, {"args", {{"based_on", "transparent"}}}}})).ok() ||
        env.snapshot(doc2)["width"].get<int>() == 54);
}

TEST(composite_histogram_counts_visible_pixels) {
  Env env;
  Json snap = env.create(40, 30);
  const std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  Json fill{{"op", "fill.apply"},
            {"target_id", bg},
            {"args", {{"color", {255, 0, 0, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 10}, {"h", 30}}}}}};
  REQUIRE(env.commit(doc, 0, Json::array({fill})).ok());
  Call h = env.call("composite.histogram", {{"document_id", doc}});
  REQUIRE(h.ok());
  const Json &r = h.result();
  CHECK_EQ(r["r"][255].get<int>(), 40 * 30);
  CHECK_EQ(r["g"][0].get<int>(), 300);
  CHECK_EQ(r["g"][255].get<int>(), 900);
  CHECK_EQ(r["l"][255].get<int>(), 900);
  CHECK_EQ(r["l"][76].get<int>(), 300);
}

TEST(image_apply_channel_with_multiply) {
  Env env;
  Json snap = env.create(32, 16);
  const std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(env.commit(doc, 0, Json::array({{{"op", "layer.create"}, {"args", {{"name", "src"}}}}})).ok());
  Json nodes = env.snapshot(doc)["nodes"];
  std::string src;
  for (const Json &n : nodes) {
    if (n["name"] == "src") {
      src = n["id"];
    }
  }
  REQUIRE(!src.empty());
  Json fill{{"op", "fill.apply"},
            {"target_id", src},
            {"args", {{"color", {255, 0, 0, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 8}, {"h", 16}}}}}};
  REQUIRE(env.commit(doc, 1, Json::array({fill})).ok());
  Json apply{{"op", "image.apply"},
             {"target_id", bg},
             {"args", {{"source_id", src}, {"channel", "green"}, {"mode", "multiply"}, {"opacity", 1.0}}}};
  REQUIRE(env.commit(doc, 2, Json::array({apply})).ok());
  const std::vector<std::uint8_t> px = env.read_layer(doc, bg);
  CHECK_EQ(+px[4 * 2 + 0], 0);
  CHECK_EQ(+px[4 * 20 + 0], 255);
  CHECK_EQ(+px[(32 * 10 + 2) * 4 + 1], 0);
  Json merged{{"op", "image.apply"},
              {"target_id", bg},
              {"args", {{"source_id", "merged"}, {"invert", true}, {"mode", "screen"}}}};
  CHECK(env.commit(doc, 3, Json::array({merged})).ok());
}

TEST(pattern_stamp_paints_the_tile) {
  Env env;
  Json snap = env.create(40, 20);
  const std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  std::vector<std::uint8_t> tile(2 * 2 * 4, 255);
  for (int i = 0; i < 4; ++i) {
    tile[static_cast<std::size_t>(i) * 4 + 1] = (i == 0 || i == 3) ? 0 : 255;
    tile[static_cast<std::size_t>(i) * 4 + 2] = (i == 0 || i == 3) ? 0 : 255;
  }
  Json stroke{{"op", "stroke.pattern"},
              {"target_id", bg},
              {"args",
               {{"w", 2},
                {"h", 2},
                {"binary_index", 0},
                {"aligned", true},
                {"size", 12},
                {"hardness", 1.0},
                {"opacity", 1.0},
                {"flow", 1.0},
                {"clip", nullptr},
                {"dabs", {10.5, 10.5, 30.5, 10.5}}}}};
  Call made = env.commit(doc, 0, Json::array({stroke}), Json::object(), tile);
  REQUIRE(made.ok());
  const std::vector<std::uint8_t> px = env.read_layer(doc, bg);
  auto at = [&](int x, int y, int c) { return +px[(static_cast<std::size_t>(y) * 40 + x) * 4 + c]; };
  CHECK_EQ(at(10, 10, 1), 0);
  CHECK_EQ(at(11, 10, 1), 255);
  CHECK_EQ(at(11, 11, 1), 0);
  CHECK_EQ(at(10, 10, 0), 255);
  CHECK_EQ(at(0, 0, 1), 255);
}

TEST(stroke_apply_with_a_sampled_tip_takes_the_request_binary) {
  Env env;
  Json snap = env.create(40, 20, "transparent");
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  auto stroke = [&](double x, bool tip) {
    Json args{{"tool", "brush"}, {"color", {0, 0, 0}}, {"size", 12}, {"hardness", 1.0}, {"opacity", 1.0},
              {"flow", 1.0},     {"clip", nullptr},     {"dabs", {x, 10.5}}};
    if (tip) {
      args["tip"] = Json{{"w", 4}, {"h", 4}, {"binary_index", 0}};
    }
    return Json{{"op", "stroke.apply"}, {"target_id", layer}, {"args", args}};
  };
  const std::vector<std::uint8_t> square(16, 255);
  Call made = env.commit(doc, 0, Json::array({stroke(10.5, true), stroke(30.5, false)}), Json::object(), square);
  REQUIRE(made.ok());
  const std::vector<std::uint8_t> px = env.read_layer(doc, layer);
  auto alpha = [&](int x, int y) { return +px[(static_cast<std::size_t>(y) * 40 + x) * 4 + 3]; };
  CHECK_EQ(alpha(14, 14), 255);
  CHECK_EQ(alpha(18, 10), 0);
  CHECK_EQ(alpha(35, 15), 0);
  CHECK_EQ(alpha(30, 10), 255);
  Call plain = env.commit(doc, 1, Json::array({stroke(10.5, false), stroke(30.5, false)}), Json::object());
  CHECK(plain.ok());
  Call missing = env.commit(doc, 2, Json::array({stroke(20.5, true)}), Json::object());
  CHECK(!missing.ok());
}

TEST(layer_matting_remove_black_and_defringe) {
  Env env;
  Json snap = env.create(20, 10, "transparent");
  const std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  auto fill = [&](std::vector<int> color, int x, int w) {
    return Json{{"op", "fill.apply"},
                {"target_id", bg},
                {"args", {{"color", color}, {"rect", {{"x", x}, {"y", 0}, {"w", w}, {"h", 10}}}}}};
  };
  REQUIRE(env.commit(doc, 0, Json::array({fill({64, 64, 64, 128}, 0, 5)})).ok());
  REQUIRE(env.commit(doc, 1,
                     Json::array({{{"op", "layer.matting"}, {"target_id", bg}, {"args", {{"mode", "remove_black"}}}}}))
              .ok());
  std::vector<std::uint8_t> px = env.read_layer(doc, bg);
  CHECK(std::abs(px[(5 * 20 + 2) * 4] - 128) <= 1);
  CHECK(std::abs(px[(5 * 20 + 2) * 4 + 3] - 128) <= 1);
  REQUIRE(env.commit(doc, 2, Json::array({fill({255, 0, 0, 255}, 10, 5), fill({0, 255, 0, 128}, 15, 2)})).ok());
  REQUIRE(
      env.commit(doc, 3,
                 Json::array(
                     {{{"op", "layer.matting"}, {"target_id", bg}, {"args", {{"mode", "defringe"}, {"width", 2}}}}}))
          .ok());
  px = env.read_layer(doc, bg);
  CHECK_EQ(+px[(5 * 20 + 15) * 4], 255);
  CHECK_EQ(+px[(5 * 20 + 15) * 4 + 1], 0);
  CHECK(std::abs(px[(5 * 20 + 15) * 4 + 3] - 128) <= 1);
  CHECK_EQ(+px[(5 * 20 + 12) * 4], 255);
}

TEST(shapes_keep_their_off_canvas_part_for_moves_and_the_drag_preview) {
  Env env;
  Json snap = env.create(120, 80);
  Doc d{env, snap["document_id"]};
  REQUIRE(d.commit({{{"op", "shape.create"}, {"args", {{"shape", shape("rect", 10, 10, 40, 30)}}}}}).ok());
  const std::string rect = d.nodes().back()["id"];
  auto move = [&](int dx) {
    return d.commit({{{"op", "layer.translate"}, {"target_id", rect}, {"args", {{"dx", dx}, {"dy", 0}}}}});
  };
  REQUIRE(move(90).ok());
  const Json moved = d.nodes().back();
  REQUIRE(moved.contains("outside"));
  CHECK_EQ(moved["content_bounds"]["w"].get<int>(), 40);
  Call ghost = env.call("layer.read",
                        {{"document_id", d.id}, {"layer_id", rect}, {"channel", "outside"}, {"dx", -90}, {"dy", 0}});
  REQUIRE(ghost.ok());
  CHECK_EQ(+ghost.binary.bytes()[(20 * 120 + 40) * 4 + 3], 255);
  REQUIRE(move(-90).ok());
  CHECK(!d.nodes().back().contains("outside"));
  CHECK(d.layer_px(rect, 49, 20) == (std::array<int, 4>{200, 40, 10, 255}));
  REQUIRE(d.commit({{{"op", "canvas.resize"},
                     {"target_id", ""},
                     {"args", {{"width", 40}, {"height", 80}, {"anchor", {0, 0}}}}}})
              .ok());
  CHECK(d.nodes().back().contains("outside"));
  REQUIRE(d.commit({{{"op", "canvas.resize"},
                     {"target_id", ""},
                     {"args", {{"width", 120}, {"height", 80}, {"anchor", {0, 0}}}}}})
              .ok());
  CHECK(d.layer_px(rect, 49, 20) == (std::array<int, 4>{200, 40, 10, 255}));
}

TEST(shapes_stroke_fill_none_and_rotation) {
  Env env;
  Json snap = env.create(120, 80);
  Doc d{env, snap["document_id"]};
  Json spec = shape("rect", 20, 20, 40, 30);
  spec["fill"] = Json::array({0, 0, 255});
  spec["stroke"] = {{"width", 4}, {"color", {255, 0, 0}}, {"align", "inside"}};
  REQUIRE(d.commit({{{"op", "shape.create"}, {"args", {{"shape", spec}}}}}).ok());
  const std::string id = d.nodes().back()["id"];
  CHECK(d.layer_px(id, 21, 35) == (std::array<int, 4>{255, 0, 0, 255}));
  CHECK(d.layer_px(id, 40, 35) == (std::array<int, 4>{0, 0, 255, 255}));
  CHECK_EQ(d.layer_px(id, 18, 35)[3], 0);
  spec["stroke"]["align"] = "outside";
  REQUIRE(d.commit({{{"op", "shape.update"}, {"target_id", id}, {"args", {{"shape", spec}}}}}).ok());
  CHECK(d.layer_px(id, 17, 35) == (std::array<int, 4>{255, 0, 0, 255}));
  CHECK(d.layer_px(id, 21, 35) == (std::array<int, 4>{0, 0, 255, 255}));
  spec["fill"] = nullptr;
  REQUIRE(d.commit({{{"op", "shape.update"}, {"target_id", id}, {"args", {{"shape", spec}}}}}).ok());
  CHECK_EQ(d.layer_px(id, 40, 35)[3], 0);
  CHECK(d.nodes().back()["shape"]["fill"].is_null());
  spec["stroke"] = nullptr;
  CHECK_EQ(d.commit({{{"op", "shape.update"}, {"target_id", id}, {"args", {{"shape", spec}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  Json square = shape("rect", 40, 20, 40, 40);
  square["angle"] = 45;
  REQUIRE(d.commit({{{"op", "shape.create"}, {"args", {{"shape", square}}}}}).ok());
  const std::string rot = d.nodes().back()["id"];
  CHECK_EQ(d.layer_px(rot, 60, 13)[3], 255);
  CHECK_EQ(d.layer_px(rot, 42, 22)[3], 0);
}

TEST(shapes_stroke_dashes_caps_and_corners) {
  Env env;
  Json snap = env.create(200, 120);
  Doc d{env, snap["document_id"]};
  Json spec = shape("rect", 20, 20, 160, 80);
  spec["fill"] = nullptr;
  spec["stroke"] = {{"width", 6}, {"color", {255, 0, 0}}, {"align", "center"}};
  REQUIRE(d.commit({{{"op", "shape.create"}, {"args", {{"shape", spec}}}}}).ok());
  const std::string id = d.nodes().back()["id"];
  auto run = [&](int y) {
    int on = 0;
    int changes = 0;
    bool last = false;
    for (int x = 30; x < 170; ++x) {
      const bool hit = d.layer_px(id, x, y)[3] > 128;
      on += hit ? 1 : 0;
      changes += x > 30 && hit != last ? 1 : 0;
      last = hit;
    }
    return std::make_pair(on, changes);
  };
  CHECK_EQ(run(20).first, 140);
  CHECK_EQ(run(20).second, 0);
  CHECK_EQ(d.layer_px(id, 17, 17)[3], 255);

  spec["stroke"]["dash"] = {4, 2};
  REQUIRE(d.commit({{{"op", "shape.update"}, {"target_id", id}, {"args", {{"shape", spec}}}}}).ok());
  CHECK_EQ(d.nodes().back()["shape"]["stroke"]["dash"], Json({4, 2}));
  const auto dashed = run(20);
  CHECK(dashed.first > 80 && dashed.first < 110);
  CHECK(dashed.second >= 6);

  spec["stroke"]["dash"] = {0, 2};
  spec["stroke"]["cap"] = "round";
  REQUIRE(d.commit({{{"op", "shape.update"}, {"target_id", id}, {"args", {{"shape", spec}}}}}).ok());
  const auto dotted = run(20);
  CHECK(dotted.first > 30 && dotted.first < 90);
  CHECK(dotted.second >= 10);

  spec["stroke"].erase("dash");
  spec["stroke"].erase("cap");
  spec["stroke"]["join"] = "round";
  REQUIRE(d.commit({{{"op", "shape.update"}, {"target_id", id}, {"args", {{"shape", spec}}}}}).ok());
  CHECK_EQ(d.layer_px(id, 17, 17)[3], 0);
  CHECK_EQ(run(20).first, 140);
  spec["stroke"]["join"] = "bevel";
  REQUIRE(d.commit({{{"op", "shape.update"}, {"target_id", id}, {"args", {{"shape", spec}}}}}).ok());
  CHECK_EQ(d.layer_px(id, 17, 17)[3], 0);
  CHECK_EQ(d.layer_px(id, 20, 17)[3], 255);

  spec["stroke"]["dash"] = {0, 0};
  CHECK_EQ(d.commit({{{"op", "shape.update"}, {"target_id", id}, {"args", {{"shape", spec}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
}
