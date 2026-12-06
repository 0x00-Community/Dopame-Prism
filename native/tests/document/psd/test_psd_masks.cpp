#include "service_env.hpp"

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/document/psd/psd_layers.hpp"
#include "editor/operators/adjust/curve.hpp"

#include <array>
#include <cstdio>
#include <cstring>

using namespace service_env;

namespace {

using Bytes = std::vector<std::uint8_t>;

std::string hex(const Bytes &b) {
  std::string out;
  char buf[3];
  for (std::uint8_t v : b) {
    std::snprintf(buf, sizeof buf, "%02x", v);
    out += buf;
  }
  return out;
}

Bytes download(Env &env, const Json &exported) {
  Bytes file;
  const std::size_t size = exported["size"];
  for (std::size_t at = 0; at < size; at += 1 << 20) {
    Call r = env.call("asset.read", {{"asset_id", exported["asset_id"]}, {"offset", at}, {"length", 1 << 20}});
    if (!r.ok()) {
      break;
    }
    file.insert(file.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
  }
  return file;
}

std::string node_id(Env &env, const std::string &doc, const std::string &name) {
  const Json snap = env.snapshot(doc);
  for (const Json &n : snap["nodes"]) {
    if (n["name"] == name) {
      return n["id"];
    }
  }
  return "";
}

Json by_name(const Json &nodes, const std::string &name) {
  for (const Json &n : nodes) {
    if (n["name"] == name) {
      return n;
    }
  }
  return Json();
}

Json rect_selection(int x, int y, int w, int h) {
  return {{"op", "selection.set"},
          {"args", {{"mode", "replace"}, {"shape", {{"kind", "ellipse"}, {"x", x}, {"y", y}, {"w", w}, {"h", h}}},
                    {"antialias", true}, {"feather", 0}}}};
}

Json square_path(double x0, double y0, double x1, double y1) {
  auto a = [](double x, double y) { return Json::array({x, y, x, y, x, y}); };
  return Json::array(
      {Json{{"closed", true}, {"anchors", Json::array({a(x0, y0), a(x1, y0), a(x1, y1), a(x0, y1)})}}});
}

PsdDocument parse(const Bytes &file) {
  ThreadPool pool(2);
  PsdDocument psd;
  std::string error;
  CHECK(read_psd(file.data(), file.size(), psd, error, pool));
  return psd;
}

const PsdLayer *layer_named(const PsdDocument &psd, const std::string &name) {
  for (const PsdLayer &l : psd.layers) {
    if (l.name == name) {
      return &l;
    }
  }
  return nullptr;
}

Bytes block(const PsdLayer &l, const std::string &key) {
  for (const PsdBlock &b : l.kept) {
    if (b.key == key) {
      return b.data;
    }
  }
  return {};
}

}

TEST(psd_mask_record_bytes_match_photoshop_files) {
  const PsdMaskParams none;
  CHECK_EQ(hex(psd_mask_record(IRect{1, 25, 23, 8}, 0, false, false, none, false)),
           std::string("0000001900000001000000210000001800000000"));
  PsdMaskParams user;
  user.user_density = 64;
  CHECK_EQ(hex(psd_mask_record(IRect{1, 25, 23, 8}, 0, false, false, user, false)),
           std::string("0000001900000001000000210000001800100140"));
  PsdMaskParams vector;
  vector.vector_density = 64;
  CHECK_EQ(hex(psd_mask_record(IRect{15, -1, 18, 10}, 0, false, true, vector, false)),
           std::string("ffffffff0000000f000000090000002100180440"));
  PsdMaskParams three;
  three.user_feather = 3.0;
  three.vector_density = 191;
  three.vector_feather = 6.0;
  CHECK_EQ(hex(psd_mask_record(IRect{0, 0, 256, 256}, 255, false, false, three, false)),
           std::string("00000000000000000000010000000100ff100e4008000000000000bf4018000000000000"));
  PsdMaskParams all;
  all.user_density = 204;
  all.user_feather = 2.6;
  all.vector_density = 250;
  all.vector_feather = 0.3;
  CHECK_EQ(hex(psd_mask_record(IRect{23, 19, 162, 162}, 0, true, false, all, true)),
           std::string("0000001300000017000000b5000000b9") + "00120200" + "0000001300000017000000b5000000b9" +
               "0fcc4004cccccccccccdfa3fd333333333333300");
  CHECK(!psd_mask_params_set(none));
  CHECK(psd_mask_params_set(vector));
}

TEST(psd_mask_density_and_feather_round_trip) {
  Env env;
  Json snap = env.create(96, 64);
  const std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call r = env.commit(doc, rev, std::move(ops));
    REQUIRE(r.ok());
    ++rev;
  };
  commit({{{"op", "layer.create"}, {"args", {{"name", "Pixel"}, {"fill", {200, 40, 10, 255}}}}}});
  const std::string pixel = node_id(env, doc, "Pixel");
  commit({rect_selection(10, 8, 50, 40), {{"op", "mask.add"}, {"target_id", pixel}, {"args", {{"from", "selection"}}}},
          {{"op", "selection.clear"}, {"args", Json::object()}},
          {{"op", "mask.properties"}, {"target_id", pixel}, {"args", {{"density", 0.6}, {"feather", 12.5}}}}});
  commit({{{"op", "layer.create"}, {"args", {{"name", "Vector"}, {"fill", {10, 120, 220, 255}}}}}});
  const std::string vector = node_id(env, doc, "Vector");
  commit({{{"op", "vector_mask.add"},
           {"target_id", vector},
           {"args", {{"from", "path"}, {"subpaths", square_path(40, 10, 90, 50)}}}},
          {{"op", "vector_mask.properties"}, {"target_id", vector}, {"args", {{"density", 0.4}, {"feather", 7.25}}}}});
  commit({{{"op", "layer.create"}, {"args", {{"name", "Both"}, {"fill", {30, 200, 90, 160}}}}}});
  const std::string both = node_id(env, doc, "Both");
  commit({rect_selection(0, 20, 70, 44), {{"op", "mask.add"}, {"target_id", both}, {"args", {{"from", "selection"}}}},
          {{"op", "selection.clear"}, {"args", Json::object()}},
          {{"op", "mask.properties"}, {"target_id", both}, {"args", {{"density", 0.85}, {"feather", 3.5}}}},
          {{"op", "vector_mask.add"},
           {"target_id", both},
           {"args", {{"from", "path"}, {"subpaths", square_path(5, 5, 80, 60)}}}},
          {{"op", "vector_mask.properties"}, {"target_id", both}, {"args", {{"density", 0.25}, {"feather", 2.0}}}}});
  commit({{{"op", "layer.create"}, {"args", {{"name", "Inside"}, {"fill", {250, 250, 250, 220}}}}}});
  const std::string inside = node_id(env, doc, "Inside");
  commit({{{"op", "layer.group"}, {"target_id", inside}, {"args", {{"name", "Folder"}}}}});
  const std::string folder = node_id(env, doc, "Folder");
  commit({{{"op", "layer.blend.set"}, {"target_id", folder}, {"args", {{"mode", "normal"}}}},
          rect_selection(20, 0, 60, 50), {{"op", "mask.add"}, {"target_id", folder}, {"args", {{"from", "selection"}}}},
          {{"op", "selection.clear"}, {"args", Json::object()}},
          {{"op", "mask.properties"}, {"target_id", folder}, {"args", {{"density", 0.35}, {"feather", 4.5}}}},
          {{"op", "vector_mask.add"},
           {"target_id", folder},
           {"args", {{"from", "path"}, {"subpaths", square_path(0, 0, 70, 64)}}}},
          {{"op", "vector_mask.properties"}, {"target_id", folder}, {"args", {{"density", 0.5}}}}});
  commit({{{"op", "adjustment.create"}, {"args", {{"kind", "invert"}, {"name", "Invert"}}}}});
  const std::string invert = node_id(env, doc, "Invert");
  commit({{{"op", "vector_mask.add"},
           {"target_id", invert},
           {"args", {{"from", "path"}, {"subpaths", square_path(60, 30, 96, 64)}}}},
          {{"op", "vector_mask.properties"}, {"target_id", invert}, {"args", {{"density", 0.7}, {"feather", 1.5}}}},
          {{"op", "mask.properties"}, {"target_id", invert}, {"args", {{"density", 0.9}}}}});

