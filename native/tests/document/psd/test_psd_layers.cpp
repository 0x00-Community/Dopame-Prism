#include "service_env.hpp"

#include "editor/document/psd/psd_layers.hpp"
#include "editor/operators/adjust/curve.hpp"
#include "../../../src/assets/psd/psd_descriptor_internal.hpp"

#include <algorithm>
#include <cmath>

using namespace service_env;

namespace {

Json lut_of(const std::vector<std::array<int, 2>> &points) {
  const auto lut = curve_lut(points);
  return Json(std::vector<int>(lut.begin(), lut.end()));
}

std::vector<Json> adjustment_cases() {
  Json selective = {{"kind", "selective_color"}, {"relative", 0}};
  const char *ranges[] = {"reds", "yellows", "greens", "cyans", "blues", "magentas", "whites", "neutrals", "blacks"};
  const char *inks[] = {"c", "m", "y", "k"};
  int v = -40;
  for (const char *r : ranges) {
    for (const char *k : inks) {
      selective[std::string(r) + "_" + k] = v;
      v = v >= 40 ? -40 : v + 3;
    }
  }
  const std::vector<std::array<int, 2>> points = {{0, 10}, {64, 40}, {128, 160}, {200, 230}, {255, 250}};
  return {
      {{"kind", "levels"}, {"in_black", 12}, {"in_white", 230}, {"gamma", 1.35}, {"out_black", 5}, {"out_white", 250}},
      {{"kind", "curves"},
       {"lut", lut_of(points)},
       {"points", {{0, 10}, {64, 40}, {128, 160}, {200, 230}, {255, 250}}}},
      {{"kind", "levels"},
       {"gamma", 0.9},
       {"red_in_black", 20},
       {"red_in_white", 240},
       {"red_gamma", 1.5},
       {"red_out_black", 0},
       {"red_out_white", 255},
       {"blue_in_black", 0},
       {"blue_in_white", 255},
       {"blue_gamma", 1.0},
       {"blue_out_black", 30},
       {"blue_out_white", 200}},
      {{"kind", "curves"},
       {"lut", lut_of({{0, 0}, {255, 255}})},
       {"points", {{0, 0}, {255, 255}}},
       {"lut_red", lut_of({{0, 20}, {128, 150}, {255, 255}})},
       {"points_red", {{0, 20}, {128, 150}, {255, 255}}},
       {"lut_blue", lut_of({{30, 0}, {255, 230}})},
       {"points_blue", {{30, 0}, {255, 230}}}},
      {{"kind", "brightness_contrast"}, {"brightness", -37}, {"contrast", 64}},
      {{"kind", "hue_saturation"},
       {"hue", 12},
       {"saturation", -5},
       {"lightness", 0},
       {"reds_hue", 20},
       {"reds_saturation", -40},
       {"reds_lightness", 10},
       {"reds_from", 315},
       {"reds_start", 345},
       {"reds_end", 15},
       {"reds_to", 45},
       {"cyans_hue", 0},
       {"cyans_saturation", 0},
       {"cyans_lightness", 0},
       {"cyans_from", 140},
       {"cyans_start", 160},
       {"cyans_end", 200},
       {"cyans_to", 220}},
      {{"kind", "hue_saturation"}, {"hue", 210}, {"saturation", 40}, {"lightness", -15}, {"colorize", 1}},
      {{"kind", "black_white"},
       {"reds", 40},
       {"yellows", 60},
       {"greens", 40},
       {"cyans", 60},
       {"blues", 20},
       {"magentas", 80},
       {"tint", 1},
       {"tint_r", 200},
       {"tint_g", 150},
       {"tint_b", 90}},
      {{"kind", "hue_saturation"}, {"hue", -120}, {"saturation", 35}, {"lightness", -20}},
      {{"kind", "color_balance"},
       {"shadow_r", 10},
       {"shadow_g", -20},
       {"shadow_b", 30},
       {"mid_r", -40},
       {"mid_g", 50},
       {"mid_b", -60},
       {"high_r", 70},
       {"high_g", -80},
       {"high_b", 90},
       {"preserve", 0}},
      {{"kind", "vibrance"}, {"vibrance", 45}, {"saturation", -15}},
      {{"kind", "exposure"}, {"exposure", 1.25}, {"offset", -0.05}, {"gamma", 0.8}},
      {{"kind", "channel_mixer"},
       {"red_r", 80},
       {"red_g", 20},
       {"red_b", 0},
       {"red_c", 5},
       {"green_r", -10},
       {"green_g", 110},
       {"green_b", 0},
       {"green_c", 0},
       {"blue_r", 0},
       {"blue_g", 30},
       {"blue_b", 70},
       {"blue_c", -5},
       {"monochrome", 0}},
      selective,
      {{"kind", "threshold"}, {"level", 77}},
      {{"kind", "posterize"}, {"levels", 6}},
      {{"kind", "invert"}},
      {{"kind", "photo_filter"},
       {"filter_r", 10},
       {"filter_g", 120},
       {"filter_b", 240},
       {"density", 60},
       {"preserve", 0}},
      {{"kind", "black_white"},
       {"reds", 10},
       {"yellows", 90},
       {"greens", -30},
       {"cyans", 150},
       {"blues", 0},
       {"magentas", 250}},
      {{"kind", "gradient_map"},
       {"from_r", 20},
       {"from_g", 0},
       {"from_b", 90},
       {"to_r", 250},
       {"to_g", 220},
       {"to_b", 10}},
      {{"kind", "gradient_map"},
       {"from_r", 0},
       {"from_g", 0},
       {"from_b", 0},
       {"to_r", 255},
       {"to_g", 255},
       {"to_b", 255},
       {"stops",
        {{{"at", 0.0}, {"mid", 0.25}, {"color", {0, 0, 0}}},
         {{"at", 0.5}, {"mid", 0.5}, {"color", {255, 0, 0}}},
         {{"at", 1.0}, {"mid", 0.75}, {"color", {255, 255, 255}}}}}},
  };
}

}

