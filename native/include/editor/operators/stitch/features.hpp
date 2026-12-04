#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace editor {

struct GrayImage {
  int width = 0;
  int height = 0;
  std::vector<std::uint8_t> px;
};

struct Keypoint {
  float x = 0.0f;
  float y = 0.0f;
  float angle = 0.0f;
  float response = 0.0f;
  int level = 0;
};

using Descriptor = std::array<std::uint64_t, 4>;

struct FeatureSet {
  std::vector<Keypoint> points;
  std::vector<Descriptor> descriptors;
};

struct FeatureParams {
  int max_points = 2500;
  int levels = 5;
  float scale = 1.3f;
  int fast_threshold = 16;
  int grid = 10;
};

FeatureSet detect_features(const GrayImage &image, const FeatureParams &params);

struct FeatureMatch {
  int a = 0;
  int b = 0;
  int distance = 0;
};

std::vector<FeatureMatch> match_features(const FeatureSet &a, const FeatureSet &b, float ratio, int max_distance);

}
