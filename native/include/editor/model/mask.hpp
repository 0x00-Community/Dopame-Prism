#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace editor {

constexpr std::size_t kMaskTilePixels = static_cast<std::size_t>(kTileSize) * kTileSize;

struct MaskTile {
  std::uint8_t px[kMaskTilePixels];
  IRect bounds;
  int uniform = -1;
  mutable std::array<std::uint8_t, 32> digest{};
  mutable bool digest_valid = false;
};

using MaskTilePtr = std::shared_ptr<const MaskTile>;

class Mask {
public:
  Mask() = default;
  Mask(int width, int height);

  int width() const { return width_; }
  int height() const { return height_; }
  int tiles_x() const { return tiles_x_; }
  int tiles_y() const { return tiles_y_; }
  std::size_t tile_count() const { return tiles_.size(); }
  IRect canvas() const { return {0, 0, width_, height_}; }
  IRect tile_rect(int tx, int ty) const;

  const MaskTile *tile(int tx, int ty) const { return tiles_[index(tx, ty)].get(); }
  const MaskTilePtr &tile_ptr(int tx, int ty) const { return tiles_[index(tx, ty)]; }
  void set_tile(int tx, int ty, MaskTilePtr tile) { tiles_[index(tx, ty)] = std::move(tile); }
  bool full(int tx, int ty) const {
    const MaskTile *t = tile(tx, ty);
    return t && t->uniform == 255;
  }

  bool empty() const;
  IRect bounds() const;
  std::uint8_t at(int x, int y) const;

private:
  std::size_t index(int tx, int ty) const {
    return static_cast<std::size_t>(ty) * static_cast<std::size_t>(tiles_x_) + static_cast<std::size_t>(tx);
  }

  int width_ = 0;
  int height_ = 0;
  int tiles_x_ = 0;
  int tiles_y_ = 0;
  std::vector<MaskTilePtr> tiles_;
};

using SelectionPtr = std::shared_ptr<const Mask>;
using MaskPtr = std::shared_ptr<const Mask>;

inline const std::uint8_t *mask_row(const MaskTile &tile, int local_x, int local_y) {
  return tile.px + static_cast<std::size_t>(local_y) * kTileSize + static_cast<std::size_t>(local_x);
}

inline IRect mask_tile_bounds(const MaskTile &tile, int tx, int ty) {
  IRect b = tile.bounds;
  b.x += tx * kTileSize;
  b.y += ty * kTileSize;
  return b;
}

}
