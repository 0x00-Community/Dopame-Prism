#include "editor/move_pixels.hpp"

#include "editor/blend.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <cstring>
#include <vector>

namespace editor {

namespace {

void gather_pixels(const Raster &raster, const IRect &rect, std::uint8_t *dst) {
  const std::size_t stride = static_cast<std::size_t>(rect.w) * 4;
  std::memset(dst, 0, stride * static_cast<std::size_t>(rect.h));
  IRect r = intersect(rect, raster.canvas());
  if (r.empty()) {
    return;
  }
  for (int ty = r.y / kTileSize; ty <= (r.bottom() - 1) / kTileSize; ++ty) {
    for (int tx = r.x / kTileSize; tx <= (r.right() - 1) / kTileSize; ++tx) {
      const Tile *t = raster.tile(tx, ty);
      if (!t) {
        continue;
      }
      IRect part = intersect(r, raster.tile_rect(tx, ty));
      for (int y = part.y; y < part.bottom(); ++y) {
        std::memcpy(dst + static_cast<std::size_t>(y - rect.y) * stride + static_cast<std::size_t>(part.x - rect.x) * 4,
                    t->px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride +
                        static_cast<std::size_t>(part.x - tx * kTileSize) * 4,
                    static_cast<std::size_t>(part.w) * 4);
      }
    }
  }
}

bool gather_coverage(const Mask &mask, const IRect &rect, std::uint8_t *dst) {
  const std::size_t stride = static_cast<std::size_t>(rect.w);
  std::memset(dst, 0, stride * static_cast<std::size_t>(rect.h));
  IRect r = intersect(rect, mask.canvas());
  if (r.empty()) {
    return false;
  }
  bool any = false;
  for (int ty = r.y / kTileSize; ty <= (r.bottom() - 1) / kTileSize; ++ty) {
    for (int tx = r.x / kTileSize; tx <= (r.right() - 1) / kTileSize; ++tx) {
      const MaskTile *t = mask.tile(tx, ty);
      if (!t) {
        continue;
      }
      any = true;
      IRect part = intersect(r, mask.tile_rect(tx, ty));
      for (int y = part.y; y < part.bottom(); ++y) {
        std::memcpy(dst + static_cast<std::size_t>(y - rect.y) * stride + static_cast<std::size_t>(part.x - rect.x),
                    mask_row(*t, part.x - tx * kTileSize, y - ty * kTileSize), static_cast<std::size_t>(part.w));
      }
    }
  }
  return any;
}

struct MoveJob {
  const Raster *src = nullptr;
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
  thread_local std::vector<std::uint8_t> km;
  thread_local std::vector<std::uint8_t> ks;
  thread_local std::vector<std::uint8_t> px;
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

}

IRect move_pixels(Raster &raster, const Mask &selection, int dx, int dy, const Rgba8 *fill, ThreadPool &pool) {
  const IRect canvas = raster.canvas();
  const IRect before = intersect(selection.bounds(), canvas);
  const IRect after = intersect({before.x + dx, before.y + dy, before.w, before.h}, canvas);
  const IRect region = unite(before, after);
  if (region.empty()) {
    return {};
  }
  const Raster src = raster;
  MoveJob job;
  job.src = &src;
  job.selection = &selection;
  job.dx = dx;
  job.dy = dy;
  if (fill) {
    job.has_fill = true;
    for (int c = 0; c < 4; ++c) {
      job.fill[c] = unorm8((*fill)[static_cast<std::size_t>(c)]);
    }
  }
  std::vector<std::pair<int, int>> list;
  for (int ty = region.y / kTileSize; ty <= (region.bottom() - 1) / kTileSize; ++ty) {
    for (int tx = region.x / kTileSize; tx <= (region.right() - 1) / kTileSize; ++tx) {
      list.emplace_back(tx, ty);
    }
  }
  std::vector<std::uint8_t> touched(list.size(), 0);
  pool.parallel_for(list.size(), [&](std::size_t i) {
    const int tx = list[i].first;
    const int ty = list[i].second;
    IRect sub = intersect(raster.tile_rect(tx, ty), region);
    if (!sub.empty() && move_tile(job, raster, tx, ty, sub)) {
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
