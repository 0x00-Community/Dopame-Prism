#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/codecs/png_codec.hpp"
#include "editor/document/args/adjust_args.hpp"
#include "editor/operators/adjust/adjust.hpp"
#include "editor/operators/composite/blend.hpp"

#include <array>
#include <cmath>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;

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

  std::string top() { return nodes().back()["id"]; }

  Bytes composite(int level = 0) {
    Call c = env.call("composite.read", {{"document_id", id}, {"level", level}});
    return Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  }
};

void apply_protocol_adjustment_formula(Bytes &px, const AdjustParams &p, BlendMode mode, float opacity, const Bytes *mask) {
  for (std::size_t i = 0; i < px.size() / 4; ++i) {
    std::uint8_t *d = px.data() + i * 4;
    if (d[3] == 0) {
      continue;
    }
    const float k = opacity * (mask ? (*mask)[i] / 255.0f : 1.0f);
    float f[3];
    adjust_target(p, d, f);
    for (int c = 0; c < 3; ++c) {
      const float cb = d[c] / 255.0f;
      const float b = mode == BlendMode::Multiply ? cb * f[c] : f[c];
      d[c] = quantize8(cb + (b - cb) * k);
    }
  }
}

int max_diff(const Bytes &a, const Bytes &b) {
  if (a.size() != b.size()) {
    return 999;
  }
  int worst = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    worst = std::max(worst, std::abs(int(a[i]) - int(b[i])));
  }
  return worst;
}

Bytes png_of(const Bytes &px, int w, int h) {
  ByteBuffer png = encode_png(px.data(), w, h, static_cast<std::size_t>(w) * 4, nullptr);
  return Bytes(png.data(), png.data() + png.size());
}

}

TEST(adjustment_layers_composite_like_the_reference) {
  Env env;
  Json snap = env.create(48, 40);
  Doc d{env, snap["document_id"]};
  const std::string bg = d.nodes()[0]["id"];
  REQUIRE(d.commit({{{"op", "pixels.clear"}, {"target_id", bg}}}).ok());
  Bytes px(48 * 40 * 4);
  for (int y = 0; y < 40; ++y) {
    for (int x = 0; x < 48; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * 48 + x) * 4;
      p[0] = static_cast<std::uint8_t>(x * 255 / 47);
      p[1] = static_cast<std::uint8_t>(y * 255 / 39);
      p[2] = static_cast<std::uint8_t>((x + y) * 255 / 85);
      p[3] = x < 4 ? 0 : (y < 4 ? 128 : 255);
    }
  }
  Call placed = env.commit(
      d.id, d.rev, {{{"op", "image.place"}, {"args", {{"name", "Photo"}, {"x", 0}, {"y", 0}, {"binary_index", 0}}}}},
      Json::object(), png_of(px, 48, 40));
  REQUIRE(placed.ok());
  d.rev = placed.result()["revision"];
  Bytes base = d.composite();
  REQUIRE(base.size() == px.size());

  Json levels{{"kind", "levels"}, {"in_black", 20},  {"in_white", 230},
              {"gamma", 1.6},     {"out_black", 10}, {"out_white", 240}};
  Json args = levels;
  args["name"] = "Levels 1";
  REQUIRE(d.commit({{{"op", "adjustment.create"}, {"args", args}}}).ok());
  const std::string adj = d.top();
  Json n = d.nodes().back();
  CHECK_EQ(n["kind"].get<std::string>(), std::string("adjustment"));
  CHECK_EQ(n["name"].get<std::string>(), std::string("Levels 1"));
  CHECK_EQ(n["mask"]["default"].get<int>(), 255);
  CHECK(parse_adjust(n["adjustment"]).gamma == parse_adjust(levels).gamma);
  Bytes want = base;
  apply_protocol_adjustment_formula(want, parse_adjust(levels), BlendMode::Normal, 1.0f, nullptr);
  CHECK(max_diff(d.composite(), want) <= 1);

  REQUIRE(
      d.commit(
           {{{"op", "fill.apply"},
             {"target_id", adj},
             {"args",
              {{"channel", "mask"}, {"color", {0, 0, 0, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 24}, {"h", 40}}}}}},
            {{"op", "layer.opacity.set"}, {"target_id", adj}, {"args", {{"opacity", 0.6}}}},
            {{"op", "layer.blend.set"}, {"target_id", adj}, {"args", {{"mode", "multiply"}}}}})
          .ok());
  Bytes mask(48 * 40, 255);
  for (int y = 0; y < 40; ++y) {
    for (int x = 0; x < 24; ++x) {
      mask[static_cast<std::size_t>(y) * 48 + x] = 0;
    }
  }
  want = base;
  apply_protocol_adjustment_formula(want, parse_adjust(levels), BlendMode::Multiply, 0.6f, &mask);
  CHECK(max_diff(d.composite(), want) <= 1);

  std::vector<Json> kinds = {
      {{"kind", "invert"}},
      {{"kind", "threshold"}, {"level", 100}},
      {{"kind", "hue_saturation"}, {"hue", 70}, {"saturation", -40}, {"lightness", 20}},
      {{"kind", "brightness_contrast"}, {"brightness", 40}, {"contrast", 30}},
      {{"kind", "posterize"}, {"levels", 4}},
      {{"kind", "photo_filter"}, {"density", 60}, {"filter_r", 0}, {"filter_g", 109}, {"filter_b", 255}},
      {{"kind", "channel_mixer"}, {"red_r", 50}, {"red_g", 50}, {"green_b", -40}, {"blue_c", 30}},
  };
  Json lut = Json::array();
  for (int i = 0; i < 256; ++i) {
    lut.push_back(255 - (i * i) / 255);
  }
  kinds.push_back({{"kind", "curves"}, {"lut", lut}});
  REQUIRE(d.commit({{{"op", "layer.visibility.set"}, {"target_id", adj}, {"args", {{"visible", false}}}}}).ok());
  CHECK(max_diff(d.composite(), base) == 0);
  for (const Json &k : kinds) {
    REQUIRE(d.commit({{{"op", "adjustment.create"}, {"args", k}}}).ok());
    want = base;
    apply_protocol_adjustment_formula(want, parse_adjust(k), BlendMode::Normal, 1.0f, nullptr);
    const int diff = max_diff(d.composite(), want);
    if (diff > 1) {
      std::fprintf(stderr, "%s: max diff %d\n", k["kind"].get<std::string>().c_str(), diff);
    }
    CHECK(diff <= 1);
    REQUIRE(d.commit({{{"op", "layer.delete"}, {"target_id", d.top()}}}).ok());
  }

  REQUIRE(d.commit({{{"op", "layer.visibility.set"}, {"target_id", adj}, {"args", {{"visible", true}}}},
                    {{"op", "layer.blend.set"}, {"target_id", adj}, {"args", {{"mode", "normal"}}}},
                    {{"op", "layer.opacity.set"}, {"target_id", adj}, {"args", {{"opacity", 1.0}}}},
                    {{"op", "layer.group"}, {"target_id", adj}}})
              .ok());
  const std::string group = d.top();
  want = base;
  apply_protocol_adjustment_formula(want, parse_adjust(levels), BlendMode::Normal, 1.0f, &mask);
  CHECK(max_diff(d.composite(), want) <= 1);
  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", group}, {"args", {{"mode", "normal"}}}}}).ok());
  CHECK(max_diff(d.composite(), base) == 0);

  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", group}, {"args", {{"mode", "pass-through"}}}}}).ok());
  Bytes level1 = d.composite(1);
  REQUIRE(level1.size() == std::size_t{24 * 20 * 4});
  CHECK(level1 != Bytes(level1.size(), 0));
}