TEST(psd_descriptor_round_trips_typed_values) {
  Descriptor d = desc_object("null");
  d["_name"] = "名前";
  d["Brgh"] = -12;
  d["Intr"] = 4096.0;
  d["Angl"] = desc_unit("#Ang", 33.5);
  d["Type"] = desc_enum("GrdT", "Rdl ");
  d["useLegacy"] = true;
  d["Nm  "] = "Custom ✓";
  d["Clrs"] = Descriptor::array({desc_object("Clrt"), 7});
  const std::vector<std::uint8_t> bytes = versioned_descriptor(d);
  Descriptor back;
  std::string error;
  REQUIRE(read_versioned_descriptor(bytes, 0, back, error));
  CHECK(back == d);
  std::vector<std::uint8_t> cut(bytes.begin(), bytes.end() - 3);
  CHECK(!read_versioned_descriptor(cut, 0, back, error));
}

TEST(psd_descriptor_writes_back_references_large_integers_class_refs_and_global_objects_unchanged) {
  std::vector<std::uint8_t> bytes;
  auto u32 = [&](std::uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) {
      bytes.push_back(static_cast<std::uint8_t>(v >> s));
    }
  };
  auto raw = [&](const std::string &t) { bytes.insert(bytes.end(), t.begin(), t.end()); };
  auto unicode = [&](const std::string &t) {
    u32(static_cast<std::uint32_t>(t.size() + 1));
    for (char c : t) {
      bytes.push_back(0);
      bytes.push_back(static_cast<std::uint8_t>(c));
    }
    bytes.push_back(0);
    bytes.push_back(0);
  };
  u32(16);
  unicode("");
  u32(0);
  raw("null");
  u32(5);
  u32(0);
  raw("Chnl");
  raw("obj ");
  u32(2);
  raw("Enmr");
  unicode("");
  u32(0);
  raw("Chnl");
  u32(0);
  raw("Chnl");
  u32(0);
  raw("Rd  ");
  raw("prop");
  unicode("");
  u32(0);
  raw("Lyr ");
  u32(0);
  raw("Opct");
  u32(0);
  raw("Big ");
  raw("comp");
  u32(1);
  u32(7);
  u32(0);
  raw("Cls ");
  raw("type");
  unicode("Layer");
  u32(0);
  raw("Lyr ");
  u32(0);
  raw("Glbl");
  raw("GlbO");
  unicode("");
  u32(0);
  raw("null");
  u32(0);
  u32(0);
  raw("Path");
  raw("Pth ");
  u32(3);
  raw("abc");
  Descriptor d;
  std::string error;
  REQUIRE(read_versioned_descriptor(bytes, 0, d, error));
  CHECK(d["Chnl"].contains("_ref"));
  CHECK_EQ(desc_number(d, "Big ", 0.0), 4294967303.0);
  CHECK(d["Cls "]["_classref"] == "Lyr ");
  CHECK(versioned_descriptor(d) == bytes);
}

