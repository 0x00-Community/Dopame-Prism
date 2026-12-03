#include "harness.hpp"
#include "service_env.hpp"

#include <cmath>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

std::vector<std::uint8_t> read_asset(Env &env, const Json &ref) {
  const std::size_t size = ref["size"].get<std::size_t>();
  std::vector<std::uint8_t> bytes;
  while (bytes.size() < size) {
    const std::size_t length = std::min<std::size_t>(size - bytes.size(), 8u << 20);
    Call part = env.call("asset.read", {{"asset_id", ref["asset_id"]}, {"offset", bytes.size()}, {"length", length}});
    CHECK(part.ok());
    if (!part.ok()) {
      break;
    }
    bytes.insert(bytes.end(), part.binary.bytes(), part.binary.bytes() + part.binary.size);
  }
  return bytes;
}

std::vector<std::uint8_t> stroke_depth_blur_psd(unsigned threads) {
  Env env(threads);
  Json snap = env.create(700, 300);
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  Json dabs = Json::array();
  for (int i = 0; i <= 160; ++i) {
    dabs.push_back(40.3 + i * 3.77);
    dabs.push_back(150.6 + 80.0 * std::sin(i / 19.0));
  }
  const Json stroke{{"op", "stroke.apply"},
                    {"target_id", layer},
                    {"args",
                     {{"tool", "brush"},
                      {"color", {0, 0, 0}},
                      {"size", 30},
                      {"hardness", 0.8},
                      {"opacity", 1},
                      {"flow", 1},
                      {"clip", nullptr},
                      {"dabs", dabs}}}};
  CHECK(env.commit(doc, 0, Json::array({stroke})).ok());
  const Json depth{{"op", "image.mode"}, {"target_id", ""}, {"args", {{"depth", 16}}}};
  CHECK(env.commit(doc, 1, Json::array({depth})).ok());
  const Json blur{{"op", "filter.apply"}, {"target_id", layer}, {"args", {{"kind", "gaussian_blur"}, {"radius", 1}}}};
  CHECK(env.commit(doc, 2, Json::array({blur})).ok());
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  CHECK(exported.ok());
  return read_asset(env, exported.result());
}

}

TEST(stroke_16_bit_blur_and_psd_export_are_byte_identical_across_runs_and_thread_counts) {
  const std::vector<std::uint8_t> one = stroke_depth_blur_psd(1);
  REQUIRE(one.size() > 26u);
  CHECK(std::string(one.begin(), one.begin() + 4) == "8BPS");
  CHECK_EQ(one[22] * 256 + one[23], 16);
  CHECK(stroke_depth_blur_psd(1) == one);
  CHECK(stroke_depth_blur_psd(3) == one);
  CHECK(stroke_depth_blur_psd(8) == one);
}
