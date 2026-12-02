#include "editor/model/mask.hpp"

namespace editor {

Mask::Mask(int width, int height)
    : width_(width), height_(height), tiles_x_((width + kTileSize - 1) / kTileSize),
      tiles_y_((height + kTileSize - 1) / kTileSize) {
  tiles_.resize(static_cast<std::size_t>(tiles_x_) * static_cast<std::size_t>(tiles_y_));
}

IRect Mask::tile_rect(int tx, int ty) const {
  return intersect({tx * kTileSize, ty * kTileSize, kTileSize, kTileSize}, canvas());
}

bool Mask::empty() const {
  for (const MaskTilePtr &t : tiles_) {
    if (t) {
      return false;
    }
  }
  return true;
}

IRect Mask::bounds() const {
  IRect out;
  for (int ty = 0; ty < tiles_y_; ++ty) {
    for (int tx = 0; tx < tiles_x_; ++tx) {
      if (const MaskTile *t = tile(tx, ty)) {
        out = unite(out, mask_tile_bounds(*t, tx, ty));
      }
    }
  }
  return out;
}

std::uint8_t Mask::at(int x, int y) const {
  if (x < 0 || y < 0 || x >= width_ || y >= height_) {
    return 0;
  }
  const MaskTile *t = tile(x / kTileSize, y / kTileSize);
  return t ? *mask_row(*t, x % kTileSize, y % kTileSize) : 0;
}

}
