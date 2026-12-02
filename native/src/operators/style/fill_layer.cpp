#include "editor/operators/style/fill_layer.hpp"

#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/paint/gradient.hpp"
#include "editor/operators/style/layer_style.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <cmath>
#include <vector>

namespace editor {

Raster render_pattern(const Raster &pattern, int scale, int width, int height, ThreadPool &pool) {
  const Raster sized(width, height);
  return render_pattern(pattern, scale, width, height, IRect{0, 0, sized.tiles_x(), sized.tiles_y()}, pool);
}

Raster render_pattern(const Raster &pattern, int scale, int width, int height, const IRect &range, ThreadPool &pool) {
  Raster out(width, height);
  const int pw = pattern.width();
  const int ph = pattern.height();
  if (pw <= 0 || ph <= 0) {
    return out;
  }
  std::vector<float> px(static_cast<std::size_t>(pw) * ph * 4, 0.0f);
  for (int y = 0; y < ph; ++y) {
    for (int x = 0; x < pw; ++x) {
      const std::uint8_t *p = pattern.pixel(x, y);
      float *q = px.data() + (static_cast<std::size_t>(y) * pw + x) * 4;
      if (p) {
        const float a = p[3] / 255.0f;
        q[0] = p[0] * a;
        q[1] = p[1] * a;
        q[2] = p[2] * a;
        q[3] = a;
      }
    }
  }
  const double s = scale / 100.0;
  const std::size_t count = static_cast<std::size_t>(range.w) * static_cast<std::size_t>(range.h);
  std::vector<TilePtr> tiles(count);
  pool.parallel_for(count, [&](std::size_t i) {
    const int tx = range.x + static_cast<int>(i % static_cast<std::size_t>(range.w));
    const int ty = range.y + static_cast<int>(i / static_cast<std::size_t>(range.w));
    const IRect r = out.tile_rect(tx, ty);
    TilePtr tile = make_zero_tile();
    for (int y = r.y; y < r.bottom(); ++y) {
      const double v = (y + 0.5) / s - 0.5;
      const int y0 = static_cast<int>(std::floor(v));
      const double fy = v - y0;
      const int ya = ((y0 % ph) + ph) % ph;
      const int yb = (ya + 1) % ph;
      std::uint8_t *row = tile->px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride;
      for (int x = r.x; x < r.right(); ++x) {
        const double u = (x + 0.5) / s - 0.5;
        const int x0 = static_cast<int>(std::floor(u));
        const double fx = u - x0;
        const int xa = ((x0 % pw) + pw) % pw;
        const int xb = (xa + 1) % pw;
        const float *p00 = px.data() + (static_cast<std::size_t>(ya) * pw + xa) * 4;
        const float *p10 = px.data() + (static_cast<std::size_t>(ya) * pw + xb) * 4;
        const float *p01 = px.data() + (static_cast<std::size_t>(yb) * pw + xa) * 4;
        const float *p11 = px.data() + (static_cast<std::size_t>(yb) * pw + xb) * 4;
        float acc[4];
        for (int c = 0; c < 4; ++c) {
          acc[c] =
              static_cast<float>((p00[c] * (1 - fx) + p10[c] * fx) * (1 - fy) + (p01[c] * (1 - fx) + p11[c] * fx) * fy);
        }
        std::uint8_t *o = row + static_cast<std::size_t>(x - tx * kTileSize) * 4;
        if (acc[3] <= 0.0f) {
          continue;
        }
        for (int c = 0; c < 3; ++c) {
          o[c] = quantize8(acc[c] / acc[3] / 255.0f);
        }
        o[3] = quantize8(acc[3]);
      }
    }
    update_tile_bounds(*tile);
    tiles[i] = std::move(tile);
  });
  for (std::size_t i = 0; i < count; ++i) {
    out.set_tile(range.x + static_cast<int>(i % static_cast<std::size_t>(range.w)),
                 range.y + static_cast<int>(i / static_cast<std::size_t>(range.w)), std::move(tiles[i]));
  }
  return out;
}

Raster render_fill_layer(const FillLayerSpec &spec, int width, int height, ThreadPool &pool) {
  Raster out(width, height);
  if (spec.kind == FillLayerKind::Solid) {
    fill_raw(out, Rgba8{spec.color[0], spec.color[1], spec.color[2], 255});
    return out;
  }
  if (spec.kind == FillLayerKind::Pattern) {
    return spec.pattern ? render_pattern(*spec.pattern, spec.pattern_scale, width, height, pool) : out;
  }
  const IRect canvas{0, 0, width, height};
  const GradientLine line = gradient_line(spec.gradient, canvas);
  const std::vector<float> table = overlay_table(spec.gradient);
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
        if (!table.empty()) {
          const float *e =
              table.data() + static_cast<std::size_t>(static_cast<float>(t) * (kGradientLut - 1) + 0.5f) * 4;
          for (int c = 0; c < 4; ++c) {
            p[c] = quantize8(e[c]);
          }
          continue;
        }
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
