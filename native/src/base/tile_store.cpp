#include "editor/base/tile_store.hpp"

#include "editor/base/memory.hpp"

#include <cstring>
#include <memory>

namespace editor {

void TileBlockFree::operator()(std::uint8_t *block) const { cached_block_free(block, kTileBytes); }

Tile::Tile() : block_(static_cast<std::uint8_t *>(cached_block_alloc(kTileBytes))), px(block_.get()) {}

TilePtr make_zero_tile() {
  TilePtr tile = std::make_shared<Tile>();
  std::memset(tile->px, 0, kTileBytes);
  tile->bounds = {};
  return tile;
}

TilePtr clone_tile(const Tile &src) {
  TilePtr tile = std::make_shared<Tile>();
  std::memcpy(tile->px, src.px, kTileBytes);
  tile->bounds = src.bounds;
  return tile;
}

bool update_tile_bounds(Tile &tile) {
  int x0 = kTileSize;
  int x1 = -1;
  int y0 = kTileSize;
  int y1 = -1;
  bool any_byte = false;
  for (int y = 0; y < kTileSize; ++y) {
    const std::uint8_t *row = tile.px + static_cast<std::size_t>(y) * kTileStride;
    std::uint64_t acc = 0;
    for (std::size_t i = 0; i < kTileStride; i += 8) {
      std::uint64_t word;
      std::memcpy(&word, row + i, 8);
      acc |= word;
    }
    if (acc == 0) {
      continue;
    }
    any_byte = true;
    int first = -1;
    for (int x = 0; x < kTileSize; ++x) {
      if (row[x * 4 + 3] != 0) {
        first = x;
        break;
      }
    }
    if (first < 0) {
      continue;
    }
    int last = first;
    for (int x = kTileSize - 1; x > first; --x) {
      if (row[x * 4 + 3] != 0) {
        last = x;
        break;
      }
    }
    x0 = std::min(x0, first);
    x1 = std::max(x1, last);
    y0 = std::min(y0, y);
    y1 = y;
  }
  tile.bounds = x1 < 0 ? IRect{} : IRect{x0, y0, x1 - x0 + 1, y1 - y0 + 1};
  return !any_byte;
}

Raster::Raster(int width, int height)
    : width_(width), height_(height), tiles_x_((width + kTileSize - 1) / kTileSize),
      tiles_y_((height + kTileSize - 1) / kTileSize) {
  tiles_.resize(static_cast<std::size_t>(tiles_x_) * static_cast<std::size_t>(tiles_y_));
}

IRect Raster::tile_rect(int tx, int ty) const {
  return intersect({tx * kTileSize, ty * kTileSize, kTileSize, kTileSize}, canvas());
}

Tile &Raster::writable(int tx, int ty) {
  TilePtr &slot = tiles_[index(tx, ty)];
  if (!slot) {
    slot = make_zero_tile();
  } else if (slot.use_count() > 1) {
    slot = clone_tile(*slot);
  }
  slot->digest_valid = false;
  return *slot;
}

void Raster::finish(int tx, int ty) {
  TilePtr &slot = tiles_[index(tx, ty)];
  if (slot && update_tile_bounds(*slot)) {
    slot.reset();
  }
}

IRect Raster::bounds() const {
  IRect out;
  for (int ty = 0; ty < tiles_y_; ++ty) {
    for (int tx = 0; tx < tiles_x_; ++tx) {
      const Tile *t = tile(tx, ty);
      if (t && !t->bounds.empty()) {
        IRect b = t->bounds;
        b.x += tx * kTileSize;
        b.y += ty * kTileSize;
        out = unite(out, b);
      }
    }
  }
  return out;
}

const std::uint8_t *Raster::pixel(int x, int y) const {
  const Tile *t = tile(x / kTileSize, y / kTileSize);
  if (!t) {
    return nullptr;
  }
  return t->px + static_cast<std::size_t>(y % kTileSize) * kTileStride + static_cast<std::size_t>(x % kTileSize) * 4;
}

}
