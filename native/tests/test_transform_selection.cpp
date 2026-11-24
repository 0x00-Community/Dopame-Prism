#include "editor/filter.hpp"
#include "harness.hpp"
#include "service_env.hpp"

#include "editor/adjust.hpp"

#include <algorithm>
#include <array>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

constexpr int kW = 100;
constexpr int kH = 80;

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

  void undo() {
    REQUIRE(env.call("edit.undo", {{"document_id", id}, {"expected_revision", rev}}).ok());
    ++rev;
  }
};

Json op(const char *name, const std::string &target, Json args) {
  return {{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

Json fill(const std::string &layer, int r, int g, int b, int x, int y, int w, int h) {
  return op("fill.apply", layer, {{"color", {r, g, b, 255}}, {"rect", {{"x", x}, {"y", y}, {"w", w}, {"h", h}}}});
}

Json select(int x, int y, int w, int h) {
  return op("selection.set", "",
            {{"mode", "replace"},
             {"shape", {{"kind", "rect"}, {"x", x}, {"y", y}, {"w", w}, {"h", h}}},
             {"antialias", false},
             {"feather", 0}});
}

Json transform(const std::string &layer, std::vector<double> m, Json extra = Json::object()) {
  Json args = std::move(extra);
  args["matrix"] = m;
  args["resample"] = "bicubic";
  return op("layer.transform", layer, std::move(args));
}

int px(const std::vector<std::uint8_t> &b, int x, int y, int c) {
  return b[(static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)) * 4 + static_cast<std::size_t>(c)];
}

}

TEST(transform_selection_moves_only_selected_pixels) {
  Env env;
  Json snap = env.create(kW, kH, "transparent");
  Doc d{env, snap["document_id"]};
  std::string layer = snap["nodes"][0]["id"];
  REQUIRE(
      d.commit({fill(layer, 255, 0, 0, 10, 10, 20, 20), fill(layer, 0, 0, 255, 60, 10, 20, 20), select(10, 10, 20, 20)})
          .ok());
  std::vector<std::uint8_t> before = env.read_layer(d.id, layer);

  // Scale 2x about (10, 10): the red square doubles, the blue one (unselected) stays.
  Call c = d.commit({transform(layer, {2, 0, 0, 2, -10, -10})});
  REQUIRE(c.ok());
  // The selection scales with the pixels; bicubic softens its edge by up to 2 px.
  const Json b = c.result()["snapshot"]["selection"]["bounds"];
  CHECK(b["x"].get<int>() >= 8 && b["x"].get<int>() <= 10 && b["y"].get<int>() >= 8 && b["y"].get<int>() <= 10);
  CHECK(b["x"].get<int>() + b["w"].get<int>() >= 50 && b["x"].get<int>() + b["w"].get<int>() <= 52);
  std::vector<std::uint8_t> after = env.read_layer(d.id, layer);
  CHECK_EQ(px(after, 45, 45, 0), 255);
  CHECK_EQ(px(after, 45, 45, 3), 255);
  CHECK_EQ(px(after, 52, 30, 3), 0);
  // The unselected blue square is untouched.
  for (int y = 10; y < 30; ++y) {
    for (int x = 60; x < 80; ++x) {
      CHECK_EQ(px(after, x, y, 2), 255);
      CHECK_EQ(px(after, x, y, 3), 255);
    }
  }
  d.undo();
  CHECK(env.read_layer(d.id, layer) == before);

  // Shrinking leaves a cleared hole behind.
  REQUIRE(d.commit({transform(layer, {0.5, 0, 0, 0.5, 5, 5})}).ok());
  after = env.read_layer(d.id, layer);
  CHECK_EQ(px(after, 15, 15, 0), 255);
  CHECK_EQ(px(after, 15, 15, 3), 255);
  CHECK_EQ(px(after, 25, 25, 3), 0);
  CHECK_EQ(px(after, 70, 20, 3), 255);
}

TEST(transform_selection_fill_and_whole_pixel_move) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 255, 0, 0, 10, 10, 20, 20), select(10, 10, 20, 20)}).ok());

  // On the Background the hole takes the fill (the background colour).
  REQUIRE(d.commit({transform(bg, {0.5, 0, 0, 0.5, 5, 5}, {{"fill", {0, 255, 0, 255}}})}).ok());
  std::vector<std::uint8_t> f = env.read_layer(d.id, bg);
  CHECK_EQ(px(f, 25, 25, 1), 255);
  CHECK_EQ(px(f, 25, 25, 3), 255);
  CHECK_EQ(px(f, 15, 15, 0), 255);
  CHECK_EQ(px(f, 15, 15, 1), 0);
  CHECK_EQ(px(f, 50, 50, 0), 255); // white outside, untouched
  d.undo();

  // A whole-pixel translation is pixels.move bit for bit, selection included.
  REQUIRE(d.commit({transform(bg, {1, 0, 0, 1, 7, 3})}).ok());
  std::vector<std::uint8_t> via_transform = env.read_layer(d.id, bg);
  Json sel_transform = env.snapshot(d.id)["selection"];
  d.undo();
  REQUIRE(d.commit({op("pixels.move", bg, {{"dx", 7}, {"dy", 3}})}).ok());
  CHECK(env.read_layer(d.id, bg) == via_transform);
  CHECK(env.snapshot(d.id)["selection"]["bounds"] == sel_transform["bounds"]);
}

TEST(transform_selection_refusals) {
  Env env;
  Json snap = env.create(kW, kH, "transparent");
  Doc d{env, snap["document_id"]};
  std::string layer = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(layer, 255, 0, 0, 10, 10, 20, 20), select(50, 40, 20, 20)}).ok());
  Call empty = d.commit({transform(layer, {2, 0, 0, 2, 0, 0})});
  CHECK_EQ(empty.code(), std::string("INVALID_ARGUMENT"));
  REQUIRE(d.commit({select(10, 10, 20, 20), op("layer.locks.set", layer, {{"transparent", true}})}).ok());
  CHECK_EQ(d.commit({transform(layer, {2, 0, 0, 2, 0, 0})}).code(), std::string("INVALID_ARGUMENT"));
}

TEST(transform_selection_outline_only) {
  Env env;
  Json snap = env.create(kW, kH, "transparent");
  Doc d{env, snap["document_id"]};
  std::string layer = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(layer, 255, 0, 0, 10, 10, 20, 20), select(10, 10, 20, 20)}).ok());
  std::vector<std::uint8_t> before = env.read_layer(d.id, layer);
  auto outline = [&](std::vector<double> m) {
    return d.commit({op("selection.transform", "", {{"matrix", m}, {"resample", "nearest"}})});
  };
  // Move by (40, 20) and double the width: pixels stay, the selection changes.
  Call c = outline({2, 0, 0, 1, 20, 20});
  REQUIRE(c.ok());
  CHECK_EQ(c.result()["affected"]["selection"].get<bool>(), true);
  CHECK(c.result()["snapshot"]["selection"]["bounds"] == (Json{{"x", 40}, {"y", 30}, {"w", 40}, {"h", 20}}));
  CHECK(env.read_layer(d.id, layer) == before);
  d.undo();
  CHECK(env.snapshot(d.id)["selection"]["bounds"] == (Json{{"x", 10}, {"y", 10}, {"w", 20}, {"h", 20}}));
  // Moved entirely off the canvas: no selection left.
  REQUIRE(outline({1, 0, 0, 1, 500, 0}).ok());
  CHECK(env.snapshot(d.id)["selection"].is_null());
  CHECK_EQ(outline({1, 0, 0, 1, 1, 0}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({select(10, 10, 20, 20)}).ok(), true);
  CHECK_EQ(outline({0, 0, 0, 0, 0, 0}).code(), std::string("INVALID_ARGUMENT"));
}

TEST(layer_via_copy_cut_and_paste) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 255, 0, 0, 10, 10, 20, 20), select(5, 5, 20, 20)}).ok());
  auto nodes = [&] { return env.snapshot(d.id)["nodes"]; };

  // Via Copy: the selected part of the Background on a new layer above it.
  Call c = d.commit({op("layer.via_copy", bg, {{"name", "Layer 1"}})});
  REQUIRE(c.ok());
  Json n = nodes();
  REQUIRE(n.size() == 2);
  CHECK_EQ(n[1]["name"].get<std::string>(), std::string("Layer 1"));
  CHECK(n[1]["bounds"] == (Json{{"x", 5}, {"y", 5}, {"w", 20}, {"h", 20}}));
  std::vector<std::uint8_t> copy = env.read_layer(d.id, n[1]["id"]);
  CHECK_EQ(px(copy, 15, 15, 0), 255); // red part
  CHECK_EQ(px(copy, 6, 6, 1), 255);   // white part of the Background
  CHECK_EQ(px(copy, 30, 30, 3), 0);   // outside the selection
  std::vector<std::uint8_t> before = env.read_layer(d.id, bg);
  d.undo();

  // Via Cut on the Background: the hole takes the fill.
  REQUIRE(d.commit({op("layer.via_copy", bg, {{"cut", true}, {"fill", {0, 0, 255, 255}}})}).ok());
  std::vector<std::uint8_t> cut_bg = env.read_layer(d.id, bg);
  CHECK_EQ(px(cut_bg, 15, 15, 2), 255);
  CHECK_EQ(px(cut_bg, 15, 15, 0), 0);
  CHECK_EQ(px(cut_bg, 28, 28, 0), 255); // red outside the selection stays
  d.undo();
  CHECK(env.read_layer(d.id, bg) == before);

  // Without a selection: Via Copy copies everything, Via Cut is refused.
  REQUIRE(d.commit({op("selection.clear", "", Json::object())}).ok());
  REQUIRE(d.commit({op("layer.via_copy", bg, Json::object())}).ok());
  CHECK(nodes()[1]["bounds"] == (Json{{"x", 0}, {"y", 0}, {"w", kW}, {"h", kH}}));
  CHECK_EQ(d.commit({op("layer.via_copy", bg, {{"cut", true}})}).code(), std::string("INVALID_ARGUMENT"));

  // Paste: the clipboard's straight RGBA as a new layer at its rect.
  std::vector<std::uint8_t> rgba(4 * 3 * 4, 0);
  for (std::size_t i = 0; i < rgba.size(); i += 4) {
    rgba[i] = 10;
    rgba[i + 1] = 200;
    rgba[i + 2] = 30;
    rgba[i + 3] = 128;
  }
  Call pasted =
      env.commit(d.id, d.rev,
                 {op("pixels.paste", "",
                     {{"rect", {{"x", 40}, {"y", 50}, {"w", 4}, {"h", 3}}}, {"name", "Pasted"}, {"index", 2}})},
                 Json::object(), rgba);
  REQUIRE(pasted.ok());
  d.rev = pasted.result()["revision"];
  n = nodes();
  REQUIRE(n.size() == 3);
  CHECK_EQ(n[2]["name"].get<std::string>(), std::string("Pasted"));
  CHECK(n[2]["bounds"] == (Json{{"x", 40}, {"y", 50}, {"w", 4}, {"h", 3}}));
  std::vector<std::uint8_t> p = env.read_layer(d.id, n[2]["id"]);
  CHECK_EQ(px(p, 41, 51, 1), 200);
  CHECK_EQ(px(p, 41, 51, 3), 128);
  CHECK_EQ(env.commit(d.id, d.rev, {op("pixels.paste", "", {{"rect", {{"x", 0}, {"y", 0}, {"w", 5}, {"h", 3}}}})},
                      Json::object(), rgba)
               .code(),
           std::string("INVALID_ARGUMENT"));

  // Paste Into / Paste Outside: the selection becomes the new layer's mask and is dropped.
  const Json into =
      op("pixels.paste", "", {{"rect", {{"x", 40}, {"y", 50}, {"w", 4}, {"h", 3}}}, {"mask", "selection"}});
  CHECK_EQ(env.commit(d.id, d.rev, {into}, Json::object(), rgba).code(), std::string("INVALID_ARGUMENT"));
  REQUIRE(d.commit({select(41, 50, 2, 3)}).ok());
  Call masked = env.commit(d.id, d.rev, {into}, Json::object(), rgba);
  REQUIRE(masked.ok());
  d.rev = masked.result()["revision"];
  CHECK(masked.result()["snapshot"]["selection"].is_null());
  n = nodes();
  REQUIRE(n.size() == 4);
  CHECK(n[3].contains("mask"));
  REQUIRE(d.commit({select(41, 50, 2, 3)}).ok());
  Call outside = env.commit(
      d.id, d.rev,
      {op("pixels.paste", "", {{"rect", {{"x", 40}, {"y", 50}, {"w", 4}, {"h", 3}}}, {"mask", "selection_inverse"}})},
      Json::object(), rgba);
  REQUIRE(outside.ok());
  d.rev = outside.result()["revision"];
  CHECK(nodes()[4].contains("mask"));
}

