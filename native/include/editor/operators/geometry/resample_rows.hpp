#pragma once

#include "editor/operators/geometry/resize.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

namespace editor {

class ThreadPool;

class RowResamplerF32 {
public:
  using Source = std::function<void(int y, int rows, std::uint16_t *rgba)>;

  RowResamplerF32(int src_w, int src_h, int dst_w, int dst_h, Resample mode, Source source, ThreadPool &pool);
  void read(int y, int rows, float *rgba);
  std::size_t peak_bytes() const { return peak_; }

private:
  void fill_to(int last);

  int src_w_;
  int src_h_;
  int dst_w_;
  int dst_h_;
  ResampleAxis ax_;
  ResampleAxis ay_;
  Source source_;
  ThreadPool &pool_;
  std::deque<std::vector<float>> rows_;
  std::vector<std::uint16_t> band_;
  int first_ = 0;
  int next_ = 0;
  int last_read_ = -1;
  std::size_t peak_ = 0;
};

}
