#pragma once

#include "editor/base/tile_grid.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/operators/composite/blend.hpp"

#include <cstdint>

namespace editor {

inline float unorm16(const std::uint8_t *h, const std::uint8_t *l, int c) {
  return static_cast<float>((static_cast<unsigned>(h[c]) << 8) | l[c]) / 65535.0f;
}

inline void store16(std::uint8_t *h, std::uint8_t *l, int c, float v) {
  const unsigned w = static_cast<unsigned>(clamp01(v) * 65535.0f + 0.5f);
  h[c] = static_cast<std::uint8_t>(w >> 8);
  l[c] = static_cast<std::uint8_t>(w & 255u);
}

inline void writable_pair(Raster &raster, Raster &low, int tx, int ty, Tile *&h, Tile *&l) {
  if (!low.tile(tx, ty) && raster.tile(tx, ty)) {
    low.set_tile(tx, ty, raster.tile_ptr(tx, ty));
  }
  h = &raster.writable(tx, ty);
  l = &low.writable(tx, ty);
}

inline void share_missing_low(const Raster &raster, Raster &low, const IRect &rect) {
  if (rect.empty()) {
    return;
  }
  const TileRange tiles = tile_range(rect);
  for (int ty = tiles.ty0; ty <= tiles.ty1; ++ty) {
    for (int tx = tiles.tx0; tx <= tiles.tx1; ++tx) {
      if (!low.tile(tx, ty) && raster.tile(tx, ty)) {
        low.set_tile(tx, ty, raster.tile_ptr(tx, ty));
      }
    }
  }
}

inline void finish_pair(Raster &raster, Raster &low, int tx, int ty) {
  raster.finish(tx, ty);
  const TilePtr &l = low.tile_ptr(tx, ty);
  if (l && update_tile_bounds(*l) && !raster.tile(tx, ty)) {
    low.set_tile(tx, ty, nullptr);
  }
}

}
