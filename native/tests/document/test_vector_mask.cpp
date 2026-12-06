#include "harness.hpp"
#include "service_env.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace editor;
using namespace service_env;

namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr int kW = 120;
constexpr int kH = 80;

Json op(const std::string &name, const std::string &target, Json args = Json::object()) {
  return Json{{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

Json rect_path(double x, double y, double w, double h) {
  auto a = [](double px, double py) { return Json::array({px, py, px, py, px, py}); };
  return Json::array(
      {Json{{"closed", true}, {"anchors", Json::array({a(x, y), a(x + w, y), a(x + w, y + h), a(x, y + h)})}}});
}

Json node(const Json &snapshot, const std::string &id) {
  for (const Json &n : snapshot["nodes"]) {
    if (n["id"] == id) {
      return n;
    }
  }
  return nullptr;
}

struct Doc {
  Env env;
  std::string id;
  std::string layer;
  std::uint64_t rev = 0;

  Doc() {
    Json snap = env.create(kW, kH);
    id = snap["document_id"];
    REQUIRE(commit({op("layer.create", "", {{"name", "Red"}, {"fill", Json::array({255, 0, 0, 255})}})}));
    layer = env.snapshot(id)["nodes"][1]["id"];
  }

  bool commit(Json ops) {
    Call c = env.commit(id, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c.ok();
  }

  Call commit_call(Json ops) {
    Call c = env.commit(id, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  }

  std::array<int, 4> px(int x, int y) {
    Bytes all = env.read_composite(id);
    const std::size_t at = (static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)) * 4;
    return {all[at], all[at + 1], all[at + 2], all[at + 3]};
  }

  Bytes mask() {
    Call c = env.call("mask.read", {{"document_id", id}, {"layer_id", layer}});
    return Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  }
};

bool red(const std::array<int, 4> &p) { return p[0] == 255 && p[1] == 0 && p[2] == 0; }
bool white(const std::array<int, 4> &p) { return p[0] == 255 && p[1] == 255 && p[2] == 255; }

}

TEST(vector_mask_hides_the_layer_outside_its_path) {
  Doc d;
  Call add =
      d.commit_call({op("vector_mask.add", d.layer, {{"from", "path"}, {"subpaths", rect_path(20, 10, 40, 40)}})});
  REQUIRE(add.ok());
  const Json snap = add.result()["snapshot"];
  const Json n = node(snap, d.layer);
  REQUIRE(n.contains("vector_mask"));
  CHECK(!n.contains("mask"));
  CHECK_EQ(n["display_mask"]["enabled"].get<bool>(), true);
  CHECK_EQ(n["display_mask"]["default"].get<int>(), 0);
  bool listed = false;
  for (const Json &p : snap["paths"]) {
    listed = listed || (p["id"] == "vm:" + d.layer && p["vector_mask"] == d.layer);
  }
  CHECK(listed);
  bool mask_rect = false;
  for (const Json &r : add.result()["affected"]["rects"]) {
    mask_rect = mask_rect || (r.value("channel", "") == "mask" && r["layer_id"] == d.layer);
  }
  CHECK(mask_rect);
  CHECK(red(d.px(30, 30)));
  CHECK(white(d.px(5, 5)));
  CHECK(white(d.px(70, 30)));
  const Bytes m = d.mask();
  REQUIRE(m.size() == static_cast<std::size_t>(kW * kH));
  CHECK_EQ(static_cast<int>(m[30 * kW + 30]), 255);
  CHECK_EQ(static_cast<int>(m[5 * kW + 5]), 0);
}

TEST(vector_mask_reveal_all_and_hide_all) {
  Doc d;
  REQUIRE(d.commit({op("vector_mask.add", d.layer, {{"from", "reveal_all"}})}));
  CHECK(red(d.px(1, 1)));
  CHECK(red(d.px(100, 70)));
  REQUIRE(d.commit({op("vector_mask.delete", d.layer)}));
  REQUIRE(d.commit({op("vector_mask.add", d.layer, {{"from", "hide_all"}})}));
  CHECK(white(d.px(1, 1)));
  CHECK(white(d.px(100, 70)));
  CHECK(!d.commit({op("vector_mask.add", d.layer, {{"from", "hide_all"}})}));
}

TEST(vector_mask_combines_with_the_pixel_mask) {
  Doc d;
  REQUIRE(d.commit({op("selection.set", "",
                       {{"mode", "replace"}, {"shape", {{"kind", "rect"}, {"x", 0}, {"y", 0}, {"w", 40}, {"h", kH}}}}),
                    op("mask.add", d.layer, {{"from", "selection"}}), op("selection.clear", "")}));
  REQUIRE(d.commit({op("vector_mask.add", d.layer, {{"from", "path"}, {"subpaths", rect_path(20, 10, 40, 40)}})}));
  CHECK(red(d.px(30, 30)));
  CHECK(white(d.px(50, 30)));
  CHECK(white(d.px(10, 5)));
  const std::uint64_t g1 = node(d.env.snapshot(d.id), d.layer)["display_mask"]["generation"];
  REQUIRE(d.commit({op("vector_mask.enable", d.layer, {{"enabled", false}})}));
  CHECK(red(d.px(10, 5)));
  CHECK(white(d.px(50, 30)));
  const std::uint64_t g2 = node(d.env.snapshot(d.id), d.layer)["display_mask"]["generation"];
  CHECK(g2 != g1);
  REQUIRE(d.commit(
      {op("vector_mask.enable", d.layer, {{"enabled", true}}), op("mask.enable", d.layer, {{"enabled", false}})}));
  CHECK(red(d.px(50, 30)));
  CHECK(white(d.px(10, 5)));
  const Bytes m = d.mask();
  CHECK_EQ(static_cast<int>(m[30 * kW + 50]), 255);
  CHECK_EQ(static_cast<int>(m[5 * kW + 10]), 0);
}

TEST(vector_mask_path_edits_moves_and_undo) {
  Doc d;
  REQUIRE(d.commit({op("vector_mask.add", d.layer, {{"from", "path"}, {"subpaths", rect_path(20, 10, 40, 40)}})}));
  REQUIRE(d.commit({op("path.set", "", {{"path_id", "vm:" + d.layer}, {"subpaths", rect_path(60, 10, 40, 40)}})}));
  CHECK(white(d.px(30, 30)));
  CHECK(red(d.px(70, 30)));
  REQUIRE(d.commit({op("layer.translate", d.layer, {{"dx", -50}, {"dy", 0}})}));
  CHECK(red(d.px(30, 30)));
  CHECK(white(d.px(70, 30)));
  Json path;
  const Json moved = d.env.snapshot(d.id);
  for (const Json &p : moved["paths"]) {
    if (p["id"] == "vm:" + d.layer) {
      path = p;
    }
  }
  REQUIRE(path.is_object());
  CHECK_EQ(path["subpaths"][0]["anchors"][0][0].get<double>(), 10.0);
  REQUIRE(d.env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  CHECK(white(d.px(30, 30)));
  CHECK(red(d.px(70, 30)));
  CHECK(!d.commit({op("path.rename", "", {{"path_id", "vm:" + d.layer}, {"name", "X"}})}));
  REQUIRE(d.commit({op("selection.from_path", "", {{"path_id", "vm:" + d.layer}})}));
  CHECK(!d.env.snapshot(d.id)["selection"].is_null());
  REQUIRE(d.commit({op("path.delete", "", {{"path_id", "vm:" + d.layer}})}));
  CHECK(!node(d.env.snapshot(d.id), d.layer).contains("vector_mask"));
  CHECK(red(d.px(5, 5)));
}

TEST(vector_mask_density_feather_and_rasterize) {
  Doc d;
  REQUIRE(d.commit({op("vector_mask.add", d.layer, {{"from", "path"}, {"subpaths", rect_path(20, 10, 40, 40)}})}));
  REQUIRE(d.commit({op("vector_mask.properties", d.layer, {{"density", 0.5}})}));
  const std::array<int, 4> half = d.px(5, 5);
  CHECK(half[0] == 255 && half[1] >= 126 && half[1] <= 128);
  CHECK(red(d.px(30, 30)));
  REQUIRE(d.commit({op("vector_mask.properties", d.layer, {{"density", 1.0}, {"feather", 4.0}})}));
  const Bytes soft = d.mask();
  const int edge = soft[30 * kW + 20];
  CHECK(edge > 60 && edge < 200);
  CHECK_EQ(static_cast<int>(soft[30 * kW + 40]), 255);
  REQUIRE(d.commit({op("vector_mask.rasterize", d.layer)}));
  const Json n = node(d.env.snapshot(d.id), d.layer);
  CHECK(!n.contains("vector_mask"));
  REQUIRE(n.contains("mask"));
  CHECK(d.mask() == soft);
}

TEST(vector_mask_follows_canvas_rotation) {
  Doc d;
  REQUIRE(d.commit({op("vector_mask.add", d.layer, {{"from", "path"}, {"subpaths", rect_path(0, 0, 30, 20)}})}));
  REQUIRE(d.commit({op("image.rotate", "", {{"rotation", "180"}})}));
  Bytes all = d.env.read_composite(d.id);
  const auto at = [&](int x, int y) {
    const std::size_t i = (static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)) * 4;
    return std::array<int, 4>{all[i], all[i + 1], all[i + 2], all[i + 3]};
  };
  CHECK(red(at(kW - 5, kH - 5)));
  CHECK(white(at(5, 5)));
}

TEST(vector_mask_subpath_operations) {
  Doc d;
  Json outer = rect_path(10, 10, 60, 60)[0];
  Json inner = rect_path(30, 30, 20, 20)[0];
  inner["op"] = "subtract";
  REQUIRE(d.commit({op("vector_mask.add", d.layer, {{"from", "path"}, {"subpaths", Json::array({outer, inner})}})}));
  CHECK(red(d.px(15, 15)));
  CHECK(white(d.px(40, 40)));
  CHECK(white(d.px(80, 40)));
  Json cross = rect_path(50, 20, 40, 20)[0];
  cross["op"] = "intersect";
  REQUIRE(d.commit({op("path.set", "", {{"path_id", "vm:" + d.layer}, {"subpaths", Json::array({outer, cross})}})}));
  CHECK(red(d.px(60, 30)));
  CHECK(white(d.px(15, 15)));
  CHECK(white(d.px(80, 30)));
  Json other = rect_path(50, 20, 40, 20)[0];
  other["op"] = "exclude";
  REQUIRE(d.commit({op("path.set", "", {{"path_id", "vm:" + d.layer}, {"subpaths", Json::array({outer, other})}})}));
  CHECK(red(d.px(15, 15)));
  CHECK(white(d.px(60, 30)));
  CHECK(red(d.px(80, 30)));
  Json lone = rect_path(10, 10, 60, 60)[0];
  lone["op"] = "subtract";
  REQUIRE(d.commit({op("path.set", "", {{"path_id", "vm:" + d.layer}, {"subpaths", Json::array({lone})}})}));
  CHECK(red(d.px(90, 70)));
  CHECK(white(d.px(40, 40)));
  Json bad = rect_path(10, 10, 60, 60)[0];
  bad["op"] = "multiply";
  CHECK(!d.commit({op("path.set", "", {{"path_id", "vm:" + d.layer}, {"subpaths", Json::array({bad})}})}));
}

TEST(fill_layer_created_with_a_vector_mask_is_a_custom_shape) {
  Env env;
  Json snap = env.create(kW, kH);
  const std::string doc = snap["document_id"];
  Json ring = Json::array({rect_path(10, 10, 60, 60)[0], rect_path(30, 30, 20, 20)[0]});
  ring[1]["op"] = "subtract";
  Call c = env.commit(doc, 0,
                      {op("fill_layer.create", "",
                          {{"name", "Shape 1"},
                           {"fill", {{"kind", "solid"}, {"color", {0, 0, 255}}}},
                           {"vector_mask", {{"subpaths", ring}}}})});
  REQUIRE(c.ok());
  const Json n = c.result()["snapshot"]["nodes"][1];
  CHECK_EQ(n["kind"].get<std::string>(), std::string("fill"));
  REQUIRE(n.contains("vector_mask"));
  CHECK_EQ(n["vector_mask"]["subpaths"][1]["op"].get<std::string>(), std::string("subtract"));
  Bytes all = env.read_composite(doc);
  auto at = [&](int x, int y) { return static_cast<int>(all[(static_cast<std::size_t>(y) * kW + x) * 4 + 2]); };
  auto rch = [&](int x, int y) { return static_cast<int>(all[(static_cast<std::size_t>(y) * kW + x) * 4]); };
  CHECK(at(15, 15) == 255 && rch(15, 15) == 0);
  CHECK(rch(40, 40) == 255);
  CHECK(rch(5, 5) == 255);
}

TEST(vector_mask_path_edit_reports_only_the_changed_area) {
  Doc d;
  REQUIRE(d.commit({op("vector_mask.add", d.layer, {{"from", "path"}, {"subpaths", rect_path(10, 10, 20, 20)}})}));
  Call c = d.commit_call({op("path.set", "", {{"path_id", "vm:" + d.layer}, {"subpaths", rect_path(14, 10, 20, 20)}})});
  REQUIRE(c.ok());
  Json rect;
  for (const Json &r : c.result()["affected"]["rects"]) {
    if (r.value("channel", "") == "mask") {
      rect = r;
    }
  }
  REQUIRE(rect.is_object());
  CHECK(rect["w"].get<int>() < kW);
  CHECK(rect["x"].get<int>() <= 10 && rect["x"].get<int>() + rect["w"].get<int>() >= 34);
  CHECK(red(d.px(32, 20)));
  CHECK(white(d.px(12, 20)));
  Call f = d.commit_call({op("vector_mask.properties", d.layer, {{"feather", 2.0}})});
  REQUIRE(f.ok());
  bool full = false;
  for (const Json &r : f.result()["affected"]["rects"]) {
    full = full || (r.value("channel", "") == "mask" && r["w"].get<int>() == kW && r["h"].get<int>() == kH);
  }
  CHECK(full);
}

TEST(unlinked_masks_stay_when_the_layer_moves) {
  Doc d;
  REQUIRE(d.commit({op("selection.set", "",
                       {{"mode", "replace"}, {"shape", {{"kind", "rect"}, {"x", 0}, {"y", 0}, {"w", 40}, {"h", kH}}}}),
                    op("mask.add", d.layer, {{"from", "selection"}}), op("selection.clear", "")}));
  REQUIRE(d.commit({op("fill.apply", d.layer,
                       {{"color", {0, 0, 255, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 20}, {"h", kH}}}})}));
  REQUIRE(d.commit({op("mask.link", d.layer, {{"linked", false}})}));
  CHECK_EQ(node(d.env.snapshot(d.id), d.layer)["mask"]["linked"].get<bool>(), false);
  REQUIRE(d.commit({op("layer.translate", d.layer, {{"dx", 20}, {"dy", 0}})}));
  const std::array<int, 4> moved = d.px(30, 10);
  CHECK(moved[2] == 255 && moved[0] == 0);
  CHECK(white(d.px(45, 10)));
  REQUIRE(d.commit({op("layer.translate", d.layer, {{"dx", 30}, {"dy", 0}, {"part", "mask"}})}));
  CHECK(white(d.px(25, 10)));
  CHECK(red(d.px(60, 10)));
  CHECK(!d.commit({op("layer.translate", d.layer, {{"dx", 1}, {"dy", 0}, {"part", "vector_mask"}})}));
  REQUIRE(d.commit({op("vector_mask.add", d.layer, {{"from", "path"}, {"subpaths", rect_path(0, 0, kW, 40)}}),
                    op("vector_mask.link", d.layer, {{"linked", false}}), op("mask.link", d.layer, {{"linked", true}})}));
  REQUIRE(d.commit({op("layer.translate", d.layer, {{"dx", 0}, {"dy", 20}})}));
  const Json n = node(d.env.snapshot(d.id), d.layer);
  CHECK_EQ(n["vector_mask"]["linked"].get<bool>(), false);
  CHECK_EQ(n["vector_mask"]["subpaths"][0]["anchors"][2][1].get<double>(), 40.0);
  CHECK(white(d.px(60, 50)));
}

namespace {

double clipped_area(std::vector<std::array<double, 2>> poly, double x0, double y0) {
  const double edges[4][3] = {{1, 0, x0}, {-1, 0, -(x0 + 1)}, {0, 1, y0}, {0, -1, -(y0 + 1)}};
  for (const auto &e : edges) {
    std::vector<std::array<double, 2>> out;
    for (std::size_t i = 0; i < poly.size(); ++i) {
      const auto &p = poly[i];
      const auto &q = poly[(i + 1) % poly.size()];
      const double dp = e[0] * p[0] + e[1] * p[1] - e[2];
      const double dq = e[0] * q[0] + e[1] * q[1] - e[2];
      if (dp >= 0) {
        out.push_back(p);
      }
      if ((dp >= 0) != (dq >= 0)) {
        const double t = dp / (dp - dq);
        out.push_back({p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t});
      }
    }
    poly = std::move(out);
    if (poly.empty()) {
      return 0.0;
    }
  }
  double area = 0.0;
  for (std::size_t i = 0; i < poly.size(); ++i) {
    const auto &p = poly[i];
    const auto &q = poly[(i + 1) % poly.size()];
    area += p[0] * q[1] - q[0] * p[1];
  }
  return std::fabs(area) / 2.0;
}

double circle_area_in_pixel(double cx, double cy, double r, int x, int y) {
  constexpr int kRows = 512;
  double sum = 0.0;
  for (int j = 0; j < kRows; ++j) {
    const double ys = y + (j + 0.5) / kRows;
    const double dy = ys - cy;
    if (dy * dy >= r * r) {
      continue;
    }
    const double h = std::sqrt(r * r - dy * dy);
    sum += std::max(0.0, std::min(cx + h, x + 1.0) - std::max(cx - h, static_cast<double>(x)));
  }
  return sum / kRows;
}

Json circle(double cx, double cy, double r) {
  const double k = 0.5522847498 * r;
  auto a = [](double x, double y, double ix, double iy, double ox, double oy) { return Json::array({x, y, ix, iy, ox, oy}); };
  return Json::array({Json{{"closed", true},
                           {"anchors", Json::array({a(cx, cy - r, cx - k, cy - r, cx + k, cy - r),
                                                    a(cx + r, cy, cx + r, cy - k, cx + r, cy + k),
                                                    a(cx, cy + r, cx + k, cy + r, cx - k, cy + r),
                                                    a(cx - r, cy, cx - r, cy + k, cx - r, cy - k)})}}});
}

}

TEST(vector_mask_edges_are_the_exact_area_of_the_path) {
  Doc d;
  const std::vector<std::array<double, 2>> tri = {{{7.3, 5.6}}, {{51.8, 17.25}}, {{19.4, 71.9}}};
  Json anchors = Json::array();
  for (const auto &p : tri) {
    anchors.push_back(Json::array({p[0], p[1], p[0], p[1], p[0], p[1]}));
  }
  REQUIRE(d.commit({op("vector_mask.add", d.layer,
                       {{"from", "path"}, {"subpaths", Json::array({Json{{"closed", true}, {"anchors", anchors}}})}})}));
  Bytes m = d.mask();
  REQUIRE(m.size() == static_cast<std::size_t>(kW * kH));
  int worst = 0;
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      const int exact = static_cast<int>(std::lround(clipped_area(tri, x, y) * 255.0));
      worst = std::max(worst, std::abs(exact - static_cast<int>(m[static_cast<std::size_t>(y) * kW + x])));
    }
  }
  std::printf("  triangle: worst edge alpha error %d against the exact area\n", worst);
  CHECK(worst <= 1);

  REQUIRE(d.commit({op("path.set", "", {{"path_id", "vm:" + d.layer}, {"subpaths", circle(60.3, 40.6, 25.2)}})}));
  m = d.mask();
  worst = 0;
  double total = 0.0;
  int edges = 0;
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      const double exact = circle_area_in_pixel(60.3, 40.6, 25.2, x, y) * 255.0;
      const int got = m[static_cast<std::size_t>(y) * kW + x];
      worst = std::max(worst, static_cast<int>(std::lround(std::fabs(exact - got))));
      if (exact > 0.5 && exact < 254.5) {
        total += got - exact;
        ++edges;
      }
    }
  }
  std::printf("  circle r=25.2: worst edge alpha error %d, mean %.2f over %d edge pixels\n", worst, total / edges, edges);
  CHECK(worst <= 6);
  CHECK(total / edges > -3.0 && total / edges < 0.5);
}