TEST(psd_curve_lut_matches_the_page_spline) {
  const auto identity = curve_lut({{0, 0}, {255, 255}});
  for (int i = 0; i < 256; ++i) {
    CHECK_EQ(+identity[static_cast<std::size_t>(i)], i);
  }
  const auto s = curve_lut({{0, 0}, {128, 160}, {255, 255}});
  CHECK_EQ(+s[128], 160);
  CHECK(s[64] > 64 && s[200] > 200);
}

TEST(psd_adjustment_and_fill_layers_round_trip) {
  Env env;
  Json snap = env.create(48, 32);
  const std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  std::vector<Json> cases = adjustment_cases();
  for (const Json &c : cases) {
    Call r = env.commit(doc, rev, Json::array({{{"op", "adjustment.create"}, {"args", c}}}));
    REQUIRE(r.ok());
    ++rev;
  }
  Json solid{{"kind", "solid"}, {"color", {12, 200, 99}}};
  Json grad{{"kind", "gradient"}, {"from", {255, 0, 0}}, {"to", {0, 0, 255}}, {"style", "radial"},
            {"angle", 30},        {"scale", 80},         {"reverse", true}};
  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "fill_layer.create"}, {"args", {{"fill", solid}}}}})).ok());
  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "fill_layer.create"}, {"args", {{"fill", grad}}}}})).ok());
  Json before = env.snapshot(doc)["nodes"];
  std::vector<std::uint8_t> composite = env.read_composite(doc);

  Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(out.ok());
  const Json &report = out.result()["export_report"];
  CHECK(report["lost"].empty());
  Call back = env.call("document.open", {{"asset_id", out.result()["asset_id"]}});
  REQUIRE(back.ok());
  const Json &imported = back.result()["import_report"];
  CHECK(imported["lost"].empty());
  CHECK(imported["degraded"].empty());
  Json after = back.result()["nodes"];
  REQUIRE(after.size() == before.size());
  for (std::size_t i = 0; i < before.size(); ++i) {
    CHECK_EQ(after[i]["name"], before[i]["name"]);
    CHECK_EQ(after[i]["kind"], before[i]["kind"]);
    if (before[i].contains("adjustment")) {
      CHECK_EQ(after[i]["adjustment"].dump(), before[i]["adjustment"].dump());
    }
    if (before[i].contains("fill_layer")) {
      CHECK_EQ(after[i]["fill_layer"].dump(), before[i]["fill_layer"].dump());
    }
  }
  CHECK(env.read_composite(back.result()["document_id"]) == composite);
}