TEST(image_rotation_is_lossless_and_moves_everything) {
  Env env;
  Json snap = env.create(kW, kH, "transparent");
  Doc d{env, snap["document_id"]};
  std::string layer = snap["nodes"][0]["id"];
  REQUIRE(
      d.commit(
           {fill(layer, 255, 0, 0, 10, 5, 1, 1), fill(layer, 0, 255, 0, 30, 40, 20, 10),
            op("mask.add", layer, {{"from", "reveal_all"}}), select(10, 20, 30, 10),
            op("channel.save", "", {{"name", "Saved"}}),
            op("path.set", "",
               {{"name", "P"},
                {"subpaths",
                 Json::array({Json{
                     {"closed", false},
                     {"anchors", {Json::array({10, 20, 10, 20, 15, 20}), Json::array({40, 30, 40, 30, 40, 30})}}}})}}),
            op("shape.create", "",
               {{"shape", {{"kind", "rect"}, {"x", 10}, {"y", 20}, {"w", 30}, {"h", 10}, {"fill", {0, 0, 255}}}}})})
          .ok());
  const std::vector<std::uint8_t> before = env.read_layer(d.id, layer);
  const Json snap0 = env.snapshot(d.id);

  // 90 degrees clockwise: (x, y) -> (H - 1 - y, x) for pixels; the canvas is 80 x 100.
  Call c = d.commit({op("image.rotate", "", {{"rotation", "cw90"}})});
  REQUIRE(c.ok());
  Json s = env.snapshot(d.id);
  CHECK_EQ(s["width"].get<int>(), kH);
  CHECK_EQ(s["height"].get<int>(), kW);
  Call red = env.call(
      "layer.read", {{"document_id", d.id}, {"layer_id", layer}, {"rect", {{"x", 74}, {"y", 10}, {"w", 1}, {"h", 1}}}});
  CHECK_EQ(static_cast<int>(red.binary.bytes()[0]), 255);
  CHECK_EQ(static_cast<int>(red.binary.bytes()[3]), 255);
  CHECK(s["selection"]["bounds"] == (Json{{"x", 50}, {"y", 10}, {"w", 10}, {"h", 30}}));
  CHECK(s["paths"][0]["subpaths"][0]["anchors"][0] == Json::array({60, 10, 60, 10, 60, 15}));
  CHECK(s["nodes"][1]["shape"]["x"] == 50 && s["nodes"][1]["shape"]["w"] == 10 && s["nodes"][1]["shape"]["h"] == 30);

  // ...and back: bit for bit.
  REQUIRE(d.commit({op("image.rotate", "", {{"rotation", "ccw90"}})}).ok());
  CHECK(env.read_layer(d.id, layer) == before);
  s = env.snapshot(d.id);
  CHECK(s["selection"]["bounds"] == snap0["selection"]["bounds"]);
  CHECK(s["paths"] == snap0["paths"]);
  CHECK(s["nodes"][1]["shape"] == snap0["nodes"][1]["shape"]);

  for (const char *r : {"180", "flip_h", "flip_v"}) {
    REQUIRE(d.commit({op("image.rotate", "", {{"rotation", r}})}).ok());
    CHECK(env.read_layer(d.id, layer) != before);
    REQUIRE(d.commit({op("image.rotate", "", {{"rotation", r}})}).ok());
    CHECK(env.read_layer(d.id, layer) == before);
  }
  REQUIRE(d.commit({op("image.rotate", "", {{"rotation", "flip_h"}})}).ok());
  Call flipped = env.call(
      "layer.read", {{"document_id", d.id}, {"layer_id", layer}, {"rect", {{"x", 89}, {"y", 5}, {"w", 1}, {"h", 1}}}});
  CHECK_EQ(static_cast<int>(flipped.binary.bytes()[0]), 255);
  CHECK_EQ(d.commit({op("image.rotate", "", {{"rotation", "45"}})}).code(), std::string("INVALID_ARGUMENT"));

  // Crop moves paths with the pixels now.
  REQUIRE(d.commit({op("canvas.crop", "", {{"x", 5}, {"y", 5}, {"w", 50}, {"h", 50}})}).ok());
  CHECK(env.snapshot(d.id)["paths"][0]["subpaths"][0]["anchors"][1] == Json::array({55, 25, 55, 25, 55, 25}));
}

TEST(clone_stamp_copies_the_layer_from_the_offset) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 255, 0, 0, 10, 10, 20, 20)}).ok());
  // A hard 12 px brush at (60, 20), cloning from 40 px to the left (the red square).
  auto clone = [&](double x, double y, int dx, int dy, double opacity = 1.0) {
    return d.commit({op("stroke.apply", bg,
                        {{"tool", "clone"},
                         {"source", {{"dx", dx}, {"dy", dy}}},
                         {"size", 12},
                         {"hardness", 1.0},
                         {"opacity", opacity},
                         {"dabs", {x, y}}})});
  };
  REQUIRE(clone(60, 20, 40, 0).ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 60, 20, 0), 255);
  CHECK_EQ(px(p, 60, 20, 1), 0);
  CHECK_EQ(px(p, 64, 20, 1), 0);
  CHECK_EQ(px(p, 75, 20, 1), 255); // outside the brush
  // Half opacity mixes the source in halfway.
  REQUIRE(clone(60, 50, 40, 30, 0.5).ok());
  p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 60, 50, 1) - 128) <= 1);
  CHECK_EQ(px(p, 60, 50, 0), 255);
  // A transparent source changes nothing; clone on the mask is refused.
  REQUIRE(d.commit({op("layer.create", "", {{"name", "Empty"}})}).ok());
  std::string top = env.snapshot(d.id)["nodes"][1]["id"];
  std::vector<std::uint8_t> before = env.read_layer(d.id, top);
  REQUIRE(d.commit({op("stroke.apply", top,
                       {{"tool", "clone"}, {"source", {{"dx", 40}, {"dy", 0}}}, {"size", 12}, {"dabs", {60, 20}}})})
              .ok());
  CHECK(env.read_layer(d.id, top) == before);
  REQUIRE(d.commit({op("mask.add", bg, {{"from", "reveal_all"}})}).ok());
  CHECK_EQ(d.commit({op("stroke.apply", bg,
                        {{"tool", "clone"},
                         {"channel", "mask"},
                         {"source", {{"dx", 1}, {"dy", 0}}},
                         {"size", 12},
                         {"dabs", {60, 20}}})})
               .code(),
           std::string("UNSUPPORTED"));
}

TEST(dodge_burn_sponge_change_tone_only) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 128, 128, 128, 0, 0, kW, kH), fill(bg, 200, 60, 60, 0, 40, kW, 40)}).ok());
  auto tone = [&](const char *tool, Json extra, double x, double y) {
    Json args{{"tool", tool}, {"size", 10}, {"hardness", 1.0}, {"opacity", 0.5}, {"dabs", {x, y}}};
    for (auto it = extra.begin(); it != extra.end(); ++it) {
      args[it.key()] = it.value();
    }
    return d.commit({op("stroke.apply", bg, args)});
  };
  // Dodge midtones at 50 %: grey 128 (l = 0.502, weight 4 l (1 - l) = 1) -> 128 + 127 * 0.5.
  REQUIRE(tone("dodge", Json::object(), 20, 20).ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 20, 20, 0) - 192) <= 1);
  CHECK_EQ(px(p, 20, 20, 3), 255);
  CHECK_EQ(px(p, 30, 20, 0), 128); // outside the brush
  // Burn midtones: 128 * (1 - 0.5).
  REQUIRE(tone("burn", Json::object(), 50, 20).ok());
  p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 50, 20, 0) - 64) <= 1);
  // Highlights barely touch a dark pixel: weight l^2.
  REQUIRE(tone("burn", {{"range", "highlights"}}, 80, 20).ok());
  p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 80, 20, 0) - 112) <= 1); // 128 * (1 - 0.5 * 0.252)
  // Sponge desaturate halves the distance to luminance; saturate pushes it out.
  REQUIRE(tone("sponge", {{"mode", "desaturate"}}, 20, 60).ok());
  p = env.read_layer(d.id, bg);
  const int l = static_cast<int>(std::lround(0.299 * 200 + 0.587 * 60 + 0.114 * 60));
  CHECK(std::abs(px(p, 20, 60, 0) - (l + (200 - l) / 2)) <= 1);
  REQUIRE(tone("sponge", {{"mode", "saturate"}}, 50, 60).ok());
  p = env.read_layer(d.id, bg);
  CHECK(px(p, 50, 60, 0) > 200);
  CHECK(px(p, 50, 60, 1) < 60);
  CHECK_EQ(tone("dodge", {{"range", "everything"}}, 20, 20).code(), std::string("INVALID_ARGUMENT"));
}

// Blur / Sharpen mix a 5x5 binomial blur of the layer before the stroke (or
// o + (o - blur)) in by the coverage times the strength.
TEST(blur_and_sharpen_tools) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  // Grey 100 left of x = 40, 150 from it on.
  REQUIRE(d.commit({fill(bg, 100, 100, 100, 0, 0, 40, kH), fill(bg, 150, 150, 150, 40, 0, kW - 40, kH)}).ok());
  auto focus = [&](const std::string &layer, const char *tool, double strength, double x, double y) {
    return d.commit({op("stroke.apply", layer,
                        {{"tool", tool}, {"size", 16}, {"hardness", 1.0}, {"opacity", strength}, {"dabs", {x, y}}})});
  };
  REQUIRE(focus(bg, "blur", 1.0, 40, 20).ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  // x = 39 sees 150 at taps x = 40, 41 (weights 4 + 1): (100 * 11 + 150 * 5) / 16 = 115.6.
  CHECK(std::abs(px(p, 39, 20, 0) - 116) <= 1);
  CHECK(std::abs(px(p, 40, 20, 0) - 134) <= 1);
  CHECK_EQ(px(p, 36, 20, 0), 100); // all taps on one side
  CHECK_EQ(px(p, 40, 20, 3), 255);
  CHECK_EQ(px(p, 40, 40, 0), 150); // outside the brush
  // Sharpen at 50 %: x = 39 goes to 100 + (84.4 - 100) / 2, x = 40 to 150 + (165.6 - 150) / 2.
  REQUIRE(focus(bg, "sharpen", 0.5, 40, 60).ok());
  p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 39, 60, 0) - 92) <= 1);
  CHECK(std::abs(px(p, 40, 60, 0) - 158) <= 1);
  CHECK_EQ(px(p, 36, 60, 0), 100);
  // At the canvas corner the edge pixels repeat: an even area stays even and opaque.
  REQUIRE(focus(bg, "blur", 1.0, 0, 0).ok());
  p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 0, 0, 0), 100);
  CHECK_EQ(px(p, 0, 0, 3), 255);
  // On a transparent layer the blur works on premultiplied colour: no dark fringe.
  REQUIRE(d.commit({op("layer.create", "", {{"name", "Square"}})}).ok());
  std::string top = env.snapshot(d.id)["nodes"][1]["id"];
  REQUIRE(d.commit({fill(top, 255, 0, 0, 60, 20, 20, 20)}).ok());
  REQUIRE(focus(top, "blur", 1.0, 60, 30).ok());
  p = env.read_layer(d.id, top);
  CHECK(std::abs(px(p, 59, 30, 3) - 80) <= 1); // 255 * 5 / 16
  CHECK_EQ(px(p, 59, 30, 0), 255);
  CHECK_EQ(px(p, 59, 30, 1), 0);
  CHECK(std::abs(px(p, 60, 30, 3) - 175) <= 1); // 255 * 11 / 16
  REQUIRE(d.commit({op("mask.add", bg, {{"from", "reveal_all"}})}).ok());
  CHECK_EQ(d.commit({op("stroke.apply", bg, {{"tool", "blur"}, {"channel", "mask"}, {"size", 12}, {"dabs", {60, 20}}})})
               .code(),
           std::string("UNSUPPORTED"));
}

