#include "editor/brush.hpp"

#include "editor/blend.hpp"
#include "editor/layer_mask.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "brush_internal.hpp"

namespace editor {

using namespace brush_internal;

namespace brush_internal {

// Smudge (protocol §5). Each dab owns the pixels of its box from (floor(cx) - R,
// floor(cy) - R), R = ceil(r) + 1; a buffer of the same size (premultiplied floats)
// is indexed by the offset in the box. Per dab and pixel inside the canvas and the
// stroke's clip: accum = accum * S + c * (1 - S) with c the current pixel, then the
// pixel becomes c + (accum - c) * coverage, quantized to 8-bit straight alpha. The
// buffer starts as the first dab's pixels inside that region (zero elsewhere), or as
// `color` with Finger Painting.
IRect apply_smudge(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask) {
  const std::size_t count = params.dabs.size() / 2;
  if (count == 0 || params.flow == 0.0f) {
    return {};
  }
  const IRect canvas = raster.canvas();
  IRect region = stroke_region(params, canvas);
  if (mask) {
    region = intersect(region, mask->bounds());
  }
  const float r = brush_radius(params.size);
  const float inner = brush_inner(r, params.hardness);
  const int R = static_cast<int>(std::ceil(r)) + 1;
  const int D = 2 * R + 1;
  const float strength = params.opacity;
  std::vector<float> accum(static_cast<std::size_t>(D) * D * 4, 0.0f);
  auto origin = [&](std::size_t i) {
    return std::make_pair(static_cast<int>(std::floor(params.dabs[i * 2])) - R,
                          static_cast<int>(std::floor(params.dabs[i * 2 + 1])) - R);
  };
  auto pixel = [&](int x, int y) -> const std::uint8_t * {
    const Tile *t = raster.tile(x / kTileSize, y / kTileSize);
    return t ? t->px + static_cast<std::size_t>(y % kTileSize) * kTileStride +
                   static_cast<std::size_t>(x % kTileSize) * 4
             : nullptr;
  };
  {
    const auto [ox, oy] = origin(0);
    for (int v = 0; v < D; ++v) {
      for (int u = 0; u < D; ++u) {
        float *a = accum.data() + (static_cast<std::size_t>(v) * D + u) * 4;
        if (params.finger) {
          a[0] = unorm8(params.color[0]);
          a[1] = unorm8(params.color[1]);
          a[2] = unorm8(params.color[2]);
          a[3] = 1.0f;
          continue;
        }
        const int x = ox + u;
        const int y = oy + v;
        const bool inside = x >= region.x && y >= region.y && x < region.right() && y < region.bottom();
        const std::uint8_t *p = inside ? pixel(x, y) : nullptr;
        if (p) {
          const float al = unorm8(p[3]);
          a[0] = unorm8(p[0]) * al;
          a[1] = unorm8(p[1]) * al;
          a[2] = unorm8(p[2]) * al;
          a[3] = al;
        }
      }
    }
  }
  IRect affected;
  std::vector<std::uint8_t> touched(static_cast<std::size_t>(raster.tile_count()), 0);
  std::vector<Tile *> tiles;
  for (std::size_t i = 0; i < count; ++i) {
    const float cx = params.dabs[i * 2];
    const float cy = params.dabs[i * 2 + 1];
    const std::pair<int, int> o0 = origin(i);
    const int ox = o0.first;
    const int oy = o0.second;
    const IRect box = intersect({ox, oy, D, D}, region);
    if (box.empty()) {
      continue;
    }
    affected = unite(affected, box);
    // Claim the box's tiles first; rows then run in parallel (each pixel owns its own
    // buffer entry), and tiles are finished once at the end.
    const int tx0 = box.x / kTileSize;
    const int ty0 = box.y / kTileSize;
    const int tw = (box.right() - 1) / kTileSize - tx0 + 1;
    const int th = (box.bottom() - 1) / kTileSize - ty0 + 1;
    tiles.assign(static_cast<std::size_t>(tw) * th, nullptr);
    for (int ty = 0; ty < th; ++ty) {
      for (int tx = 0; tx < tw; ++tx) {
        tiles[static_cast<std::size_t>(ty) * tw + tx] = &raster.writable(tx0 + tx, ty0 + ty);
        touched[static_cast<std::size_t>(ty0 + ty) * raster.tiles_x() + (tx0 + tx)] = 1;
      }
    }
    auto run_row = [&](int y) {
      const float dy = (static_cast<float>(y) + 0.5f) - cy;
      const int ty = y / kTileSize;
      for (int x = box.x; x < box.right();) {
        const int tx = x / kTileSize;
        const int end = std::min(box.right(), (tx + 1) * kTileSize);
        Tile &tile = *tiles[static_cast<std::size_t>(ty - ty0) * tw + (tx - tx0)];
        std::uint8_t *px = tile.px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride +
                           static_cast<std::size_t>(x - tx * kTileSize) * 4;
        for (; x < end; ++x, px += 4) {
          float *a = accum.data() + (static_cast<std::size_t>(y - oy) * D + (x - ox)) * 4;
          const float al = unorm8(px[3]);
          const float c[4] = {unorm8(px[0]) * al, unorm8(px[1]) * al, unorm8(px[2]) * al, al};
          for (int k = 0; k < 4; ++k) {
            a[k] = a[k] * strength + c[k] * (1.0f - strength);
          }
          const float dx = (static_cast<float>(x) + 0.5f) - cx;
          float cov = brush_falloff(std::sqrt(dx * dx + dy * dy) / r, inner) * params.flow;
          if (mask) {
            cov = cov * unorm8(mask->at(x, y));
          }
          if (cov <= 0.0f) {
            continue;
          }
          float o[4];
          for (int k = 0; k < 4; ++k) {
            o[k] = c[k] + (a[k] - c[k]) * cov;
          }
          for (int k = 0; k < 3; ++k) {
            px[k] = quantize8(o[3] > 0.0f ? std::min(o[k] / o[3], 1.0f) : 0.0f);
          }
          px[3] = quantize8(o[3]);
        }
      }
    };
    constexpr int kRows = 4;
    if (static_cast<std::int64_t>(box.w) * box.h >= 4096) {
      const int chunks = (box.h + kRows - 1) / kRows;
      pool.parallel_for(static_cast<std::size_t>(chunks), [&](std::size_t c) {
        const int y0 = box.y + static_cast<int>(c) * kRows;
        for (int y = y0; y < std::min(box.bottom(), y0 + kRows); ++y) {
          run_row(y);
        }
      });
    } else {
      for (int y = box.y; y < box.bottom(); ++y) {
        run_row(y);
      }
    }
  }
  for (int ty = 0; ty < raster.tiles_y(); ++ty) {
    for (int tx = 0; tx < raster.tiles_x(); ++tx) {
      if (touched[static_cast<std::size_t>(ty) * raster.tiles_x() + tx]) {
        raster.finish(tx, ty);
      }
    }
  }
  return affected;
}

}

}