  const Json before = env.snapshot(doc)["nodes"];
  const Bytes composite = env.read_composite(doc);
  Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(out.ok());
  CHECK(out.result()["export_report"]["degraded"].empty());
  CHECK(out.result()["export_report"]["lost"].empty());

  const PsdDocument psd = parse(download(env, out.result()));
  const PsdLayer *p = layer_named(psd, "Pixel");
  REQUIRE(p != nullptr);
  CHECK_EQ(int(p->mask_params.user_density), 153);
  CHECK_EQ(p->mask_params.user_feather, 12.5);
  CHECK(!p->has_real_mask);
  const PsdLayer *v = layer_named(psd, "Vector");
  REQUIRE(v != nullptr);
  CHECK(v->has_mask);
  CHECK(v->mask.from_render);
  CHECK(v->mask.rect.empty());
  CHECK_EQ(int(v->mask_params.vector_density), 102);
  CHECK_EQ(v->mask_params.vector_feather, 7.25);
  const PsdLayer *b = layer_named(psd, "Both");
  REQUIRE(b != nullptr);
  CHECK(b->has_real_mask);
  CHECK(b->real_mask.rect == b->mask.rect);
  CHECK(b->real_mask.bytes == b->mask.bytes);
  CHECK_EQ(int(b->mask_params.user_density), 217);
  CHECK_EQ(b->mask_params.user_feather, 3.5);
  CHECK_EQ(int(b->mask_params.vector_density), 64);
  CHECK_EQ(b->mask_params.vector_feather, 2.0);
  const PsdLayer *f = layer_named(psd, "Folder");
  REQUIRE(f != nullptr);
  CHECK(f->section == PsdSection::GroupOpen);
  CHECK_EQ(int(f->mask_params.user_density), 89);
  CHECK_EQ(f->mask_params.user_feather, 4.5);
  CHECK_EQ(int(f->mask_params.vector_density), 128);