// Smudge drags colour along the stroke: with Strength 1 the first dab's pixels are
// carried unchanged, at 0 nothing changes, in between the colour fades out.
TEST(smudge_drags_colour_along_the_stroke) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 255, 0, 0, 0, 0, 40, kH), fill(bg, 0, 0, 255, 40, 0, kW - 40, kH)}).ok());
  auto smudge = [&](double strength, double y, Json extra = Json::object()) {
    Json dabs = Json::array();
    for (double x = 30; x <= 62; x += 2) {
      dabs.push_back(x);
      dabs.push_back(y);
    }
    Json args{{"tool", "smudge"}, {"size", 10}, {"hardness", 1.0}, {"opacity", strength}, {"dabs", dabs}};
    for (auto it = extra.begin(); it != extra.end(); ++it) {
      args[it.key()] = it.value();
    }
    return d.commit({op("stroke.apply", bg, args)});
  };
  std::vector<std::uint8_t> before = env.read_layer(d.id, bg);
  REQUIRE(smudge(0.0, 20).ok());
  CHECK(env.read_layer(d.id, bg) == before);
  REQUIRE(smudge(1.0, 20).ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 55, 20, 0), 255); // red carried 15 px into the blue
  CHECK_EQ(px(p, 55, 20, 2), 0);
  CHECK_EQ(px(p, 55, 30, 2), 255); // below the stroke
  CHECK_EQ(px(p, 75, 20, 2), 255); // past its end
  REQUIRE(smudge(0.5, 50).ok());
  p = env.read_layer(d.id, bg);
  CHECK(px(p, 42, 50, 0) > px(p, 55, 50, 0)); // fades along the stroke
  CHECK(px(p, 42, 50, 0) > 60);
  CHECK(px(p, 55, 50, 2) > 200);
  // Finger Painting starts with the colour.
  REQUIRE(smudge(1.0, 70, {{"finger", true}, {"color", {0, 255, 0}}}).ok());
  p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 30, 70, 1), 255);
  CHECK_EQ(px(p, 60, 70, 1), 255);
  CHECK_EQ(px(p, 60, 70, 0), 0);
  // The selection limits the paste.
  REQUIRE(d.commit({fill(bg, 0, 0, 255, 40, 0, kW - 40, kH), select(0, 0, 50, kH)}).ok());
  REQUIRE(smudge(1.0, 20).ok());
  p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 45, 20, 0), 255);
  CHECK_EQ(px(p, 55, 20, 2), 255);
  REQUIRE(d.commit({op("mask.add", bg, {{"from", "reveal_all"}})}).ok());
  CHECK_EQ(
      d.commit({op("stroke.apply", bg, {{"tool", "smudge"}, {"channel", "mask"}, {"size", 12}, {"dabs", {60, 20}}})})
          .code(),
      std::string("UNSUPPORTED"));
}

// layer.transform with 9 numbers: a projective map of the whole layer and its mask.
TEST(layer_transform_projective) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  REQUIRE(d.commit({op("layer.create", "", {{"name", "Card"}})}).ok());
  std::string top = env.snapshot(d.id)["nodes"][1]["id"];
  REQUIRE(d.commit({fill(top, 255, 0, 0, 20, 20, 40, 40), op("mask.add", top, {{"from", "reveal_all"}})}).ok());
  // x' = x / (1 + 0.004 x): the right side recedes.
  Json m = {1, 0, 0, 0, 1, 0, 0.004, 0, 1};
  REQUIRE(d.commit({op("layer.transform", top, {{"matrix", m}, {"resample", "bilinear"}})}).ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, top);
  CHECK_EQ(px(p, 22, 40, 3), 255);
  CHECK_EQ(px(p, 47, 40, 3), 255); // the right edge x = 60 lands at 60 / 1.24 = 48.4
  CHECK_EQ(px(p, 50, 40, 3), 0);
  CHECK_EQ(px(p, 30, 40, 0), 255);
  // A selection or a singular matrix is refused.
  REQUIRE(d.commit({select(0, 0, 10, 10)}).ok());
  CHECK_EQ(d.commit({op("layer.transform", top, {{"matrix", m}, {"resample", "bilinear"}})}).code(),
           std::string("UNSUPPORTED"));
  REQUIRE(d.commit({op("selection.clear", "", Json::object())}).ok());
  CHECK_EQ(d.commit({op("layer.transform", top, {{"matrix", {1, 2, 3, 2, 4, 6, 0, 0, 1}}, {"resample", "bilinear"}})})
               .code(),
           std::string("INVALID_ARGUMENT"));
}

// High Pass, Minimum / Maximum, Emboss and Find Edges (protocol §5.11).
TEST(other_and_stylize_filters) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  auto filter = [&](const std::string &layer, Json args) { return d.commit({op("filter.apply", layer, args)}); };
  // Flat grey has no detail: High Pass gives 128; across an edge it splits around 128.
  REQUIRE(d.commit({fill(bg, 100, 100, 100, 0, 0, kW, kH), fill(bg, 200, 200, 200, 50, 0, kW - 50, kH)}).ok());
  REQUIRE(filter(bg, {{"kind", "high_pass"}, {"radius", 3}}).ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 10, 10, 0), 128);
  CHECK(px(p, 49, 10, 0) < 100);
  CHECK(px(p, 50, 10, 0) > 156);
  CHECK_EQ(px(p, 49, 10, 3), 255);
  // Find Edges: white where flat, dark on the edge.
  REQUIRE(d.commit({fill(bg, 0, 0, 0, 0, 0, kW, kH), fill(bg, 255, 255, 255, 50, 0, kW - 50, kH)}).ok());
  REQUIRE(filter(bg, {{"kind", "find_edges"}}).ok());
  p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 10, 10, 0), 255);
  CHECK_EQ(px(p, 49, 10, 0), 0); // |gx| = 4 * 255
  CHECK_EQ(px(p, 80, 10, 0), 255);
  // Emboss lit from the left (0 degrees, height 1, 100 %): flat 128, the edge's lit side bright.
  REQUIRE(d.commit({fill(bg, 0, 0, 0, 0, 0, kW, kH), fill(bg, 100, 100, 100, 50, 0, kW - 50, kH)}).ok());
  REQUIRE(filter(bg, {{"kind", "emboss"}, {"angle", 0}, {"height", 1}, {"amount", 1.0}}).ok());
  p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 10, 10, 0), 128);
  CHECK_EQ(px(p, 49, 10, 0), 28); // 128 + (0 - 100)
  CHECK_EQ(px(p, 50, 10, 0), 28);
  CHECK_EQ(px(p, 51, 10, 0), 128);
  CHECK_EQ(px(p, 49, 10, 1), px(p, 49, 10, 0)); // grey
  // Maximum grows a transparent layer's red square by r (still red), Minimum shrinks it.
  REQUIRE(d.commit({op("layer.create", "", {{"name", "Dot"}})}).ok());
  std::string top = env.snapshot(d.id)["nodes"][1]["id"];
  REQUIRE(d.commit({fill(top, 255, 0, 0, 40, 30, 10, 10)}).ok());
  REQUIRE(filter(top, {{"kind", "maximum"}, {"radius", 2}}).ok());
  p = env.read_layer(d.id, top);
  CHECK_EQ(px(p, 38, 28, 3), 255);
  CHECK_EQ(px(p, 38, 28, 0), 255);
  CHECK_EQ(px(p, 38, 28, 1), 0);
  CHECK_EQ(px(p, 37, 30, 3), 0);
  REQUIRE(filter(top, {{"kind", "minimum"}, {"radius", 3}}).ok());
  p = env.read_layer(d.id, top);
  CHECK_EQ(px(p, 41, 31, 3), 255); // 38 + 3
  CHECK_EQ(px(p, 40, 31, 3), 0);
  CHECK_EQ(filter(bg, {{"kind", "emboss"}, {"angle", 0}, {"height", 11}, {"amount", 1.0}}).code(),
           std::string("INVALID_ARGUMENT"));
}

// Image > Adjustments > Channel Mixer and Photo Filter (protocol §5.7).
TEST(channel_mixer_and_photo_filter) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  auto adjust = [&](Json args) { return d.commit({op("adjust.apply", bg, args)}); };
  REQUIRE(d.commit({fill(bg, 200, 50, 10, 0, 0, kW, kH)}).ok());
  // Swap red and blue.
  REQUIRE(adjust({{"kind", "channel_mixer"}, {"red_r", 0}, {"red_b", 100}, {"blue_r", 100}, {"blue_b", 0}}).ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 5, 5, 0), 10);
  CHECK_EQ(px(p, 5, 5, 1), 50);
  CHECK_EQ(px(p, 5, 5, 2), 200);
  // A constant adds a share of white; Monochrome uses the red row for all channels.
  REQUIRE(adjust({{"kind", "channel_mixer"}, {"green_c", 50}}).ok());
  p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 5, 5, 1) - 178) <= 1); // 50 + 127.5
  REQUIRE(adjust({{"kind", "channel_mixer"}, {"monochrome", 1}, {"red_r", 40}, {"red_g", 40}, {"red_b", 20}}).ok());
  p = env.read_layer(d.id, bg);
  const int grey = static_cast<int>(std::lround(0.4 * 10 + 0.4 * 178 + 0.2 * 200));
  CHECK(std::abs(px(p, 5, 5, 0) - grey) <= 1);
  CHECK_EQ(px(p, 5, 5, 0), px(p, 5, 5, 2));
  // Photo Filter at 100 % red without Preserve Luminosity multiplies by the filter.
  REQUIRE(d.commit({fill(bg, 200, 100, 50, 0, 0, kW, kH)}).ok());
  REQUIRE(adjust({{"kind", "photo_filter"},
                  {"filter_r", 255},
                  {"filter_g", 0},
                  {"filter_b", 0},
                  {"density", 100},
                  {"preserve", 0}})
              .ok());
  p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 5, 5, 0), 200);
  CHECK_EQ(px(p, 5, 5, 1), 0);
  CHECK_EQ(px(p, 5, 5, 2), 0);
  // With Preserve Luminosity a grey keeps its lightness and takes the filter's hue.
  REQUIRE(d.commit({fill(bg, 128, 128, 128, 0, 0, kW, kH)}).ok());
  REQUIRE(adjust({{"kind", "photo_filter"}, {"density", 50}}).ok());
  p = env.read_layer(d.id, bg);
  const int mx = std::max({px(p, 5, 5, 0), px(p, 5, 5, 1), px(p, 5, 5, 2)});
  const int mn = std::min({px(p, 5, 5, 0), px(p, 5, 5, 1), px(p, 5, 5, 2)});
  CHECK(std::abs((mx + mn) / 2 - 128) <= 1);
  CHECK(px(p, 5, 5, 0) > px(p, 5, 5, 2)); // warming
  CHECK_EQ(adjust({{"kind", "channel_mixer"}, {"red_r", 300}}).code(), std::string("INVALID_ARGUMENT"));
}

// History Brush: paint the layer as it was at a History step (protocol §5).
TEST(history_brush_paints_an_earlier_state) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 255, 0, 0, 0, 0, kW, kH)}).ok()); // step 1
  REQUIRE(d.commit({fill(bg, 0, 0, 255, 0, 0, kW, kH)}).ok()); // step 2
  auto brush = [&](int step, double x) {
    return d.commit(
        {op("stroke.apply", bg,
            {{"tool", "history"}, {"source_step", step}, {"size", 10}, {"hardness", 1.0}, {"dabs", {x, 20}}})});
  };
  REQUIRE(brush(1, 20).ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 20, 20, 0), 255);
  CHECK_EQ(px(p, 20, 20, 2), 0);
  CHECK_EQ(px(p, 40, 20, 2), 255); // outside the brush
  REQUIRE(brush(0, 60).ok());      // the snapshot: the white background
  p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 60, 20, 0), 255);
  CHECK_EQ(px(p, 60, 20, 1), 255);
  // layer.read at a step gives that state's pixels.
  Call c = env.call(
      "layer.read",
      {{"document_id", d.id}, {"layer_id", bg}, {"step", 1}, {"rect", {{"x", 0}, {"y", 0}, {"w", kW}, {"h", kH}}}});
  REQUIRE(c.ok());
  CHECK_EQ(c.binary.bytes()[(20 * kW + 40) * 4], 255);
  CHECK_EQ(c.binary.bytes()[(20 * kW + 40) * 4 + 2], 0);
  // A step past the current one, or a layer that did not exist then, is refused.
  CHECK_EQ(brush(9, 20).code(), std::string("INVALID_ARGUMENT"));
  REQUIRE(d.commit({op("layer.create", "", {{"name", "Late"}})}).ok());
  std::string top = env.snapshot(d.id)["nodes"][1]["id"];
  CHECK_EQ(
      d.commit({op("stroke.apply", top, {{"tool", "history"}, {"source_step", 1}, {"size", 10}, {"dabs", {20, 20}}})})
          .code(),
      std::string("INVALID_ARGUMENT"));
}

