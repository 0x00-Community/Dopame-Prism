#include "harness.hpp"
#include "wal_lines.hpp"
#include "service_env.hpp"

#include "editor/assets/codecs/png_codec.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using namespace editor;
using namespace service_env;

namespace {

using Bytes = std::vector<std::uint8_t>;

Json op(const std::string &name, const std::string &target, Json args = Json::object()) {
  return Json{{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

Json rect_sel(int x, int y, int w, int h) {
  return op("selection.set", "",
            {{"mode", "replace"}, {"shape", {{"kind", "rect"}, {"x", x}, {"y", y}, {"w", w}, {"h", h}}}});
}

Bytes read_mask(Env &env, const std::string &doc, const std::string &layer, Json *result = nullptr,
                const Json &rect = nullptr) {
  Json payload{{"document_id", doc}, {"layer_id", layer}};
  if (!rect.is_null()) {
    payload["rect"] = rect;
  }
  Call c = env.call("mask.read", payload);
  if (result) {
    *result = c.response;
  }
  return Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size);
}

Bytes read_sel(Env &env, const std::string &doc, const Json &rect) {
  Call c = env.call("selection.read", {{"document_id", doc}, {"rect", rect}});
  return Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size);
}

Json node(const Json &snapshot, const std::string &id) {
  for (const Json &n : snapshot["nodes"]) {
    if (n["id"] == id) {
      return n;
    }
  }
  return nullptr;
}

Json whole(int w, int h) { return Json{{"x", 0}, {"y", 0}, {"w", w}, {"h", h}}; }

std::vector<Json> mask_rects(const Json &affected) {
  std::vector<Json> out;
  for (const Json &r : affected["rects"]) {
    if (r.value("channel", "") == "mask") {
      out.push_back(r);
    }
  }
  return out;
}

std::vector<Json> pixel_rects(const Json &affected) {
  std::vector<Json> out;
  for (const Json &r : affected["rects"]) {
    if (!r.contains("channel")) {
      out.push_back(r);
    }
  }
  return out;
}

std::string add_layer(Env &env, const std::string &doc, std::uint64_t rev, const Json &fill) {
  Json args{{"name", "Top"}};
  if (!fill.is_null()) {
    args["fill"] = fill;
  }
  Call c = env.commit(doc, rev, {{{"op", "layer.create"}, {"args", args}}});
  return c.result()["affected"]["created"][0];
}

}

TEST(service_mask_add_read_and_errors) {
  Env env;
  Json snap = env.create(300, 200);
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  std::string top = add_layer(env, doc, 0, Json::array({255, 0, 0, 255}));
  CHECK(!node(env.snapshot(doc), top).contains("mask"));
  Json r;
  read_mask(env, doc, top, &r);
  CHECK_EQ(r["error"]["code"].get<std::string>(), std::string("NOT_FOUND"));

  Call add = env.commit(doc, 1, {op("mask.add", top, {{"from", "reveal_all"}})});
  REQUIRE(add.ok());
  const Json &a = add.result()["affected"];
  CHECK_EQ(a["structure"].get<bool>(), true);
  CHECK(a["objects"] == Json::array({top}));
  std::vector<Json> mr = mask_rects(a);
  REQUIRE(mr.size() == 1);
  CHECK(mr[0] == (Json{{"layer_id", top}, {"channel", "mask"}, {"x", 0}, {"y", 0}, {"w", 300}, {"h", 200}}));
  CHECK(pixel_rects(a).empty());
  Json mnode = node(add.result()["snapshot"], top)["mask"];
  REQUIRE(mnode.is_object());
  CHECK_EQ(mnode["enabled"].get<bool>(), true);
  CHECK_EQ(mnode["default"].get<int>(), 255);
  std::uint64_t g1 = mnode["generation"];
  CHECK(g1 > 0);
  CHECK_EQ(node(add.result()["snapshot"], top)["generation"].get<std::uint64_t>(),
           node(env.snapshot(doc), top)["generation"].get<std::uint64_t>());
  Bytes all = read_mask(env, doc, top, &r);
  CHECK_EQ(all.size(), static_cast<std::size_t>(300 * 200));
  CHECK(std::all_of(all.begin(), all.end(), [](std::uint8_t v) { return v == 255; }));
  CHECK(r["result"]["rect"] == whole(300, 200));
  CHECK_EQ(r["result"]["stride"].get<int>(), 300);
  CHECK_EQ(r["result"]["format"].get<std::string>(), std::string("r8"));
  CHECK_EQ(r["result"]["generation"].get<std::uint64_t>(), g1);
  Bytes part = read_mask(env, doc, top, &r, Json{{"x", 290}, {"y", -5}, {"w", 20}, {"h", 10}});
  CHECK(r["result"]["rect"] == (Json{{"x", 290}, {"y", 0}, {"w", 10}, {"h", 5}}));
  CHECK_EQ(part.size(), static_cast<std::size_t>(50));
  Bytes outside = read_mask(env, doc, top, &r, Json{{"x", 400}, {"y", 0}, {"w", 20}, {"h", 10}});
  CHECK(outside.empty());
  CHECK_EQ(r["result"]["stride"].get<int>(), 0);

  CHECK_EQ(env.commit(doc, 2, {op("mask.add", top)}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.commit(doc, 2, {op("mask.delete", bg)}).code(), std::string("NOT_FOUND"));
  CHECK_EQ(env.commit(doc, 2, {op("mask.apply", bg)}).code(), std::string("NOT_FOUND"));
  CHECK_EQ(env.commit(doc, 2, {op("mask.enable", bg, {{"enabled", false}})}).code(), std::string("NOT_FOUND"));
  CHECK_EQ(env.commit(doc, 2, {op("mask.enable", top)}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.commit(doc, 2, {op("mask.add", bg, {{"from", "everything"}})}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.commit(doc, 2, {op("fill.apply", bg, {{"color", {0, 0, 0, 255}}, {"channel", "mask"}})}).code(),
           std::string("NOT_FOUND"));
  CHECK_EQ(env.commit(doc, 2, {op("fill.apply", top, {{"color", {0, 0, 0, 255}}, {"channel", "alpha"}})}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(
      env.commit(doc, 2, {op("fill.flood", top, {{"x", 1}, {"y", 1}, {"color", {0, 0, 0, 255}}, {"channel", "mask"}})})
          .code(),
      std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.commit(doc, 2, {op("pixels.clear", top, {{"channel", "mask"}})}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(
      env.commit(doc, 2,
                 {op("stroke.apply", top, {{"tool", "eraser"}, {"size", 10}, {"dabs", {50, 50}}, {"channel", "mask"}})})
          .code(),
      std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.snapshot(doc)["revision"].get<int>(), 2);
  CHECK_EQ(env.journal_lines(doc), static_cast<std::size_t>(3));

  Call sel = env.commit(doc, 2, {rect_sel(20, 30, 100, 50)});
  REQUIRE(sel.ok());
  Call fs = env.commit(doc, 3, {op("mask.add", bg, {{"from", "selection"}})});
  REQUIRE(fs.ok());
  CHECK_EQ(node(fs.result()["snapshot"], bg)["mask"]["default"].get<int>(), 0);
  CHECK(read_mask(env, doc, bg) == read_sel(env, doc, whole(300, 200)));
  CHECK_EQ(env.commit(doc, 4, {op("mask.delete", bg)}).ok(), true);
  Call fi = env.commit(doc, 5, {op("mask.add", bg, {{"from", "selection_inverse"}})});
  REQUIRE(fi.ok());
  Bytes inv = read_mask(env, doc, bg);
  Bytes s = read_sel(env, doc, whole(300, 200));
  bool ok = inv.size() == s.size();
  for (std::size_t i = 0; i < s.size() && ok; ++i) {
    ok = inv[i] == 255 - s[i];
  }
  CHECK(ok);
  CHECK_EQ(node(fi.result()["snapshot"], bg)["mask"]["default"].get<int>(), 255);
  Call del = env.commit(doc, 6, {op("mask.delete", bg)});
  REQUIRE(del.ok());
  CHECK(mask_rects(del.result()["affected"]).empty());
  CHECK_EQ(del.result()["affected"]["structure"].get<bool>(), true);
  CHECK(!node(del.result()["snapshot"], bg).contains("mask"));
  REQUIRE(env.commit(doc, 7, {{{"op", "selection.clear"}, {"target_id", ""}, {"args", Json::object()}}}).ok());
  Call nosel = env.commit(doc, 8, {op("mask.add", bg, {{"from", "selection_inverse"}})});
  REQUIRE(nosel.ok());
  CHECK_EQ(node(nosel.result()["snapshot"], bg)["mask"]["default"].get<int>(), 0);
  Bytes zeros = read_mask(env, doc, bg);
  CHECK(std::all_of(zeros.begin(), zeros.end(), [](std::uint8_t v) { return v == 0; }));

  Call caps = env.call("capabilities.list", Json::object());
  int found = 0;
  for (const Json &o : caps.result()["ops"]) {
    found += o == "mask.add" || o == "mask.delete" || o == "mask.apply" || o == "mask.enable" || o == "pixels.move";
  }
  CHECK_EQ(found, 5);
  bool method = false;
  for (const Json &m : caps.result()["methods"]) {
    method = method || m == "mask.read";
  }
  CHECK(method);
}

TEST(service_mask_paint_composite_undo_redo) {
  Env env;
  Json snap = env.create(300, 200);
  std::string doc = snap["document_id"];
  std::string top = add_layer(env, doc, 0, Json::array({255, 0, 0, 255}));
  REQUIRE(env.commit(doc, 1, {op("mask.add", top)}).ok());
  Bytes plain = env.read_composite(doc);
  Bytes layer_before = env.read_layer(doc, top);
  std::uint64_t layer_gen = node(env.snapshot(doc), top)["generation"];
  std::uint64_t mask_gen = node(env.snapshot(doc), top)["mask"]["generation"];
  Json stroke{{"tool", "brush"}, {"color", {0, 0, 0}},     {"size", 20},
              {"hardness", 0},   {"dabs", {100.5, 100.5}}, {"channel", "mask"}};
  Call painted = env.commit(doc, 2, {op("stroke.apply", top, stroke)});
  REQUIRE(painted.ok());
  const Json &a = painted.result()["affected"];
  CHECK(pixel_rects(a).empty());
  std::vector<Json> mr = mask_rects(a);
  REQUIRE(mr.size() == 1);
  CHECK(mr[0] == (Json{{"layer_id", top}, {"channel", "mask"}, {"x", 90}, {"y", 90}, {"w", 21}, {"h", 21}}));
  CHECK_EQ(a["structure"].get<bool>(), false);
  Json n = node(painted.result()["snapshot"], top);
  CHECK_EQ(n["generation"].get<std::uint64_t>(), layer_gen);
  CHECK(n["mask"]["generation"].get<std::uint64_t>() > mask_gen);
  CHECK(env.read_layer(doc, top) == layer_before);
  Bytes m1 = read_mask(env, doc, top);
  CHECK_EQ(static_cast<int>(m1[100 * 300 + 100]), 0);
  CHECK_EQ(static_cast<int>(m1[100 * 300 + 105]), 128);
  CHECK_EQ(static_cast<int>(m1[5 * 300 + 5]), 255);
  Bytes comp = env.read_composite(doc);
  std::size_t c105 = (100 * 300 + 105) * 4;
  CHECK_EQ(static_cast<int>(comp[c105]), 255);
  CHECK_EQ(static_cast<int>(comp[c105 + 1]), 127);
  std::size_t c100 = (100 * 300 + 100) * 4;
  CHECK_EQ(static_cast<int>(comp[c100 + 1]), 255);
  CHECK_EQ(static_cast<int>(comp[5 * 4 + 1]), 0);
  Call png = env.call("document.export_png", {{"document_id", doc}});
  Image image;
  std::string error;
  REQUIRE(decode_png(png.binary.bytes(), png.binary.size, image, error));
  CHECK(image.rgba == comp);

  Json grad{{"kind", "linear"},
            {"x0", 0},
            {"y0", 0},
            {"x1", 300},
            {"y1", 0},
            {"from", {0, 0, 0, 255}},
            {"to", {255, 255, 255, 255}},
            {"channel", "mask"},
            {"clip", {{"x", 0}, {"y", 150}, {"w", 300}, {"h", 50}}}};
  Json fill{{"color", {0, 0, 0, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 10}, {"h", 10}}}, {"channel", "mask"}};
  Json invert{{"kind", "invert"}, {"channel", "mask"}};
  Call more = env.commit(
      doc, 3, {op("gradient.apply", top, grad), op("fill.apply", top, fill), op("adjust.apply", top, invert)});
  REQUIRE(more.ok());
  CHECK_EQ(node(more.result()["snapshot"], top)["mask"]["default"].get<int>(), 0);
  Bytes m2 = read_mask(env, doc, top);
  CHECK_EQ(static_cast<int>(m2[5 * 300 + 5]), 255);
  CHECK_EQ(static_cast<int>(m2[50 * 300 + 50]), 0);
  CHECK_EQ(static_cast<int>(m2[100 * 300 + 100]), 255);
  CHECK_EQ(static_cast<int>(m2[160 * 300 + 0]), 255);
  CHECK_EQ(static_cast<int>(m2[160 * 300 + 299]), 0);
  std::vector<Json> mr2 = mask_rects(more.result()["affected"]);
  REQUIRE(mr2.size() == 1);
  CHECK(mr2[0]["w"] == 300 && mr2[0]["h"] == 200);

  Call off = env.commit(doc, 4, {op("mask.enable", top, {{"enabled", false}})});
  REQUIRE(off.ok());
  CHECK_EQ(off.result()["affected"]["structure"].get<bool>(), true);
  CHECK(mask_rects(off.result()["affected"]).empty());
  CHECK(off.result()["affected"]["objects"] == Json::array({top}));
  CHECK_EQ(node(off.result()["snapshot"], top)["mask"]["enabled"].get<bool>(), false);
  Bytes disabled = env.read_composite(doc);
  std::size_t c50 = (50 * 300 + 50) * 4;
  CHECK_EQ(static_cast<int>(disabled[c50 + 1]), 0);

  std::uint64_t before_undo = node(env.snapshot(doc), top)["mask"]["generation"];
  Call u1 = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 5}});
  REQUIRE(u1.ok());
  CHECK_EQ(node(u1.result()["snapshot"], top)["mask"]["enabled"].get<bool>(), true);
  Call u2 = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 6}});
  REQUIRE(u2.ok());
  CHECK(read_mask(env, doc, top) == m1);
  CHECK_EQ(mask_rects(u2.result()["affected"]).size(), static_cast<std::size_t>(1));
  CHECK(node(u2.result()["snapshot"], top)["mask"]["generation"].get<std::uint64_t>() > before_undo);
  CHECK_EQ(node(u2.result()["snapshot"], top)["mask"]["default"].get<int>(), 255);
  Call u3 = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 7}});
  REQUIRE(u3.ok());
  Bytes m0 = read_mask(env, doc, top);
  CHECK(std::all_of(m0.begin(), m0.end(), [](std::uint8_t v) { return v == 255; }));
  CHECK(env.read_composite(doc) == plain);
  Call u4 = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 8}});
  REQUIRE(u4.ok());
  CHECK(!node(u4.result()["snapshot"], top).contains("mask"));
  CHECK_EQ(u4.result()["affected"]["structure"].get<bool>(), true);
  CHECK(mask_rects(u4.result()["affected"]).empty());
  Call r1 = env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 9}});
  REQUIRE(r1.ok());
  CHECK_EQ(mask_rects(r1.result()["affected"]).size(), static_cast<std::size_t>(1));
  Call r2 = env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 10}});
  REQUIRE(r2.ok());
  CHECK(read_mask(env, doc, top) == m1);
  CHECK(env.read_composite(doc) == comp);
  Call r3 = env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 11}});
  REQUIRE(r3.ok());
  CHECK(read_mask(env, doc, top) == m2);

  int with_masks = 0;
  bool null_record = false;
  for (const std::string &line : test_support::wal_lines(env.journal.path_for(doc))) {
    Json rec = Json::parse(line);
    if (rec.contains("masks")) {
      ++with_masks;
      for (const Json &m : rec["masks"]) {
        null_record = null_record || (m.contains("mask") && m["mask"].is_null());
      }
    }
  }
  CHECK_EQ(with_masks, 11);
  CHECK(null_record);
}

