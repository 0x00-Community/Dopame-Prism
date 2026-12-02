#pragma once

#include "editor/base/geometry.hpp"
#include "editor/operators/segment/quick_select.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;

struct GrabCutTuning {
  int components = 5;
  int iterations = 5;
  float gamma = 50.0f;
  std::size_t work_px = 65536;
  int margin_min = 16;
  float margin_frac = 0.15f;
  int band = 2;
  bool refine = true;
  float keep_island = 0.05f;
  float fill_hole = 0.01f;
  int cut_block = 256;
  int cut_overlap = 32;
  float centre_sigma = 0.35f;
  float barrier = 0.45f;
  float hysteresis = 0.3f;
};

struct SegmentStats {
  double read_ms = 0.0;
  double model_ms = 0.0;
  double cut_ms = 0.0;
  double refine_ms = 0.0;
  double tile_ms = 0.0;
  double band_cut_ms = 0.0;
  int step = 1;
  int iterations = 0;
  std::size_t nodes = 0;
  std::size_t band_nodes = 0;
  std::size_t band_tiles = 0;
  std::size_t band_pieces = 0;
};

struct SegmentResult {
  IRect rect;
  std::vector<std::uint8_t> cover;
};

struct ObjectSeed {
  IRect box;
  std::vector<double> polygon;
};

enum class SubjectBackend : std::uint8_t { Classic, Model };

struct SubjectPrior {
  int w = 0;
  int h = 0;
  std::vector<float> fg;
};

bool object_select(const RgbaReader &read, int width, int height, const ObjectSeed &seed, bool hard_edge,
                   ThreadPool &pool, SegmentResult &out, SegmentStats *stats = nullptr,
                   const GrabCutTuning &tuning = {});
std::vector<float> subject_seed_score(const RgbaReader &read, int width, int height, ThreadPool &pool, int &work_w,
                                      int &work_h, const GrabCutTuning &tuning = {});
bool subject_select(const RgbaReader &read, int width, int height, SubjectBackend backend,
                    const SubjectPrior *prior, bool hard_edge, ThreadPool &pool, SegmentResult &out,
                    SegmentStats *stats = nullptr, const GrabCutTuning &tuning = {});

}
