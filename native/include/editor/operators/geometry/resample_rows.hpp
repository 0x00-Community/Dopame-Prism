#pragma once

#include "editor/operators/geometry/resize.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <vector>

namespace editor {

class ThreadPool;

class RowResamplerF32 {
public:
  using Source = std::function<void(int y, int rows, std::uint16_t *rgba)>;
  enum class Output { Straight, Premultiplied };

  RowResamplerF32(int src_w, int src_h, int dst_w, int dst_h, Resample mode, Source source, ThreadPool &pool);
  void read(int y, int rows, float *rgba, Output output = Output::Straight);
  std::size_t peak_bytes() const { return peak_; }
  bool gathers() const { return !scatter_; }

private:
  int load_band();
  void gather_to(int last);
  void scatter_to(int last, int from);
  void account();

  int src_w_;
  int src_h_;
  int dst_w_;
  int dst_h_;
  ResampleTaps ax_;
  ResampleTaps ay_;
  std::vector<int> keep_from_;
  bool scatter_ = false;
  int band_rows_ = 64;
  Source source_;
  ThreadPool &pool_;
  std::vector<std::uint16_t> band_;
  std::vector<double> filtered_;
  std::deque<std::vector<double>> rows_;
  std::map<int, std::vector<double>> open_;
  int first_ = 0;
  int next_ = 0;
  int last_read_ = -1;
  std::size_t peak_ = 0;
};

}
