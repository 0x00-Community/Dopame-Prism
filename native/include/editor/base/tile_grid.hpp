#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <cstddef>

namespace editor {

struct TileRange {
  int tx0 = 0;
  int ty0 = 0;
  int tx1 = -1;
  int ty1 = -1;

  int width() const { return tx1 - tx0 + 1; }
  int height() const { return ty1 - ty0 + 1; }
  std::size_t count() const {
    return width() <= 0 || height() <= 0 ? 0 : static_cast<std::size_t>(width()) * static_cast<std::size_t>(height());
  }
};

inline TileRange tile_range(const IRect &r) {
  return {r.x / kTileSize, r.y / kTileSize, (r.right() - 1) / kTileSize, (r.bottom() - 1) / kTileSize};
}

inline IRect local_of(const IRect &r, int tx, int ty) { return {r.x - tx * kTileSize, r.y - ty * kTileSize, r.w, r.h}; }

inline bool complete_tile(const IRect &local) { return local.w == kTileSize && local.h == kTileSize; }

template <typename Fn> void for_each_tile(const TileRange &range, Fn &&fn) {
  for (int ty = range.ty0; ty <= range.ty1; ++ty) {
    for (int tx = range.tx0; tx <= range.tx1; ++tx) {
      fn(tx, ty);
    }
  }
}

template <typename Fn> void parallel_tiles(ThreadPool &pool, const TileRange &range, Fn &&fn) {
  const int w = range.width();
  pool.parallel_for(range.count(), [&](std::size_t i) {
    fn(range.tx0 + static_cast<int>(i % static_cast<std::size_t>(w)),
       range.ty0 + static_cast<int>(i / static_cast<std::size_t>(w)), i);
  });
}

}
