#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace editor {
namespace content_aware_internal {

constexpr int kBand = 8;
constexpr int kChannels = 6;
constexpr int kFeatures = 8;
constexpr float kGradientWeight = 1.5f;
constexpr int kTextureRadius = 2;
constexpr float kTextureWeight = 2.0f;

struct Level {
  int w = 0;
  int h = 0;
  std::vector<float> img;
  std::vector<float> feat;
  float texture = 0;
  std::vector<std::uint8_t> hole;
  std::vector<std::uint8_t> allow;
  std::vector<std::uint8_t> center_ok;
  std::vector<int> centers;
  std::vector<std::uint8_t> target;
  std::vector<int> targets;
  std::vector<std::size_t> band_start;
  std::vector<int> holes;

  std::size_t at(int x, int y) const { return static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x; }
};

void features(Level &l, bool all);

}
}
