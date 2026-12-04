#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace editor {

using Homography = std::array<double, 9>;

enum class MotionModel : std::uint8_t { Translation, Similarity, Homography };

struct PointPair {
  double ax = 0.0;
  double ay = 0.0;
  double bx = 0.0;
  double by = 0.0;
};

struct PairEstimate {
  bool ok = false;
  Homography h{1, 0, 0, 0, 1, 0, 0, 0, 1};
  std::vector<int> inliers;
  double confidence = 0.0;
  int iterations = 0;
};

PairEstimate estimate_pair(const std::vector<PointPair> &points, MotionModel model, double threshold,
                           std::uint64_t seed);

struct PanoView {
  int width = 0;
  int height = 0;
};

struct PanoPair {
  int i = 0;
  int j = 0;
  Homography h{1, 0, 0, 0, 1, 0, 0, 0, 1};
  std::vector<PointPair> points;
  double confidence = 0.0;
};

enum class AlignKind : std::uint8_t { Planar, Rotation };

struct PanoAlignment {
  AlignKind kind = AlignKind::Planar;
  MotionModel motion = MotionModel::Homography;
  int reference = 0;
  std::vector<bool> placed;
  std::vector<Homography> planar;
  std::vector<Homography> rotation;
  double focal = 0.0;
  double k1 = 0.0;
  double rms = 0.0;
  double max_error = 0.0;
  int residuals = 0;
  int iterations = 0;
  bool ok = false;
};

std::vector<bool> largest_component(int count, const std::vector<PanoPair> &pairs, int &reference);
PanoAlignment align_planar(const std::vector<PanoView> &views, const std::vector<PanoPair> &pairs, MotionModel motion,
                           double robust);
PanoAlignment align_rotation(const std::vector<PanoView> &views, const std::vector<PanoPair> &pairs, bool distortion,
                             double robust);
bool wave_correct(PanoAlignment &alignment);

bool undistort_point(double k1, double radius, double x, double y, double &ox, double &oy);
void distort_point(double k1, double radius, double x, double y, double &ox, double &oy);

}