  Call back = env.call("document.open", {{"asset_id", out.result()["asset_id"]}});
  REQUIRE(back.ok());
  CHECK(back.result()["import_report"]["degraded"].empty());
  CHECK(back.result()["import_report"]["lost"].empty());
  const Json after = back.result()["nodes"];
  REQUIRE(after.size() == before.size());
  for (const char *name : {"Pixel", "Vector", "Both", "Folder", "Invert"}) {
    const Json x = by_name(after, name);
    const Json y = by_name(before, name);
    REQUIRE(x.is_object());
    CHECK_EQ(x.contains("mask"), y.contains("mask"));
    CHECK_EQ(x.contains("vector_mask"), y.contains("vector_mask"));
    if (y.contains("mask")) {
      CHECK_EQ(x["mask"]["density"].get<double>(), y["mask"]["density"].get<double>());
      CHECK_EQ(x["mask"]["feather"].get<double>(), y["mask"]["feather"].get<double>());
      CHECK_EQ(x["mask"]["enabled"], y["mask"]["enabled"]);
    }
    if (y.contains("vector_mask")) {
      CHECK_EQ(x["vector_mask"]["density"].get<double>(), y["vector_mask"]["density"].get<double>());
      CHECK_EQ(x["vector_mask"]["feather"].get<double>(), y["vector_mask"]["feather"].get<double>());
      CHECK_EQ(x["vector_mask"]["invert"], y["vector_mask"]["invert"]);
    }
  }
  CHECK(env.read_composite(back.result()["document_id"]) == composite);
}

TEST(psd_mask_density_that_is_not_a_whole_percent_is_reported) {
  Env env;
  Json snap = env.create(16, 16);
  const std::string doc = snap["document_id"];
  REQUIRE(env.commit(doc, 0, {{{"op", "layer.create"}, {"args", {{"name", "Odd"}, {"fill", {1, 2, 3, 255}}}}}}).ok());
  const std::string odd = node_id(env, doc, "Odd");
  REQUIRE(env.commit(doc, 1,
                     {{{"op", "mask.add"}, {"target_id", odd}, {"args", {{"from", "hide_all"}}}},
                      {{"op", "mask.properties"}, {"target_id", odd}, {"args", {{"density", 0.123}}}}})
              .ok());
  Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(out.ok());
  const Json &degraded = out.result()["export_report"]["degraded"];
  REQUIRE(degraded.size() == 1);
  CHECK(degraded[0].get<std::string>().find("mask density saved as 31/255") != std::string::npos);
  Call back = env.call("document.open", {{"asset_id", out.result()["asset_id"]}});
  REQUIRE(back.ok());
  CHECK_EQ(by_name(back.result()["nodes"], "Odd")["mask"]["density"].get<double>(), 0.12);
}

