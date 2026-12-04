#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/model/mask.hpp"
#include "editor/operators/stitch/registration.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;

enum class PanoLayout : std::uint8_t { Auto, Perspective, Cylindrical, Spherical, Collage, Reposition };
enum class PanoProjection : std::uint8_t { Planar, Perspective, Cylindrical, Spherical };

struct PhotomergeParams {
  PanoLayout layout = PanoLayout::Auto;
  bool blend = true;
  bool vignette = false;
  bool distortion = false;
  std::uint64_t seed = 1;
  double work_pixels = 1.5e6;
  double seam_pixels = 1.5e6;
  int max_canvas = 16384;
  int bands = 0;
};

struct PanoSource {
  const Raster *raster = nullptr;
  IRect rect;
};

struct PanoMap {
  PanoProjection projection = PanoProjection::Planar;
  std::vector<PanoView> views;
  std::vector<Homography> planar;
  std::vector<Homography> planar_inv;
  std::vector<Homography> rotation;
  std::vector<double> focal;
  double k1 = 0.0;
  double s = 1.0;
  double q = 1.0;
  double ox = 0.0;
  double oy = 0.0;
  std::vector<double> theta_center;
  int width = 0;
  int height = 0;

  bool to_source(int k, double cx, double cy, double &sx, double &sy) const;
  bool to_canvas(int k, double sx, double sy, double &cx, double &cy) const;
};

struct PhotomergeStats {
  PanoLayout layout = PanoLayout::Auto;
  PanoProjection projection = PanoProjection::Planar;
  MotionModel motion = MotionModel::Homography;
  bool rotation_model = false;
  int placed = 0;
  int pairs = 0;
  std::vector<int> features;
  std::vector<std::array<int, 4>> pair_counts;
  double rms = 0.0;
  double max_error = 0.0;
  double rotation_rms = -1.0;
  double homography_rms = -1.0;
  double focal = 0.0;
  double k1 = 0.0;
  double hspan_deg = 0.0;
  double vspan_deg = 0.0;
  double scale = 1.0;
  int bands = 0;
  int blended_tiles = 0;
  int corrected_tiles = 0;
  bool wave = false;
  bool vignette_fitted = false;
  double vignette_a = 0.0;
  double vignette_b = 0.0;
  std::vector<std::array<double, 3>> gains;
  double ms_prepare = 0.0;
  double ms_features = 0.0;
  double ms_match = 0.0;
  double ms_align = 0.0;
  double ms_low = 0.0;
  double ms_seams = 0.0;
  double ms_warp = 0.0;
  double ms_blend = 0.0;
  std::vector<std::string> notes;
};

struct PhotomergeResult {
  int width = 0;
  int height = 0;
  std::vector<bool> placed;
  std::vector<Raster> layers;
  std::vector<MaskPtr> masks;
  std::vector<IRect> boxes;
  PanoMap map;
  PhotomergeStats stats;
};

PhotomergeResult photomerge(const std::vector<PanoSource> &sources, const PhotomergeParams &params, ThreadPool &pool);

const char *pano_layout_name(PanoLayout layout);
const char *pano_projection_name(PanoProjection projection);

}