TEST(service_mask_follows_layer_ops) {
  Env env;
  Json snap = env.create(600, 400);
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  std::string top = add_layer(env, doc, 0, Json::array({0, 0, 255, 255}));
  REQUIRE(env.commit(doc, 1, {op("mask.add", top, {{"from", "hide_all"}})}).ok());
  Json fill{
      {"color", {255, 255, 255, 255}}, {"rect", {{"x", 100}, {"y", 100}, {"w", 50}, {"h", 40}}}, {"channel", "mask"}};
  REQUIRE(env.commit(doc, 2, {op("fill.apply", top, fill)}).ok());
  Bytes m = read_mask(env, doc, top);

  Call moved = env.commit(doc, 3, {op("layer.translate", top, {{"dx", 30}, {"dy", -20}})});
  REQUIRE(moved.ok());
  std::vector<Json> mr = mask_rects(moved.result()["affected"]);
  REQUIRE(mr.size() == 1);
  CHECK(mr[0]["x"] == 0 && mr[0]["y"] == 0 && mr[0]["w"] == 286 && mr[0]["h"] == 256);
  Bytes t = read_mask(env, doc, top);
  CHECK_EQ(static_cast<int>(t[80 * 600 + 130]), 255);
  CHECK_EQ(static_cast<int>(t[80 * 600 + 129]), 0);
  CHECK_EQ(static_cast<int>(t[119 * 600 + 179]), 255);
  CHECK_EQ(static_cast<int>(t[120 * 600 + 179]), 0);

  Call shifted =
      env.commit(doc, 4, {op("layer.transform", top, {{"matrix", {1, 0, 0, 1, -30, 20}}, {"resample", "bilinear"}})});
  REQUIRE(shifted.ok());
  CHECK(read_mask(env, doc, top) == m);

  Call dup = env.commit(doc, 5, {op("layer.duplicate", top)});
  REQUIRE(dup.ok());
  std::string copy = dup.result()["affected"]["created"][0];
  Json cn = node(dup.result()["snapshot"], copy);
  CHECK(cn["mask"]["default"] == 0);
  CHECK(cn["mask"]["generation"].get<std::uint64_t>() >
        node(dup.result()["snapshot"], top)["mask"]["generation"].get<std::uint64_t>());
  CHECK(read_mask(env, doc, copy) == m);
  CHECK_EQ(mask_rects(dup.result()["affected"]).size(), static_cast<std::size_t>(1));

  Bytes composite = env.read_composite(doc);
  Call merged = env.commit(doc, 6, {op("layer.merge_down", copy)});
  REQUIRE(merged.ok());
  CHECK(env.read_composite(doc) == composite);

  Call canvas = env.commit(doc, 7, {op("canvas.resize", "", {{"width", 700}, {"height", 450}, {"anchor", {0, 0}}})});
  REQUIRE(canvas.ok());
  CHECK_EQ(mask_rects(canvas.result()["affected"]).size(), static_cast<std::size_t>(1));
  Bytes c = read_mask(env, doc, top);
  REQUIRE(c.size() == static_cast<std::size_t>(700 * 450));
  CHECK_EQ(static_cast<int>(c[120 * 700 + 120]), 255);
  CHECK_EQ(static_cast<int>(c[420 * 700 + 650]), 0);
  REQUIRE(env.commit(doc, 8, {op("mask.add", bg, {{"from", "reveal_all"}})}).ok());
  Call centered =
      env.commit(doc, 9, {op("canvas.resize", "", {{"width", 800}, {"height", 450}, {"anchor", {0.5, 0}}})});
  REQUIRE(centered.ok());
  Bytes cb = read_mask(env, doc, bg);
  CHECK_EQ(static_cast<int>(cb[10 * 800 + 10]), 255);
  CHECK_EQ(static_cast<int>(cb[10 * 800 + 799]), 255);

  Call resized =
      env.commit(doc, 10, {op("image.resize", "", {{"width", 400}, {"height", 225}, {"resample", "bilinear"}})});
  REQUIRE(resized.ok());
  Bytes r = read_mask(env, doc, top);
  REQUIRE(r.size() == static_cast<std::size_t>(400 * 225));
  CHECK_EQ(static_cast<int>(r[60 * 400 + 85]), 255);
  CHECK_EQ(static_cast<int>(r[60 * 400 + 110]), 0);
  CHECK_EQ(static_cast<int>(r[10 * 400 + 10]), 0);
  CHECK_EQ(static_cast<int>(r[200 * 400 + 390]), 0);

  Call rotate =
      env.commit(doc, 11, {op("layer.transform", top, {{"matrix", {0, 1, -1, 0, 400, 0}}, {"resample", "nearest"}})});
  REQUIRE(rotate.ok());
  CHECK_EQ(mask_rects(rotate.result()["affected"]).size(), static_cast<std::size_t>(1));
  Bytes rot = read_mask(env, doc, top);
  bool same = true;
  for (int y = 0; y < 225 && same; ++y) {
    for (int x = 0; x < 400 && same; ++x) {
      int sx = y;
      int sy = 399 - x;
      std::uint8_t expect = sy >= 0 && sy < 225 ? r[static_cast<std::size_t>(sy) * 400 + sx] : 0;
      same = rot[static_cast<std::size_t>(y) * 400 + x] == expect;
    }
  }
  CHECK(same);

  Call u = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 12}});
  REQUIRE(u.ok());
  CHECK(read_mask(env, doc, top) == r);
}

