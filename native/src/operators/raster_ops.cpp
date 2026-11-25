#include "editor/operators/raster_ops.hpp"

#include "editor/operators/adjust.hpp"
#include "editor/operators/layer_mask.hpp"
#include "editor/operators/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cstring>
#include <memory>

#if defined(__clang__)
#define EDITOR_VECTORIZE_LOOP _Pragma("clang loop vectorize(enable) interleave(enable)")
#else
#define EDITOR_VECTORIZE_LOOP
#endif

#include "raster_internal.hpp"

namespace editor {

using namespace raster_internal;

namespace {

void fill_span(Tile &tile, int tx, int ty, const IRect &sub, const Rgba8 &color) {
  for (int y = sub.y; y < sub.bottom(); ++y) {
    std::uint8_t *p = tile_at(tile, tx, ty, sub.x, y);
    for (int x = 0; x < sub.w; ++x, p += 4) {
      std::memcpy(p, color.data(), 4);
    }
  }
}

Rgba8 over_transparent(const Rgba8 &color) {
  Rgba8 out{{0, 0, 0, 0}};
  float src[3] = {unorm8(color[0]), unorm8(color[1]), unorm8(color[2])};
  over_pixel(out.data(), src, unorm8(color[3]));
  return out;
}

}

void read_pixels(const Raster &raster, const IRect &rect, std::uint8_t *dst, std::size_t stride, ThreadPool &pool) {
  std::vector<TileSpan> spans = spans_of(raster, rect);
  pool.parallel_for(spans.size(), [&](std::size_t i) {
    const TileSpan &s = spans[i];
    const Tile *tile = raster.tile(s.tx, s.ty);
    for (int y = s.sub.y; y < s.sub.bottom(); ++y) {
      std::uint8_t *out =
          dst + static_cast<std::size_t>(y - rect.y) * stride + static_cast<std::size_t>(s.sub.x - rect.x) * 4;
      if (tile) {
        std::memcpy(out, tile_at(*tile, s.tx, s.ty, s.sub.x, y), static_cast<std::size_t>(s.sub.w) * 4);
      } else {
        std::memset(out, 0, static_cast<std::size_t>(s.sub.w) * 4);
      }
    }
  });
}

IRect write_pixels(Raster &raster, int x, int y, const std::uint8_t *src, int width, int height, std::size_t stride,
                   ThreadPool &pool) {
  IRect target = clip_rect64(x, y, width, height, raster.canvas());
  std::vector<TileSpan> spans = spans_of(raster, target);
  pool.parallel_for(spans.size(), [&](std::size_t i) {
    const TileSpan &s = spans[i];
    Tile &tile = raster.writable(s.tx, s.ty);
    for (int row = s.sub.y; row < s.sub.bottom(); ++row) {
      const std::uint8_t *in =
          src + static_cast<std::size_t>(row - y) * stride + static_cast<std::size_t>(s.sub.x - x) * 4;
      std::memcpy(tile_at(tile, s.tx, s.ty, s.sub.x, row), in, static_cast<std::size_t>(s.sub.w) * 4);
    }
    raster.finish(s.tx, s.ty);
  });
  return target;
}

IRect write_plane(Raster &raster, int x, int y, const std::uint8_t *src, int width, int height, std::size_t stride,
                  ThreadPool &pool) {
  IRect target = clip_rect64(x, y, width, height, raster.canvas());
  std::vector<TileSpan> spans = spans_of(raster, target);
  pool.parallel_for(spans.size(), [&](std::size_t i) {
    const TileSpan &s = spans[i];
    Tile &tile = raster.writable(s.tx, s.ty);
    for (int row = s.sub.y; row < s.sub.bottom(); ++row) {
      const std::uint8_t *in =
          src + static_cast<std::size_t>(row - y) * stride + static_cast<std::size_t>(s.sub.x - x) * 4;
      std::memcpy(tile_at(tile, s.tx, s.ty, s.sub.x, row), in, static_cast<std::size_t>(s.sub.w) * 4);
    }
    update_tile_bounds(tile);
  });
  return target;
}

void fill_raw(Raster &raster, const Rgba8 &color) {
  bool zero = color[0] == 0 && color[1] == 0 && color[2] == 0 && color[3] == 0;
  TilePtr full;
  for (int ty = 0; ty < raster.tiles_y(); ++ty) {
    for (int tx = 0; tx < raster.tiles_x(); ++tx) {
      if (zero) {
        raster.set_tile(tx, ty, nullptr);
        continue;
      }
      IRect r = raster.tile_rect(tx, ty);
      bool whole = r.w == kTileSize && r.h == kTileSize;
      if (whole && full) {
        raster.set_tile(tx, ty, full);
        continue;
      }
      TilePtr tile = make_zero_tile();
      fill_span(*tile, tx, ty, r, color);
      update_tile_bounds(*tile);
      if (whole) {
        mark_uniform(*tile, color);
        full = tile;
      }
      raster.set_tile(tx, ty, std::move(tile));
    }
  }
}

IRect fill_over(Raster &raster, const IRect &rect, const Rgba8 &color, ThreadPool &pool, const Mask *mask) {
  if (color[3] == 0) {
    return {};
  }
  IRect region = intersect(rect, raster.canvas());
  std::vector<TileSpan> spans = spans_of(raster, region);
  std::vector<const MaskTile *> masks(spans.size(), nullptr);
  std::vector<std::uint8_t> skip(spans.size(), 0);
  if (mask) {
    for (std::size_t i = 0; i < spans.size(); ++i) {
      TileSpan &s = spans[i];
      const MaskTile *m = mask->tile(s.tx, s.ty);
      s.sub = m ? intersect(s.sub, mask_tile_bounds(*m, s.tx, s.ty)) : IRect{};
      skip[i] = s.sub.empty() ? 1 : 0;
      masks[i] = m && m->uniform != 255 ? m : nullptr;
    }
  }
  Rgba8 fresh = over_transparent(color);
  TilePtr shared_full;
  for (std::size_t i = 0; i < spans.size(); ++i) {
    const TileSpan &s = spans[i];
    if (!skip[i] && !masks[i] && !raster.tile(s.tx, s.ty) && s.sub.w == kTileSize && s.sub.h == kTileSize) {
      shared_full = make_zero_tile();
      fill_span(*shared_full, s.tx, s.ty, s.sub, fresh);
      update_tile_bounds(*shared_full);
      break;
    }
  }
  float src[3] = {unorm8(color[0]), unorm8(color[1]), unorm8(color[2])};
  float as = unorm8(color[3]);
  pool.parallel_for(spans.size(), [&](std::size_t i) {
    const TileSpan &s = spans[i];
    if (skip[i]) {
      return;
    }
    if (const MaskTile *m = masks[i]) {
      Tile &tile = raster.writable(s.tx, s.ty);
      for (int y = s.sub.y; y < s.sub.bottom(); ++y) {
        std::uint8_t *d = tile_at(tile, s.tx, s.ty, s.sub.x, y);
        const std::uint8_t *k = mask_row(*m, s.sub.x - s.tx * kTileSize, y - s.ty * kTileSize);
        for (int x = 0; x < s.sub.w; ++x, d += 4) {
          if (k[x] != 0) {
            over_pixel(d, src, as * unorm8(k[x]));
          }
        }
      }
      raster.finish(s.tx, s.ty);
      return;
    }
    if (!raster.tile(s.tx, s.ty)) {
      if (shared_full && s.sub.w == kTileSize && s.sub.h == kTileSize) {
        raster.set_tile(s.tx, s.ty, shared_full);
        return;
      }
      Tile &tile = raster.writable(s.tx, s.ty);
      fill_span(tile, s.tx, s.ty, s.sub, fresh);
      raster.finish(s.tx, s.ty);
      return;
    }
    Tile &tile = raster.writable(s.tx, s.ty);
    for (int y = s.sub.y; y < s.sub.bottom(); ++y) {
      std::uint8_t *d = tile_at(tile, s.tx, s.ty, s.sub.x, y);
      for (int x = 0; x < s.sub.w; ++x, d += 4) {
        over_pixel(d, src, as);
      }
    }
    raster.finish(s.tx, s.ty);
  });
  if (!mask) {
    return region;
  }
  IRect out;
  for (std::size_t i = 0; i < spans.size(); ++i) {
    if (!skip[i]) {
      out = unite(out, spans[i].sub);
    }
  }
  return out;
}

IRect clear_pixels(Raster &raster, const IRect &rect, ThreadPool &pool, const Mask *mask) {
  std::vector<TileSpan> spans = spans_of(raster, rect);
  std::vector<std::uint8_t> touched(spans.size(), 0);
  pool.parallel_for(spans.size(), [&](std::size_t i) {
    TileSpan &s = spans[i];
    const Tile *current = raster.tile(s.tx, s.ty);
    if (!current) {
      return;
    }
    const MaskTile *m = nullptr;
    if (mask) {
      m = mask->tile(s.tx, s.ty);
      if (!m) {
        return;
      }
      s.sub = intersect(intersect(s.sub, mask_tile_bounds(*m, s.tx, s.ty)), absolute_bounds(*current, s.tx, s.ty));
      if (s.sub.empty()) {
        return;
      }
    }
    touched[i] = 1;
    if (!mask && s.sub == raster.tile_rect(s.tx, s.ty)) {
      raster.set_tile(s.tx, s.ty, nullptr);
      return;
    }
    Tile &tile = raster.writable(s.tx, s.ty);
    for (int y = s.sub.y; y < s.sub.bottom(); ++y) {
      std::uint8_t *d = tile_at(tile, s.tx, s.ty, s.sub.x, y);
      if (!m) {
        std::memset(d, 0, static_cast<std::size_t>(s.sub.w) * 4);
        continue;
      }
      const std::uint8_t *k = mask_row(*m, s.sub.x - s.tx * kTileSize, y - s.ty * kTileSize);
      for (int x = 0; x < s.sub.w; ++x, d += 4) {
        if (k[x] != 0 && d[3] != 0) {
          d[3] = quantize8(unorm8(d[3]) * (1.0f - unorm8(k[x])));
        }
      }
    }
    raster.finish(s.tx, s.ty);
  });
  IRect out;
  for (std::size_t i = 0; i < spans.size(); ++i) {
    if (touched[i]) {
      out = unite(out, spans[i].sub);
    }
  }
  return out;
}

Raster translate_raster(const Raster &raster, int dx, int dy, ThreadPool &pool) {
  Raster out(raster.width(), raster.height());
  std::size_t count = out.tile_count();
  pool.parallel_for(count, [&](std::size_t i) {
    int tx = static_cast<int>(i % static_cast<std::size_t>(out.tiles_x()));
    int ty = static_cast<int>(i / static_cast<std::size_t>(out.tiles_x()));
    IRect dest = out.tile_rect(tx, ty);
    IRect source = clip_rect64(static_cast<std::int64_t>(dest.x) - dx, static_cast<std::int64_t>(dest.y) - dy, dest.w,
                               dest.h, raster.canvas());
    std::vector<TileSpan> spans = spans_of(raster, source);
    TilePtr tile;
    for (const TileSpan &s : spans) {
      const Tile *src = raster.tile(s.tx, s.ty);
      if (!src) {
        continue;
      }
      if (!tile) {
        tile = make_zero_tile();
      }
      for (int y = s.sub.y; y < s.sub.bottom(); ++y) {
        std::memcpy(tile_at(*tile, tx, ty, s.sub.x + dx, y + dy), tile_at(*src, s.tx, s.ty, s.sub.x, y),
                    static_cast<std::size_t>(s.sub.w) * 4);
      }
    }
    if (tile && !update_tile_bounds(*tile)) {
      out.set_tile(tx, ty, std::move(tile));
    }
  });
  return out;
}

Raster tile_pattern(const std::uint8_t *tile, int w, int h, int width, int height, const IRect &region,
                    ThreadPool &pool) {
  Raster src(width, height);
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> row(stride * 64);
  for (int y0 = region.y; y0 < region.bottom(); y0 += 64) {
    const int rows = std::min(64, region.bottom() - y0);
    for (int r = 0; r < rows; ++r) {
      const int ty = (y0 + r) % h;
      std::uint8_t *d = row.data() + static_cast<std::size_t>(r) * stride;
      for (int x = 0; x < region.w; ++x) {
        const int tx = (region.x + x) % w;
        std::memcpy(d + static_cast<std::size_t>(x) * 4, tile + (static_cast<std::size_t>(ty) * w + tx) * 4, 4);
      }
    }
    write_pixels(src, region.x, y0, row.data(), region.w, rows, stride, pool);
  }
  return src;
}

void read_level_rgba(const Raster &raster, const IRect &rect, int level, std::uint8_t *dst, std::size_t stride,
                     ThreadPool &pool) {
  const int n = 1 << level;
  pool.parallel_for(static_cast<std::size_t>(rect.h), [&](std::size_t i) {
    const int oy = rect.y + static_cast<int>(i);
    const int y0 = oy * n;
    const int y1 = std::min(raster.height(), y0 + n);
    const int ty = y0 / kTileSize;
    std::uint8_t *row = dst + i * stride;
    for (int ox = rect.x; ox < rect.right(); ++ox) {
      const int x0 = ox * n;
      const int x1 = std::min(raster.width(), x0 + n);
      const int tx = x0 / kTileSize;
      std::uint8_t *o = row + static_cast<std::size_t>(ox - rect.x) * 4;
      const Tile *tile = raster.tile(tx, ty);
      if (!tile) {
        std::memset(o, 0, 4);
        continue;
      }
      std::uint64_t sr = 0;
      std::uint64_t sg = 0;
      std::uint64_t sb = 0;
      std::uint64_t sa = 0;
      for (int y = y0; y < y1; ++y) {
        const std::uint8_t *p = tile->px + (static_cast<std::size_t>(y - ty * kTileSize) * kTileSize +
                                            static_cast<std::size_t>(x0 - tx * kTileSize)) *
                                               4;
        for (int x = x0; x < x1; ++x, p += 4) {
          const std::uint64_t a = p[3];
          sr += p[0] * a;
          sg += p[1] * a;
          sb += p[2] * a;
          sa += a;
        }
      }
      const std::uint64_t count = static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0);
      if (sa == 0) {
        std::memset(o, 0, 4);
        continue;
      }
      o[0] = static_cast<std::uint8_t>((2 * sr + sa) / (2 * sa));
      o[1] = static_cast<std::uint8_t>((2 * sg + sa) / (2 * sa));
      o[2] = static_cast<std::uint8_t>((2 * sb + sa) / (2 * sa));
      o[3] = static_cast<std::uint8_t>((2 * sa + count) / (2 * count));
    }
  });
}

