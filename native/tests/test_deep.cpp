#include "harness.hpp"
#include "service_env.hpp"

#include <cstdint>
#include <set>
#include <string>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

Json op(const char *name, const std::string &target, Json args) {
  return {{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

struct Deep {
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
  Call step(const char *method) {
    Call c = env.call(method, {{"document_id", id}, {"expected_revision", rev}});
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  }
  Layer &layer(std::size_t i) { return const_cast<Document *>(env.kernel.document(id))->state.layers[i]; }
  static int at(const Raster &r, int x, int y, int ch) {
    const std::uint8_t *p = r.width() > 0 ? r.pixel(x, y) : nullptr;
    return p ? p[ch] : -1;
  }
  int hi(std::size_t i, int x, int y, int ch) { return at(layer(i).raster, x, y, ch); }
  int lo(std::size_t i, int x, int y, int ch) { return at(layer(i).low, x, y, ch); }
  void set_lo(std::size_t i, int x, int y, int ch, std::uint8_t v) {
    Layer &l = layer(i);
    Tile &t = l.low.writable(x / kTileSize, y / kTileSize);
    t.px[(static_cast<std::size_t>(y % kTileSize) * kTileSize + static_cast<std::size_t>(x % kTileSize)) * 4 +
         static_cast<std::size_t>(ch)] = v;
  }
};

}

// A 16-bit document keeps a low-byte plane next to each layer's 8-bit raster (value = hi * 256 + lo). Geometry that
// only moves pixels runs on both planes, an 8-bit-only op re-derives the low bytes of the tiles it touched
// (lo = hi, i.e. hi * 257), undo restores both, and converting back to 8 bits rounds instead of truncating.
TEST(deep_document_keeps_low_bytes) {
  Env env;
  Json snap = env.create(300, 40);
  Deep d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("fill.apply", bg, {{"color", {100, 100, 100, 255}}})}).ok());
  CHECK_EQ(env.call("document.snapshot", {{"document_id", d.id}}).result()["color"]["pixel_format"],
           std::string("rgba8"));
  CHECK_EQ(d.layer(0).low.width(), 0);
  REQUIRE(d.commit({op("image.mode", "", {{"depth", 16}})}).ok());
  Json s16 = env.call("document.snapshot", {{"document_id", d.id}}).result();
  CHECK_EQ(s16["color"]["pixel_format"], std::string("rgba16"));
  CHECK_EQ(s16["bit_depth"].get<int>(), 16);
  CHECK(d.layer(0).low.shares_tile(d.layer(0).raster, 0, 0));
  CHECK_EQ(d.commit({op("image.mode", "", {{"depth", 32}})}).code(), std::string("UNSUPPORTED"));

  REQUIRE(d.commit({op("layer.create", "", {{"name", "Top"}})}).ok());
  const std::string top = env.call("document.snapshot", {{"document_id", d.id}}).result()["nodes"][1]["id"];
  REQUIRE(d.commit({op("fill.apply", top, {{"color", {50, 60, 70, 255}}, {"rect", {{"x", 10}, {"y", 5}, {"w", 8}, {"h", 8}}}})})
              .ok());
  CHECK_EQ(d.lo(1, 12, 6, 0), 50);
  d.set_lo(1, 12, 6, 0, 200);
  REQUIRE(d.commit({op("layer.translate", top, {{"dx", 260}, {"dy", 3}})}).ok());
  CHECK_EQ(d.hi(1, 272, 9, 0), 50);
  CHECK_EQ(d.lo(1, 272, 9, 0), 200);
  CHECK_EQ(d.lo(1, 273, 9, 0), 50);
  REQUIRE(d.commit({op("canvas.resize", "", {{"width", 320}, {"height", 40}, {"anchor", {1, 0.5}}})}).ok());
  CHECK_EQ(d.hi(1, 292, 9, 0), 50);
  CHECK_EQ(d.lo(1, 292, 9, 0), 200);

  d.set_lo(0, 20, 20, 1, 7);
  d.set_lo(0, 300, 20, 1, 9);
  REQUIRE(d.commit({op("fill.apply", bg, {{"color", {10, 20, 30, 255}}, {"rect", {{"x", 290}, {"y", 0}, {"w", 30}, {"h", 40}}}})})
              .ok());
  CHECK_EQ(d.lo(0, 20, 20, 1), 7);
  CHECK_EQ(d.hi(0, 300, 20, 1), 20);
  CHECK_EQ(d.lo(0, 300, 20, 1), 20);
  REQUIRE(d.step("edit.undo").ok());
  CHECK_EQ(d.hi(0, 300, 20, 1), 100);
  CHECK_EQ(d.lo(0, 300, 20, 1), 9);

  REQUIRE(d.commit({op("image.mode", "", {{"depth", 8}})}).ok());
  CHECK_EQ(d.layer(1).low.width(), 0);
  CHECK_EQ(d.hi(1, 292, 9, 0), 51);
  CHECK_EQ(d.hi(1, 293, 9, 0), 50);
  CHECK_EQ(d.hi(0, 20, 20, 1), 100);
  CHECK_EQ(env.call("document.snapshot", {{"document_id", d.id}}).result()["bit_depth"].get<int>(), 8);
}