// Image > Auto Tone / Auto Contrast / Auto Color, Adjustments > Equalize.
TEST(auto_tone_contrast_color_equalize) {
  // Tables straight from histograms.
  std::array<std::array<std::uint64_t, 256>, 3> h{};
  for (int v = 50; v <= 150; ++v) {
    h[0][static_cast<std::size_t>(v)] = 10;      // red 50..150
    h[1][static_cast<std::size_t>(v + 50)] = 10; // green 100..200
    h[2][static_cast<std::size_t>(v)] = 10;
  }
  auto tone = auto_tables(AutoMode::Tone, h);
  CHECK_EQ(tone[0][50], 0);
  CHECK_EQ(tone[0][150], 255);
  CHECK_EQ(tone[1][100], 0);
  CHECK_EQ(tone[1][200], 255);
  auto contrast = auto_tables(AutoMode::Contrast, h);
  CHECK_EQ(contrast[0][50], 0); // one range 50..200 for all channels
  CHECK_EQ(contrast[0][200], 255);
  CHECK(contrast[0][150] < 255);
  CHECK(contrast[0][100] == contrast[1][100]);
  auto eq = auto_tables(AutoMode::Equalize, h);
  CHECK_EQ(eq[0][200], 255);
  CHECK(eq[0][100] > 60 && eq[0][100] < 120);
  // Through the op: a dull layer gets its full range; the selection limits it.
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 80, 100, 120, 0, 0, kW, kH), fill(bg, 160, 140, 130, 0, 0, 50, kH)}).ok());
  REQUIRE(d.commit({op("adjust.auto", bg, {{"mode", "tone"}})}).ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 10, 10, 0), 255);
  CHECK_EQ(px(p, 80, 10, 0), 0);
  CHECK_EQ(px(p, 80, 10, 2), 0);
  CHECK_EQ(px(p, 10, 10, 2), 255);
  REQUIRE(d.commit({fill(bg, 80, 100, 120, 0, 0, kW, kH), fill(bg, 160, 140, 130, 0, 0, 50, kH)}).ok());
  REQUIRE(d.commit({op("adjust.auto", bg, {{"mode", "contrast"}})}).ok());
  p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 80, 10, 0), 0);   // 80 is the darkest value of all channels
  CHECK_EQ(px(p, 10, 10, 0), 255); // 160 the lightest
  CHECK(px(p, 80, 10, 2) > 100);   // blue 120 keeps its place in between
  CHECK_EQ(d.commit({op("adjust.auto", bg, {{"mode", "levels"}})}).code(), std::string("INVALID_ARGUMENT"));
}

// Magic Eraser: the flood region erased (alpha only), soft-edged with anti-alias.
TEST(magic_eraser_erases_the_flood_region) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  REQUIRE(d.commit({op("layer.create", "", {{"name", "Art"}})}).ok());
  std::string top = env.snapshot(d.id)["nodes"][1]["id"];
  REQUIRE(d.commit({fill(top, 250, 250, 250, 0, 0, kW, kH), fill(top, 30, 60, 200, 30, 20, 30, 30),
                    fill(top, 245, 245, 245, 80, 10, 10, 10)})
              .ok());
  auto erase = [&](Json extra) {
    Json args{{"x", 5}, {"y", 5}, {"tolerance", 32}, {"antialias", false}};
    for (auto it = extra.begin(); it != extra.end(); ++it) {
      args[it.key()] = it.value();
    }
    return d.commit({op("pixels.magic_erase", top, args)});
  };
  REQUIRE(erase(Json::object()).ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, top);
  CHECK_EQ(px(p, 5, 5, 3), 0);
  CHECK_EQ(px(p, 85, 15, 3), 0);   // 245 is within the tolerance and connected
  CHECK_EQ(px(p, 40, 30, 3), 255); // the blue square stays
  CHECK_EQ(px(p, 40, 30, 2), 200);
  // The blue square at half opacity with anti-alias: the coverage is a 3x3 mean.
  REQUIRE(d.commit({fill(top, 250, 250, 250, 0, 0, kW, kH), fill(top, 30, 60, 200, 30, 20, 30, 30)}).ok());
  REQUIRE(erase({{"x", 40}, {"y", 30}, {"opacity", 0.5}, {"antialias", true}}).ok());
  p = env.read_layer(d.id, top);
  CHECK(std::abs(px(p, 40, 30, 3) - 128) <= 1); // k = 0.5
  CHECK(std::abs(px(p, 30, 30, 3) - 170) <= 1); // left column: 6 / 9 of the region
  CHECK(std::abs(px(p, 29, 30, 3) - 213) <= 1); // just outside: 3 / 9
  CHECK_EQ(px(p, 5, 5, 3), 255);
  CHECK_EQ(px(p, 40, 30, 2), 200); // colour kept
  REQUIRE(d.commit({op("layer.locks.set", top, {{"transparent", true}})}).ok());
  CHECK_EQ(erase(Json::object()).code(), std::string("INVALID_ARGUMENT"));
}

// Brush tip Angle / Roundness: an elliptical dab.
TEST(brush_tip_angle_and_roundness) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  auto dab = [&](double angle, double x, double y) {
    return d.commit({op("stroke.apply", bg,
                        {{"tool", "brush"},
                         {"color", {0, 0, 0}},
                         {"size", 40},
                         {"hardness", 1.0},
                         {"roundness", 0.25},
                         {"angle", angle},
                         {"dabs", {x, y}}})});
  };
  REQUIRE(dab(0, 30.5, 30.5).ok()); // long axis horizontal: 20 px, short 5 px
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 45, 30, 0), 0);     // 15 px along
  CHECK_EQ(px(p, 30, 33, 0), 0);     // 3 px across
  CHECK_EQ(px(p, 30, 38, 0), 255);   // 8 px across: outside
  REQUIRE(dab(90, 70.5, 40.5).ok()); // turned upright
  p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 70, 25, 0), 0);
  CHECK_EQ(px(p, 78, 40, 0), 255);
  CHECK_EQ(d.commit({op("stroke.apply", bg,
                        {{"tool", "brush"}, {"color", {0, 0, 0}}, {"size", 4}, {"roundness", 0}, {"dabs", {5, 5}}})})
               .code(),
           std::string("INVALID_ARGUMENT"));
}

// Clipping masks (protocol §6.3): a clipped layer shows only where its base has pixels;
// the base's opacity and mode apply to the whole clipping group.
TEST(clipping_masks_composite) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("layer.create", "", {{"name", "Base"}})}).ok());
  std::string base = env.snapshot(d.id)["nodes"][1]["id"];
  REQUIRE(d.commit({op("layer.create", "", {{"name", "Art"}})}).ok());
  std::string art = env.snapshot(d.id)["nodes"][2]["id"];
  REQUIRE(d.commit({fill(base, 200, 100, 50, 20, 20, 20, 20), fill(art, 0, 0, 255, 0, 0, kW, kH),
                    op("layer.clip.set", art, {{"clipped", true}})})
              .ok());
  CHECK_EQ(env.snapshot(d.id)["nodes"][2]["clipped"].get<bool>(), true);
  auto at = [&](int x, int y, int c) {
    return static_cast<int>(env.read_composite(d.id)[(static_cast<std::size_t>(y) * kW + x) * 4 + c]);
  };
  CHECK_EQ(at(30, 30, 2), 255); // inside the base: the clipped blue
  CHECK_EQ(at(30, 30, 0), 0);
  CHECK_EQ(at(5, 5, 0), 255); // outside: the white background, no blue
  CHECK_EQ(at(5, 5, 2), 255);
  CHECK_EQ(at(5, 5, 1), 255);
  // The base's opacity fades the whole group.
  REQUIRE(d.commit({op("layer.opacity.set", base, {{"opacity", 0.5}})}).ok());
  CHECK(std::abs(at(30, 30, 0) - 128) <= 1);
  CHECK_EQ(at(30, 30, 2), 255);
  // Multiply inside the group works on the base's colours.
  REQUIRE(d.commit({op("layer.opacity.set", base, {{"opacity", 1.0}}), fill(art, 128, 128, 128, 0, 0, kW, kH),
                    op("layer.blend.set", art, {{"mode", "multiply"}})})
              .ok());
  CHECK(std::abs(at(30, 30, 0) - 100) <= 1);
  CHECK(std::abs(at(30, 30, 1) - 50) <= 1);
  CHECK_EQ(at(5, 5, 0), 255);
  // A hidden base hides its clipped layers; releasing the clip shows the layer everywhere.
  REQUIRE(d.commit({op("layer.visibility.set", base, {{"visible", false}})}).ok());
  CHECK_EQ(at(30, 30, 0), 255);
  REQUIRE(
      d.commit({op("layer.visibility.set", base, {{"visible", true}}), op("layer.clip.set", art, {{"clipped", false}})})
          .ok());
  CHECK(std::abs(at(5, 5, 0) - 128) <= 1);
  // Merge Down of a clipped layer applies the clip: the result is the base's shape.
  REQUIRE(d.commit({op("layer.clip.set", art, {{"clipped", true}})}).ok());
  std::vector<std::uint8_t> shown = env.read_composite(d.id);
  REQUIRE(d.commit({op("layer.merge_down", art, Json::object())}).ok());
  CHECK(env.read_composite(d.id) == shown);
  std::vector<std::uint8_t> merged = env.read_layer(d.id, base);
  CHECK_EQ(px(merged, 5, 5, 3), 0);
  CHECK(std::abs(px(merged, 30, 30, 0) - 100) <= 1);
  REQUIRE(d.commit({op("layer.create", "", {{"name", "Art 2"}})}).ok());
  art = env.snapshot(d.id)["nodes"][2]["id"];
  REQUIRE(d.commit({op("layer.group", art, Json::object())}).ok());
  std::string group = env.snapshot(d.id)["nodes"].back()["id"];
  CHECK_EQ(d.commit({op("layer.clip.set", group, {{"clipped", true}})}).code(), std::string("UNSUPPORTED"));
}

// Select > Grow (adjacent pixels within tolerance) and Similar (anywhere).
TEST(selection_grow_and_similar) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 200, 0, 0, 0, 0, 50, kH), fill(bg, 0, 0, 200, 50, 0, kW - 50, kH),
                    fill(bg, 210, 10, 5, 80, 60, 10, 10)})
              .ok());
  auto selected = [&](int x, int y) {
    Call c = env.call("selection.read", {{"document_id", d.id}, {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    return c.binary.size ? static_cast<int>(c.binary.bytes()[0]) : -1;
  };
  REQUIRE(d.commit({select(5, 5, 10, 10), op("selection.grow", bg, {{"tolerance", 32}})}).ok());
  CHECK_EQ(selected(40, 70), 255); // the whole connected red half
  CHECK_EQ(selected(55, 10), 0);   // blue
  CHECK_EQ(selected(85, 65), 0);   // red, but not connected
  REQUIRE(d.commit({select(5, 5, 10, 10), op("selection.grow", bg, {{"tolerance", 32}, {"similar", true}})}).ok());
  CHECK_EQ(selected(40, 70), 255);
  CHECK_EQ(selected(85, 65), 255); // similar colours anywhere
  CHECK_EQ(selected(55, 10), 0);
  REQUIRE(d.commit({select(5, 5, 10, 10), op("selection.grow", bg, {{"tolerance", 5}, {"similar", true}})}).ok());
  CHECK_EQ(selected(85, 65), 0); // 210 / 10 / 5 is farther than 5 from 200 / 0 / 0
  REQUIRE(d.commit({op("selection.clear", "", Json::object())}).ok());
  CHECK_EQ(d.commit({op("selection.grow", bg, Json::object())}).code(), std::string("INVALID_ARGUMENT"));
}

// Edit > Fade: a History step's result faded back toward the state before it.
TEST(fade_last_step) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 200, 100, 0, 0, 0, kW, kH)}).ok());                     // step 1
  REQUIRE(d.commit({op("adjust.apply", bg, {{"kind", "invert"}})}).ok());            // step 2: 55 155 255
  REQUIRE(d.commit({op("history.fade", bg, {{"step", 2}, {"opacity", 0.5}})}).ok()); // halfway
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 5, 5, 0) - 128) <= 1);
  CHECK(std::abs(px(p, 5, 5, 1) - 128) <= 1);
  CHECK(std::abs(px(p, 5, 5, 2) - 128) <= 1);
  // Previewing again (amend) starts from the same pair, not from the faded pixels.
  Call amended = env.commit(d.id, d.rev, Json::array({op("history.fade", bg, {{"step", 2}, {"opacity", 0.25}})}),
                            Json{{"amend", true}});
  REQUIRE(amended.ok());
  d.rev = amended.result()["revision"];
  p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 5, 5, 0) - 164) <= 1); // 200 + (55 - 200) / 4
  // Multiply: the inverted colours multiplied over the original.
  REQUIRE(d.commit({op("history.fade", bg, {{"step", 2}, {"opacity", 1.0}, {"mode", "multiply"}})}).ok());
  p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 5, 5, 0) - 43) <= 1); // 200 * 55 / 255
  CHECK_EQ(d.commit({op("history.fade", bg, {{"step", 0}, {"opacity", 0.5}})}).code(), std::string("INVALID_ARGUMENT"));
}

