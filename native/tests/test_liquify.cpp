#include "service_env.hpp"

#include <cstring>

using namespace service_env;

namespace {

std::vector<std::uint8_t> field_bytes(int gw, int gh, float dx, float dy) {
  std::vector<float> f(static_cast<std::size_t>(gw) * gh * 2);
  for (std::size_t i = 0; i < f.size(); i += 2) {
    f[i] = dx;
    f[i + 1] = dy;
  }
  std::vector<std::uint8_t> out(f.size() * sizeof(float));
  std::memcpy(out.data(), f.data(), out.size());
  return out;
}

}

TEST(liquify_applies_the_backward_displacement_field) {
  Env env;
  Json snap = env.create(64, 32, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  REQUIRE(
      env.commit(doc, rev++,
                 Json::array(
                     {{{"op", "fill.apply"},
                       {"target_id", layer},
                       {"args", {{"color", {255, 0, 0, 255}}, {"rect", {{"x", 10}, {"y", 8}, {"w", 8}, {"h", 8}}}}}}}))
          .ok());
  const auto before = env.read_layer(doc, layer);
  Call zero = env.commit(
      doc, rev++, Json::array({{{"op", "filter.liquify"}, {"target_id", layer}, {"args", {{"gw", 9}, {"gh", 5}}}}}),
      Json::object(), field_bytes(9, 5, 0, 0));
  REQUIRE(zero.ok());
  CHECK(env.read_layer(doc, layer) == before);
  Call shift = env.commit(
      doc, rev++, Json::array({{{"op", "filter.liquify"}, {"target_id", layer}, {"args", {{"gw", 9}, {"gh", 5}}}}}),
      Json::object(), field_bytes(9, 5, -10, 0));
  REQUIRE(shift.ok());
  const auto after = env.read_layer(doc, layer);
  auto alpha = [&](const std::vector<std::uint8_t> &px, int x, int y) {
    return px[(static_cast<std::size_t>(y) * 64 + x) * 4 + 3];
  };
  CHECK_EQ(+alpha(after, 21, 12), 255);
  CHECK_EQ(+alpha(after, 27, 12), 255);
  CHECK_EQ(+alpha(after, 12, 12), 0);
  CHECK_EQ(+alpha(after, 29, 12), 0);
  Call bad = env.commit(
      doc, rev, Json::array({{{"op", "filter.liquify"}, {"target_id", layer}, {"args", {{"gw", 9}, {"gh", 5}}}}}),
      Json::object(), field_bytes(9, 4, 0, 0));
  CHECK_EQ(bad.code(), std::string("INVALID_ARGUMENT"));
}

namespace {

Json patch_points(double x, double y, double w, double h, double dx, double dy, double bulge) {
  Json out = Json::array();
  for (int j = 0; j < 4; ++j) {
    for (int i = 0; i < 4; ++i) {
      const bool mid_i = i == 1 || i == 2;
      const bool mid_j = j == 1 || j == 2;
      const double ox = mid_j && i == 0 ? -bulge : mid_j && i == 3 ? bulge : 0.0;
      const double oy = mid_i && j == 0 ? -bulge : mid_i && j == 3 ? bulge : 0.0;
      out.push_back(x + w * i / 3.0 + dx + ox);
      out.push_back(y + h * j / 3.0 + dy + oy);
    }
  }
  return out;
}

}

TEST(warp_identity_keeps_pixels_and_translation_moves_them) {
  Env env;
  Json snap = env.create(64, 48, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  REQUIRE(env.commit(doc, rev++,
                     Json::array(
                         {{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args",
                            {{"color", {0, 0, 255, 255}}, {"rect", {{"x", 16}, {"y", 12}, {"w", 24}, {"h", 18}}}}}}}))
              .ok());
  const auto before = env.read_layer(doc, layer);
  const Json box = {{"x", 16}, {"y", 12}, {"w", 24}, {"h", 18}};
  auto warp = [&](Json points) {
    return env.commit(
        doc, rev++,
        Json::array({{{"op", "layer.warp"}, {"target_id", layer}, {"args", {{"points", points}, {"box", box}}}}}));
  };
  REQUIRE(warp(patch_points(16, 12, 24, 18, 0, 0, 0)).ok());
  CHECK(env.read_layer(doc, layer) == before);
  REQUIRE(warp(patch_points(16, 12, 24, 18, 7, 0, 0)).ok());
  const auto moved = env.read_layer(doc, layer);
  auto alpha = [](const std::vector<std::uint8_t> &px, int x, int y) {
    return px[(static_cast<std::size_t>(y) * 64 + x) * 4 + 3];
  };
  CHECK_EQ(+alpha(moved, 22, 20), 0);
  CHECK_EQ(+alpha(moved, 23, 20), 255);
  CHECK_EQ(+alpha(moved, 46, 20), 255);
  CHECK_EQ(+alpha(moved, 47, 20), 0);
  REQUIRE(warp(patch_points(23, 12, 24, 18, 0, 0, 6)).ok());
  const auto bulged = env.read_layer(doc, layer);
  int before_count = 0;
  int after_count = 0;
  for (std::size_t k = 3; k < moved.size(); k += 4) {
    before_count += moved[k] > 0;
    after_count += bulged[k] > 0;
  }
  CHECK_EQ(before_count, 24 * 18);
  CHECK(after_count > before_count);
  Json short_points = patch_points(16, 12, 24, 18, 0, 0, 0);
  short_points.erase(short_points.end() - 2, short_points.end());
  CHECK_EQ(warp(short_points).code(), std::string("INVALID_ARGUMENT"));
}

TEST(warp_carries_the_mask_and_keeps_pixels_past_the_canvas) {
  Env env;
  Json snap = env.create(64, 48, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  };
  REQUIRE(commit(Json::array({{{"op", "layer.create"}, {"args", {{"name", "Block"}}}}})).ok());
  const std::string layer = env.snapshot(doc)["nodes"][1]["id"];
  const Json box = {{"x", 16}, {"y", 12}, {"w", 24}, {"h", 18}};
  REQUIRE(
      commit(Json::array(
                 {{{"op", "fill.apply"}, {"target_id", layer}, {"args", {{"color", {0, 0, 255, 255}}, {"rect", box}}}},
                  {{"op", "mask.add"}, {"target_id", layer}, {"args", {{"from", "hide_all"}}}},
                  {{"op", "fill.apply"},
                   {"target_id", layer},
                   {"args",
                    {{"color", {255, 255, 255, 255}},
                     {"rect", {{"x", 16}, {"y", 12}, {"w", 12}, {"h", 18}}},
                     {"channel", "mask"}}}}}))
          .ok());
  auto warp = [&](Json points, Json area) {
    return commit(
        Json::array({{{"op", "layer.warp"}, {"target_id", layer}, {"args", {{"points", points}, {"box", area}}}}}));
  };
  auto mask = [&]() {
    Call c = env.call("mask.read", {{"document_id", doc}, {"layer_id", layer}});
    return std::vector<std::uint8_t>(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  };
  REQUIRE(warp(patch_points(16, 12, 24, 18, 7, 0, 0), box).ok());
  const auto moved = mask();
  CHECK_EQ(+moved[20 * 64 + 22], 0);
  CHECK_EQ(+moved[20 * 64 + 23], 255);
  CHECK_EQ(+moved[20 * 64 + 34], 255);
  CHECK_EQ(+moved[20 * 64 + 35], 0);
  REQUIRE(warp(patch_points(23, 12, 24, 18, 30, 0, 0), {{"x", 23}, {"y", 12}, {"w", 24}, {"h", 18}}).ok());
  const Json node = env.snapshot(doc)["nodes"][1];
  CHECK(node.contains("outside"));
  CHECK(node["mask"].contains("outside"));
  CHECK_EQ(node["content_bounds"]["x"].get<int>(), 53);
  CHECK_EQ(node["content_bounds"]["w"].get<int>(), 24);
}