// The point of 16 bits: darken with Levels (output white 32) and brighten back (input white 32). In 8 bits the ramp
// collapses to 33 levels; in 16 bits the low bytes keep the detail and nearly every level comes back.
TEST(deep_levels_round_trip_keeps_the_ramp) {
  auto levels_after = [](int depth) -> std::pair<std::size_t, int> {
    Env env;
    Json snap = env.create(256, 4);
    Deep d{env, snap["document_id"]};
    const std::string bg = snap["nodes"][0]["id"];
    Json ramp = Json::array();
    for (int x = 0; x < 256; ++x) {
      ramp.push_back(op("fill.apply", bg, {{"color", {x, x, x, 255}}, {"rect", {{"x", x}, {"y", 0}, {"w", 1}, {"h", 4}}}}));
    }
    CHECK(d.commit(ramp).ok());
    if (depth == 16) {
      CHECK(d.commit({op("image.mode", "", {{"depth", 16}})}).ok());
    }
    CHECK(d.commit({op("adjust.apply", bg, {{"kind", "levels"}, {"out_white", 32}})}).ok());
    CHECK(d.commit({op("adjust.apply", bg, {{"kind", "levels"}, {"in_white", 32}})}).ok());
    std::set<int> seen;
    for (int x = 0; x < 256; ++x) {
      seen.insert(d.hi(0, x, 1, 0));
    }
    const int last = d.hi(0, 255, 1, 0);
    return std::make_pair(seen.size(), last);
  };
  const auto eight = levels_after(8);
  const auto sixteen = levels_after(16);
  CHECK(eight.first <= 40u);
  CHECK(sixteen.first >= 250u);
  CHECK_EQ(eight.second, 255);
  CHECK_EQ(sixteen.second, 255);
}

// Gradients render into both bytes in a 16-bit document: a dark 0..16 ramp stretched by Levels (input white 16) keeps
// nearly every level instead of the 17 an 8-bit gradient can hold.
TEST(deep_gradient_renders_low_bytes) {
  auto levels_after = [](int depth) -> std::size_t {
    Env env;
    Json snap = env.create(256, 4);
    Deep d{env, snap["document_id"]};
    const std::string bg = snap["nodes"][0]["id"];
    if (depth == 16) {
      CHECK(d.commit({op("image.mode", "", {{"depth", 16}})}).ok());
    }
    CHECK(d.commit({op("gradient.apply", bg,
                       {{"kind", "linear"}, {"x0", 0}, {"y0", 0}, {"x1", 256}, {"y1", 0}, {"from", {0, 0, 0, 255}},
                        {"to", {16, 16, 16, 255}}, {"opacity", 1}})})
              .ok());
    CHECK(d.commit({op("adjust.apply", bg, {{"kind", "levels"}, {"in_white", 16}})}).ok());
    std::set<int> seen;
    for (int x = 0; x < 256; ++x) {
      seen.insert(d.hi(0, x, 1, 0));
    }
    return seen.size();
  };
  CHECK(levels_after(8) <= 17u);
  CHECK(levels_after(16) >= 200u);
}