TEST(psd_drawn_curves_round_trip_as_maps) {
  for (int depth : {8, 16}) {
    Env env;
    Json snap = env.create(64, 32);
    const std::string doc = snap["document_id"];
    std::uint64_t rev = 0;
    REQUIRE(env.commit(doc, rev++,
                       {{{"op", "gradient.apply"},
                         {"target_id", snap["nodes"][0]["id"]},
                         {"args",
                          {{"kind", "linear"}, {"x0", 0}, {"y0", 0}, {"x1", 64}, {"y1", 32}, {"from", {0, 30, 90, 255}},
                           {"to", {255, 220, 140, 255}}, {"opacity", 1}}}}})
                .ok());
    Json lut = Json::array();
    Json red = Json::array();
    for (int i = 0; i < 256; ++i) {
      lut.push_back((i * 7 + (i % 13) * 5) % 256);
      red.push_back(255 - i);
    }
    REQUIRE(env.commit(doc, rev++,
                       {{{"op", "adjustment.create"},
                         {"args", {{"kind", "curves"}, {"name", "Drawn"}, {"lut", lut}, {"lut_red", red}}}}})
                .ok());
    if (depth == 16) {
      REQUIRE(env.commit(doc, rev++, {{{"op", "image.mode"}, {"args", {{"depth", 16}}}}}).ok());
    }
    const Json before = by_name(env.snapshot(doc)["nodes"], "Drawn");
    const Bytes composite = env.read_composite(doc);
    Call png = env.call("document.export", {{"document_id", doc}, {"format", "png"}});
    REQUIRE(png.ok());
    const Bytes deep = download(env, png.result());
    Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
    REQUIRE(out.ok());
    CHECK(out.result()["export_report"]["degraded"].empty());

    const PsdDocument psd = parse(download(env, out.result()));
    const PsdLayer *l = layer_named(psd, "Drawn");
    REQUIRE(l != nullptr);
    const Bytes curv = block(*l, "curv");
    REQUIRE(curv.size() >= 7 + 512 + 10 + 2 * 258);
    CHECK_EQ(hex(Bytes(curv.begin(), curv.begin() + 7)), std::string("01000100000003"));
    for (int i = 0; i < 256; ++i) {
      CHECK_EQ(int(curv[7 + i]), lut[i].get<int>());
      CHECK_EQ(int(curv[7 + 256 + i]), red[i].get<int>());
    }
    CHECK_EQ(hex(Bytes(curv.begin() + 519, curv.begin() + 531)), std::string("437276200004000000020000"));
    CHECK_EQ(int(curv[531 + 255]), lut[255].get<int>());
    CHECK_EQ(hex(Bytes(curv.begin() + 787, curv.begin() + 789)), std::string("0001"));

    Call back = env.call("document.open", {{"asset_id", out.result()["asset_id"]}});
    REQUIRE(back.ok());
    CHECK(back.result()["import_report"]["degraded"].empty());
    const std::string doc2 = back.result()["document_id"];
    CHECK_EQ(by_name(back.result()["nodes"], "Drawn")["adjustment"].dump(), before["adjustment"].dump());
    CHECK(env.read_composite(doc2) == composite);
    Call png2 = env.call("document.export", {{"document_id", doc2}, {"format", "png"}});
    REQUIRE(png2.ok());
    CHECK(download(env, png2.result()) == deep);
  }
}

