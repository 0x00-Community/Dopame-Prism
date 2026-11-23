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