bool raster_uniform(const Raster &raster, const IRect &rect, int level, Rgba8 &out) {
  const IRect base = clip_rect64(static_cast<std::int64_t>(rect.x) << level, static_cast<std::int64_t>(rect.y) << level,
                                 static_cast<std::int64_t>(rect.w) << level, static_cast<std::int64_t>(rect.h) << level,
                                 raster.canvas());
  if (base.empty()) {
    return false;
  }
  bool first = true;
  for (int ty = base.y / kTileSize; ty * kTileSize < base.bottom(); ++ty) {
    for (int tx = base.x / kTileSize; tx * kTileSize < base.right(); ++tx) {
      const IRect sub = intersect(base, raster.tile_rect(tx, ty));
      const IRect local{sub.x - tx * kTileSize, sub.y - ty * kTileSize, sub.w, sub.h};
      Rgba8 value{};
      if (!tile_uniform(raster.tile(tx, ty), local, value)) {
        return false;
      }
      if (first) {
        out = value;
        first = false;
      } else if (value != out) {
        return false;
      }
    }
  }
  if (level > 0 && out[3] == 0) {
    out = {0, 0, 0, 0};
  }
  return true;
}

void thumbnail_size(int width, int height, int max, int &out_width, int &out_height) {
  if (width <= max && height <= max) {
    out_width = width;
    out_height = height;
    return;
  }
  if (width >= height) {
    out_width = max;
    out_height = std::max(1, static_cast<int>((static_cast<std::int64_t>(height) * max * 2 + width) / (2 * width)));
  } else {
    out_height = max;
    out_width = std::max(1, static_cast<int>((static_cast<std::int64_t>(width) * max * 2 + height) / (2 * height)));
  }
}