// Dialog previews: a preview commit parks the redo tail, dropping it restores the tail, keeping it (any later
// commit) discards the tail like a normal edit. Amend names the transaction it merges into.
TEST(preview_drop_restores_redo) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 200, 100, 0, 0, 0, kW, kH)}).ok());
  REQUIRE(d.commit({fill(bg, 10, 20, 30, 0, 0, kW, kH)}).ok());
  auto step = [&](const char *method) {
    Call c = env.call(method, {{"document_id", d.id}, {"expected_revision", d.rev}});
    if (c.ok()) {
      d.rev = c.result()["revision"];
    }
    return c;
  };
  auto history = [&]() { return env.call("history.list", {{"document_id", d.id}}).result(); };
  REQUIRE(step("edit.undo").ok());
  CHECK_EQ(history()["entries"].size(), 2u);
  CHECK_EQ(history()["cursor"].get<int>(), 1);
  auto preview = [&](const Json &extra) {
    Json all = extra;
    all["preview"] = true;
    all["label"] = "Invert";
    Call c = env.commit(d.id, d.rev, Json::array({fill(bg, 55, 155, 255, 0, 0, kW, kH)}), all);
    if (c.ok()) {
      d.rev = c.result()["revision"];
    }
    return c;
  };
  Call p1 = preview(Json::object());
  REQUIRE(p1.ok());
  Json during = history();
  CHECK_EQ(during["entries"].size(), 2u);
  CHECK_EQ(during["preview"]["transaction_id"], p1.result()["transaction_id"]);
  CHECK_EQ(during["preview"]["parked"].size(), 1u);
  CHECK_EQ(px(env.read_layer(d.id, bg), 5, 5, 0), 55);
  Call p2 = preview({{"amend", p1.result()["transaction_id"]}});
  REQUIRE(p2.ok());
  CHECK(p2.result()["amended"].get<bool>());
  CHECK_EQ(px(env.read_layer(d.id, bg), 5, 5, 0), 55);
  CHECK_EQ(env.call("edit.preview.drop", {{"document_id", d.id}, {"expected_revision", d.rev}, {"transaction_id", "nope"}})
               .code(),
           std::string("INVALID_ARGUMENT"));
  Call dropped = env.call("edit.preview.drop", {{"document_id", d.id},
                                                {"expected_revision", d.rev},
                                                {"transaction_id", p2.result()["transaction_id"]}});
  REQUIRE(dropped.ok());
  d.rev = dropped.result()["revision"];
  CHECK_EQ(px(env.read_layer(d.id, bg), 5, 5, 0), 200);
  Json h = history();
  CHECK_EQ(h["entries"].size(), 2u);
  CHECK_EQ(h["cursor"].get<int>(), 1);
  REQUIRE(step("edit.redo").ok());
  CHECK_EQ(px(env.read_layer(d.id, bg), 5, 5, 0), 10);
  REQUIRE(step("edit.undo").ok());
  Call kept = preview(Json::object());
  REQUIRE(kept.ok());
  CHECK(!env.call("edit.preview.keep", {{"document_id", d.id}, {"transaction_id", "nope"}}).result()["kept"].get<bool>());
  CHECK(history().contains("preview"));
  CHECK(env.call("edit.preview.keep", {{"document_id", d.id}, {"transaction_id", kept.result()["transaction_id"]}})
            .result()["kept"]
            .get<bool>());
  h = history();
  CHECK(!h.contains("preview"));
  CHECK_EQ(h["entries"].size(), 2u);
  CHECK_EQ(h["cursor"].get<int>(), 2);
  REQUIRE(d.commit({fill(bg, 1, 2, 3, 0, 0, 4, 4)}).ok());
  h = history();
  CHECK_EQ(h["entries"].size(), 3u);
  CHECK(!h.contains("preview"));
  CHECK_EQ(h["entries"][1]["label"].get<std::string>(), std::string("Invert"));
  CHECK_EQ(env.call("edit.preview.drop", {{"document_id", d.id},
                                          {"expected_revision", d.rev},
                                          {"transaction_id", kept.result()["transaction_id"]}})
               .code(),
           std::string("INVALID_ARGUMENT"));
  Call stale = env.commit(d.id, d.rev, Json::array({fill(bg, 9, 9, 9, 0, 0, 4, 4)}), {{"amend", "tx-unknown"}});
  REQUIRE(stale.ok());
  CHECK(!stale.result()["amended"].get<bool>());
}

// Edit > Fill with a pattern: the tile repeats from the canvas origin.
TEST(fill_pattern_tiles_from_the_origin) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  // A 2x2 checker: red, blue / blue, red.
  const std::vector<std::uint8_t> tile = {255, 0, 0, 255, 0, 0, 255, 255, 0, 0, 255, 255, 255, 0, 0, 255};
  auto fill_pattern = [&](double opacity) {
    Call c = env.commit(
        d.id, d.rev,
        Json::array({op("fill.pattern", bg, {{"w", 2}, {"h", 2}, {"opacity", opacity}, {"binary_index", 0}})}),
        Json::object(), tile);
    if (c.ok()) {
      d.rev = c.result()["revision"];
    }
    return c;
  };
  REQUIRE(fill_pattern(1.0).ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 0, 0, 0), 255);
  CHECK_EQ(px(p, 1, 0, 2), 255);
  CHECK_EQ(px(p, 51, 0, 2), 255);
  CHECK_EQ(px(p, 51, 1, 0), 255);
  // Through a selection at half opacity over white.
  REQUIRE(d.commit({fill(bg, 255, 255, 255, 0, 0, kW, kH), select(10, 10, 10, 10)}).ok());
  REQUIRE(fill_pattern(0.5).ok());
  p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 10, 10, 1) - 128) <= 1); // red at 50 % over white
  CHECK_EQ(px(p, 10, 10, 0), 255);
  CHECK_EQ(px(p, 5, 5, 1), 255); // outside the selection
  CHECK_EQ(env.commit(d.id, d.rev, Json::array({op("fill.pattern", bg, {{"w", 3}, {"h", 2}, {"binary_index", 0}})}),
                      Json::object(), tile)
               .code(),
           std::string("INVALID_ARGUMENT"));
}

// Quick Selection: grows from the brushed pixels to the region's edges.
TEST(quick_selection_grows_to_edges) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 200, 30, 30, 0, 0, 50, kH), fill(bg, 30, 30, 200, 50, 0, kW - 50, kH)}).ok());
  auto selected = [&](int x, int y) {
    Call c = env.call("selection.read", {{"document_id", d.id}, {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    return c.binary.size ? static_cast<int>(c.binary.bytes()[0]) : -1;
  };
  REQUIRE(d.commit({op("selection.quick", bg, {{"size", 10}, {"dabs", {20, 40, 25, 42}}, {"mode", "add"}})}).ok());
  CHECK_EQ(selected(45, 10), 255); // the whole red side
  CHECK_EQ(selected(2, 78), 255);
  CHECK_EQ(selected(55, 10), 0); // stops at the blue
  // Brushing the blue adds it; Option (subtract) takes a brushed area back out.
  REQUIRE(d.commit({op("selection.quick", bg, {{"size", 10}, {"dabs", {70, 40}}, {"mode", "add"}})}).ok());
  CHECK_EQ(selected(95, 75), 255);
  REQUIRE(d.commit({op("selection.quick", bg, {{"size", 10}, {"dabs", {70, 40}}, {"mode", "subtract"}})}).ok());
  CHECK_EQ(selected(95, 75), 0);
  CHECK_EQ(selected(45, 10), 255);
  // An even area is taken whole, however far it reaches.
  REQUIRE(d.commit({op("selection.clear", "", Json::object()), fill(bg, 128, 128, 128, 0, 0, kW, kH)}).ok());
  REQUIRE(d.commit({op("selection.quick", bg, {{"size", 4}, {"dabs", {5, 5}}, {"mode", "add"}})}).ok());
  CHECK_EQ(selected(15, 15), 255);
  CHECK_EQ(selected(90, 70), 255);
}

// Background Eraser: erases what matches the sampled colour, keeps the rest.
TEST(background_eraser_keeps_other_colours) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  REQUIRE(d.commit({op("layer.create", "", {{"name", "Art"}})}).ok());
  std::string top = env.snapshot(d.id)["nodes"][1]["id"];
  auto paint = [&]() {
    return d.commit({fill(top, 250, 250, 250, 0, 0, kW, kH), fill(top, 200, 20, 20, 40, 20, 20, 20)});
  };
  auto erase = [&](Json extra) {
    Json args{{"size", 24}, {"hardness", 1.0}, {"tolerance", 50}, {"dabs", {30, 30, 40, 30, 50, 30, 60, 30, 70, 30}}};
    for (auto it = extra.begin(); it != extra.end(); ++it) {
      args[it.key()] = it.value();
    }
    return d.commit({op("pixels.background_erase", top, args)});
  };
  // Sampling once (on the white): the white goes, the red square stays.
  REQUIRE(paint().ok());
  REQUIRE(erase({{"sampling", "once"}, {"limits", "discontiguous"}}).ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, top);
  CHECK_EQ(px(p, 33, 30, 3), 0);
  CHECK_EQ(px(p, 50, 30, 3), 255);
  CHECK_EQ(px(p, 30, 60, 3), 255); // outside the brush
  // Sampling continuously: the dabs on the square sample red and erase it too.
  REQUIRE(paint().ok());
  REQUIRE(erase({{"sampling", "continuous"}, {"limits", "discontiguous"}}).ok());
  p = env.read_layer(d.id, top);
  CHECK_EQ(px(p, 50, 30, 3), 0);
  // Protect the foreground colour (the red): kept even when sampled.
  REQUIRE(paint().ok());
  REQUIRE(erase({{"sampling", "continuous"}, {"protect", {200, 20, 20}}}).ok());
  p = env.read_layer(d.id, top);
  CHECK_EQ(px(p, 50, 30, 3), 255);
  CHECK_EQ(px(p, 33, 30, 3), 0);
}

// Image > Duplicate: a new document with the same layers and pixels, its own history.
TEST(duplicate_document) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 10, 20, 30, 0, 0, kW, kH), op("layer.create", "", {{"name", "Top"}})}).ok());
  Call dup = env.call("document.duplicate", {{"document_id", d.id}, {"name", "Copy"}});
  REQUIRE(dup.ok());
  const std::string id2 = dup.result()["document_id"];
  CHECK(id2 != d.id);
  CHECK_EQ(dup.result()["name"].get<std::string>(), std::string("Copy"));
  CHECK_EQ(dup.result()["nodes"].size(), static_cast<std::size_t>(2));
  CHECK(env.read_composite(id2) == env.read_composite(d.id));
  // Independent: editing the copy leaves the source alone, and the copy has no undo.
  Doc d2{env, id2, dup.result()["revision"].get<std::uint64_t>()};
  REQUIRE(d2.commit({fill(bg, 200, 0, 0, 0, 0, kW, kH)}).ok());
  CHECK_EQ(env.read_layer(d.id, bg)[0], 10);
  CHECK_EQ(env.read_layer(id2, bg)[0], 200);
  Call h = env.call("history.list", {{"document_id", id2}});
  CHECK_EQ(h.result()["entries"].size(), static_cast<std::size_t>(1));
}

