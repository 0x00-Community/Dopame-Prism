#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/model/mask.hpp"
#include "editor/operators/stitch/features.hpp"
#include "editor/operators/stitch/photomerge.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace editor {

class ThreadPool;

namespace stitch {

struct WorkImage {
  int width = 0;
  int height = 0;
  int factor = 1;
  std::vector<std::uint8_t> rgba;
  GrayImage gray;
};

WorkImage make_work_image(const PanoSource &source, double work_pixels, ThreadPool &pool);

struct LowImage {
  IRect box;
  std::vector<float> rgb;
  std::vector<std::uint8_t> alpha;
  std::vector<float> radius;
};

struct Correction {
  std::array<double, 3> gain{1.0, 1.0, 1.0};
  double va = 0.0;
  double vb = 0.0;
};

double correction_factor(const Correction &c, int channel, double radius);

LowImage warp_low(const PanoMap &map, int k, const WorkImage &work, double r, int low_w, int low_h,
                  const IRect &full_box, ThreadPool &pool);
void correct_low(LowImage &low, const Correction &c);
bool fit_vignette(const std::vector<LowImage> &low, const std::vector<bool> &placed, int reference, double &a,
                  double &b);
std::vector<std::array<double, 3>> solve_gains(const std::vector<LowImage> &low, const std::vector<bool> &placed,
                                               int reference);
std::vector<std::uint8_t> find_seams(const std::vector<LowImage> &low, const std::vector<bool> &placed, int low_w,
                                     int low_h, ThreadPool &pool);

Raster warp_full(const PanoMap &map, int k, const PanoSource &source, const Correction &c, const IRect &box, int width,
                 int height, ThreadPool &pool);

struct SeamLabels {
  int width = 0;
  int height = 0;
  double r = 1.0;
  std::vector<std::uint8_t> labels;
};

void label_rect(const SeamLabels &seams, const std::vector<const Raster *> &layers, const std::vector<IRect> &boxes,
                const IRect &rect, std::uint8_t *out);

struct BlendOutcome {
  int bands = 0;
  int blended_tiles = 0;
  int corrected_tiles = 0;
};

BlendOutcome blend_layers(std::vector<Raster> &layers, std::vector<MaskPtr> &masks, const std::vector<IRect> &boxes,
                          const SeamLabels &seams, int width, int height, int bands, bool blend, ThreadPool &pool,
                          const std::function<void(double)> &progress);

}

}