std::vector<std::uint8_t> thumbnail(const Raster &raster, int max, int &out_width, int &out_height, ThreadPool &pool) {
  const int w = raster.width();
  const int h = raster.height();
  thumbnail_size(w, h, max, out_width, out_height);
  const int tw = out_width;
  const int th = out_height;
  std::vector<std::uint8_t> out(static_cast<std::size_t>(tw) * static_cast<std::size_t>(th) * 4, 0);
  std::vector<int> xmap(static_cast<std::size_t>(w));
  for (int ox = 0; ox < tw; ++ox) {
    int x0 = static_cast<int>(static_cast<std::int64_t>(ox) * w / tw);
    int x1 = static_cast<int>(static_cast<std::int64_t>(ox + 1) * w / tw);
    for (int x = x0; x < x1; ++x) {
      xmap[static_cast<std::size_t>(x)] = ox;
    }
  }
  pool.parallel_for(static_cast<std::size_t>(th), [&](std::size_t oy_index) {
    int oy = static_cast<int>(oy_index);
    int y0 = static_cast<int>(static_cast<std::int64_t>(oy) * h / th);
    int y1 = static_cast<int>(static_cast<std::int64_t>(oy + 1) * h / th);
    std::vector<std::uint64_t> sums(static_cast<std::size_t>(tw) * 4, 0);
    for (int y = y0; y < y1; ++y) {
      int ty = y / kTileSize;
      for (int tx = 0; tx < raster.tiles_x(); ++tx) {
        const Tile *tile = raster.tile(tx, ty);
        if (!tile) {
          continue;
        }
        IRect r = raster.tile_rect(tx, ty);
        const std::uint8_t *p = tile_at(*tile, tx, ty, r.x, y);
        for (int x = r.x; x < r.right(); ++x, p += 4) {
          std::uint64_t a = p[3];
          if (a == 0) {
            continue;
          }
          std::uint64_t *s = sums.data() + static_cast<std::size_t>(xmap[static_cast<std::size_t>(x)]) * 4;
          s[0] += p[0] * a;
          s[1] += p[1] * a;
          s[2] += p[2] * a;
          s[3] += a;
        }
      }
    }
    for (int ox = 0; ox < tw; ++ox) {
      int x0 = static_cast<int>(static_cast<std::int64_t>(ox) * w / tw);
      int x1 = static_cast<int>(static_cast<std::int64_t>(ox + 1) * w / tw);
      std::uint64_t count = static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0);
      const std::uint64_t *s = sums.data() + static_cast<std::size_t>(ox) * 4;
      std::uint8_t *o =
          out.data() + (static_cast<std::size_t>(oy) * static_cast<std::size_t>(tw) + static_cast<std::size_t>(ox)) * 4;
      if (s[3] == 0) {
        continue;
      }
      for (int c = 0; c < 3; ++c) {
        o[c] = static_cast<std::uint8_t>((s[c] + s[3] / 2) / s[3]);
      }
      o[3] = static_cast<std::uint8_t>((s[3] + count / 2) / count);
    }
  });
  return out;
}

}
