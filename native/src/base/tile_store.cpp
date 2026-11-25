#include "editor/base/tile_store.hpp"

#include "editor/base/memory.hpp"

#include <algorithm>
#include <cstring>
#include <memory>

namespace editor {

namespace {

constexpr std::uint64_t kUniformYes = std::uint64_t{1} << 32;
constexpr std::uint64_t kUniformNo = std::uint64_t{2} << 32;
constexpr IRect kWholeTile{0, 0, kTileSize, kTileSize};

}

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

void mark_uniform(const Tile &tile, const Rgba8 &color) {
  std::uint32_t word = 0;
  std::memcpy(&word, color.data(), 4);
  tile.uniform.store(kUniformYes | word, std::memory_order_relaxed);
}

bool span_uniform(const std::uint8_t *px, std::size_t stride, int w, int h, int bpp, std::uint8_t *out) {
  if (w <= 0 || h <= 0) {
    return false;
  }
  std::memcpy(out, px, static_cast<std::size_t>(bpp));
  std::uint8_t pattern[kTileStride];
  for (std::size_t i = 0; i < kTileStride; ++i) {
    pattern[i] = out[i % static_cast<std::size_t>(bpp)];
  }
  const std::size_t row_bytes = static_cast<std::size_t>(w) * static_cast<std::size_t>(bpp);
  for (int y = 0; y < h; ++y) {
    const std::uint8_t *row = px + static_cast<std::size_t>(y) * stride;
    for (std::size_t i = 0; i < row_bytes; i += kTileStride) {
      if (std::memcmp(row + i, pattern, std::min(kTileStride, row_bytes - i)) != 0) {
        return false;
      }
    }
  }
  return true;
}

bool tile_uniform(const Tile *tile, const IRect &local, Rgba8 &out) {
  if (!tile) {
    out = {0, 0, 0, 0};
    return true;
  }
  const std::uint64_t state = tile->uniform.load(std::memory_order_relaxed);
  if ((state & ~std::uint64_t{0xffffffff}) == kUniformYes) {
    const auto word = static_cast<std::uint32_t>(state);
    std::memcpy(out.data(), &word, 4);
    return true;
  }
  const bool whole = local == kWholeTile;
  if (whole && state == kUniformNo) {
    return false;
  }
  const IRect inside = intersect(tile->bounds, local);
  bool uniform = false;
  if (inside.empty() || inside == local) {
    const std::uint8_t *origin =
        tile->px + (static_cast<std::size_t>(local.y) * kTileSize + static_cast<std::size_t>(local.x)) * 4;
    uniform = span_uniform(origin, kTileStride, local.w, local.h, 4, out.data());
  }
  if (whole) {
    if (uniform) {
      mark_uniform(*tile, out);
    } else {
      tile->uniform.store(kUniformNo, std::memory_order_relaxed);
    }
  }
  return uniform;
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
  slot->uniform.store(0, std::memory_order_relaxed);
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
