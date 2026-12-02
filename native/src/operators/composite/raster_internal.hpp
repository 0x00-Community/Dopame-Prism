#pragma once

#include "editor/base/tile_grid.hpp"
#include "editor/operators/adjust/adjust.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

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

inline std::vector<TileSpan> spans_of(const Raster &raster, const IRect &rect) {
  std::vector<TileSpan> out;
  IRect r = intersect(rect, raster.canvas());
  if (r.empty()) {
    return out;
  }
  const TileRange tiles = tile_range(r);
  out.reserve(tiles.count());
  for_each_tile(tiles, [&](int tx, int ty) { out.push_back({tx, ty, intersect(raster.tile_rect(tx, ty), r)}); });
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
