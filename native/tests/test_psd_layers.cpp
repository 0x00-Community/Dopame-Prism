#include "service_env.hpp"

#include "editor/psd_descriptor.hpp"
#include "editor/psd_layers.hpp"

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
      {{"kind", "brightness_contrast"}, {"brightness", -37}, {"contrast", 64}},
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