TEST(psd_group_fill_opacity_round_trips_and_scales_the_contents) {
  Env env;
  Json snap = env.create(16, 16);
  const std::string doc = snap["document_id"];
  REQUIRE(env.commit(doc, 0, Json::array({{{"op", "layer.create"}, {"args", {{"name", "Red"}, {"fill", {200, 20, 40, 255}}}}}})).ok());
  const std::string red = env.snapshot(doc)["nodes"][1]["id"];
  REQUIRE(env.commit(doc, 1, Json::array({{{"op", "layer.group"}, {"target_id", red}, {"args", {{"name", "G"}}}}})).ok());
  std::string g;
  const Json nodes = env.snapshot(doc)["nodes"];
  for (const Json &n : nodes) {
    if (n["kind"] == "group") {
      g = n["id"];
    }
  }
  REQUIRE(!g.empty());
  REQUIRE(env.commit(doc, 2,
                     Json::array({{{"op", "layer.blend.set"}, {"target_id", g}, {"args", {{"mode", "normal"}}}},
                                  {{"op", "layer.opacity.set"}, {"target_id", g}, {"args", {{"opacity", 0.8}}}},
                                  {{"op", "layer.fill.set"}, {"target_id", g}, {"args", {{"fill", 0.5}}}}}))
              .ok());
  const std::vector<std::uint8_t> composite = env.read_composite(doc);
  REQUIRE(composite.size() >= 4);
  CHECK(std::abs(composite[0] - (255 - 0.4 * 55)) <= 1.0);
  CHECK(std::abs(composite[1] - (255 - 0.4 * 235)) <= 1.0);
  Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(out.ok());
  Call back = env.call("document.open", {{"asset_id", out.result()["asset_id"]}});
  REQUIRE(back.ok());
  double fill = -1.0;
  for (const Json &n : back.result()["nodes"]) {
    if (n["kind"] == "group") {
      fill = n["fill"].get<double>();
    }
  }
  CHECK(std::abs(fill - 128.0 / 255.0) < 1e-9);
  const std::vector<std::uint8_t> reopened = env.read_composite(back.result()["document_id"]);
  REQUIRE(reopened.size() == composite.size());
  int worst = 0;
  for (std::size_t i = 0; i < composite.size(); ++i) {
    worst = std::max(worst, std::abs(int(reopened[i]) - int(composite[i])));
  }
  CHECK(worst <= 1);
}

