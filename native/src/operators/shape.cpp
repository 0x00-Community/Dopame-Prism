#include "editor/shape.hpp"

#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace editor {

namespace {

constexpr double kPi = 3.14159265358979323846;

SelectionShape outline(const ShapeSpec &s) {
  SelectionShape out;
  out.x = s.x;
  out.y = s.y;
  out.w = s.w;
  out.h = s.h;
  if (s.kind == ShapeLayerKind::Ellipse) {
    out.kind = ShapeKind::Ellipse;
    return out;
  }
  if (s.kind == ShapeLayerKind::Polygon) {
    out.kind = ShapeKind::Polygon;
    const int n = std::clamp(s.sides, 3, 100);
    const int count = s.star > 0.0 ? n * 2 : n;
    const double cx = s.x + s.w / 2.0;
    const double cy = s.y + s.h / 2.0;
    for (int i = 0; i < count; ++i) {
      const double a = -kPi / 2.0 + 2.0 * kPi * i / count;
      const double k = s.star > 0.0 && i % 2 == 1 ? 1.0 - s.star : 1.0;
      out.points.push_back(cx + std::cos(a) * s.w / 2.0 * k);
      out.points.push_back(cy + std::sin(a) * s.h / 2.0 * k);
    }
    return out;
  }
  if (s.kind == ShapeLayerKind::Line) {
    out.kind = ShapeKind::Polygon;
    const double len = std::hypot(s.w, s.h);
    const double nx = len > 0.0 ? -s.h / len * s.weight / 2.0 : 0.0;
    const double ny = len > 0.0 ? s.w / len * s.weight / 2.0 : 0.0;
    const double ex = s.x + s.w;
    const double ey = s.y + s.h;
    out.points = {s.x + nx, s.y + ny, ex + nx, ey + ny, ex - nx, ey - ny, s.x - nx, s.y - ny};
    return out;
  }
  const double r = std::min({s.radius, s.w / 2.0, s.h / 2.0});
  if (s.kind == ShapeLayerKind::Rect || r < 0.5) {
    out.kind = ShapeKind::Rect;
    return out;
  }
  out.kind = ShapeKind::Polygon;
  const int steps = std::clamp(static_cast<int>(std::ceil(r / 2.0)), 4, 32);
  const double cx[4] = {s.x + s.w - r, s.x + s.w - r, s.x + r, s.x + r};
  const double cy[4] = {s.y + r, s.y + s.h - r, s.y + s.h - r, s.y + r};
  for (int corner = 0; corner < 4; ++corner) {
    const double start = -kPi / 2.0 + corner * kPi / 2.0;
    for (int i = 0; i <= steps; ++i) {
      const double a = start + (kPi / 2.0) * i / steps;
      out.points.push_back(cx[corner] + r * std::cos(a));
      out.points.push_back(cy[corner] + r * std::sin(a));
    }
  }
  return out;
}

}

IRect shape_bounds(const ShapeSpec &shape) {
  const double pad = shape.kind == ShapeLayerKind::Line ? shape.weight / 2.0 + 1.0 : 1.0;
  const double x0 = std::min(shape.x, shape.x + shape.w) - pad;
  const double y0 = std::min(shape.y, shape.y + shape.h) - pad;
  const double x1 = std::max(shape.x, shape.x + shape.w) + pad;
  const double y1 = std::max(shape.y, shape.y + shape.h) + pad;
  return {static_cast<int>(std::floor(x0)), static_cast<int>(std::floor(y0)),
          static_cast<int>(std::ceil(x1) - std::floor(x0)), static_cast<int>(std::ceil(y1) - std::floor(y0))};
}

Raster render_shape(const ShapeSpec &shape, int width, int height, ThreadPool &pool) {
  Raster out(width, height);
  const bool line = shape.kind == ShapeLayerKind::Line;
  if (line ? !(shape.weight > 0.0) || !(std::hypot(shape.w, shape.h) > 0.0) : !(shape.w > 0.0) || !(shape.h > 0.0)) {
    return out;
  }
  const Coverage cov = rasterize_shape(outline(shape), true, width, height, pool);
  const int scale = cov.scale;
  TilePtr full;
  std::vector<std::pair<int, int>> partial;
  for (int ty = 0; ty < cov.grid.tiles_y(); ++ty) {
    for (int tx = 0; tx < cov.grid.tiles_x(); ++tx) {
      const MaskTile *t = cov.grid.tile(tx, ty);
      if (!t || t->uniform == 0) {
        continue;
      }
      const IRect r = out.tile_rect(tx, ty);
      if (t->uniform == scale && r.w == kTileSize && r.h == kTileSize) {
        if (!full) {
          full = make_zero_tile();
          for (std::size_t p = 0; p < static_cast<std::size_t>(kTileSize) * kTileSize; ++p) {
            std::uint8_t *px = full->px + p * 4;
            px[0] = shape.fill[0];
            px[1] = shape.fill[1];
            px[2] = shape.fill[2];
            px[3] = 255;
          }
          update_tile_bounds(*full);
        }
        out.set_tile(tx, ty, full);
        continue;
      }
      partial.emplace_back(tx, ty);
    }
  }
  std::vector<TilePtr> tiles(partial.size());
  pool.parallel_for(partial.size(), [&](std::size_t i) {
    const auto [tx, ty] = partial[i];
    const MaskTile *t = cov.grid.tile(tx, ty);
    const IRect r = out.tile_rect(tx, ty);
    TilePtr tile = make_zero_tile();
    for (int y = 0; y < r.h; ++y) {
      for (int x = 0; x < r.w; ++x) {
        const std::size_t p = static_cast<std::size_t>(y) * kTileSize + static_cast<std::size_t>(x);
        const int v = t->uniform >= 0 ? t->uniform : t->px[p];
        if (v <= 0) {
          continue;
        }
        std::uint8_t *px = tile->px + p * 4;
        px[0] = shape.fill[0];
        px[1] = shape.fill[1];
        px[2] = shape.fill[2];
        px[3] = static_cast<std::uint8_t>((std::min(v, scale) * 255 + scale / 2) / scale);
      }
    }
    if (!update_tile_bounds(*tile)) {
      tiles[i] = std::move(tile);
    }
  });
  for (std::size_t i = 0; i < partial.size(); ++i) {
    if (tiles[i]) {
      out.set_tile(partial[i].first, partial[i].second, std::move(tiles[i]));
    }
  }
  return out;
}

}
