#include "editor/fill_layer.hpp"

#include "editor/raster_ops.hpp"
#include "editor/thread_pool.hpp"

namespace editor {

Raster render_fill_layer(const FillLayerSpec &spec, int width, int height, ThreadPool &pool) {
  Raster out(width, height);
  if (spec.kind == FillLayerKind::Solid) {
    fill_raw(out, Rgba8{spec.color[0], spec.color[1], spec.color[2], 255});
    return out;
  }
  const IRect canvas{0, 0, width, height};
  const GradientLine line = gradient_line(spec.gradient, canvas);
  const std::size_t count = static_cast<std::size_t>(out.tiles_x()) * static_cast<std::size_t>(out.tiles_y());
  std::vector<TilePtr> tiles(count);
  pool.parallel_for(count, [&](std::size_t i) {
    const int tx = static_cast<int>(i % static_cast<std::size_t>(out.tiles_x()));
    const int ty = static_cast<int>(i / static_cast<std::size_t>(out.tiles_x()));
    const IRect r = out.tile_rect(tx, ty);
    TilePtr tile = make_zero_tile();
    for (int y = r.y; y < r.bottom(); ++y) {
      std::uint8_t *row = tile->px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride;
      for (int x = r.x; x < r.right(); ++x) {
        const double t = gradient_at(line, x + 0.5, y + 0.5);
        std::uint8_t *p = row + static_cast<std::size_t>(x - tx * kTileSize) * 4;
        for (int c = 0; c < 3; ++c) {
          const float a = unorm8(spec.gradient.from[static_cast<std::size_t>(c)]);
          const float b = unorm8(spec.gradient.to[static_cast<std::size_t>(c)]);
          p[c] = quantize8(a + (b - a) * static_cast<float>(t));
        }
        const float fa = static_cast<float>(spec.gradient.from_alpha);
        const float ta = static_cast<float>(spec.gradient.to_alpha);
        p[3] = quantize8(fa + (ta - fa) * static_cast<float>(t));
      }
    }
    update_tile_bounds(*tile);
    tiles[i] = std::move(tile);
  });
  for (std::size_t i = 0; i < count; ++i) {
    out.set_tile(static_cast<int>(i % static_cast<std::size_t>(out.tiles_x())),
                 static_cast<int>(i / static_cast<std::size_t>(out.tiles_x())), std::move(tiles[i]));
  }
  return out;
}

}