TEST(psd_layer_styles_round_trip) {
  Env env;
  Json snap = env.create(64, 48, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  REQUIRE(env.commit(doc, 0,
                     Json::array({{{"op", "fill.apply"},
                                   {"target_id", layer},
                                   {"args",
                                    {{"color", {200, 120, 40, 255}},
                                     {"rect", {{"x", 16}, {"y", 12}, {"w", 32}, {"h", 24}}}}}}}))
              .ok());
  Json style{
      {"drop_shadow",
       {{"color", {10, 20, 30}},
        {"opacity", 0.6},
        {"mode", "multiply"},
        {"angle", 135},
        {"distance", 7},
        {"spread", 10},
        {"size", 9}}},
      {"inner_shadow",
       {{"color", {40, 0, 80}}, {"opacity", 0.5}, {"angle", 45}, {"distance", 3}, {"choke", 20}, {"size", 4}}},
      {"outer_glow", {{"color", {255, 240, 0}}, {"opacity", 0.8}, {"mode", "screen"}, {"spread", 15}, {"size", 6}}},
      {"inner_glow", {{"color", {0, 255, 200}}, {"opacity", 0.4}, {"source", "center"}, {"choke", 5}, {"size", 8}}},
      {"bevel_emboss",
       {{"style", "pillow_emboss"},
        {"depth", 250},
        {"direction", "down"},
        {"size", 6},
        {"soften", 2},
        {"angle", 60},
        {"altitude", 40}}},
      {"satin",
       {{"color", {90, 0, 0}}, {"opacity", 0.3}, {"angle", 30}, {"distance", 5}, {"size", 7}, {"invert", false}}},
      {"stroke", {{"size", 3}, {"position", "center"}, {"color", {0, 0, 255}}, {"opacity", 0.9}}},
      {"color_overlay", {{"color", {0, 128, 0}}, {"opacity", 0.25}, {"mode", "overlay"}}},
      {"gradient_overlay",
       {{"from", {255, 0, 0}},
        {"to", {0, 0, 255}},
        {"opacity", 0.5},
        {"style", "radial"},
        {"angle", 20},
        {"scale", 70},
        {"reverse", true}}}};
  Call styled = env.commit(
      doc, 1, Json::array({{{"op", "layer.style.set"}, {"target_id", layer}, {"args", {{"style", style}}}}}));
  REQUIRE(styled.ok());
  Json before = env.snapshot(doc)["nodes"][0]["style"];
  std::vector<std::uint8_t> composite = env.read_composite(doc);
  Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(out.ok());
  CHECK(out.result()["export_report"]["lost"].empty());
  Call back = env.call("document.open", {{"asset_id", out.result()["asset_id"]}});
  REQUIRE(back.ok());
  CHECK(back.result()["import_report"]["lost"].empty());
  CHECK(back.result()["import_report"]["degraded"].empty());
  CHECK_EQ(back.result()["nodes"][0]["style"].dump(), before.dump());
  CHECK(env.read_composite(back.result()["document_id"]) == composite);
}

TEST(gradient_opacity_stops_and_fill_independent_overlays) {
  Env env;
  Json snap = env.create(100, 10, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  const std::string base = snap["nodes"][0]["id"];
  Json grad{{"kind", "gradient"},  {"from", {255, 0, 0}}, {"to", {255, 0, 0}},
            {"from_opacity", 1.0}, {"to_opacity", 0.0},   {"angle", 0}};
  REQUIRE(env.commit(doc, 0, Json::array({{{"op", "fill_layer.create"}, {"args", {{"fill", grad}}}}})).ok());
  const std::string fill = env.snapshot(doc)["nodes"][1]["id"];
  std::vector<std::uint8_t> px = env.read_layer(doc, fill);
  CHECK(px[3] >= 252);
  CHECK(px[99 * 4 + 3] <= 3);
  CHECK(std::abs(px[50 * 4 + 3] - 128) <= 3);

  REQUIRE(env.commit(doc, 1, Json::array({{{"op", "layer.delete"}, {"target_id", fill}}})).ok());
  REQUIRE(env.commit(doc, 2,
                     Json::array(
                         {{{"op", "fill.apply"},
                           {"target_id", base},
                           {"args",
                            {{"color", {0, 0, 255, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 100}, {"h", 10}}}}}}}))
              .ok());
  REQUIRE(env.commit(doc, 3, Json::array({{{"op", "layer.fill.set"}, {"target_id", base}, {"args", {{"fill", 0.0}}}}}))
              .ok());
  CHECK(env.read_composite(doc)[3] == 0);
  Json style{{"color_overlay", {{"color", {0, 255, 0}}, {"opacity", 0.5}}}};
  REQUIRE(
      env.commit(doc, 4, Json::array({{{"op", "layer.style.set"}, {"target_id", base}, {"args", {{"style", style}}}}}))
          .ok());
  std::vector<std::uint8_t> out = env.read_composite(doc);
  CHECK(out[1] >= 254);
  CHECK(std::abs(out[3] - 128) <= 1);

  Json both{{"gradient_overlay",
             {{"from", {255, 255, 0}}, {"to", {255, 255, 0}}, {"from_opacity", 0.25}, {"to_opacity", 0.75}}}};
  REQUIRE(
      env.commit(doc, 5, Json::array({{{"op", "layer.style.set"}, {"target_id", base}, {"args", {{"style", both}}}}}))
          .ok());
  Json before = env.snapshot(doc)["nodes"][0]["style"]["gradient_overlay"];
  CHECK(std::abs(before["from_opacity"].get<double>() - 0.25) < 1e-9);
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(exported.ok());
  Call back = env.call("document.open", {{"asset_id", exported.result()["asset_id"]}});
  REQUIRE(back.ok());
  CHECK_EQ(back.result()["nodes"][0]["style"]["gradient_overlay"].dump(), before.dump());
  CHECK(env.read_composite(back.result()["document_id"]) == env.read_composite(doc));
}

TEST(psd_gradient_stops_round_trip_for_fill_and_overlay) {
  Env env;
  Json snap = env.create(64, 8);
  const std::string doc = snap["document_id"];
  const std::string base = snap["nodes"][0]["id"];
  Json stops = Json::array({{{"at", 0.0}, {"mid", 0.5}, {"color", {0, 0, 255}}},
                            {{"at", 0.5}, {"mid", 0.3}, {"color", {255, 0, 0}}},
                            {{"at", 1.0}, {"mid", 0.5}, {"color", {0, 255, 0}}}});
  Json fades =
      Json::array({{{"at", 0.0}, {"mid", 0.5}, {"opacity", 1.0}}, {{"at", 1.0}, {"mid", 0.5}, {"opacity", 0.5}}});
  Json style{{"gradient_overlay", {{"style", "linear"}, {"angle", 0}, {"stops", stops}, {"opacity_stops", fades}}}};
  REQUIRE(
      env.commit(doc, 0, Json::array({{{"op", "layer.style.set"}, {"target_id", base}, {"args", {{"style", style}}}}}))
          .ok());
  Json fill{{"kind", "gradient"}, {"style", "linear"}, {"angle", 0}, {"stops", stops}};
  REQUIRE(env.commit(doc, 1, Json::array({{{"op", "fill_layer.create"}, {"args", {{"fill", fill}}}}})).ok());
  Json before = env.snapshot(doc)["nodes"];
  const std::vector<std::uint8_t> composite = env.read_composite(doc);
  const std::size_t mid = (static_cast<std::size_t>(4) * 64 + 31) * 4;
  CHECK(composite[mid] >= 250 && composite[mid + 1] <= 8 && composite[mid + 2] <= 8);
  const std::size_t left = (static_cast<std::size_t>(4) * 64) * 4;
  CHECK(composite[left + 2] >= 250);
  Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(out.ok());
  Call back = env.call("document.open", {{"asset_id", out.result()["asset_id"]}});
  REQUIRE(back.ok());
  CHECK(back.result()["import_report"]["degraded"].empty());
  Json after = back.result()["nodes"];
  REQUIRE(after.size() == before.size());
  CHECK_EQ(after[0]["style"]["gradient_overlay"].dump(), before[0]["style"]["gradient_overlay"].dump());
  CHECK_EQ(after[1]["fill_layer"].dump(), before[1]["fill_layer"].dump());
  CHECK(env.read_composite(back.result()["document_id"]) == composite);
}

TEST(psd_gradient_interpolation_round_trip) {
  Env env;
  Json snap = env.create(64, 8);
  const std::string doc = snap["document_id"];
  const std::string base = snap["nodes"][0]["id"];
  Json style{{"gradient_overlay",
              {{"style", "linear"}, {"angle", 0}, {"from", {0, 0, 0}}, {"to", {255, 255, 255}},
               {"interpolation", "linear"}}}};
  REQUIRE(
      env.commit(doc, 0, Json::array({{{"op", "layer.style.set"}, {"target_id", base}, {"args", {{"style", style}}}}}))
          .ok());
  Json fill{{"kind", "gradient"}, {"style", "linear"}, {"angle", 0}, {"from", {255, 0, 0}},
            {"to", {0, 0, 255}},  {"interpolation", "perceptual"}};
  REQUIRE(env.commit(doc, 1, Json::array({{{"op", "fill_layer.create"}, {"args", {{"fill", fill}}}}})).ok());
  Json before = env.snapshot(doc)["nodes"];
  CHECK_EQ(before[0]["style"]["gradient_overlay"]["interpolation"].get<std::string>(), std::string("linear"));
  CHECK_EQ(before[1]["fill_layer"]["interpolation"].get<std::string>(), std::string("perceptual"));
  const std::string layer = before[1]["id"];
  const std::vector<std::uint8_t> px = env.read_layer(doc, layer);
  const std::size_t mid = (static_cast<std::size_t>(4) * 64 + 32) * 4;
  CHECK(std::abs(px[mid] - 140) <= 3 && std::abs(px[mid + 1] - 83) <= 3 && std::abs(px[mid + 2] - 162) <= 3);
  const std::vector<std::uint8_t> composite = env.read_composite(doc);
  Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(out.ok());
  Call back = env.call("document.open", {{"asset_id", out.result()["asset_id"]}});
  REQUIRE(back.ok());
  CHECK(back.result()["import_report"]["degraded"].empty());
  Json after = back.result()["nodes"];
  REQUIRE(after.size() == before.size());
  CHECK_EQ(after[0]["style"]["gradient_overlay"].dump(), before[0]["style"]["gradient_overlay"].dump());
  CHECK_EQ(after[1]["fill_layer"].dump(), before[1]["fill_layer"].dump());
  CHECK(env.read_composite(back.result()["document_id"]) == composite);
  Json bad{{"kind", "gradient"}, {"interpolation", "smooth"}};
  CHECK(!env.commit(doc, 2, Json::array({{{"op", "fill_layer.create"}, {"args", {{"fill", bad}}}}})).ok());
}

TEST(psd_vector_masks_round_trip) {
  Env env;
  Json snap = env.create(96, 64);
  const std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto a = [](double x, double y, double ix, double iy, double ox, double oy) {
    return Json::array({x, y, ix, iy, ox, oy});
  };
  Json path = Json::array({Json{{"closed", true},
                                {"anchors", Json::array({a(10, 10, 10, 10, 30, 4), a(60, 12, 50, 6, 60, 12),
                                                         a(70, 50, 70, 50, 70, 50), a(14, 54, 14, 54, 14, 54)})}}});
  REQUIRE(env.commit(doc, rev++, {{{"op", "layer.create"}, {"args", {{"name", "Shaped"}, {"fill", {200, 40, 10, 255}}}}}})
              .ok());
  const std::string shaped = env.snapshot(doc)["nodes"][1]["id"];
  REQUIRE(env.commit(doc, rev++,
                     {{{"op", "vector_mask.add"}, {"target_id", shaped}, {"args", {{"from", "path"}, {"subpaths", path}}}}})
              .ok());
  path[0]["anchors"].push_back(a(40, 40, 40, 40, 40, 40));
  Json hole = Json{{"closed", true},
                   {"anchors", Json::array({a(25, 25, 25, 25, 25, 25), a(45, 25, 45, 25, 45, 25), a(45, 40, 45, 40, 45, 40)})},
                   {"op", "subtract"}};
  REQUIRE(env.commit(doc, rev++,
                     {{{"op", "path.set"},
                       {"target_id", ""},
                       {"args", {{"path_id", "vm:" + shaped}, {"subpaths", Json::array({path[0], hole})}}}}})
              .ok());
  REQUIRE(env.commit(doc, rev++, {{{"op", "layer.create"}, {"args", {{"name", "Shown"}, {"fill", {0, 90, 200, 128}}}}}})
              .ok());
  const std::string shown = env.snapshot(doc)["nodes"][2]["id"];
  REQUIRE(env.commit(doc, rev++,
                     {{{"op", "vector_mask.add"}, {"target_id", shown}, {"args", {{"from", "reveal_all"}}}},
                      {{"op", "vector_mask.enable"}, {"target_id", shown}, {"args", {{"enabled", false}}}}})
              .ok());
  const Json before = env.snapshot(doc)["nodes"];
  const std::vector<std::uint8_t> composite = env.read_composite(doc);
  Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(out.ok());
  CHECK(out.result()["export_report"]["degraded"].empty());
  Call back = env.call("document.open", {{"asset_id", out.result()["asset_id"]}});
  REQUIRE(back.ok());
  CHECK(back.result()["import_report"]["degraded"].empty());
  const Json after = back.result()["nodes"];
  REQUIRE(after.size() == before.size());
  for (std::size_t i = 1; i < after.size(); ++i) {
    REQUIRE(after[i].contains("vector_mask"));
    const Json &x = after[i]["vector_mask"];
    const Json &y = before[i]["vector_mask"];
    CHECK_EQ(x["invert"], y["invert"]);
    CHECK_EQ(x["enabled"], y["enabled"]);
    CHECK_EQ(x["subpaths"].size(), y["subpaths"].size());
    for (std::size_t s = 0; s < x["subpaths"].size(); ++s) {
      CHECK_EQ(x["subpaths"][s].value("op", std::string("add")), y["subpaths"][s].value("op", std::string("add")));
    }
    for (std::size_t s = 0; s < x["subpaths"].size(); ++s) {
      for (std::size_t k = 0; k < y["subpaths"][s]["anchors"].size(); ++k) {
        for (std::size_t c = 0; c < 6; ++c) {
          const double d = x["subpaths"][s]["anchors"][k][c].get<double>() - y["subpaths"][s]["anchors"][k][c].get<double>();
          CHECK(d > -0.02 && d < 0.02);
        }
      }
    }
  }
  CHECK(env.read_composite(back.result()["document_id"]) == composite);
}

TEST(descriptor_strings_keep_surrogate_pairs) {
  Descriptor d = desc_object("null");
  d["Nm  "] = "图层 é 😀";
  std::vector<std::uint8_t> bytes;
  write_descriptor(bytes, d);
  Descriptor back;
  std::string error;
  std::size_t pos = 0;
  REQUIRE(read_descriptor(bytes.data(), bytes.size(), pos, back, error));
  CHECK_EQ(back["Nm  "].get<std::string>(), std::string("图层 é 😀"));
}
