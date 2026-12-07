#include "editor/operators/composite/raster_ops.hpp"

#include "editor/operators/adjust/adjust.hpp"
#include "editor/operators/composite/deep_pixels.hpp"
#include "editor/operators/kernels/thumbnail.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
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

alignas(16) const std::uint8_t kZeroRow[4] = {};

struct MaskedSpans {
  std::vector<TileSpan> spans;
  std::vector<const MaskTile *> masks;
  std::vector<std::uint8_t> skip;
};

MaskedSpans masked_spans(const Raster &raster, const IRect &region, const Mask *mask) {
  MaskedSpans out;
  out.spans = spans_of(raster, region);
  out.masks.assign(out.spans.size(), nullptr);
  out.skip.assign(out.spans.size(), 0);
  if (mask) {
    for (std::size_t i = 0; i < out.spans.size(); ++i) {
      TileSpan &s = out.spans[i];
      const MaskTile *m = mask->tile(s.tx, s.ty);
      s.sub = m ? intersect(s.sub, mask_tile_bounds(*m, s.tx, s.ty)) : IRect{};
      out.skip[i] = s.sub.empty() ? 1 : 0;
      out.masks[i] = m && m->uniform != 255 ? m : nullptr;
    }
  }
  return out;
}

IRect touched_union(const MaskedSpans &m) {
  IRect out;
  for (std::size_t i = 0; i < m.spans.size(); ++i) {
    if (!m.skip[i]) {
      out = unite(out, m.spans[i].sub);
    }
  }
  return out;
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

void read_low_plane(const Raster &low, const Raster &high, const IRect &rect, std::uint8_t *dst, std::size_t stride,
                    ThreadPool &pool) {
  if (low.width() != high.width() || low.height() != high.height()) {
    read_pixels(low, rect, dst, stride, pool);
    return;
  }
  std::vector<TileSpan> spans = spans_of(low, rect);
  pool.parallel_for(spans.size(), [&](std::size_t i) {
    const TileSpan &s = spans[i];
    const Tile *tile = low.tile(s.tx, s.ty) ? low.tile(s.tx, s.ty) : high.tile(s.tx, s.ty);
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

void fade_raster(Raster &dst, const Raster &before, const Raster &after, const IRect &rect, float opacity, BlendMode mode,
                 ThreadPool &pool) {
  if (mode != BlendMode::Normal) {
    Raster out = before;
    merge_onto(out, after, opacity, mode, pool, nullptr, 255);
    dst = std::move(out);
    return;
  }
  if (rect.empty()) {
    return;
  }
  const std::size_t stride = static_cast<std::size_t>(rect.w) * 4;
  std::vector<std::uint8_t> o(stride * static_cast<std::size_t>(rect.h));
  std::vector<std::uint8_t> n(o.size());
  read_pixels(before, rect, o.data(), stride, pool);
  read_pixels(after, rect, n.data(), stride, pool);
  pool.parallel_for(static_cast<std::size_t>(rect.h), [&](std::size_t r) {
    for (int x = 0; x < rect.w; ++x) {
      std::uint8_t *p = o.data() + r * stride + static_cast<std::size_t>(x) * 4;
      const std::uint8_t *q = n.data() + r * stride + static_cast<std::size_t>(x) * 4;
      const float ao = unorm8(p[3]);
      const float an = unorm8(q[3]);
      const float am = ao + (an - ao) * opacity;
      for (int k = 0; k < 3; ++k) {
        const float v = unorm8(p[k]) * ao + (unorm8(q[k]) * an - unorm8(p[k]) * ao) * opacity;
        p[k] = am > 0.0f ? quantize8(std::min(v / am, 1.0f)) : 0;
      }
      p[3] = quantize8(am);
      if (p[3] == 0) {
        p[0] = p[1] = p[2] = 0;
      }
    }
  });
  write_pixels(dst, rect.x, rect.y, o.data(), rect.w, rect.h, stride, pool);
}

namespace {

void read_both(const Raster &hi, const Raster *low, const IRect &rect, std::uint8_t *h, std::uint8_t *l, std::size_t stride,
               ThreadPool &pool) {
  read_pixels(hi, rect, h, stride, pool);
  if (!low) {
    std::memcpy(l, h, stride * static_cast<std::size_t>(rect.h));
    return;
  }
  Raster shared = *low;
  share_missing_low(hi, shared, rect);
  read_pixels(shared, rect, l, stride, pool);
}

}

void fade_raster_deep(Raster &dst, Raster &dst_low, const Raster &before, const Raster *before_low, const Raster &after,
                      const Raster *after_low, const IRect &rect, float opacity, BlendMode mode, ThreadPool &pool) {
  const IRect region = intersect(rect, dst.canvas());
  if (region.empty()) {
    return;
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  const std::size_t bytes = stride * static_cast<std::size_t>(region.h);
  std::vector<std::uint8_t> oh(bytes);
  std::vector<std::uint8_t> ol(bytes);
  if (mode != BlendMode::Normal) {
    CompositeLayer base{&before, 1.0f, BlendMode::Normal};
    base.low = before_low;
    CompositeLayer top{&after, opacity, mode};
    top.low = after_low;
    const std::size_t wide = stride * 2;
    std::vector<std::uint8_t> both(wide * static_cast<std::size_t>(region.h));
    composite_region_deep({base, top}, region, both.data(), wide, pool);
    for (std::size_t p = 0; p < bytes / 4; ++p) {
      std::memcpy(oh.data() + p * 4, both.data() + p * 8, 4);
      std::memcpy(ol.data() + p * 4, both.data() + p * 8 + 4, 4);
    }
  } else {
    std::vector<std::uint8_t> nh(bytes);
    std::vector<std::uint8_t> nl(bytes);
    read_both(before, before_low, region, oh.data(), ol.data(), stride, pool);
    read_both(after, after_low, region, nh.data(), nl.data(), stride, pool);
    pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t r) {
      for (int x = 0; x < region.w; ++x) {
        const std::size_t at = r * stride + static_cast<std::size_t>(x) * 4;
        std::uint8_t *ph = oh.data() + at;
        std::uint8_t *pl = ol.data() + at;
        const std::uint8_t *qh = nh.data() + at;
        const std::uint8_t *ql = nl.data() + at;
        const float ao = unorm16(ph, pl, 3);
        const float an = unorm16(qh, ql, 3);
        const float am = ao + (an - ao) * opacity;
        if (am * 65535.0f + 0.5f < 1.0f) {
          std::memset(ph, 0, 4);
          std::memset(pl, 0, 4);
          continue;
        }
        for (int k = 0; k < 3; ++k) {
          const float co = unorm16(ph, pl, k) * ao;
          const float v = co + (unorm16(qh, ql, k) * an - co) * opacity;
          store16(ph, pl, k, std::min(v / am, 1.0f));
        }
        store16(ph, pl, 3, am);
      }
    });
  }
  write_pixels(dst, region.x, region.y, oh.data(), region.w, region.h, stride, pool);
  write_plane(dst_low, region.x, region.y, ol.data(), region.w, region.h, stride, pool);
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

IRect fill_over_deep(Raster &raster, Raster &low, const IRect &rect, const Rgba8 &color, ThreadPool &pool,
                     const Mask *mask) {
  if (color[3] == 0) {
    return {};
  }
  const IRect region = intersect(rect, raster.canvas());
  const MaskedSpans m = masked_spans(raster, region, mask);
  const bool opaque = color[3] == 255;
  auto whole = [&](std::size_t i) {
    return opaque && !m.skip[i] && !m.masks[i] && m.spans[i].sub == raster.tile_rect(m.spans[i].tx, m.spans[i].ty);
  };
  TilePtr full;
  for (std::size_t i = 0; i < m.spans.size() && !full; ++i) {
    if (whole(i) && m.spans[i].sub.w == kTileSize && m.spans[i].sub.h == kTileSize) {
      full = make_zero_tile();
      fill_span(*full, m.spans[i].tx, m.spans[i].ty, m.spans[i].sub, color);
      update_tile_bounds(*full);
      mark_uniform(*full, color);
    }
  }
  const float src[3] = {unorm8(color[0]), unorm8(color[1]), unorm8(color[2])};
  const float as = unorm8(color[3]);
  pool.parallel_for(m.spans.size(), [&](std::size_t i) {
    const TileSpan &s = m.spans[i];
    if (m.skip[i]) {
      return;
    }
    if (whole(i)) {
      TilePtr t = full;
      if (s.sub.w != kTileSize || s.sub.h != kTileSize) {
        t = make_zero_tile();
        fill_span(*t, s.tx, s.ty, s.sub, color);
        update_tile_bounds(*t);
      }
      raster.set_tile(s.tx, s.ty, t);
      low.set_tile(s.tx, s.ty, std::move(t));
      return;
    }
    const MaskTile *k = m.masks[i];
    Tile *h = nullptr;
    Tile *l = nullptr;
    writable_pair(raster, low, s.tx, s.ty, h, l);
    for (int y = s.sub.y; y < s.sub.bottom(); ++y) {
      std::uint8_t *dh = tile_at(*h, s.tx, s.ty, s.sub.x, y);
      std::uint8_t *dl = tile_at(*l, s.tx, s.ty, s.sub.x, y);
      const std::uint8_t *row = k ? mask_row(*k, s.sub.x - s.tx * kTileSize, y - s.ty * kTileSize) : nullptr;
      for (int x = 0; x < s.sub.w; ++x, dh += 4, dl += 4) {
        if (row && row[x] == 0) {
          continue;
        }
        float rgb[3] = {unorm16(dh, dl, 0), unorm16(dh, dl, 1), unorm16(dh, dl, 2)};
        float ab = unorm16(dh, dl, 3);
        composite_pixel_t<BlendMode::Normal>(rgb, ab, src, row ? as * unorm8(row[x]) : as);
        for (int c = 0; c < 3; ++c) {
          store16(dh, dl, c, rgb[c]);
        }
        store16(dh, dl, 3, ab);
      }
    }
    finish_pair(raster, low, s.tx, s.ty);
  });
  return mask ? touched_union(m) : region;
}

IRect clear_pixels_deep(Raster &raster, Raster &low, const IRect &rect, ThreadPool &pool, const Mask *mask) {
  std::vector<TileSpan> spans = spans_of(raster, rect);
  std::vector<std::uint8_t> touched(spans.size(), 0);
  pool.parallel_for(spans.size(), [&](std::size_t i) {
    TileSpan &s = spans[i];
    const Tile *current = raster.tile(s.tx, s.ty);
    const Tile *current_low = low.tile(s.tx, s.ty);
    if (!current && !current_low) {
      return;
    }
    const MaskTile *m = nullptr;
    if (mask) {
      m = mask->tile(s.tx, s.ty);
      if (!m) {
        return;
      }
      s.sub = intersect(s.sub, mask_tile_bounds(*m, s.tx, s.ty));
      if (current && (!current_low || current_low == current)) {
        s.sub = intersect(s.sub, absolute_bounds(*current, s.tx, s.ty));
      }
      if (s.sub.empty()) {
        return;
      }
    }
    touched[i] = 1;
    if (!mask && s.sub == raster.tile_rect(s.tx, s.ty)) {
      raster.set_tile(s.tx, s.ty, nullptr);
      low.set_tile(s.tx, s.ty, nullptr);
      return;
    }
    Tile *h = nullptr;
    Tile *l = nullptr;
    writable_pair(raster, low, s.tx, s.ty, h, l);
    for (int y = s.sub.y; y < s.sub.bottom(); ++y) {
      std::uint8_t *dh = tile_at(*h, s.tx, s.ty, s.sub.x, y);
      std::uint8_t *dl = tile_at(*l, s.tx, s.ty, s.sub.x, y);
      if (!m) {
        std::memset(dh, 0, static_cast<std::size_t>(s.sub.w) * 4);
        std::memset(dl, 0, static_cast<std::size_t>(s.sub.w) * 4);
        continue;
      }
      const std::uint8_t *k = mask_row(*m, s.sub.x - s.tx * kTileSize, y - s.ty * kTileSize);
      for (int x = 0; x < s.sub.w; ++x, dh += 4, dl += 4) {
        if (k[x] != 0 && (dh[3] != 0 || dl[3] != 0)) {
          store16(dh, dl, 3, unorm16(dh, dl, 3) * (1.0f - unorm8(k[x])));
        }
      }
    }
    finish_pair(raster, low, s.tx, s.ty);
  });
  IRect out;
  for (std::size_t i = 0; i < spans.size(); ++i) {
    if (touched[i]) {
      out = unite(out, spans[i].sub);
    }
  }
  return out;
}

void copy_masked_deep(const Raster &src, const Raster &src_low, const Mask *mask, Raster &out, Raster &out_low,
                      ThreadPool &pool) {
  const std::size_t count = src.tile_count();
  pool.parallel_for(count, [&](std::size_t i) {
    const int tx = static_cast<int>(i % static_cast<std::size_t>(src.tiles_x()));
    const int ty = static_cast<int>(i / static_cast<std::size_t>(src.tiles_x()));
    const Tile *sh = src.tile(tx, ty);
    const Tile *sl = src_low.tile(tx, ty) ? src_low.tile(tx, ty) : sh;
    const MaskTile *m = mask ? mask->tile(tx, ty) : nullptr;
    if (!sl || (mask && !m)) {
      return;
    }
    const IRect r = src.tile_rect(tx, ty);
    Tile *h = nullptr;
    Tile *l = nullptr;
    writable_pair(out, out_low, tx, ty, h, l);
    for (int y = r.y; y < r.bottom(); ++y) {
      const std::uint8_t *row = m ? mask_row(*m, r.x - tx * kTileSize, y - ty * kTileSize) : nullptr;
      const std::uint8_t *ph = sh ? tile_at(*sh, tx, ty, r.x, y) : kZeroRow;
      const std::uint8_t *pl = tile_at(*sl, tx, ty, r.x, y);
      std::uint8_t *dh = tile_at(*h, tx, ty, r.x, y);
      std::uint8_t *dl = tile_at(*l, tx, ty, r.x, y);
      for (int x = 0; x < r.w; ++x, ph += sh ? 4 : 0, pl += 4, dh += 4, dl += 4) {
        const float k = row ? unorm8(row[x]) : 1.0f;
        float a = unorm16(ph, pl, 3) * k;
        store16(dh, dl, 3, a);
        if (dh[3] == 0 && dl[3] == 0) {
          std::memset(dh, 0, 4);
          std::memset(dl, 0, 4);
          continue;
        }
        for (int c = 0; c < 3; ++c) {
          dh[c] = ph[c];
          dl[c] = pl[c];
        }
      }
    }
    finish_pair(out, out_low, tx, ty);
  });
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
  return block_thumbnail<4>(
      raster.width(), raster.height(), max, out_width, out_height, pool,
      [&](int y0, int y1, const int *xmap, std::uint64_t *sums) {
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
              std::uint64_t *s = sums + static_cast<std::size_t>(xmap[static_cast<std::size_t>(x)]) * 4;
              s[0] += p[0] * a;
              s[1] += p[1] * a;
              s[2] += p[2] * a;
              s[3] += a;
            }
          }
        }
      },
      [](const std::uint64_t *s, std::uint64_t count, std::uint8_t *o) {
        if (s[3] == 0) {
          return;
        }
        for (int c = 0; c < 3; ++c) {
          o[c] = static_cast<std::uint8_t>((s[c] + s[3] / 2) / s[3]);
        }
        o[3] = static_cast<std::uint8_t>((s[3] + count / 2) / count);
      });
}

}
