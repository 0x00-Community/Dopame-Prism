#include "editor/operators/paint/move_pixels.hpp"

#include "editor/base/scratch.hpp"
#include "editor/base/tile_grid.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/deep_pixels.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <cstring>
#include <vector>

namespace editor {

namespace {

void gather_pixels(const Raster &raster, const IRect &rect, std::uint8_t *dst, const Raster *fallback = nullptr) {
  const std::size_t stride = static_cast<std::size_t>(rect.w) * 4;
  std::memset(dst, 0, stride * static_cast<std::size_t>(rect.h));
  IRect r = intersect(rect, raster.canvas());
  if (r.empty()) {
    return;
  }
  for_each_tile(tile_range(r), [&](int tx, int ty) {
    const Tile *t = raster.tile(tx, ty);
    if (!t && fallback) {
      t = fallback->tile(tx, ty);
    }
    if (!t) {
      return;
    }
    IRect part = intersect(r, raster.tile_rect(tx, ty));
    for (int y = part.y; y < part.bottom(); ++y) {
      std::memcpy(dst + static_cast<std::size_t>(y - rect.y) * stride + static_cast<std::size_t>(part.x - rect.x) * 4,
                  t->px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride +
                      static_cast<std::size_t>(part.x - tx * kTileSize) * 4,
                  static_cast<std::size_t>(part.w) * 4);
    }
  });
}

bool gather_coverage(const Mask &mask, const IRect &rect, std::uint8_t *dst) {
  const std::size_t stride = static_cast<std::size_t>(rect.w);
  std::memset(dst, 0, stride * static_cast<std::size_t>(rect.h));
  IRect r = intersect(rect, mask.canvas());
  if (r.empty()) {
    return false;
  }
  bool any = false;
  for_each_tile(tile_range(r), [&](int tx, int ty) {
    const MaskTile *t = mask.tile(tx, ty);
    if (!t) {
      return;
    }
    any = true;
    IRect part = intersect(r, mask.tile_rect(tx, ty));
    for (int y = part.y; y < part.bottom(); ++y) {
      std::memcpy(dst + static_cast<std::size_t>(y - rect.y) * stride + static_cast<std::size_t>(part.x - rect.x),
                  mask_row(*t, part.x - tx * kTileSize, y - ty * kTileSize), static_cast<std::size_t>(part.w));
    }
  });
  return any;
}

struct MoveJob {
  const Raster *src = nullptr;
  const Raster *src_low = nullptr;
  const Mask *selection = nullptr;
  int dx = 0;
  int dy = 0;
  bool has_fill = false;
  float fill[4] = {0, 0, 0, 0};
};

inline void move_pixel(const MoveJob &job, std::uint8_t *d, const std::uint8_t *s, std::uint8_t km, std::uint8_t ks) {
  const float k = unorm8(km);
  const float af = unorm8(s[3]) * unorm8(ks);
  const float al = unorm8(d[3]);
  float ch[3];
  float ah;
  if (job.has_fill) {
    const float fa = job.fill[3];
    ah = al + (fa - al) * k;
    for (int c = 0; c < 3; ++c) {
      ch[c] = ah > 0.0f ? (unorm8(d[c]) * al * (1.0f - k) + job.fill[c] * fa * k) / ah : 0.0f;
    }
  } else {
    ah = al * (1.0f - k);
    for (int c = 0; c < 3; ++c) {
      ch[c] = unorm8(d[c]);
    }
  }
  if (af == 0.0f) {
    if (job.has_fill) {
      for (int c = 0; c < 3; ++c) {
        d[c] = quantize8(ch[c]);
      }
    }
    d[3] = quantize8(ah);
    return;
  }
  const float a = af + ah * (1.0f - af);
  for (int c = 0; c < 3; ++c) {
    const float cf = unorm8(s[c]);
    d[c] = quantize8(a > 0.0f ? (cf * af + ch[c] * ah * (1.0f - af)) / a : 0.0f);
  }
  d[3] = quantize8(a);
}

bool move_tile(const MoveJob &job, Raster &raster, int tx, int ty, const IRect &sub) {
  thread_local ScratchBuffer<std::uint8_t> km_buffer;
  ScratchLease<std::uint8_t> km(km_buffer);
  thread_local ScratchBuffer<std::uint8_t> ks_buffer;
  ScratchLease<std::uint8_t> ks(ks_buffer);
  thread_local ScratchBuffer<std::uint8_t> px_buffer;
  ScratchLease<std::uint8_t> px(px_buffer);
  const std::size_t n = static_cast<std::size_t>(sub.w) * static_cast<std::size_t>(sub.h);
  km.resize(n);
  ks.resize(n);
  px.resize(n * 4);
  const IRect from{sub.x - job.dx, sub.y - job.dy, sub.w, sub.h};
  bool here = gather_coverage(*job.selection, sub, km.data());
  bool there = gather_coverage(*job.selection, from, ks.data());
  if (!here && !there) {
    return false;
  }
  gather_pixels(*job.src, from, px.data());
  const Tile *current = raster.tile(tx, ty);
  bool any = false;
  for (std::size_t i = 0; i < n && !any; ++i) {
    if (ks[i] != 0 && px[i * 4 + 3] != 0) {
      any = true;
    } else if (km[i] != 0 && (job.has_fill || current)) {
      any = true;
    }
  }
  if (!any) {
    return false;
  }
  Tile &tile = raster.writable(tx, ty);
  const int ox = tx * kTileSize;
  const int oy = ty * kTileSize;
  for (int y = 0; y < sub.h; ++y) {
    std::uint8_t *d =
        tile.px + static_cast<std::size_t>(sub.y + y - oy) * kTileStride + static_cast<std::size_t>(sub.x - ox) * 4;
    const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(sub.w);
    for (int x = 0; x < sub.w; ++x, d += 4) {
      const std::size_t i = row + static_cast<std::size_t>(x);
      const std::uint8_t *s = px.data() + i * 4;
      if (km[i] == 0 && (ks[i] == 0 || s[3] == 0)) {
        continue;
      }
      move_pixel(job, d, s, km[i], ks[i]);
    }
  }
  raster.finish(tx, ty);
  return true;
}


void move_pixel_deep(const MoveJob &job, std::uint8_t *dh, std::uint8_t *dl, const std::uint8_t *sh,
                     const std::uint8_t *sl, std::uint8_t km, std::uint8_t ks) {
  const float k = unorm8(km);
  const float af = unorm16(sh, sl, 3) * unorm8(ks);
  const float al = unorm16(dh, dl, 3);
  float ch[3];
  float ah;
  if (job.has_fill) {
    const float fa = job.fill[3];
    ah = al + (fa - al) * k;
    for (int c = 0; c < 3; ++c) {
      ch[c] = ah > 0.0f ? (unorm16(dh, dl, c) * al * (1.0f - k) + job.fill[c] * fa * k) / ah : 0.0f;
    }
  } else {
    ah = al * (1.0f - k);
    for (int c = 0; c < 3; ++c) {
      ch[c] = unorm16(dh, dl, c);
    }
  }
  if (af == 0.0f) {
    if (job.has_fill) {
      for (int c = 0; c < 3; ++c) {
        store16(dh, dl, c, ch[c]);
      }
    }
    store16(dh, dl, 3, ah);
    return;
  }
  const float a = af + ah * (1.0f - af);
  for (int c = 0; c < 3; ++c) {
    store16(dh, dl, c, a > 0.0f ? (unorm16(sh, sl, c) * af + ch[c] * ah * (1.0f - af)) / a : 0.0f);
  }
  store16(dh, dl, 3, a);
}

bool move_tile_deep(const MoveJob &job, Raster &raster, Raster &low, int tx, int ty, const IRect &sub) {
  thread_local ScratchBuffer<std::uint8_t> km_buffer;
  ScratchLease<std::uint8_t> km(km_buffer);
  thread_local ScratchBuffer<std::uint8_t> ks_buffer;
  ScratchLease<std::uint8_t> ks(ks_buffer);
  thread_local ScratchBuffer<std::uint8_t> hi_buffer;
  ScratchLease<std::uint8_t> hi(hi_buffer);
  thread_local ScratchBuffer<std::uint8_t> lo_buffer;
  ScratchLease<std::uint8_t> lo(lo_buffer);
  const std::size_t n = static_cast<std::size_t>(sub.w) * static_cast<std::size_t>(sub.h);
  km.resize(n);
  ks.resize(n);
  hi.resize(n * 4);
  lo.resize(n * 4);
  const IRect from{sub.x - job.dx, sub.y - job.dy, sub.w, sub.h};
  bool here = gather_coverage(*job.selection, sub, km.data());
  bool there = gather_coverage(*job.selection, from, ks.data());
  if (!here && !there) {
    return false;
  }
  gather_pixels(*job.src, from, hi.data());
  gather_pixels(*job.src_low, from, lo.data(), job.src);
  const bool current = raster.tile(tx, ty) || low.tile(tx, ty);
  bool any = false;
  for (std::size_t i = 0; i < n && !any; ++i) {
    if (ks[i] != 0 && (hi[i * 4 + 3] != 0 || lo[i * 4 + 3] != 0)) {
      any = true;
    } else if (km[i] != 0 && (job.has_fill || current)) {
      any = true;
    }
  }
  if (!any) {
    return false;
  }
  Tile *h = nullptr;
  Tile *l = nullptr;
  writable_pair(raster, low, tx, ty, h, l);
  const int ox = tx * kTileSize;
  const int oy = ty * kTileSize;
  for (int y = 0; y < sub.h; ++y) {
    const std::size_t at = static_cast<std::size_t>(sub.y + y - oy) * kTileStride + static_cast<std::size_t>(sub.x - ox) * 4;
    std::uint8_t *dh = h->px + at;
    std::uint8_t *dl = l->px + at;
    const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(sub.w);
    for (int x = 0; x < sub.w; ++x, dh += 4, dl += 4) {
      const std::size_t i = row + static_cast<std::size_t>(x);
      const std::uint8_t *sh = hi.data() + i * 4;
      const std::uint8_t *sl = lo.data() + i * 4;
      if (km[i] == 0 && (ks[i] == 0 || (sh[3] == 0 && sl[3] == 0))) {
        continue;
      }
      move_pixel_deep(job, dh, dl, sh, sl, km[i], ks[i]);
    }
  }
  finish_pair(raster, low, tx, ty);
  return true;
}

}

IRect move_pixels(Raster &raster, const Mask &selection, int dx, int dy, const Rgba8 *fill, ThreadPool &pool,
                  Raster *low) {
  const IRect canvas = raster.canvas();
  const IRect before = intersect(selection.bounds(), canvas);
  const IRect after = intersect({before.x + dx, before.y + dy, before.w, before.h}, canvas);
  const IRect region = unite(before, after);
  if (region.empty()) {
    return {};
  }
  const Raster src = raster;
  const Raster src_low = low ? *low : Raster();
  MoveJob job;
  job.src = &src;
  job.src_low = &src_low;
  job.selection = &selection;
  job.dx = dx;
  job.dy = dy;
  if (fill) {
    job.has_fill = true;
    for (int c = 0; c < 4; ++c) {
      job.fill[c] = unorm8((*fill)[static_cast<std::size_t>(c)]);
    }
  }
  const TileRange tiles = tile_range(region);
  std::vector<std::uint8_t> touched(tiles.count(), 0);
  parallel_tiles(pool, tiles, [&](int tx, int ty, std::size_t i) {
    IRect sub = intersect(raster.tile_rect(tx, ty), region);
    if (!sub.empty() && (low ? move_tile_deep(job, raster, *low, tx, ty, sub) : move_tile(job, raster, tx, ty, sub))) {
      touched[i] = 1;
    }
  });
  for (std::uint8_t t : touched) {
    if (t) {
      return region;
    }
  }
  return {};
}

}