TEST(service_mask_merge_disabled_apply_thumbnail) {
  Env env;
  Json snap = env.create(512, 256);
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  std::string top = add_layer(env, doc, 0, Json::array({0, 0, 255, 255}));
  REQUIRE(env.commit(doc, 1, {op("mask.add", top, {{"from", "hide_all"}})}).ok());
  Json half{
      {"color", {255, 255, 255, 255}}, {"rect", {{"x", 256}, {"y", 0}, {"w", 256}, {"h", 256}}}, {"channel", "mask"}};
  REQUIRE(env.commit(doc, 2, {op("fill.apply", top, half)}).ok());
  Call th = env.call("layer.thumbnail", {{"document_id", doc}, {"layer_id", top}, {"max", 64}, {"channel", "mask"}});
  REQUIRE(th.ok());
  CHECK(th.result()["width"] == 64 && th.result()["height"] == 32);
  REQUIRE(th.binary.size == static_cast<std::size_t>(64 * 32 * 4));
  CHECK_EQ(static_cast<int>(th.binary.bytes()[0]), 0);
  CHECK_EQ(static_cast<int>(th.binary.bytes()[3]), 255);
  CHECK_EQ(static_cast<int>(th.binary.bytes()[(5 * 64 + 40) * 4 + 1]), 255);
  CHECK_EQ(env.call("layer.thumbnail", {{"document_id", doc}, {"layer_id", bg}, {"channel", "mask"}}).code(),
           std::string("NOT_FOUND"));
  CHECK_EQ(env.call("layer.thumbnail", {{"document_id", doc}, {"layer_id", top}, {"channel", "rgb"}}).code(),
           std::string("INVALID_ARGUMENT"));
  Call pix = env.call("layer.thumbnail", {{"document_id", doc}, {"layer_id", top}, {"max", 64}});
  CHECK_EQ(static_cast<int>(pix.binary.bytes()[2]), 255);

  REQUIRE(env.commit(doc, 3, {op("mask.enable", top, {{"enabled", false}})}).ok());
  Call merged = env.commit(doc, 4, {op("layer.merge_down", top)});
  REQUIRE(merged.ok());
  Bytes all_blue = env.read_layer(doc, bg);
  CHECK_EQ(static_cast<int>(all_blue[2]), 255);
  CHECK_EQ(static_cast<int>(all_blue[0]), 0);
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 5}}).ok());
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 6}}).ok());

  Bytes before = env.read_layer(doc, top);
  Call applied = env.commit(doc, 7, {op("mask.apply", top)});
  REQUIRE(applied.ok());
  CHECK(!node(applied.result()["snapshot"], top).contains("mask"));
  std::vector<Json> pr = pixel_rects(applied.result()["affected"]);
  REQUIRE(pr.size() == 1);
  CHECK(pr[0]["x"] == 0 && pr[0]["w"] == 256);
  Bytes after = env.read_layer(doc, top);
  CHECK_EQ(static_cast<int>(after[3]), 0);
  CHECK_EQ(static_cast<int>(after[2]), 255);
  CHECK(std::equal(after.begin() + 256 * 4, after.begin() + 512 * 4, before.begin() + 256 * 4));
  CHECK_EQ(static_cast<int>(after[(100 * 512 + 300) * 4 + 3]), 255);
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 8}}).ok());
  CHECK(env.read_layer(doc, top) == before);
  CHECK(node(env.snapshot(doc), top).contains("mask"));
}

