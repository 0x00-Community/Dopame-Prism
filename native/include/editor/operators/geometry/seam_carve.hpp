#pragma once

#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;

struct RgbaImage {
  int w = 0;
  int h = 0;
  std::vector<std::uint8_t> px;
};

class SeamCarver {
public:
  explicit SeamCarver(const RgbaImage &image, ThreadPool *pool = nullptr, const std::vector<float> *bias = nullptr);

  int width() const { return cw_; }
  int height() const { return h_; }
  std::vector<int> seam() const;
  void remove(const std::vector<int> &seam);
  int source(int x, int y) const;
  RgbaImage gather(const RgbaImage &image) const;
  std::vector<float> costs() const;

private:
  std::size_t row(int y) const;
  float energy_at(int x, int y) const;
  float cell(int x, int y, int &pick) const;
  void near_seam(const std::vector<int> &seam, int y, int &lo, int &hi) const;

  ThreadPool *pool_ = nullptr;
  int w_ = 0;
  int h_ = 0;
  int cw_ = 0;
  std::vector<int> off_;
  std::vector<int> idx_;
  std::vector<float> lum_;
  std::vector<float> energy_;
  std::vector<float> cost_;
  std::vector<float> bias_;
};

RgbaImage seam_carve(const RgbaImage &src, int width, int height, ThreadPool *pool = nullptr);

struct CarveOptions {
  std::vector<std::uint8_t> protect;
  bool skin = false;
  double amount = 1.0;
};

std::vector<std::uint8_t> skin_tones(const RgbaImage &image);
RgbaImage seam_carve_protected(const RgbaImage &src, int width, int height, const std::vector<std::uint8_t> &keep,
                               ThreadPool *pool = nullptr);
RgbaImage content_aware_scale(const RgbaImage &src, int width, int height, const CarveOptions &options,
                              ThreadPool &pool);

}
