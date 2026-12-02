#include "editor/operators/geometry/rotate.hpp"

#include "editor/base/tile_grid.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace editor {

namespace {

inline void source_of(Rotation r, int w, int h, int ox, int oy, int &sx, int &sy) {
  switch (r) {
  case Rotation::Cw90:
    sx = oy;
    sy = h - 1 - ox;
    break;
  case Rotation::Ccw90:
    sx = w - 1 - oy;
    sy = ox;
    break;
  case Rotation::R180:
    sx = w - 1 - ox;
    sy = h - 1 - oy;
    break;
  case Rotation::FlipH:
    sx = w - 1 - ox;
    sy = oy;
    break;
  case Rotation::FlipV:
    sx = ox;
    sy = h - 1 - oy;
    break;
  }
}

}

bool parse_rotation(const std::string &name, Rotation &out) {
  if (name == "cw90") {
    out = Rotation::Cw90;
  } else if (name == "ccw90") {
    out = Rotation::Ccw90;
  } else if (name == "180") {
    out = Rotation::R180;
  } else if (name == "flip_h") {
    out = Rotation::FlipH;
  } else if (name == "flip_v") {
    out = Rotation::FlipV;
  } else {
    return false;
  }
  return true;
}

void rotated_size(Rotation r, int width, int height, int &out_width, int &out_height) {
  const bool quarter = r == Rotation::Cw90 || r == Rotation::Ccw90;
  out_width = quarter ? height : width;
  out_height = quarter ? width : height;
}

void rotate_point(Rotation r, int width, int height, double x, double y, double &ox, double &oy) {
  switch (r) {
  case Rotation::Cw90:
    ox = height - y;
    oy = x;
    break;
  case Rotation::Ccw90:
    ox = y;
    oy = width - x;
    break;
  case Rotation::R180:
    ox = width - x;
    oy = height - y;
    break;
  case Rotation::FlipH:
    ox = width - x;
    oy = y;
    break;
  case Rotation::FlipV:
    ox = x;
    oy = height - y;
    break;
  }
}

IRect rotate_rect(Rotation r, int width, int height, const IRect &rect) {
  if (rect.empty()) {
    return {};
  }
  double ax = 0, ay = 0, bx = 0, by = 0;
  rotate_point(r, width, height, rect.x, rect.y, ax, ay);
  rotate_point(r, width, height, rect.right(), rect.bottom(), bx, by);
  const int x0 = static_cast<int>(std::min(ax, bx));
  const int y0 = static_cast<int>(std::min(ay, by));
  return {x0, y0, static_cast<int>(std::max(ax, bx)) - x0, static_cast<int>(std::max(ay, by)) - y0};
}

Raster rotate_raster(const Raster &src, Rotation r, ThreadPool &pool) {
  const int w = src.width();
  const int h = src.height();
  int ow = 0;
  int oh = 0;
  rotated_size(r, w, h, ow, oh);
  Raster out(ow, oh);
  const IRect bounds = rotate_rect(r, w, h, src.bounds());
  if (bounds.empty()) {
    return out;
  }
  const TileRange tiles = tile_range(bounds);
  parallel_tiles(pool, tiles, [&](int tx, int ty, std::size_t) {
    const IRect part = intersect(out.tile_rect(tx, ty), bounds);
    if (part.empty()) {
      return;
    }
    TilePtr tile = make_zero_tile();
    for (int y = part.y; y < part.bottom(); ++y) {
      std::uint8_t *row = tile->px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride;
      for (int x = part.x; x < part.right(); ++x) {
        int sx = 0;
        int sy = 0;
        source_of(r, w, h, x, y, sx, sy);
        const Tile *s = src.tile(sx / kTileSize, sy / kTileSize);
        if (!s) {
          continue;
        }
        std::memcpy(row + static_cast<std::size_t>(x - tx * kTileSize) * 4,
                    s->px + static_cast<std::size_t>(sy % kTileSize) * kTileStride +
                        static_cast<std::size_t>(sx % kTileSize) * 4,
                    4);
      }
    }
    if (!update_tile_bounds(*tile)) {
      out.set_tile(tx, ty, std::move(tile));
    }
  });
  return out;
}

MaskPtr rotate_mask(const Mask &src, std::uint8_t value, Rotation r, ThreadPool &pool) {
  const int w = src.width();
  const int h = src.height();
  int ow = 0;
  int oh = 0;
  rotated_size(r, w, h, ow, oh);
  const IRect stored = stored_bounds(src);
  const IRect at = rotate_rect(r, w, h, stored);
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(std::max(at.w, 0)) *
                                  static_cast<std::size_t>(std::max(at.h, 0)));
  pool.parallel_for(static_cast<std::size_t>(std::max(at.h, 0)), [&](std::size_t row) {
    const int y = at.y + static_cast<int>(row);
    for (int x = at.x; x < at.right(); ++x) {
      int sx = 0;
      int sy = 0;
      source_of(r, w, h, x, y, sx, sy);
      bytes[row * static_cast<std::size_t>(at.w) + static_cast<std::size_t>(x - at.x)] =
          src.tile(sx / kTileSize, sy / kTileSize) ? src.at(sx, sy) : value;
    }
  });
  return mask_from_bytes(ow, oh, value, at, bytes.data(), static_cast<std::size_t>(std::max(at.w, 0)), pool);
}

std::vector<Rotation> orientation_rotations(int orientation) {
  switch (orientation) {
  case 2:
    return {Rotation::FlipH};
  case 3:
    return {Rotation::R180};
  case 4:
    return {Rotation::FlipV};
  case 5:
    return {Rotation::Cw90, Rotation::FlipH};
  case 6:
    return {Rotation::Cw90};
  case 7:
    return {Rotation::Cw90, Rotation::FlipV};
  case 8:
    return {Rotation::Ccw90};
  default:
    return {};
  }
}

Raster orient_raster(Raster src, int orientation, ThreadPool &pool) {
  for (Rotation r : orientation_rotations(orientation)) {
    src = rotate_raster(src, r, pool);
  }
  return src;
}

}