TEST(service_pixels_move_selection_and_undo) {
  Env env;
  Json snap = env.create(300, 200);
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(env.commit(doc, 0,
                     {op("fill.apply", bg,
                         {{"color", {255, 0, 0, 255}}, {"rect", {{"x", 20}, {"y", 30}, {"w", 40}, {"h", 20}}}})})
              .ok());
  CHECK_EQ(env.commit(doc, 1, {op("pixels.move", bg, {{"dx", 5}, {"dy", 5}})}).code(), std::string("INVALID_ARGUMENT"));
  REQUIRE(env.commit(doc, 1, {rect_sel(20, 30, 40, 20)}).ok());
  Bytes before = env.read_layer(doc, bg);
  Json sel_before = env.snapshot(doc)["selection"];
  Call moved = env.commit(doc, 2,
                          {
                              op("pixels.move", bg, {{"dx", 100}, {"dy", 50}}),
                          });
  REQUIRE(moved.ok());
  const Json &a = moved.result()["affected"];
  CHECK_EQ(a["selection"].get<bool>(), true);
  CHECK(a["rects"] == Json::array({Json{{"layer_id", bg}, {"x", 20}, {"y", 30}, {"w", 140}, {"h", 70}}}));
  CHECK(moved.result()["snapshot"]["selection"]["bounds"] == (Json{{"x", 120}, {"y", 80}, {"w", 40}, {"h", 20}}));
  Bytes after = env.read_layer(doc, bg);
  auto at = [&](const Bytes &b, int x, int y, int c) {
    return static_cast<int>(b[(static_cast<std::size_t>(y) * 300 + x) * 4 + c]);
  };
  CHECK_EQ(at(after, 30, 35, 3), 0);
  CHECK_EQ(at(after, 130, 85, 0), 255);
  CHECK_EQ(at(after, 130, 85, 1), 0);
  CHECK_EQ(at(after, 119, 85, 1), 255);

  Call undo = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 3}});
  REQUIRE(undo.ok());
  CHECK(env.read_layer(doc, bg) == before);
  CHECK(undo.result()["snapshot"]["selection"]["bounds"] == sel_before["bounds"]);
  Call filled = env.commit(doc, 4, {op("pixels.move", bg, {{"dx", -30}, {"dy", 0}, {"fill", {255, 255, 255, 255}}})});
  REQUIRE(filled.ok());
  Bytes f = env.read_layer(doc, bg);
  CHECK_EQ(at(f, 50, 35, 1), 255);
  CHECK_EQ(at(f, 50, 35, 3), 255);
  CHECK_EQ(at(f, 5, 35, 1), 0);
  CHECK_EQ(at(f, 0, 35, 0), 255);
  CHECK(filled.result()["snapshot"]["selection"]["bounds"] == (Json{{"x", 0}, {"y", 30}, {"w", 30}, {"h", 20}}));
  Call warn = env.call("edit.validate", {{"document_id", doc},
                                         {"transaction",
                                          {{"transaction_id", "v"},
                                           {"expected_revision", 5},
                                           {"origin", "human"},
                                           {"policy", {{"scopes", {"document:write"}}}},
                                           {"operations", {op("pixels.move", bg, {{"dx", 0}, {"dy", 0}})}}}}});
  REQUIRE(warn.ok());
  CHECK_EQ(warn.result()["warnings"].size(), static_cast<std::size_t>(1));
  std::string top = add_layer(env, doc, 5, nullptr);
  REQUIRE(env.commit(doc, 6, {op("mask.add", top, {{"from", "selection"}})}).ok());
  Bytes mask_before = read_mask(env, doc, top);
  REQUIRE(env.commit(doc, 7, {op("pixels.move", top, {{"dx", 10}, {"dy", 10}})}).ok());
  CHECK(read_mask(env, doc, top) == mask_before);
}

