#pragma once

#include "editor/adjust.hpp"
#include "editor/layer_mask.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cstring>
#include <memory>

#if defined(__clang__)
#define EDITOR_VECTORIZE_LOOP _Pragma("clang loop vectorize(enable) interleave(enable)")
#else
#define EDITOR_VECTORIZE_LOOP
#endif

namespace editor {
namespace raster_internal {

struct TileSpan {
  int tx = 0;
  int ty = 0;
  IRect sub;
};

namespace {

inline std::vector<TileSpan> spans_of(const Raster &raster, const IRect &rect) {
  std::vector<TileSpan> out;
  IRect r = intersect(rect, raster.canvas());
  if (r.empty()) {
    return out;
  }
  int tx0 = r.x / kTileSize;
  int ty0 = r.y / kTileSize;
  int tx1 = (r.right() - 1) / kTileSize;
  int ty1 = (r.bottom() - 1) / kTileSize;
  out.reserve(static_cast<std::size_t>(tx1 - tx0 + 1) * static_cast<std::size_t>(ty1 - ty0 + 1));
  for (int ty = ty0; ty <= ty1; ++ty) {
    for (int tx = tx0; tx <= tx1; ++tx) {
      out.push_back({tx, ty, intersect(raster.tile_rect(tx, ty), r)});
    }
  }
  return out;
}

inline std::uint8_t *tile_at(Tile &tile, int tx, int ty, int x, int y) {
  return tile.px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride +
         static_cast<std::size_t>(x - tx * kTileSize) * 4;
}

inline const std::uint8_t *tile_at(const Tile &tile, int tx, int ty, int x, int y) {
  return tile.px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride +
         static_cast<std::size_t>(x - tx * kTileSize) * 4;
}

inline IRect absolute_bounds(const Tile &tile, int tx, int ty) {
  IRect b = tile.bounds;
  b.x += tx * kTileSize;
  b.y += ty * kTileSize;
  return b;
}

}

}
}