TEST(adjustment_layer_ops_and_refusals) {
  Env env;
  Json snap = env.create(32, 32);
  Doc d{env, snap["document_id"]};
  const std::string bg = d.nodes()[0]["id"];
  REQUIRE(d.commit({{{"op", "fill.apply"}, {"target_id", bg}, {"args", {{"color", {200, 100, 50, 255}}}}}}).ok());
  REQUIRE(d.commit({{{"op", "adjustment.create"}, {"args", {{"kind", "posterize"}, {"levels", 4}}}}}).ok());
  const std::string adj = d.top();
  CHECK_EQ(d.nodes().back()["name"].get<std::string>(), std::string("posterize"));
  CHECK_EQ(d.nodes().back()["bounds"]["w"].get<int>(), 0);
  Bytes posterized = d.composite();

  Call updated =
      d.commit({{{"op", "adjustment.update"}, {"target_id", adj}, {"args", {{"kind", "posterize"}, {"levels", 2}}}}});
  REQUIRE(updated.ok());
  CHECK(updated.result()["affected"]["structure"].get<bool>());
  CHECK_EQ(d.nodes().back()["adjustment"]["levels"].get<int>(), 2);
  CHECK(d.composite() != posterized);
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  CHECK_EQ(d.nodes().back()["adjustment"]["levels"].get<int>(), 4);
  CHECK(d.composite() == posterized);

  CHECK_EQ(d.commit({{{"op", "adjustment.update"}, {"target_id", adj}, {"args", {{"kind", "invert"}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({{{"op", "adjustment.update"}, {"target_id", bg}, {"args", {{"kind", "invert"}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({{{"op", "adjustment.create"}, {"args", {{"kind", "posterize"}, {"levels", 1}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({{{"op", "fill.apply"}, {"target_id", adj}, {"args", {{"color", {1, 2, 3, 255}}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({{{"op", "mask.apply"}, {"target_id", adj}}}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({{{"op", "layer.merge_down"}, {"target_id", adj}}}).code(), std::string("UNSUPPORTED"));
  CHECK_EQ(d.commit({{{"op", "selection.from_alpha"}, {"target_id", adj}, {"args", {{"mode", "replace"}}}}}).code(),
           std::string("INVALID_ARGUMENT"));

  REQUIRE(d.commit({{{"op", "layer.duplicate"}, {"target_id", adj}}}).ok());
  Json n = d.nodes();
  REQUIRE(n.size() == 3);
  CHECK_EQ(n[2]["kind"].get<std::string>(), std::string("adjustment"));
  CHECK_EQ(n[2]["adjustment"], n[1]["adjustment"]);
  CHECK(n[2].contains("mask"));

  Json lut = Json::array();
  for (int i = 0; i < 256; ++i) {
    lut.push_back(i);
  }
  Json curves{{"kind", "curves"}, {"lut", lut}, {"points", {{0, 0}, {128, 160}, {255, 255}}}};
  REQUIRE(d.commit({{{"op", "adjustment.create"}, {"args", curves}}}).ok());
  CHECK_EQ(d.nodes().back()["adjustment"]["points"], curves["points"]);
  curves["points"] = {{0, 0}};
  CHECK_EQ(d.commit({{{"op", "adjustment.update"}, {"target_id", d.top()}, {"args", curves}}}).code(),
           std::string("INVALID_ARGUMENT"));

  Call exported = env.call("document.export", {{"document_id", d.id}, {"format", "psd"}});
  REQUIRE(exported.ok());
  CHECK(exported.result()["export_report"]["lost"].dump().find("adjustment layer") == std::string::npos);
  CHECK(exported.result()["export_report"]["preserved"].dump().find("adjustment layers") != std::string::npos);
}

TEST(adjustment_layer_as_clipping_base) {
  Env env;
  Json snap = env.create(32, 32);
  Doc d{env, snap["document_id"]};
  const std::string bg = d.nodes()[0]["id"];
  REQUIRE(d.commit({{{"op", "fill.apply"}, {"target_id", bg}, {"args", {{"color", {200, 100, 50, 255}}}}}}).ok());
  REQUIRE(d.commit({{{"op", "adjustment.create"}, {"args", {{"kind", "invert"}}}}}).ok());
  const std::string base = d.top();
  REQUIRE(d.commit({{{"op", "adjustment.create"}, {"args", {{"kind", "posterize"}, {"levels", 2}}}}}).ok());
  const std::string clipped = d.top();
  REQUIRE(d.commit({{{"op", "layer.clip.set"}, {"target_id", clipped}, {"args", {{"clipped", true}}}}}).ok());
  auto near = [&](int x, std::array<int, 3> want) {
    const Bytes px = d.composite();
    const std::uint8_t *p = px.data() + (static_cast<std::size_t>(5) * 32 + static_cast<std::size_t>(x)) * 4;
    return std::abs(p[0] - want[0]) <= 1 && std::abs(p[1] - want[1]) <= 1 && std::abs(p[2] - want[2]) <= 1 && p[3] == 255;
  };
  CHECK(near(4, {0, 255, 255}));
  CHECK(near(24, {0, 255, 255}));
  REQUIRE(d.commit({{{"op", "fill.apply"},
                     {"target_id", base},
                     {"args",
                      {{"channel", "mask"},
                       {"color", {0, 0, 0, 255}},
                       {"rect", {{"x", 0}, {"y", 0}, {"w", 16}, {"h", 32}}}}}}})
              .ok());
  CHECK(near(4, {200, 100, 50}));
  CHECK(near(24, {0, 255, 255}));
  REQUIRE(d.commit({{{"op", "layer.visibility.set"}, {"target_id", clipped}, {"args", {{"visible", false}}}}}).ok());
  CHECK(near(4, {200, 100, 50}));
  CHECK(near(24, {55, 155, 205}));
  REQUIRE(d.commit({{{"op", "layer.visibility.set"}, {"target_id", clipped}, {"args", {{"visible", true}}}},
                    {{"op", "layer.opacity.set"}, {"target_id", base}, {"args", {{"opacity", 0.5}}}}})
              .ok());
  CHECK(near(4, {200, 100, 50}));
  CHECK(near(24, {100, 178, 153}));
  REQUIRE(d.commit({{{"op", "layer.visibility.set"}, {"target_id", base}, {"args", {{"visible", false}}}}}).ok());
  CHECK(near(24, {200, 100, 50}));
}