// Filter > Distort: inverse maps over the selection's bounds (or the canvas).
TEST(distort_filters) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  Json stripes = Json::array();
  for (int x = 0; x < kW; x += 10) {
    stripes.push_back(fill(bg, (x / 10) % 2 ? 255 : 0, 0, 0, x, 0, 10, kH));
  }
  REQUIRE(d.commit(stripes).ok());
  const std::vector<std::uint8_t> base = env.read_layer(d.id, bg);
  auto filter = [&](Json args) { return d.commit({op("filter.apply", bg, args)}); };
  // Zero settings change nothing.
  REQUIRE(filter({{"kind", "twirl"}, {"angle", 0}}).ok());
  CHECK(env.read_layer(d.id, bg) == base);
  REQUIRE(filter({{"kind", "pinch"}, {"amount", 0}}).ok());
  CHECK(env.read_layer(d.id, bg) == base);
  REQUIRE(filter({{"kind", "ripple"}, {"amount", 0}, {"wavelength", 16}}).ok());
  CHECK(env.read_layer(d.id, bg) == base);
  // Twirl: the centre and the box's edge stay, the middle turns.
  REQUIRE(filter({{"kind", "twirl"}, {"angle", 90}}).ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 55, 40, 0), px(base, 55, 40, 0)); // near the centre: turned within its stripe
  CHECK_EQ(px(p, 2, 40, 0), px(base, 2, 40, 0));
  int changed = 0;
  for (int x = 20; x < 80; ++x) {
    changed += px(p, x, 25, 0) != px(base, x, 25, 0) ? 1 : 0;
  }
  CHECK(changed > 10);
  d.undo();
  // Spherize and Ripple move pixels; Polar's two directions differ.
  REQUIRE(filter({{"kind", "spherize"}, {"amount", 0.8}}).ok());
  CHECK(env.read_layer(d.id, bg) != base);
  d.undo();
  REQUIRE(filter({{"kind", "polar"}, {"mode", "rect_to_polar"}}).ok());
  const std::vector<std::uint8_t> polar = env.read_layer(d.id, bg);
  d.undo();
  REQUIRE(filter({{"kind", "polar"}, {"mode", "polar_to_rect"}}).ok());
  CHECK(env.read_layer(d.id, bg) != polar);
  d.undo();
  // A selection is the box: outside it nothing moves.
  REQUIRE(d.commit({select(10, 10, 40, 40),
                    op("filter.apply", bg, {{"kind", "ripple"}, {"amount", 1.0}, {"wavelength", 8}})})
              .ok());
  p = env.read_layer(d.id, bg);
  CHECK_EQ(px(p, 70, 60, 0), px(base, 70, 60, 0));
  CHECK_EQ(filter({{"kind", "pinch"}, {"amount", 2}}).code(), std::string("INVALID_ARGUMENT"));
}

TEST(add_noise_is_deterministic_and_bounded) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 128, 128, 128, 0, 0, kW, kH)}).ok());
  auto noise = [&](double amount, const char *dist, bool mono, int seed) {
    return d.commit({op(
        "filter.apply", bg,
        {{"kind", "add_noise"}, {"amount", amount}, {"distribution", dist}, {"monochromatic", mono}, {"seed", seed}})});
  };
  REQUIRE(noise(0.25, "uniform", false, 7).ok());
  std::vector<std::uint8_t> a = env.read_layer(d.id, bg);
  int lo = 255, hi = 0;
  double sum = 0;
  bool grey = true;
  for (std::size_t i = 0; i < a.size(); i += 4) {
    lo = std::min<int>(lo, a[i]);
    hi = std::max<int>(hi, a[i]);
    sum += a[i];
    grey = grey && a[i] == a[i + 1];
    CHECK_EQ(static_cast<int>(a[i + 3]), 255);
  }
  CHECK(lo >= 128 - 32 && hi <= 128 + 32); // 25 % uniform: +-32 levels
  CHECK(lo < 110 && hi > 146);
  CHECK(std::fabs(sum / (kW * kH) - 128.0) < 1.5);
  CHECK(!grey); // colour noise differs per channel
  d.undo();
  // Same seed, same noise; another seed, other noise; monochromatic stays grey.
  REQUIRE(noise(0.25, "uniform", false, 7).ok());
  CHECK(env.read_layer(d.id, bg) == a);
  d.undo();
  REQUIRE(noise(0.25, "uniform", false, 8).ok());
  CHECK(env.read_layer(d.id, bg) != a);
  d.undo();
  REQUIRE(noise(0.5, "gaussian", true, 3).ok());
  std::vector<std::uint8_t> g = env.read_layer(d.id, bg);
  bool mono = true;
  for (std::size_t i = 0; i < g.size(); i += 4) {
    mono = mono && g[i] == g[i + 1] && g[i] == g[i + 2];
  }
  CHECK(mono);
  CHECK_EQ(noise(5.0, "uniform", false, 1).code(), std::string("INVALID_ARGUMENT"));
}

TEST(box_and_motion_blur_spread_a_dot) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 128, 128, 128, 0, 0, kW, kH), fill(bg, 255, 255, 255, 50, 40, 1, 1)}).ok());
  // Box Blur radius 2: a 5 x 5 square at 128 + 127 / 25.
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "box_blur"}, {"radius", 2}})}).ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 50, 40, 0) - 133) <= 1);
  CHECK(std::abs(px(p, 52, 42, 0) - 133) <= 1);
  CHECK_EQ(px(p, 53, 40, 0), 128);
  CHECK_EQ(px(p, 50, 43, 0), 128);
  d.undo();
  // Motion Blur 0 degrees, distance 10: an 11 px horizontal streak at 128 + 127 / 11.
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "motion_blur"}, {"angle", 0}, {"distance", 10}})}).ok());
  p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 50, 40, 0) - 140) <= 1);
  CHECK(std::abs(px(p, 45, 40, 0) - 140) <= 1);
  CHECK(std::abs(px(p, 55, 40, 0) - 140) <= 1);
  CHECK_EQ(px(p, 56, 40, 0), 128);
  CHECK_EQ(px(p, 50, 41, 0), 128);
  d.undo();
  // 90 degrees: vertical.
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "motion_blur"}, {"angle", 90}, {"distance", 10}})}).ok());
  p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 50, 45, 0) - 140) <= 1);
  CHECK_EQ(px(p, 51, 40, 0), 128);
  CHECK_EQ(d.commit({op("filter.apply", bg, {{"kind", "motion_blur"}, {"angle", 0}, {"distance", 0}})}).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(healing_brush_takes_the_target_colour_and_the_source_texture) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  // Left half white with one dark dot (the source); right half grey 100 (the target).
  REQUIRE(d.commit({fill(bg, 255, 255, 255, 0, 0, 50, kH), fill(bg, 100, 100, 100, 50, 0, 50, kH),
                    fill(bg, 155, 155, 155, 20, 40, 1, 1)})
              .ok());
  // Heal at (70, 40) from 50 px to the left: the flat white heals to grey 100, and the
  // dot (100 levels darker than its surroundings) comes over as 100 - 100.
  REQUIRE(d.commit({op("stroke.apply", bg,
                       {{"tool", "heal"},
                        {"source", {{"dx", 50}, {"dy", 0}}},
                        {"size", 16},
                        {"hardness", 1.0},
                        {"dabs", {70, 40}}})})
              .ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 66, 40, 0) - 100) <= 2);
  CHECK(std::abs(px(p, 74, 44, 1) - 100) <= 2);
  CHECK(px(p, 70, 40, 0) < 20);    // the dot, now dark against grey
  CHECK_EQ(px(p, 80, 40, 0), 100); // outside the brush
  CHECK_EQ(px(p, 20, 40, 0), 155); // the source is untouched
}

TEST(spot_healing_removes_a_blemish) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  // Grey 120 with a dark 4 x 4 blemish at (48, 38).
  REQUIRE(d.commit({fill(bg, 120, 120, 120, 0, 0, kW, kH), fill(bg, 10, 10, 10, 48, 38, 4, 4)}).ok());
  REQUIRE(
      d.commit({op("stroke.apply", bg, {{"tool", "spot_heal"}, {"size", 12}, {"hardness", 1.0}, {"dabs", {50, 40}}})})
          .ok());
  std::vector<std::uint8_t> p = env.read_layer(d.id, bg);
  CHECK(std::abs(px(p, 49, 39, 0) - 120) <= 2);
  CHECK(std::abs(px(p, 50, 40, 0) - 120) <= 2);
  CHECK_EQ(px(p, 70, 40, 0), 120);
}

TEST(psd_keeps_alpha_channels_and_paths) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(
      d.commit(
           {fill(bg, 255, 0, 0, 10, 10, 20, 20),
            op("selection.set", "",
               {{"mode", "replace"},
                {"shape", {{"kind", "ellipse"}, {"x", 20}, {"y", 15}, {"w", 50}, {"h", 40}}},
                {"antialias", true},
                {"feather", 0}}),
            op("channel.save", "", {{"name", "Mask é"}}), op("selection.clear", "", Json::object()),
            op("path.set", "",
               {{"name", "Outline"},
                {"subpaths",
                 Json::array({Json{{"closed", true},
                                   {"anchors",
                                    {Json::array({10, 10, 10, 10, 10, 10}), Json::array({60, 12, 50, 8, 70, 16}),
                                     Json::array({30, 50, 30, 50, 30, 50})}}},
                              Json{{"closed", false},
                                   {"anchors",
                                    {Json::array({5, 70, 5, 70, 5, 70}), Json::array({90, 75, 90, 75, 90, 75})}}}})}})})
          .ok());
  const Json snap0 = env.snapshot(d.id);
  Call before = env.call("channel.read", {{"document_id", d.id}, {"channel_id", snap0["channels"][0]["id"]}});
  REQUIRE(before.ok());
  Call exported = env.call("document.export", {{"document_id", d.id}, {"format", "psd"}});
  REQUIRE(exported.ok());
  const std::string report = exported.result()["export_report"].dump();
  CHECK(report.find("1 alpha channels") != std::string::npos);
  CHECK(report.find("1 paths") != std::string::npos);
  std::vector<std::uint8_t> file;
  const std::size_t size = exported.result()["size"];
  for (std::size_t at = 0; at < size; at += 300000) {
    Call r = env.call("asset.read", {{"asset_id", exported.result()["asset_id"]}, {"offset", at}, {"length", 300000}});
    file.insert(file.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
  }
  Call begun = env.call("asset.begin", {{"name", "c.psd"}, {"size", file.size()}});
  std::string asset = begun.result()["asset_id"];
  env.call("asset.chunk", {{"asset_id", asset}, {"offset", 0}}, file);
  env.call("asset.commit", {{"asset_id", asset}});
  Call opened = env.call("document.open", {{"asset_id", asset}});
  REQUIRE(opened.ok());
  const std::string doc2 = opened.result()["document_id"];
  const Json snap1 = env.snapshot(doc2);
  REQUIRE(snap1["channels"].size() == 1);
  CHECK_EQ(snap1["channels"][0]["name"].get<std::string>(), std::string("Mask é"));
  Call after = env.call("channel.read", {{"document_id", doc2}, {"channel_id", snap1["channels"][0]["id"]}});
  REQUIRE(after.binary.size == before.binary.size);
  CHECK(std::equal(before.binary.bytes(), before.binary.bytes() + before.binary.size, after.binary.bytes()));
  REQUIRE(snap1["paths"].size() == 1);
  CHECK_EQ(snap1["paths"][0]["name"].get<std::string>(), std::string("Outline"));
  const Json &a = snap0["paths"][0]["subpaths"];
  const Json &b = snap1["paths"][0]["subpaths"];
  REQUIRE(a.size() == b.size());
  for (std::size_t s = 0; s < a.size(); ++s) {
    CHECK(a[s]["closed"] == b[s]["closed"]);
    REQUIRE(a[s]["anchors"].size() == b[s]["anchors"].size());
    for (std::size_t i = 0; i < a[s]["anchors"].size(); ++i) {
      for (std::size_t k = 0; k < 6; ++k) {
        CHECK(std::fabs(a[s]["anchors"][i][k].get<double>() - b[s]["anchors"][i][k].get<double>()) < 0.02);
      }
    }
  }
}