TEST(psd_curves_mixing_drawn_and_point_curves_keep_their_pixels) {
  Env env;
  Json snap = env.create(32, 16);
  const std::string doc = snap["document_id"];
  Json lut = Json::array();
  for (int i = 0; i < 256; ++i) {
    lut.push_back(i < 128 ? i * 2 : 255 - (i - 128));
  }
  const std::vector<std::array<int, 2>> pts = {{0, 20}, {128, 100}, {255, 240}};
  const auto red = curve_lut(pts);
  Json args = {{"kind", "curves"}, {"name", "Mixed"}, {"lut", lut}};
  args["lut_red"] = std::vector<int>(red.begin(), red.end());
  args["points_red"] = pts;
  REQUIRE(env.commit(doc, 0, {{{"op", "adjustment.create"}, {"args", args}}}).ok());
  REQUIRE(env.commit(doc, 1,
                     {{{"op", "gradient.apply"},
                       {"target_id", snap["nodes"][0]["id"]},
                       {"args",
                        {{"kind", "linear"}, {"x0", 0}, {"y0", 0}, {"x1", 32}, {"y1", 0}, {"from", {0, 0, 0, 255}},
                         {"to", {255, 255, 255, 255}}, {"opacity", 1}}}}})
              .ok());
  const Bytes composite = env.read_composite(doc);
  Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(out.ok());
  const Json &degraded = out.result()["export_report"]["degraded"];
  REQUIRE(degraded.size() == 1);
  CHECK(degraded[0].get<std::string>().find("control points dropped") != std::string::npos);
  Call back = env.call("document.open", {{"asset_id", out.result()["asset_id"]}});
  REQUIRE(back.ok());
  const Json adj = by_name(back.result()["nodes"], "Mixed")["adjustment"];
  CHECK(!adj.contains("points_red"));
  CHECK_EQ(adj["lut_red"].dump(), Json(std::vector<int>(red.begin(), red.end())).dump());
  CHECK(env.read_composite(back.result()["document_id"]) == composite);
}

namespace {

Json circle_path(double cx, double cy, double r) {
  const double k = 0.5522847498 * r;
  auto a = [](double x, double y, double ix, double iy, double ox, double oy) { return Json::array({x, y, ix, iy, ox, oy}); };
  return Json::array({Json{{"closed", true},
                           {"anchors", Json::array({a(cx, cy - r, cx - k, cy - r, cx + k, cy - r),
                                                    a(cx + r, cy, cx + r, cy - k, cx + r, cy + k),
                                                    a(cx, cy + r, cx + k, cy + r, cx - k, cy + r),
                                                    a(cx - r, cy, cx - r, cy + k, cx - r, cy - k)})}}});
}

struct StoredShape {
  Bytes file;
  int alpha_at_corner = 0;
};

void shape_file_with_stored_pixels(Env &env, bool irrelevant, StoredShape &s) {
  Json snap = env.create(64, 64);
  const std::string doc = snap["document_id"];
  Call made = env.commit(doc, 0,
                         {{{"op", "fill_layer.create"},
                           {"args",
                            {{"name", "Shape"},
                             {"fill", {{"kind", "solid"}, {"color", {255, 0, 0}}}},
                             {"vector_mask", {{"subpaths", circle_path(32, 32, 16)}}}}}}});
  REQUIRE(made.ok());
  Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(out.ok());
  const PsdDocument exported = parse(download(env, out.result()));
  const PsdLayer *shape = layer_named(exported, "Shape");
  REQUIRE(shape != nullptr);
  CHECK(shape->irrelevant);
  CHECK(shape->rect == (IRect{16, 16, 32, 32}));
  Call reopened = env.call("document.open", {{"asset_id", out.result()["asset_id"]}});
  REQUIRE(reopened.ok());
  CHECK(by_name(reopened.result()["nodes"], "Shape")["vector_mask"].value("in_pixels", false));
  CHECK(env.read_composite(reopened.result()["document_id"]) == env.read_composite(doc));

  std::vector<PsdOutLayer> layers(2);
  layers[0].name = "Background";
  layers[0].rect = IRect{0, 0, 64, 64};
  layers[0].rgba = [](int, int rows, std::uint8_t *dst, std::size_t stride) {
    std::memset(dst, 255, stride * static_cast<std::size_t>(rows));
  };
  layers[1].name = "Shape";
  layers[1].rect = IRect{16, 16, 32, 32};
  layers[1].irrelevant = irrelevant;
  for (const PsdBlock &b : shape->kept) {
    if (b.key == "SoCo" || b.key == "vmsk") {
      layers[1].blocks.push_back(b);
    }
  }
  CHECK_EQ(layers[1].blocks.size(), std::size_t{2});
  layers[1].rgba = [](int, int rows, std::uint8_t *dst, std::size_t stride) {
    for (int r = 0; r < rows; ++r) {
      for (int x = 0; x < 32; ++x) {
        std::uint8_t *p = dst + static_cast<std::size_t>(r) * stride + static_cast<std::size_t>(x) * 4;
        p[0] = 255;
        p[1] = 0;
        p[2] = 0;
        p[3] = 100;
      }
    }
  };
  s.alpha_at_corner = 100;
  write_psd(64, 64, layers, [](int, int rows, std::uint8_t *dst, std::size_t stride) {
    std::memset(dst, 255, stride * static_cast<std::size_t>(rows));
  }, [&](const std::uint8_t *data, std::size_t size) { s.file.insert(s.file.end(), data, data + size); }, env.pool);
}

std::array<int, 4> pixel(Env &env, const std::string &doc, int x, int y) {
  const Bytes all = env.read_composite(doc);
  const std::size_t at = (static_cast<std::size_t>(y) * 64 + static_cast<std::size_t>(x)) * 4;
  return {all[at], all[at + 1], all[at + 2], all[at + 3]};
}

}

