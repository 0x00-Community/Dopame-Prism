#pragma once

#include "editor/layer_mask.hpp"

#include <algorithm>
#include <cstring>
#include <memory>

namespace editor {
namespace mask_internal {

inline IRect local_of(const IRect &r, int tx, int ty) { return {r.x - tx * kTileSize, r.y - ty * kTileSize, r.w, r.h}; }

inline bool complete(const IRect &local) { return local.w == kTileSize && local.h == kTileSize; }

inline std::shared_ptr<MaskTile> blank_tile(std::uint8_t value, const IRect &local) {
  auto tile = std::make_shared<MaskTile>();
  std::memset(tile->px, 0, kMaskTilePixels);
  for (int y = local.y; y < local.bottom(); ++y) {
    std::memset(tile->px + static_cast<std::size_t>(y) * kTileSize + static_cast<std::size_t>(local.x), value,
                static_cast<std::size_t>(local.w));
  }
  tile->bounds = {};
  return tile;
}

inline void tile_xy(const Mask &grid, std::size_t i, int &tx, int &ty) {
  tx = static_cast<int>(i % static_cast<std::size_t>(grid.tiles_x()));
  ty = static_cast<int>(i / static_cast<std::size_t>(grid.tiles_x()));
}

inline bool any_stored(const Mask &grid, const IRect &rect) {
  IRect r = intersect(rect, grid.canvas());
  if (r.empty()) {
    return false;
  }
  for (int ty = r.y / kTileSize; ty <= (r.bottom() - 1) / kTileSize; ++ty) {
    for (int tx = r.x / kTileSize; tx <= (r.right() - 1) / kTileSize; ++tx) {
      if (grid.tile(tx, ty)) {
        return true;
      }
    }
  }
  return false;
}

inline void read_row(const Mask &grid, std::uint8_t value, int y, int x0, int x1, std::uint8_t *out) {
  if (y < 0 || y >= grid.height()) {
    std::memset(out, value, static_cast<std::size_t>(x1 - x0 + 1));
    return;
  }
  int x = x0;
  while (x <= x1) {
    if (x < 0 || x >= grid.width()) {
      out[x - x0] = value;
      ++x;
      continue;
    }
    int tx = x / kTileSize;
    int end = std::min(x1, std::min(grid.width() - 1, tx * kTileSize + kTileSize - 1));
    const MaskTile *t = grid.tile(tx, y / kTileSize);
    if (t) {
      std::memcpy(out + (x - x0), mask_row(*t, x - tx * kTileSize, y % kTileSize),
                  static_cast<std::size_t>(end - x + 1));
    } else {
      std::memset(out + (x - x0), value, static_cast<std::size_t>(end - x + 1));
    }
    x = end + 1;
  }
}

}
}