namespace {

Bytes sub_rect(const Bytes &src, int stride_px, int bpp, int x, int y, int w, int h) {
  Bytes out;
  for (int r = y; r < y + h; ++r) {
    auto b = src.begin() + (static_cast<std::ptrdiff_t>(r) * stride_px + x) * bpp;
    out.insert(out.end(), b, b + static_cast<std::ptrdiff_t>(w) * bpp);
  }
  return out;
}

}

TEST(service_canvas_crop_moves_layers_masks_selection) {
  Env env;
  Json snap = env.create(300, 200);
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  std::string top = add_layer(env, doc, 0, nullptr);
  Json grad{{"kind", "radial"},      {"x0", 120}, {"y0", 90}, {"x1", 260}, {"y1", 90}, {"from", {255, 0, 30, 255}},
            {"to", {0, 90, 255, 40}}};
  REQUIRE(env.commit(doc, 1,
                     {op("gradient.apply", top, grad), rect_sel(70, 60, 90, 50),
                      op("mask.add", top, {{"from", "selection"}}), rect_sel(40, 30, 200, 120)})
              .ok());
  Bytes top_before = env.read_layer(doc, top);
  Bytes bg_before = env.read_layer(doc, bg);
  Bytes mask_before = read_mask(env, doc, top);
  Bytes sel_before = read_sel(env, doc, whole(300, 200));
  Bytes comp_before = env.read_composite(doc);
  REQUIRE(sel_before.size() == static_cast<std::size_t>(300 * 200));

  Call crop = env.commit(doc, 2, {op("canvas.crop", "", {{"x", 50}, {"y", 40}, {"w", 200}, {"h", 100}})});
  REQUIRE(crop.ok());
  const Json &aff = crop.result()["affected"];
  CHECK(aff["structure"] == true);
  CHECK(crop.result()["snapshot"]["width"] == 200 && crop.result()["snapshot"]["height"] == 100);
  CHECK_EQ(pixel_rects(aff).size(), static_cast<std::size_t>(2));
  CHECK_EQ(mask_rects(aff).size(), static_cast<std::size_t>(1));
  for (const Json &r : aff["rects"]) {
    CHECK(r["x"] == 0 && r["y"] == 0 && r["w"] == 200 && r["h"] == 100);
  }
  Bytes top_after = env.read_layer(doc, top);
  Bytes mask_after = read_mask(env, doc, top);
  Bytes sel_after = read_sel(env, doc, whole(200, 100));
  CHECK(top_after == sub_rect(top_before, 300, 4, 50, 40, 200, 100));
  CHECK(env.read_layer(doc, bg) == sub_rect(bg_before, 300, 4, 50, 40, 200, 100));
  CHECK(mask_after == sub_rect(mask_before, 300, 1, 50, 40, 200, 100));
  CHECK(sel_after == sub_rect(sel_before, 300, 1, 50, 40, 200, 100));
  CHECK(env.read_composite(doc) == sub_rect(comp_before, 300, 4, 50, 40, 200, 100));
  CHECK(crop.result()["snapshot"]["selection"]["bounds"]["x"] == 0);
  CHECK(crop.result()["snapshot"]["selection"]["bounds"]["w"] == 190);

  Call u = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 3}});
  REQUIRE(u.ok());
  CHECK(env.snapshot(doc)["width"] == 300);
  CHECK(env.read_layer(doc, top) == top_before);
  CHECK(read_mask(env, doc, top) == mask_before);
  CHECK(read_sel(env, doc, whole(300, 200)) == sel_before);
  Call r = env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 4}});
  REQUIRE(r.ok());
  CHECK(env.read_layer(doc, top) == top_after);
  CHECK(read_mask(env, doc, top) == mask_after);
  CHECK(read_sel(env, doc, whole(200, 100)) == sel_after);

  Call clipped = env.commit(doc, 5, {op("canvas.crop", "", {{"x", -10}, {"y", 90}, {"w", 30}, {"h", 500}})});
  REQUIRE(clipped.ok());
  CHECK(clipped.result()["snapshot"]["width"] == 20 && clipped.result()["snapshot"]["height"] == 10);
  CHECK(env.read_layer(doc, top) == sub_rect(top_after, 200, 4, 0, 90, 20, 10));
  CHECK(clipped.result()["snapshot"]["selection"].is_null() || !clipped.result()["snapshot"].contains("selection") ||
        clipped.result()["snapshot"]["selection"]["bounds"]["h"] == 10);

  Json whole_crop = {op("canvas.crop", "", {{"x", -5}, {"y", 0}, {"w", 100}, {"h", 10}})};
  Call warned = env.validate(doc, 6, whole_crop);
  REQUIRE(warned.ok());
  CHECK_EQ(warned.result()["warnings"].size(), static_cast<std::size_t>(1));
  Call same = env.commit(doc, 6, whole_crop);
  REQUIRE(same.ok());
  CHECK(!same.result().contains("warnings"));

  std::uint64_t revision = env.snapshot(doc)["revision"];
  const std::vector<Json> bad = {
      {{"x", 20}, {"y", 0}, {"w", 5}, {"h", 5}},  {{"x", 0}, {"y", 0}, {"w", 0}, {"h", 5}},
      {{"x", -5}, {"y", 0}, {"w", 5}, {"h", 5}},  {{"x", 0}, {"y", 0}, {"w", -3}, {"h", 5}},
      {{"x", 0.5}, {"y", 0}, {"w", 5}, {"h", 5}}, {{"x", 0}, {"y", 0}, {"w", 5}},
  };
  for (const Json &args : bad) {
    Call e = env.commit(doc, revision, {op("canvas.crop", "", args)});
    CHECK_EQ(e.code(), std::string("INVALID_ARGUMENT"));
  }
  CHECK_EQ(env.snapshot(doc)["revision"].get<std::uint64_t>(), revision);
}