TEST(clouds_and_difference_clouds) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("pixels.clear", bg, Json::object())}).ok());
  const Json black = Json::array({0, 0, 0});
  const Json white = Json::array({255, 255, 255});
  REQUIRE(d.commit({op("filter.apply", bg,
                       {{"kind", "clouds"}, {"seed", 7}, {"foreground", black}, {"background", white}})})
              .ok());
  const std::vector<std::uint8_t> px = env.read_layer(d.id, bg);
  int lo = 255;
  int hi = 0;
  bool exact = true;
  bool opaque = true;
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      const std::size_t i = (static_cast<std::size_t>(y) * kW + x) * 4;
      const int want = static_cast<int>(std::floor(255.0f - 255.0f * clouds_value(7, x, y) + 0.5f));
      exact = exact && px[i] == want && px[i + 1] == want && px[i + 2] == want;
      opaque = opaque && px[i + 3] == 255;
      lo = std::min(lo, int(px[i]));
      hi = std::max(hi, int(px[i]));
    }
  }
  CHECK(exact);
  CHECK(opaque);
  CHECK(hi - lo > 100); // a real cloud pattern, not a flat fill
  // A different seed gives different clouds.
  CHECK(clouds_value(7, 30, 20) != clouds_value(8, 30, 20) || clouds_value(7, 70, 50) != clouds_value(8, 70, 50));
  // Difference Clouds with the same seed and colours cancels them: black everywhere.
  REQUIRE(d.commit({op("filter.apply", bg,
                       {{"kind", "difference_clouds"}, {"seed", 7}, {"foreground", black}, {"background", white}})})
              .ok());
  const std::vector<std::uint8_t> diff = env.read_layer(d.id, bg);
  bool zero = true;
  for (std::size_t i = 0; i < diff.size(); i += 4) {
    zero = zero && diff[i] == 0 && diff[i + 1] == 0 && diff[i + 2] == 0 && diff[i + 3] == 255;
  }
  CHECK(zero);
  // Inside a selection only.
  Json sel{{"op", "selection.set"},
           {"target_id", ""},
           {"args", {{"mode", "replace"}, {"shape", {{"kind", "rect"}, {"x", 10}, {"y", 10}, {"w", 20}, {"h", 20}}}}}};
  REQUIRE(d.commit({sel, op("filter.apply", bg,
                            {{"kind", "clouds"}, {"seed", 3}, {"foreground", black}, {"background", white}})})
              .ok());
  const std::vector<std::uint8_t> part = env.read_layer(d.id, bg);
  CHECK_EQ(int(part[(5 * kW + 5) * 4]), 0);
  CHECK(part[(20 * kW + 20) * 4] != 0 || part[(15 * kW + 25) * 4] != 0);
  CHECK_EQ(d.commit({op("filter.apply", bg, {{"kind", "clouds"}, {"seed", 3}})}).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(mosaic_and_solarize) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  Json stripes = Json::array();
  for (int x = 0; x < kW; x += 5) {
    stripes.push_back(fill(bg, (x / 5) % 2 ? 0 : 255, 0, 0, x, 0, 5, kH));
  }
  REQUIRE(d.commit(stripes).ok());
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "mosaic"}, {"cell", 10}})}).ok());
  std::vector<std::uint8_t> px = env.read_layer(d.id, bg);
  bool uniform = true;
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      const std::uint8_t *p = &px[(static_cast<std::size_t>(y) * kW + x) * 4];
      uniform = uniform && std::abs(int(p[0]) - 128) <= 1 && p[1] == 0 && p[2] == 0 && p[3] == 255;
    }
  }
  CHECK(uniform); // every 10 px cell is half red, half black
  // A cell that is half transparent: the colour stays, alpha halves.
  REQUIRE(d.commit({op("pixels.clear", bg, Json::object()), fill(bg, 0, 0, 255, 0, 0, 5, 10)}).ok());
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "mosaic"}, {"cell", 10}})}).ok());
  px = env.read_layer(d.id, bg);
  CHECK_EQ(int(px[(3 * kW + 7) * 4 + 2]), 255);
  CHECK(std::abs(int(px[(3 * kW + 7) * 4 + 3]) - 128) <= 1);
  CHECK_EQ(int(px[(3 * kW + 15) * 4 + 3]), 0); // the next cell stays empty
  // Solarize: channels above 127 invert.
  REQUIRE(d.commit({fill(bg, 200, 100, 128, 0, 0, kW, kH)}).ok());
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "solarize"}})}).ok());
  px = env.read_layer(d.id, bg);
  CHECK_EQ(int(px[0]), 55);
  CHECK_EQ(int(px[1]), 100);
  CHECK_EQ(int(px[2]), 127);
  CHECK_EQ(d.commit({op("filter.apply", bg, {{"kind", "mosaic"}, {"cell", 1}})}).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(wave_and_zigzag) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  Json stripes = Json::array();
  for (int x = 0; x < kW; x += 10) {
    stripes.push_back(fill(bg, (x / 10) % 2 ? 255 : 0, 0, 0, x, 0, 10, kH));
  }
  REQUIRE(d.commit(stripes).ok());
  const std::vector<std::uint8_t> base = env.read_layer(d.id, bg);
  auto run = [&](Json args) -> std::vector<std::uint8_t> {
    CHECK(d.commit({op("filter.apply", bg, args)}).ok());
    std::vector<std::uint8_t> out = env.read_layer(d.id, bg);
    d.undo();
    return out;
  };
  // Amplitude 0 / amount 0 change nothing.
  CHECK(run({{"kind", "wave"}, {"wavelength", 20}, {"amplitude", 0}}) == base);
  CHECK(run({{"kind", "zigzag"}, {"amount", 0}, {"ridges", 5}}) == base);
  // A wave bends the vertical stripes; each type differs.
  const auto sine = run({{"kind", "wave"}, {"wavelength", 24}, {"amplitude", 4}, {"type", "sine"}});
  const auto tri = run({{"kind", "wave"}, {"wavelength", 24}, {"amplitude", 4}, {"type", "triangle"}});
  const auto sq = run({{"kind", "wave"}, {"wavelength", 24}, {"amplitude", 4}, {"type", "square"}});
  CHECK(sine != base);
  CHECK(sine != tri);
  CHECK(tri != sq);
  // ZigZag: the three styles differ and leave the corners alone.
  const auto around = run({{"kind", "zigzag"}, {"amount", 0.6}, {"ridges", 5}, {"style", "around_center"}});
  const auto out = run({{"kind", "zigzag"}, {"amount", 0.6}, {"ridges", 5}, {"style", "out_from_center"}});
  const auto pond = run({{"kind", "zigzag"}, {"amount", 0.6}, {"ridges", 5}, {"style", "pond_ripples"}});
  CHECK(around != base);
  CHECK(around != out);
  CHECK(out != pond);
  CHECK(std::equal(around.begin(), around.begin() + 4, base.begin()));
  CHECK_EQ(d.commit({op("filter.apply", bg, {{"kind", "wave"}, {"wavelength", 24}, {"amplitude", 4}, {"type", "saw"}})})
               .code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(crystallize_and_pointillize) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  Json stripes = Json::array();
  for (int x = 0; x < kW; x += 7) {
    stripes.push_back(fill(bg, (x * 37) % 256, (x * 11) % 256, 200, x, 0, 7, kH));
  }
  REQUIRE(d.commit(stripes).ok());
  const std::vector<std::uint8_t> base = env.read_layer(d.id, bg);
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "crystallize"}, {"cell", 12}})}).ok());
  std::vector<std::uint8_t> px = env.read_layer(d.id, bg);
  bool seeded = true;
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      float sx = 0, sy = 0, d2 = 0;
      crystal_seed(12, x, y, sx, sy, d2);
      const int qx = std::clamp(static_cast<int>(std::floor(sx)), 0, kW - 1);
      const int qy = std::clamp(static_cast<int>(std::floor(sy)), 0, kH - 1);
      const std::size_t i = (static_cast<std::size_t>(y) * kW + x) * 4;
      const std::size_t s = (static_cast<std::size_t>(qy) * kW + qx) * 4;
      seeded = seeded && px[i] == base[s] && px[i + 1] == base[s + 1] && px[i + 2] == base[s + 2];
    }
  }
  CHECK(seeded);
  CHECK(px != base);
  d.undo();
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "pointillize"}, {"cell", 12}, {"background", {255, 255, 255}}})})
              .ok());
  px = env.read_layer(d.id, bg);
  int gaps = 0;
  int dots = 0;
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      float sx = 0, sy = 0, d2 = 0;
      crystal_seed(12, x, y, sx, sy, d2);
      const std::size_t i = (static_cast<std::size_t>(y) * kW + x) * 4;
      if (d2 > 5.4f * 5.4f) {
        gaps += px[i] == 255 && px[i + 1] == 255 && px[i + 2] == 255;
      } else {
        dots += px[i + 2] == 200;
      }
    }
  }
  CHECK(gaps > kW * kH / 10);
  CHECK(dots > kW * kH / 10);
  CHECK_EQ(d.commit({op("filter.apply", bg, {{"kind", "pointillize"}, {"cell", 12}})}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({op("filter.apply", bg, {{"kind", "crystallize"}, {"cell", 2}})}).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(blur_sharpen_and_average_commands) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 0, 0, 0, 0, 0, kW, kH), fill(bg, 200, 200, 200, 50, 0, 50, kH)}).ok());
  auto at = [&](const std::vector<std::uint8_t> &px, int x) {
    return int(px[(static_cast<std::size_t>(20) * kW + x) * 4]);
  };
  auto run = [&](const char *kind) -> std::vector<std::uint8_t> {
    CHECK(d.commit({op("filter.apply", bg, {{"kind", kind}})}).ok());
    std::vector<std::uint8_t> px = env.read_layer(d.id, bg);
    d.undo();
    return px;
  };
  // Blur: the edge at x = 50 spreads over one pixel each side (1:2:1).
  const auto blur = run("blur");
  CHECK_EQ(at(blur, 48), 0);
  CHECK_EQ(at(blur, 49), 50); // 200 / 4
  CHECK_EQ(at(blur, 50), 150);
  CHECK_EQ(at(blur, 51), 200);
  // Blur More reaches two pixels (1:4:6:4:1).
  const auto more = run("blur_more");
  CHECK_EQ(at(more, 48), 13); // 200 / 16
  CHECK_EQ(at(more, 51), 188);
  // Sharpen overshoots the edge; Sharpen More more so, clamped.
  const auto sharp = run("sharpen");
  CHECK_EQ(at(sharp, 49), 0);
  CHECK_EQ(at(sharp, 50), 250); // 200 + (200 - 150)
  CHECK_EQ(at(run("sharpen_more"), 50), 255);
  // Average: half black, half 200 grey -> 100 everywhere.
  const auto avg = run("average");
  CHECK_EQ(at(avg, 3), 100);
  CHECK_EQ(at(avg, 97), 100);
}

TEST(median_removes_specks_and_matches_a_sort) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  Json ops = Json::array({fill(bg, 100, 150, 200, 0, 0, kW, kH)});
  // Single-pixel specks and a ramp.
  for (int i = 0; i < 30; ++i) {
    ops.push_back(fill(bg, 255, 0, 0, (i * 37) % kW, (i * 23) % kH, 1, 1));
  }
  for (int x = 0; x < 20; ++x) {
    ops.push_back(fill(bg, x * 12, 50, 50, 70 + x % 30, 60, 1, 10));
  }
  REQUIRE(d.commit(ops).ok());
  const std::vector<std::uint8_t> base = env.read_layer(d.id, bg);
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "median"}, {"radius", 2}})}).ok());
  const std::vector<std::uint8_t> px = env.read_layer(d.id, bg);
  bool same = true;
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      for (int c = 0; c < 4; ++c) {
        std::vector<int> v;
        for (int j = -2; j <= 2; ++j) {
          for (int i = -2; i <= 2; ++i) {
            const int sx = std::clamp(x + i, 0, kW - 1);
            const int sy = std::clamp(y + j, 0, kH - 1);
            v.push_back(base[(static_cast<std::size_t>(sy) * kW + sx) * 4 + c]);
          }
        }
        std::sort(v.begin(), v.end());
        same = same && px[(static_cast<std::size_t>(y) * kW + x) * 4 + c] == v[12];
      }
    }
  }
  CHECK(same);
  CHECK_EQ(int(px[((23 % kH) * kW + 37 % kW) * 4]), 100); // a speck is gone
  CHECK_EQ(d.commit({op("filter.apply", bg, {{"kind", "median"}, {"radius", 0}})}).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(diffuse_and_wind) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 0, 0, 0, 0, 0, kW, kH), fill(bg, 255, 255, 255, 40, 0, 4, kH)}).ok());
  const std::vector<std::uint8_t> base = env.read_layer(d.id, bg);
  auto px = [](const std::vector<std::uint8_t> &v, int x, int y) {
    return int(v[(static_cast<std::size_t>(y) * kW + x) * 4]);
  };
  // Wind from the left: the white bar streaks to the right only, fading.
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "wind"}, {"method", "wind"}, {"direction", "left"}})}).ok());
  std::vector<std::uint8_t> w = env.read_layer(d.id, bg);
  CHECK_EQ(px(w, 38, 10), 0);
  CHECK(px(w, 44, 10) > 100);
  CHECK(px(w, 44, 10) > px(w, 46, 10));
  CHECK_EQ(px(w, 60, 10), 0);
  d.undo();
  // Blast from the right: longer streaks to the left.
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "wind"}, {"method", "blast"}, {"direction", "right"}})}).ok());
  w = env.read_layer(d.id, bg);
  CHECK(px(w, 34, 10) > 0 || px(w, 34, 11) > 0);
  CHECK_EQ(px(w, 45, 10), 0);
  d.undo();
  // Diffuse: every pixel is one of its 3x3 neighbours; the bar's edges become ragged.
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "diffuse"}})}).ok());
  w = env.read_layer(d.id, bg);
  bool neighbour = true;
  int changed = 0;
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      bool found = false;
      for (int j = -1; j <= 1 && !found; ++j) {
        for (int i = -1; i <= 1 && !found; ++i) {
          found = px(w, x, y) == px(base, std::clamp(x + i, 0, kW - 1), std::clamp(y + j, 0, kH - 1));
        }
      }
      neighbour = neighbour && found;
      changed += px(w, x, y) != px(base, x, y);
    }
  }
  CHECK(neighbour);
  CHECK(changed > kH); // both edges of the bar move in places
}

