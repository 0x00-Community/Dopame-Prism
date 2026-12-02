#include "editor/operators/selection/selection.hpp"

#include "editor/operators/composite/raster_ops.hpp"

#include "editor/base/sha256.hpp"
#include "editor/base/tile_grid.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>

#include "selection_internal.hpp"

namespace editor {

using namespace selection_internal;

namespace {

MaskTilePtr shared_uniform_tile(std::uint8_t value) {
  static std::mutex mutex;
  static std::array<MaskTilePtr, 256> tiles;
  std::lock_guard<std::mutex> lock(mutex);
  MaskTilePtr &slot = tiles[value];
  if (!slot) {
    auto tile = std::make_shared<MaskTile>();
    std::memset(tile->px, value, kMaskTilePixels);
    tile->bounds = value != 0 ? IRect{0, 0, kTileSize, kTileSize} : IRect{};
    tile->uniform = value;
    tile->digest = sha256(tile->px, kMaskTilePixels);
    tile->digest_valid = true;
    slot = std::move(tile);
  }
  return slot;
}

}

namespace selection_internal {

MaskTilePtr uniform_tile(std::uint8_t value, const IRect &local) {
  if (value == 0) {
    return nullptr;
  }
  if (complete_tile(local)) {
    return value == 255 ? full_mask_tile() : shared_uniform_tile(value);
  }
  auto tile = new_mask_tile();
  for (int y = local.y; y < local.bottom(); ++y) {
    std::memset(tile->px + static_cast<std::size_t>(y) * kTileSize + static_cast<std::size_t>(local.x), value,
                static_cast<std::size_t>(local.w));
  }
  return finish_mask_tile(std::move(tile), local);
}

std::vector<std::size_t> tiles_in(const Mask &grid, const IRect &rect) {
  std::vector<std::size_t> out;
  IRect r = intersect(rect, grid.canvas());
  if (r.empty()) {
    return out;
  }
  for_each_tile(tile_range(r), [&](int tx, int ty) {
    out.push_back(static_cast<std::size_t>(ty) * static_cast<std::size_t>(grid.tiles_x()) +
                  static_cast<std::size_t>(tx));
  });
  return out;
}

void fill_rect(Mask &grid, const IRect &rect, std::uint8_t value, ThreadPool &pool) {
  IRect r = intersect(rect, grid.canvas());
  std::vector<std::size_t> list = tiles_in(grid, r);
  pool.parallel_for(list.size(), [&](std::size_t k) {
    int tx = static_cast<int>(list[k] % static_cast<std::size_t>(grid.tiles_x()));
    int ty = static_cast<int>(list[k] / static_cast<std::size_t>(grid.tiles_x()));
    IRect tr = grid.tile_rect(tx, ty);
    IRect sub = intersect(tr, r);
    if (sub == tr) {
      grid.set_tile(tx, ty, uniform_tile(value, local_of(tr, tx, ty)));
      return;
    }
    auto tile = new_mask_tile();
    IRect l = local_of(sub, tx, ty);
    for (int y = l.y; y < l.bottom(); ++y) {
      std::memset(tile->px + static_cast<std::size_t>(y) * kTileSize + static_cast<std::size_t>(l.x), value,
                  static_cast<std::size_t>(l.w));
    }
    grid.set_tile(tx, ty, finish_mask_tile(std::move(tile), local_of(tr, tx, ty)));
  });
}

}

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

MaskTilePtr full_mask_tile() {
  static const MaskTilePtr tile = [] {
    auto t = std::make_shared<MaskTile>();
    std::memset(t->px, 255, kMaskTilePixels);
    t->bounds = {0, 0, kTileSize, kTileSize};
    t->uniform = 255;
    t->digest = sha256(t->px, kMaskTilePixels);
    t->digest_valid = true;
    return MaskTilePtr(std::move(t));
  }();
  return tile;
}

MaskTilePtr uniform_mask_tile(std::uint8_t value) {
  return value == 255 ? full_mask_tile() : shared_uniform_tile(value);
}

MaskTilePtr finish_mask_tile(std::shared_ptr<MaskTile> tile, const IRect &local, std::uint8_t null_value) {
  int x0 = kTileSize;
  int x1 = -1;
  int y0 = kTileSize;
  int y1 = -1;
  const std::size_t origin = static_cast<std::size_t>(local.y) * kTileSize + static_cast<std::size_t>(local.x);
  const std::uint8_t first = tile->px[origin];
  bool uniform = true;
  for (int y = local.y; y < local.bottom(); ++y) {
    const std::uint8_t *row = tile->px + static_cast<std::size_t>(y) * kTileSize;
    int lo = -1;
    int hi = -1;
    for (int x = local.x; x < local.right(); ++x) {
      if (row[x] != first) {
        uniform = false;
      }
      if (row[x] != 0) {
        if (lo < 0) {
          lo = x;
        }
        hi = x;
      }
    }
    if (lo >= 0) {
      x0 = std::min(x0, lo);
      x1 = std::max(x1, hi);
      y0 = std::min(y0, y);
      y1 = y;
    }
  }
  if (uniform && first == null_value) {
    return nullptr;
  }
  if (x1 < 0) {
    if (complete_tile(local)) {
      return shared_uniform_tile(0);
    }
    tile->bounds = {};
    tile->uniform = 0;
    return tile;
  }
  if (uniform && first == 255 && complete_tile(local)) {
    return full_mask_tile();
  }
  tile->bounds = {x0, y0, x1 - x0 + 1, y1 - y0 + 1};
  tile->uniform = uniform ? first : -1;
  return tile;
}

}