// Merging in a 16-bit document composites at 16 bits: a dark 16-bit gradient under a 50 % grey layer, flattened onto
// white, then stretched with Levels keeps far more than the handful of levels an 8-bit merge would leave.
TEST(deep_merge_keeps_low_bytes) {
  auto levels_after = [](bool deep) -> std::size_t {
    Env env;
    Json snap = env.create(256, 4);
    Deep d{env, snap["document_id"]};
    const std::string bg = snap["nodes"][0]["id"];
    if (deep) {
      CHECK(d.commit({op("image.mode", "", {{"depth", 16}})}).ok());
    }
    CHECK(d.commit({op("gradient.apply", bg,
                       {{"kind", "linear"}, {"x0", 0}, {"y0", 0}, {"x1", 256}, {"y1", 0}, {"from", {0, 0, 0, 255}},
                        {"to", {16, 16, 16, 255}}, {"opacity", 1}})})
              .ok());
    CHECK(d.commit({op("layer.create", "", {{"name", "Veil"}, {"fill", {0, 0, 0, 255}}})}).ok());
    const std::string veil = d.layer(1).id;
    CHECK(d.commit({op("layer.opacity.set", veil, {{"opacity", 0.25}})}).ok());
    CHECK(d.commit({op("layer.merge", veil, {{"with", {bg}}, {"background", {255, 255, 255}}})}).ok());
    CHECK(d.commit({op("adjust.apply", d.layer(0).id, {{"kind", "levels"}, {"in_white", 12}})}).ok());
    std::set<int> seen;
    for (int x = 0; x < 256; ++x) {
      seen.insert(d.hi(0, x, 1, 0));
    }
    return seen.size();
  };
  CHECK(levels_after(false) <= 14u);
  CHECK(levels_after(true) >= 180u);
}

TEST(grayscale_mode_converts_layers_and_keeps_the_composite_gray) {
  Env env;
  Json made = env.create(8, 8);
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  auto fill = [&](std::uint64_t rev, int r, int g, int b) {
    Json op{{"op", "fill.apply"},
            {"target_id", bg},
            {"args", {{"color", {r, g, b, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 8}, {"h", 8}}}}}};
    return env.commit(doc, rev, {op});
  };
  auto near = [](int got, int want) { return got >= want - 1 && got <= want + 1; };
  auto mode = [&](std::uint64_t rev, Json args) {
    return env.commit(doc, rev, {{{"op", "image.mode"}, {"target_id", ""}, {"args", std::move(args)}}});
  };
  REQUIRE(fill(0, 200, 40, 100).ok());
  Call gray = mode(1, {{"color", "gray"}});
  REQUIRE(gray.ok());
  CHECK_EQ(gray.result()["snapshot"]["color_mode"].get<std::string>(), std::string("gray"));
  std::vector<std::uint8_t> px = env.read_layer(doc, bg);
  CHECK(near(px[0], 95) && px[0] == px[1] && px[1] == px[2]);
  REQUIRE(fill(2, 255, 0, 0).ok());
  px = env.read_layer(doc, bg);
  CHECK(near(px[0], 77) && px[0] == px[1] && px[1] == px[2]);
  const std::vector<std::uint8_t> comp = env.read_composite(doc);
  CHECK(near(comp[0], 77) && comp[0] == comp[1] && comp[1] == comp[2]);
  CHECK_EQ(mode(3, {{"color", "cmyk"}}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(mode(3, Json::object()).code(), std::string("INVALID_ARGUMENT"));
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 3}}).ok());
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 4}}).ok());
  CHECK_EQ(env.snapshot(doc)["color_mode"].get<std::string>(), std::string("rgb"));
  px = env.read_layer(doc, bg);
  CHECK_EQ(static_cast<int>(px[0]), 200);
  CHECK_EQ(static_cast<int>(px[1]), 40);
  REQUIRE(env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 5}}).ok());
  Call back = mode(6, {{"color", "rgb"}});
  REQUIRE(back.ok());
  CHECK_EQ(back.result()["snapshot"]["color_mode"].get<std::string>(), std::string("rgb"));
  const std::vector<std::uint8_t> after = env.read_composite(doc);
  CHECK(near(after[0], 95) && after[0] == after[1]);
}