TEST(offset_wraps_repeats_or_clears) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 0, 0, 0, 0, 0, kW, kH), fill(bg, 255, 0, 0, kW - 10, 0, 10, kH),
                    fill(bg, 0, 255, 0, 0, 0, 10, kH)})
              .ok());
  auto px = [&](const std::vector<std::uint8_t> &v, int x, int y, int c) {
    return int(v[(static_cast<std::size_t>(y) * kW + x) * 4 + c]);
  };
  auto run = [&](const char *undefined) -> std::vector<std::uint8_t> {
    CHECK(d.commit({op("filter.apply", bg,
                       {{"kind", "offset"}, {"horizontal", 20}, {"vertical", 0}, {"undefined", undefined}})})
              .ok());
    std::vector<std::uint8_t> v = env.read_layer(d.id, bg);
    d.undo();
    return v;
  };
  // Wrap: the red right edge comes round to x 10..19, green moves to 20..29.
  auto w = run("wrap");
  CHECK_EQ(px(w, 15, 5, 0), 255);
  CHECK_EQ(px(w, 25, 5, 1), 255);
  // Repeat: the left 20 columns repeat the green edge.
  auto r = run("repeat");
  CHECK_EQ(px(r, 5, 5, 1), 255);
  CHECK_EQ(px(r, 15, 5, 1), 255);
  // Transparent: the uncovered columns are empty.
  auto t = run("transparent");
  CHECK_EQ(px(t, 5, 5, 3), 0);
  CHECK_EQ(px(t, 25, 5, 1), 255);
  CHECK_EQ(
      d.commit({op("filter.apply", bg, {{"kind", "offset"}, {"horizontal", 1}, {"vertical", 0}, {"undefined", "x"}})})
          .code(),
      std::string("INVALID_ARGUMENT"));
}

TEST(dust_and_scratches_keeps_detail_under_the_threshold) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  // Grey 100 with a speck of 255 and a faint dot of 110.
  REQUIRE(d.commit({fill(bg, 100, 100, 100, 0, 0, kW, kH), fill(bg, 255, 255, 255, 30, 30, 1, 1),
                    fill(bg, 110, 110, 110, 60, 60, 1, 1)})
              .ok());
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "dust_scratches"}, {"radius", 1}, {"threshold", 20}})}).ok());
  const std::vector<std::uint8_t> px = env.read_layer(d.id, bg);
  CHECK_EQ(int(px[(30 * kW + 30) * 4]), 100); // the speck differs by 155: replaced
  CHECK_EQ(int(px[(60 * kW + 60) * 4]), 110); // the faint dot differs by 10: kept
  d.undo();
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "dust_scratches"}, {"radius", 1}, {"threshold", 0}})}).ok());
  CHECK_EQ(int(env.read_layer(d.id, bg)[(60 * kW + 60) * 4]), 100); // threshold 0: a plain median
}

TEST(trace_contour_outlines_a_level) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 50, 50, 50, 0, 0, kW, kH), fill(bg, 200, 200, 200, 40, 0, 20, kH)}).ok());
  auto px = [&](const std::vector<std::uint8_t> &v, int x) {
    return int(v[(static_cast<std::size_t>(30) * kW + x) * 4]);
  };
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "trace_contour"}, {"level", 128}, {"edge", "lower"}})}).ok());
  std::vector<std::uint8_t> v = env.read_layer(d.id, bg);
  CHECK_EQ(px(v, 39), 0);   // dark pixel just left of the bright bar
  CHECK_EQ(px(v, 59), 255); // bright pixel at the bar's right edge: Lower marks the dark side only
  CHECK_EQ(px(v, 20), 255);
  d.undo();
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "trace_contour"}, {"level", 128}, {"edge", "upper"}})}).ok());
  v = env.read_layer(d.id, bg);
  CHECK_EQ(px(v, 59), 0); // the bright side of the right edge
  CHECK_EQ(px(v, 39), 255);
  CHECK_EQ(d.commit({op("filter.apply", bg, {{"kind", "trace_contour"}, {"level", 300}})}).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(tiles_shift_tiles_over_the_background) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 10, 20, 30, 0, 0, kW, kH)}).ok());
  REQUIRE(d.commit({op("filter.apply", bg,
                       {{"kind", "tiles"}, {"count", 8}, {"max_offset", 20}, {"background", {255, 255, 255}}})})
              .ok());
  const std::vector<std::uint8_t> px = env.read_layer(d.id, bg);
  int gaps = 0;
  int image = 0;
  bool only = true;
  for (std::size_t i = 0; i < px.size(); i += 4) {
    if (px[i] == 255 && px[i + 1] == 255 && px[i + 2] == 255) {
      ++gaps;
    } else if (px[i] == 10 && px[i + 1] == 20 && px[i + 2] == 30) {
      ++image;
    } else {
      only = false;
    }
  }
  CHECK(only); // every pixel is either the image or the background colour
  CHECK(gaps > 0);
  CHECK(image > static_cast<int>(px.size() / 4) / 2);
  CHECK_EQ(d.commit({op("filter.apply", bg, {{"kind", "tiles"}, {"count", 8}, {"max_offset", 20}})}).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(custom_kernel_filter) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 100, 100, 100, 0, 0, kW, kH), fill(bg, 200, 200, 200, 50, 0, 50, kH)}).ok());
  const std::vector<std::uint8_t> base = env.read_layer(d.id, bg);
  auto px = [&](const std::vector<std::uint8_t> &v, int x) {
    return int(v[(static_cast<std::size_t>(20) * kW + x) * 4]);
  };
  Json identity = Json::array();
  for (int i = 0; i < 25; ++i) {
    identity.push_back(i == 12 ? 1 : 0);
  }
  auto run = [&](Json kernel, int scale, int offset) -> std::vector<std::uint8_t> {
    CHECK(d.commit(
               {op("filter.apply", bg, {{"kind", "custom"}, {"kernel", kernel}, {"scale", scale}, {"offset", offset}})})
              .ok());
    std::vector<std::uint8_t> v = env.read_layer(d.id, bg);
    d.undo();
    return v;
  };
  CHECK(run(identity, 1, 0) == base);
  CHECK_EQ(px(run(identity, 1, 30), 10), 130); // offset
  CHECK_EQ(px(run(identity, 2, 0), 10), 50);   // scale
  // A 3x3 box mean (9 ones, scale 9): the edge at x = 50 becomes 133 / 167.
  Json box = Json::array();
  for (int j = 0; j < 5; ++j) {
    for (int i = 0; i < 5; ++i) {
      box.push_back(i >= 1 && i <= 3 && j >= 1 && j <= 3 ? 1 : 0);
    }
  }
  const auto mean = run(box, 9, 0);
  CHECK_EQ(px(mean, 49), 133);
  CHECK_EQ(px(mean, 50), 167);
  CHECK_EQ(d.commit({op("filter.apply", bg, {{"kind", "custom"}, {"kernel", {1, 2, 3}}, {"scale", 1}, {"offset", 0}})})
               .code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(fibers_are_vertical_streaks) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("filter.apply", bg,
                       {{"kind", "fibers"},
                        {"variance", 16},
                        {"strength", 8},
                        {"seed", 5},
                        {"foreground", {0, 0, 0}},
                        {"background", {255, 255, 255}}})})
              .ok());
  const std::vector<std::uint8_t> px = env.read_layer(d.id, bg);
  bool exact = true;
  double dx = 0.0;
  double dy = 0.0;
  for (int y = 0; y + 1 < kH; ++y) {
    for (int x = 0; x + 1 < kW; ++x) {
      const std::size_t i = (static_cast<std::size_t>(y) * kW + x) * 4;
      const int want = static_cast<int>(std::floor(255.0f - 255.0f * fibers_value(5, 16, 8, x, y) + 0.5f));
      exact = exact && px[i] == want;
      dx += std::abs(int(px[i]) - int(px[i + 4]));
      dy += std::abs(int(px[i]) - int(px[i + static_cast<std::size_t>(kW) * 4]));
    }
  }
  CHECK(exact);
  CHECK(dx > 2.0 * dy); // much more change across than along the fibres
  CHECK_EQ(d.commit({op("filter.apply", bg,
                        {{"kind", "fibers"},
                         {"variance", 0},
                         {"strength", 4},
                         {"seed", 1},
                         {"foreground", {0, 0, 0}},
                         {"background", {255, 255, 255}}})})
               .code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(despeckle_blurs_flat_areas_and_keeps_edges) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  // A faint speck (110 on 100) and a hard edge (100 | 220).
  REQUIRE(d.commit({fill(bg, 100, 100, 100, 0, 0, kW, kH), fill(bg, 110, 110, 110, 20, 20, 1, 1),
                    fill(bg, 220, 220, 220, 60, 0, 40, kH)})
              .ok());
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "despeckle"}})}).ok());
  const std::vector<std::uint8_t> px = env.read_layer(d.id, bg);
  auto at = [&](int x, int y) { return int(px[(static_cast<std::size_t>(y) * kW + x) * 4]); };
  CHECK_EQ(at(20, 20), 103); // the speck is blurred: (4 * 110 + 12 * 100) / 16 = 102.5
  CHECK_EQ(at(59, 30), 100); // the edge stays hard
  CHECK_EQ(at(60, 30), 220);
}

TEST(hsb_hsl_writes_hue_saturation_brightness) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({fill(bg, 0, 255, 0, 0, 0, kW, kH), fill(bg, 128, 128, 128, 50, 0, 50, kH)}).ok());
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "hsb_hsl"}, {"mode", "hsb"}})}).ok());
  std::vector<std::uint8_t> px = env.read_layer(d.id, bg);
  // Pure green: hue 120 deg -> 85, saturation 255, brightness 255; grey: 0, 0, 128.
  CHECK_EQ(int(px[0]), 85);
  CHECK_EQ(int(px[1]), 255);
  CHECK_EQ(int(px[2]), 255);
  const std::size_t g = static_cast<std::size_t>(60) * 4;
  CHECK_EQ(int(px[g]), 0);
  CHECK_EQ(int(px[g + 1]), 0);
  CHECK_EQ(int(px[g + 2]), 128);
  d.undo();
  REQUIRE(d.commit({op("filter.apply", bg, {{"kind", "hsb_hsl"}, {"mode", "hsl"}})}).ok());
  px = env.read_layer(d.id, bg);
  CHECK_EQ(int(px[2]), 128); // HSL lightness of pure green: (255 + 0) / 2
  CHECK_EQ(int(px[1]), 255);
}

TEST(clone_stamp_samples_through_a_source_transform) {
  auto run = [](const Json &source, std::vector<std::uint8_t> &out) {
    Env env;
    Json snap = env.create(kW, kH);
    Doc d{env, snap["document_id"]};
    std::string bg = snap["nodes"][0]["id"];
    REQUIRE(d.commit({fill(bg, 255, 0, 0, 10, 10, 20, 20)}).ok());
    REQUIRE(d.commit({op("stroke.apply", bg,
                         {{"tool", "clone"}, {"source", source}, {"size", 40}, {"hardness", 1.0}, {"dabs", {60, 20}}})})
                .ok());
    out = env.read_layer(d.id, bg);
  };
  std::vector<std::uint8_t> plain;
  std::vector<std::uint8_t> shifted;
  run({{"dx", 40}, {"dy", 0}}, plain);
  run({{"dx", 40}, {"dy", 0}, {"transform", {1, 0, 0, 1, -40, 0}}}, shifted);
  CHECK(plain == shifted);
  std::vector<std::uint8_t> scaled;
  run({{"dx", 40}, {"dy", 0}, {"transform", {0.5, 0, 0, 0.5, -10, 10}}}, scaled);
  CHECK_EQ(px(plain, 76, 20, 1), 255);
  CHECK_EQ(px(scaled, 76, 20, 0), 255);
  CHECK_EQ(px(scaled, 76, 20, 1), 0);
  CHECK_EQ(px(scaled, 45, 20, 1), 0);
  std::vector<std::uint8_t> turned;
  run({{"dx", 40}, {"dy", 0}, {"transform", {-1, 0, 0, -1, 80, 40}}}, turned);
  CHECK_EQ(px(turned, 76, 20, 1), 255);
  CHECK_EQ(px(turned, 52, 20, 1), 0);
  CHECK_EQ(px(turned, 52, 20, 0), 255);
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  CHECK_EQ(d.commit({op("stroke.apply", snap["nodes"][0]["id"],
                        {{"tool", "clone"}, {"source", {{"dx", 1}, {"dy", 0}, {"transform", {1, 2, 2, 4, 0, 0}}}}, {"size", 9}, {"dabs", {9, 9}}})})
               .code(),
           std::string("INVALID_ARGUMENT"));
}