TEST(service_canvas_crop_drops_selection_outside) {
  Env env;
  Json snap = env.create(100, 100);
  std::string doc = snap["document_id"];
  REQUIRE(env.commit(doc, 0, {rect_sel(0, 0, 10, 10)}).ok());
  Call crop = env.commit(doc, 1, {op("canvas.crop", "", {{"x", 50}, {"y", 50}, {"w", 20}, {"h", 20}})});
  REQUIRE(crop.ok());
  CHECK(!crop.result()["snapshot"].contains("selection") || crop.result()["snapshot"]["selection"].is_null());
}

TEST(service_mask_selection_filters_and_grey_view) {
  Env env;
  Json snap = env.create(64, 32, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  };
  REQUIRE(commit(Json::array({op("layer.create", "", {{"name", "A"}})})).ok());
  const std::string layer = env.snapshot(doc)["nodes"][1]["id"];
  REQUIRE(commit(Json::array({op("fill.apply", layer, {{"color", {255, 0, 0, 255}}})})).ok());
  REQUIRE(commit(Json::array({op("mask.add", layer, {{"from", "reveal_all"}})})).ok());
  REQUIRE(commit(Json::array({op("fill.apply", layer,
                                 {{"color", {0, 0, 0, 255}},
                                  {"channel", "mask"},
                                  {"rect", {{"x", 32}, {"y", 0}, {"w", 32}, {"h", 32}}}})}))
              .ok());
  REQUIRE(commit(Json::array({op("selection.from_mask", layer, {{"mode", "replace"}})})).ok());
  const Json sel = env.snapshot(doc)["selection"];
  CHECK_EQ(sel["bounds"]["x"].get<int>(), 0);
  CHECK_EQ(sel["bounds"]["w"].get<int>(), 32);
  const Bytes before = read_mask(env, doc, layer);
  REQUIRE(commit(Json::array({op("selection.clear", "")})).ok());
  REQUIRE(
      commit(Json::array({op("filter.apply", layer, {{"kind", "gaussian_blur"}, {"radius", 4}, {"channel", "mask"}})}))
          .ok());
  const Bytes after = read_mask(env, doc, layer);
  CHECK_EQ(+after[16 * 64 + 5], 255);
  CHECK(after[16 * 64 + 31] < 250 && after[16 * 64 + 31] > 5);
  CHECK(after[16 * 64 + 32] > 5);
  CHECK(before[16 * 64 + 32] == 0);
  Call grey = env.call("layer.read", {{"document_id", doc}, {"layer_id", layer}, {"channel", "mask_gray"}});
  REQUIRE(grey.ok());
  CHECK_EQ(+grey.binary.bytes()[(16 * 64 + 5) * 4], 255);
  CHECK_EQ(+grey.binary.bytes()[(16 * 64 + 60) * 4], 0);
  CHECK_EQ(+grey.binary.bytes()[(16 * 64 + 60) * 4 + 3], 255);
  REQUIRE(commit(Json::array({op("mask.properties", layer, {{"density", 0.5}})})).ok());
  const Bytes dense = read_mask(env, doc, layer);
  CHECK(dense[16 * 64 + 60] >= 126 && dense[16 * 64 + 60] <= 129);
  CHECK_EQ(env.snapshot(doc)["nodes"][1]["mask"]["density"].get<double>(), 0.5);
  REQUIRE(commit(Json::array({op("mask.properties", layer, {{"density", 1.0}, {"feather", 6}})})).ok());
  const Bytes soft = read_mask(env, doc, layer);
  CHECK(soft[16 * 64 + 50] < 10);
  CHECK(soft[16 * 64 + 40] > after[16 * 64 + 40]);
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}}).ok());
  ++rev;
  CHECK(read_mask(env, doc, layer) == dense);
}

TEST(mask_properties_feather_on_a_hide_all_mask_keeps_the_layer_hidden) {
  Env env;
  const std::string doc = env.create(64, 48)["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c.ok();
  };
  REQUIRE(commit({{{"op", "layer.create"}, {"args", {{"name", "Paint"}}}}}));
  const std::string layer = env.snapshot(doc)["nodes"][1]["id"];
  REQUIRE(commit({{{"op", "fill.apply"},
                   {"target_id", layer},
                   {"args", {{"color", {200, 30, 30, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 64}, {"h", 48}}}}}}}));
  const Bytes before = env.read_composite(doc);
  REQUIRE(commit({{{"op", "mask.add"}, {"target_id", layer}, {"args", {{"from", "hide_all"}}}}}));
  REQUIRE(commit({{{"op", "mask.properties"}, {"target_id", layer}, {"args", {{"feather", 4.0}}}}}));
  const Bytes after = env.read_composite(doc);
  REQUIRE(after.size() == before.size());
  CHECK(after != before);
  CHECK_EQ(static_cast<int>(after[0]), 255);
  CHECK_EQ(static_cast<int>(after[1]), 255);
}