TEST(psd_shape_layer_shows_its_stored_edges_until_the_path_or_fill_changes) {
  Env env;
  StoredShape stored;
  shape_file_with_stored_pixels(env, true, stored);
  Call opened = env.call("document.open", {{"asset_id", env.upload(stored.file)}});
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  std::uint64_t rev = opened.result()["revision"];
  const Json shape = by_name(opened.result()["nodes"], "Shape");
  REQUIRE(shape.contains("vector_mask"));
  CHECK_EQ(shape["kind"].get<std::string>(), std::string("fill"));
  CHECK(shape["vector_mask"].value("in_pixels", false));
  const std::string id = shape["id"];
  const std::array<int, 4> corner = pixel(env, doc, 17, 17);
  CHECK_EQ(corner[1], 255 - (255 * stored.alpha_at_corner + 127) / 255);
  CHECK_EQ(pixel(env, doc, 32, 32)[1], corner[1]);
  CHECK_EQ(pixel(env, doc, 8, 8)[1], 255);

  Call again = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(again.ok());
  const PsdDocument saved = parse(download(env, again.result()));
  const PsdLayer *kept = layer_named(saved, "Shape");
  REQUIRE(kept != nullptr);
  CHECK(kept->irrelevant);
  CHECK(kept->rect == (IRect{16, 16, 32, 32}));

  REQUIRE(env.commit(doc, rev, {{{"op", "path.set"}, {"args", {{"path_id", "vm:" + id}, {"subpaths", circle_path(33, 32, 16)}}}}})
              .ok());
  ++rev;
  CHECK(!by_name(env.snapshot(doc)["nodes"], "Shape")["vector_mask"].value("in_pixels", false));
  CHECK_EQ(pixel(env, doc, 17, 17)[1], 255);
  CHECK_EQ(pixel(env, doc, 33, 32)[1], 0);
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}}).ok());
  ++rev;
  CHECK_EQ(pixel(env, doc, 17, 17)[1], corner[1]);
  CHECK(by_name(env.snapshot(doc)["nodes"], "Shape")["vector_mask"].value("in_pixels", false));

  REQUIRE(env.commit(doc, rev, {{{"op", "fill_layer.update"}, {"target_id", id}, {"args", {{"fill", shape["fill_layer"]}}}}})
              .ok());
  ++rev;
  CHECK(!by_name(env.snapshot(doc)["nodes"], "Shape")["vector_mask"].value("in_pixels", false));
  CHECK_EQ(pixel(env, doc, 17, 17)[1], 255);
  CHECK_EQ(pixel(env, doc, 32, 32)[1], 0);
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}}).ok());
  ++rev;
  REQUIRE(env.commit(doc, rev, {{{"op", "layer.rasterize"}, {"target_id", id}, {"args", Json::object()}}}).ok());
  CHECK_EQ(pixel(env, doc, 17, 17)[1], 255);
  CHECK_EQ(pixel(env, doc, 32, 32)[1], 0);
}

TEST(psd_shape_pixels_without_the_irrelevant_flag_are_rendered_from_the_path) {
  Env env;
  StoredShape stored;
  shape_file_with_stored_pixels(env, false, stored);
  Call opened = env.call("document.open", {{"asset_id", env.upload(stored.file)}});
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  CHECK(!by_name(opened.result()["nodes"], "Shape")["vector_mask"].value("in_pixels", false));
  CHECK_EQ(pixel(env, doc, 17, 17)[1], 255);
  CHECK_EQ(pixel(env, doc, 32, 32)[1], 0);
}
