#pragma once

#include "editor/base/geometry.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace editor {

constexpr int kTileSize = 256;
constexpr std::size_t kTileStride = static_cast<std::size_t>(kTileSize) * 4;
constexpr std::size_t kTileBytes = kTileStride * kTileSize;

struct TileBlockFree {
  void operator()(std::uint8_t *block) const;
};

struct Tile {
  Tile();
  Tile(const Tile &) = delete;
  Tile &operator=(const Tile &) = delete;

private:
  std::unique_ptr<std::uint8_t, TileBlockFree> block_;

public:
  std::uint8_t *const px;
  IRect bounds;
  mutable std::array<std::uint8_t, 32> digest{};
  mutable bool digest_valid = false;
  mutable std::atomic<std::uint64_t> uniform{0};
};

using TilePtr = std::shared_ptr<Tile>;

TilePtr make_zero_tile();
TilePtr clone_tile(const Tile &src);
bool update_tile_bounds(Tile &tile);
void mark_uniform(const Tile &tile, const Rgba8 &color);
bool tile_uniform(const Tile *tile, const IRect &local, Rgba8 &out);
bool span_uniform(const std::uint8_t *px, std::size_t stride, int w, int h, int bpp, std::uint8_t *out);

class Raster {
public:
  Raster() = default;
  Raster(int width, int height);

  int width() const { return width_; }
  int height() const { return height_; }
  int tiles_x() const { return tiles_x_; }
  int tiles_y() const { return tiles_y_; }
  std::size_t tile_count() const { return tiles_.size(); }
  IRect canvas() const { return {0, 0, width_, height_}; }
  IRect tile_rect(int tx, int ty) const;

  const Tile *tile(int tx, int ty) const { return tiles_[index(tx, ty)].get(); }
  const TilePtr &tile_ptr(int tx, int ty) const { return tiles_[index(tx, ty)]; }
  void set_tile(int tx, int ty, TilePtr tile) { tiles_[index(tx, ty)] = std::move(tile); }
  Tile &writable(int tx, int ty);
  void finish(int tx, int ty);

  IRect bounds() const;
  bool shares_tile(const Raster &other, int tx, int ty) const {
    return tiles_[index(tx, ty)] == other.tiles_[index(tx, ty)];
  }
  const std::uint8_t *pixel(int x, int y) const;

private:
  std::size_t index(int tx, int ty) const {
    return static_cast<std::size_t>(ty) * static_cast<std::size_t>(tiles_x_) + static_cast<std::size_t>(tx);
  }

  int width_ = 0;
  int height_ = 0;
  int tiles_x_ = 0;
  int tiles_y_ = 0;
  std::vector<TilePtr> tiles_;
};

}
