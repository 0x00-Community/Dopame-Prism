#include "editor/filter.hpp"

#include "editor/blend.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>

#include "filter_internal.hpp"

namespace editor {

using namespace filter_internal;

namespace filter_internal {

// Emboss / Find Edges (protocol §5.11): small neighbourhoods of the straight 8-bit
// colours (edges clamp); alpha is kept.
IRect apply_local(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const std::pair<int, int> off = emboss_offset(params.angle, params.distance);
  const int reach = params.kind == FilterKind::Emboss ? std::max(std::abs(off.first), std::abs(off.second)) : 1;
  const IRect canvas = raster.canvas();
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const IRect src = intersect(expand(region, reach), canvas);
  const std::size_t sstride = static_cast<std::size_t>(src.w) * 4;
  std::vector<std::uint8_t> in(sstride * static_cast<std::size_t>(src.h));
  read_pixels(raster, src, in.data(), sstride, pool);
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  auto at = [&](int x, int y) {
    const int sx = std::min(std::max(x, 0), canvas.w - 1) - src.x;
    const int sy = std::min(std::max(y, 0), canvas.h - 1) - src.y;
    return in.data() + static_cast<std::size_t>(sy) * sstride + static_cast<std::size_t>(sx) * 4;
  };
  auto luma = [](const std::uint8_t *p) { return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]; };
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  const float amount = static_cast<float>(params.amount);
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      const std::uint8_t *orig = at(x, y);
      float filtered[4];
      if (params.kind == FilterKind::Emboss) {
        // Lit from `angle`: brighter where the image rises toward the light.
        const float d = luma(at(x - off.first, y - off.second)) - luma(at(x + off.first, y + off.second));
        const float v = std::min(255.0f, std::max(0.0f, std::floor(128.0f + amount * d + 0.5f))) / 255.0f;
        filtered[0] = filtered[1] = filtered[2] = v;
      } else {
        const std::uint8_t *tl = at(x - 1, y - 1);
        const std::uint8_t *t = at(x, y - 1);
        const std::uint8_t *tr = at(x + 1, y - 1);
        const std::uint8_t *l = at(x - 1, y);
        const std::uint8_t *r = at(x + 1, y);
        const std::uint8_t *bl = at(x - 1, y + 1);
        const std::uint8_t *b = at(x, y + 1);
        const std::uint8_t *br = at(x + 1, y + 1);
        for (int c = 0; c < 3; ++c) {
          const float gx = (tr[c] + 2.0f * r[c] + br[c]) - (tl[c] + 2.0f * l[c] + bl[c]);
          const float gy = (bl[c] + 2.0f * b[c] + br[c]) - (tl[c] + 2.0f * t[c] + tr[c]);
          const float g = std::sqrt(gx * gx + gy * gy) * 0.25f;
          filtered[c] = std::min(255.0f, std::max(0.0f, std::floor(255.0f - g + 0.5f))) / 255.0f;
        }
      }
      filtered[3] = unorm8(orig[3]);
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig, filtered, k, out.data() + ry * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Distort: each pixel of the box takes the bilinear (premultiplied) sample at its
// distort_source point, edges repeated; the selection mixes it in.
// Mosaic: each cell of the grid from the canvas origin becomes the premultiplied mean of
// the whole cell (within the canvas); written where the layer has pixels in its cells,
// mixed through the selection. Solarize: each channel above 127 is inverted.
IRect apply_mosaic_solarize(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  const bool mosaic = params.kind == FilterKind::Mosaic;
  const int cell = std::max(1, params.distance);
  IRect region = raster.bounds();
  if (mosaic && !region.empty()) {
    const int x0 = region.x / cell * cell;
    const int y0 = region.y / cell * cell;
    const int x1 = (region.right() + cell - 1) / cell * cell;
    const int y1 = (region.bottom() + cell - 1) / cell * cell;
    region = intersect({x0, y0, x1 - x0, y1 - y0}, canvas);
  }
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  // The cells' source covers whole cells around the region.
  IRect src = region;
  if (mosaic) {
    const int x0 = src.x / cell * cell;
    const int y0 = src.y / cell * cell;
    const int x1 = (src.right() + cell - 1) / cell * cell;
    const int y1 = (src.bottom() + cell - 1) / cell * cell;
    src = intersect({x0, y0, x1 - x0, y1 - y0}, canvas);
  }
  const std::size_t sstride = static_cast<std::size_t>(src.w) * 4;
  std::vector<std::uint8_t> source(sstride * static_cast<std::size_t>(src.h));
  read_pixels(raster, src, source.data(), sstride, pool);
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  auto at = [&](int x, int y) {
    return source.data() + static_cast<std::size_t>(y - src.y) * sstride + static_cast<std::size_t>(x - src.x) * 4;
  };
  // Mosaic: the mean of every cell row by row (cells cached per row of cells).
  const int cols = mosaic ? (src.w + cell - 1) / cell : 0;
  const int rows = mosaic ? (src.h + cell - 1) / cell : 0;
  std::vector<std::array<float, 4>> means(static_cast<std::size_t>(cols) * static_cast<std::size_t>(rows));
  if (mosaic) {
    pool.parallel_for(means.size(), [&](std::size_t i) {
      const int cx = src.x + static_cast<int>(i % static_cast<std::size_t>(cols)) * cell;
      const int cy = src.y + static_cast<int>(i / static_cast<std::size_t>(cols)) * cell;
      double acc[4] = {};
      int n = 0;
      for (int y = cy; y < std::min(cy + cell, src.bottom()); ++y) {
        for (int x = cx; x < std::min(cx + cell, src.right()); ++x) {
          const std::uint8_t *p = at(x, y);
          const double a = p[3] / 255.0;
          acc[0] += p[0] / 255.0 * a;
          acc[1] += p[1] / 255.0 * a;
          acc[2] += p[2] / 255.0 * a;
          acc[3] += a;
          ++n;
        }
      }
      std::array<float, 4> m{};
      const double a = n > 0 ? acc[3] / n : 0.0;
      for (int c = 0; c < 3; ++c) {
        m[static_cast<std::size_t>(c)] = a > 0.0 ? static_cast<float>(std::min(1.0, acc[c] / acc[3])) : 0.0f;
      }
      m[3] = static_cast<float>(a);
      means[i] = m;
    });
  }
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      const std::uint8_t *orig = at(x, y);
      float filtered[4];
      if (mosaic) {
        const std::size_t ci = static_cast<std::size_t>((y - src.y) / cell) * static_cast<std::size_t>(cols) +
                               static_cast<std::size_t>((x - src.x) / cell);
        for (int c = 0; c < 4; ++c) {
          filtered[c] = means[ci][static_cast<std::size_t>(c)];
        }
      } else {
        for (int c = 0; c < 3; ++c) {
          const int v = orig[c];
          filtered[c] = static_cast<float>(v > 127 ? 255 - v : v) / 255.0f;
        }
        filtered[3] = unorm8(orig[3]);
      }
      const std::size_t o = ry * stride + static_cast<std::size_t>(x - region.x) * 4;
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig, filtered, k, out.data() + o);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Crystallize: each pixel takes the colour at its nearest seed (Voronoi cells).
// Pointillize: within 0.45 cell of the nearest seed the seed's colour, elsewhere the
// background colour (opaque). Over the canvas within the selection.
IRect apply_crystallize(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  const bool dots = params.kind == FilterKind::Pointillize;
  IRect region = dots ? canvas : intersect(expand(raster.bounds(), 2 * params.distance), canvas);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(source, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> out(orig.size());
  const float radius = 0.45f * static_cast<float>(params.distance);
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      float sx = 0.0f;
      float sy = 0.0f;
      float d2 = 0.0f;
      crystal_seed(params.distance, x, y, sx, sy, d2);
      float filtered[4];
      if (dots && d2 > radius * radius) {
        for (int c = 0; c < 3; ++c) {
          filtered[c] = unorm8(params.background[static_cast<std::size_t>(c)]);
        }
        filtered[3] = 1.0f;
      } else {
        const int qx = std::clamp(static_cast<int>(std::floor(sx)), 0, canvas.w - 1);
        const int qy = std::clamp(static_cast<int>(std::floor(sy)), 0, canvas.h - 1);
        const std::uint8_t *p = source.pixel(qx, qy);
        for (int c = 0; c < 4; ++c) {
          filtered[c] = p ? unorm8(p[c]) : 0.0f;
        }
        if (dots && filtered[3] < 1.0f) {
          // over the background, so the dots sit on an opaque ground
          for (int c = 0; c < 3; ++c) {
            filtered[c] = filtered[c] * filtered[3] +
                          unorm8(params.background[static_cast<std::size_t>(c)]) * (1.0f - filtered[3]);
          }
          filtered[3] = 1.0f;
        }
      }
      const std::size_t o = ry * stride + static_cast<std::size_t>(x - region.x) * 4;
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig.data() + o, filtered, k, out.data() + o);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Diffuse (Normal): each pixel takes the pixel at a hashed offset in -1..1 on each axis
// (edges repeated). Wind: per channel the brightest of the pixel and the pixels up to
// L upwind, each dimmed by k * 255 / (L + 1), with L = round(distance * (0.5 + u / 2))
// per row (u a row hash); alpha follows the same rule.
IRect apply_diffuse_wind(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  const bool wind = params.kind == FilterKind::Wind;
  const int reach = wind ? params.distance : 1;
  const int dir = params.angle < 0.0 ? -1 : 1;
  IRect region = raster.bounds();
  if (wind) {
    region = intersect(dir > 0 ? IRect{region.x, region.y, region.w + reach, region.h}
                               : IRect{region.x - reach, region.y, region.w + reach, region.h},
                       canvas);
  } else {
    region = intersect(expand(region, 1), canvas);
  }
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const IRect src = intersect(expand(region, reach), canvas);
  const std::size_t sstride = static_cast<std::size_t>(src.w) * 4;
  std::vector<std::uint8_t> in(sstride * static_cast<std::size_t>(src.h));
  read_pixels(raster, src, in.data(), sstride, pool);
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  auto at = [&](int x, int y) {
    const int sx = std::min(std::max(x, 0), canvas.w - 1) - src.x;
    const int sy = std::min(std::max(y, 0), canvas.h - 1) - src.y;
    return in.data() + static_cast<std::size_t>(sy) * sstride + static_cast<std::size_t>(sx) * 4;
  };
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    const float u = static_cast<float>(pcg_hash(static_cast<std::uint32_t>(y) + 0x51ed270bu) >> 8u) / 16777216.0f;
    const int len = static_cast<int>(std::lround(static_cast<float>(params.distance) * (0.5f + u * 0.5f)));
    for (int x = region.x; x < region.right(); ++x) {
      float filtered[4];
      if (wind) {
        float best[4];
        const std::uint8_t *o = at(x, y);
        for (int c = 0; c < 4; ++c) {
          best[c] = static_cast<float>(o[c]);
        }
        for (int k = 1; k <= len; ++k) {
          const std::uint8_t *p = at(x - dir * k, y);
          const float fall = static_cast<float>(k) * 255.0f / static_cast<float>(len + 1);
          for (int c = 0; c < 4; ++c) {
            best[c] = std::max(best[c], static_cast<float>(p[c]) - fall);
          }
        }
        for (int c = 0; c < 4; ++c) {
          filtered[c] = std::floor(best[c] + 0.5f) / 255.0f;
        }
      } else {
        const std::uint32_t h =
            pcg_hash(static_cast<std::uint32_t>(x) + pcg_hash(static_cast<std::uint32_t>(y) + 0x2545f491u));
        const int dx = static_cast<int>(h % 3u) - 1;
        const int dy = static_cast<int>((h / 3u) % 3u) - 1;
        const std::uint8_t *p = at(x + dx, y + dy);
        for (int c = 0; c < 4; ++c) {
          filtered[c] = unorm8(p[c]);
        }
      }
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(at(x, y), filtered, k, out.data() + ry * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Trace Contour: per channel 0 where the value crosses `level` against the right or the
// lower neighbour (Lower: the pixel is below the level and a neighbour at or above it;
// Upper: the reverse), 255 elsewhere; alpha unchanged, edges repeated.
IRect apply_trace_contour(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const IRect src = intersect(expand(region, 1), canvas);
  const std::size_t sstride = static_cast<std::size_t>(src.w) * 4;
  std::vector<std::uint8_t> in(sstride * static_cast<std::size_t>(src.h));
  read_pixels(raster, src, in.data(), sstride, pool);
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  auto at = [&](int x, int y) {
    const int sx = std::min(std::max(x, 0), canvas.w - 1) - src.x;
    const int sy = std::min(std::max(y, 0), canvas.h - 1) - src.y;
    return in.data() + static_cast<std::size_t>(sy) * sstride + static_cast<std::size_t>(sx) * 4;
  };
  const int level = params.threshold;
  const bool upper = params.angle != 0.0;
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      const std::uint8_t *o = at(x, y);
      const std::uint8_t *r = at(x + 1, y);
      const std::uint8_t *b = at(x, y + 1);
      float filtered[4];
      for (int c = 0; c < 3; ++c) {
        const bool self_above = o[c] >= level;
        const bool edge =
            upper ? (self_above && (r[c] < level || b[c] < level)) : (!self_above && (r[c] >= level || b[c] >= level));
        filtered[c] = edge ? 0.0f : 1.0f;
      }
      filtered[3] = unorm8(o[3]);
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(o, filtered, k, out.data() + ry * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Tiles: square tiles of `distance` px from the canvas origin, tile (i, j) moved by a
// hashed offset of up to `amount` of a tile on each axis; later tiles (by row, then
// column) cover earlier ones; where no tile lands, the opaque background colour.
IRect apply_tiles(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  IRect region = canvas;
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(source, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> out(orig.size());
  const int size = std::max(1, params.distance);
  const float reach = static_cast<float>(params.amount) * static_cast<float>(size);
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      const int ti = x / size;
      const int tj = y / size;
      bool hit = false;
      int sx = 0;
      int sy = 0;
      for (int j = tj - 1; j <= tj + 1; ++j) {
        for (int i = ti - 1; i <= ti + 1; ++i) {
          if (i < 0 || j < 0) {
            continue;
          }
          const std::uint32_t h =
              pcg_hash(static_cast<std::uint32_t>(i) + pcg_hash(static_cast<std::uint32_t>(j) + 0x7f4a7c15u));
          const float ux = static_cast<float>(h >> 8u) / 16777216.0f;
          const float uy = static_cast<float>(pcg_hash(h) >> 8u) / 16777216.0f;
          const int ox = static_cast<int>(std::lround((ux * 2.0f - 1.0f) * reach));
          const int oy = static_cast<int>(std::lround((uy * 2.0f - 1.0f) * reach));
          const int lx = x - (i * size + ox);
          const int ly = y - (j * size + oy);
          if (lx >= 0 && ly >= 0 && lx < size && ly < size) {
            const int qx = i * size + lx;
            const int qy = j * size + ly;
            if (qx < canvas.w && qy < canvas.h) {
              hit = true; // the last covering tile in this order wins
              sx = qx;
              sy = qy;
            }
          }
        }
      }
      float filtered[4];
      if (hit) {
        const std::uint8_t *p = source.pixel(sx, sy);
        for (int c = 0; c < 4; ++c) {
          filtered[c] = p ? unorm8(p[c]) : 0.0f;
        }
      } else {
        for (int c = 0; c < 3; ++c) {
          filtered[c] = unorm8(params.background[static_cast<std::size_t>(c)]);
        }
        filtered[3] = 1.0f;
      }
      const std::size_t o = ry * stride + static_cast<std::size_t>(x - region.x) * 4;
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig.data() + o, filtered, k, out.data() + o);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

}

std::pair<int, int> emboss_offset(double angle, int height) {
  const double a = angle * 3.14159265358979323846 / 180.0;
  return {static_cast<int>(std::lround(height * std::cos(a))), static_cast<int>(std::lround(-height * std::sin(a)))};
}

}
