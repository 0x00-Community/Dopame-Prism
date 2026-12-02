#pragma once

#include "editor/operators/composite/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace editor {

template <int Sums, class Accumulate, class Emit>
std::vector<std::uint8_t> block_thumbnail(int w, int h, int max, int &out_width, int &out_height, ThreadPool &pool,
                                          Accumulate &&accumulate, Emit &&emit) {
  thumbnail_size(w, h, max, out_width, out_height);
  const int tw = out_width;
  const int th = out_height;
  std::vector<std::uint8_t> out(static_cast<std::size_t>(tw) * static_cast<std::size_t>(th) * 4, 0);
  std::vector<int> xmap(static_cast<std::size_t>(w));
  for (int ox = 0; ox < tw; ++ox) {
    int x0 = static_cast<int>(static_cast<std::int64_t>(ox) * w / tw);
    int x1 = static_cast<int>(static_cast<std::int64_t>(ox + 1) * w / tw);
    for (int x = x0; x < x1; ++x) {
      xmap[static_cast<std::size_t>(x)] = ox;
    }
  }
  pool.parallel_for(static_cast<std::size_t>(th), [&](std::size_t oy_index) {
    int oy = static_cast<int>(oy_index);
    int y0 = static_cast<int>(static_cast<std::int64_t>(oy) * h / th);
    int y1 = static_cast<int>(static_cast<std::int64_t>(oy + 1) * h / th);
    std::vector<std::uint64_t> sums(static_cast<std::size_t>(tw) * Sums, 0);
    accumulate(y0, y1, xmap.data(), sums.data());
    for (int ox = 0; ox < tw; ++ox) {
      int x0 = static_cast<int>(static_cast<std::int64_t>(ox) * w / tw);
      int x1 = static_cast<int>(static_cast<std::int64_t>(ox + 1) * w / tw);
      std::uint64_t count = static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0);
      std::uint8_t *o =
          out.data() + (static_cast<std::size_t>(oy) * static_cast<std::size_t>(tw) + static_cast<std::size_t>(ox)) * 4;
      emit(sums.data() + static_cast<std::size_t>(ox) * Sums, count, o);
    }
  });
  return out;
}

}
