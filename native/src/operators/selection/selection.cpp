#include "editor/operators/selection/selection.hpp"

#include "editor/base/color_math.hpp"
#include "editor/base/scratch.hpp"
#include "editor/operators/composite/raster_ops.hpp"

#include "editor/base/sha256.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>

#include "selection_internal.hpp"

namespace editor {

using namespace selection_internal;

namespace {

float color_range_value(const ColorRangeSpec &spec, int r, int g, int b) {
  using Range = ColorRangeSpec::Range;
  if (spec.range != Range::Sampled) {
    const float y = static_cast<float>(luma601_milli(r, g, b)) / 1000.0f;
    switch (spec.range) {
    case Range::Shadows:
      return std::clamp((128.0f - y) / 64.0f, 0.0f, 1.0f);
    case Range::Highlights:
      return std::clamp((y - 128.0f) / 64.0f, 0.0f, 1.0f);
    default:
      return std::clamp(1.0f - (std::fabs(y - 128.0f) - 32.0f) / 32.0f, 0.0f, 1.0f);
    }
  }
  float best = 1e9f;
  for (const auto &c : spec.colors) {
    const float dr = static_cast<float>(r - c[0]);
    const float dg = static_cast<float>(g - c[1]);
    const float db = static_cast<float>(b - c[2]);
    best = std::min(best, std::sqrt(dr * dr + dg * dg + db * db));
  }
  const float f = static_cast<float>(spec.fuzziness);
  if (f <= 0.0f) {
    return best == 0.0f ? 1.0f : 0.0f;
  }
  return std::clamp((f - best) / (f / 2.0f), 0.0f, 1.0f);
}

}

namespace selection_internal {

SelectionPtr finish_selection(Mask mask) {
  if (mask.empty()) {
    return nullptr;
  }
  return std::make_shared<const Mask>(std::move(mask));
}

}

const NameEntry<SelectMode> kSelectModeNames[4] = {{"replace", SelectMode::Replace},
                                                   {"add", SelectMode::Add},
                                                   {"subtract", SelectMode::Subtract},
                                                   {"intersect", SelectMode::Intersect}};

bool parse_select_mode(const std::string &name, SelectMode &mode) { return find_name(kSelectModeNames, name, mode); }

bool same_selection(const Mask *a, const Mask *b) {
  if (a == b) {
    return true;
  }
  if (!a || !b || a->width() != b->width() || a->height() != b->height()) {
    return false;
  }
  for (int ty = 0; ty < a->tiles_y(); ++ty) {
    for (int tx = 0; tx < a->tiles_x(); ++tx) {
      if (a->tile_ptr(tx, ty) != b->tile_ptr(tx, ty)) {
        return false;
      }
    }
  }
  return true;
}

Coverage color_range_coverage(const Raster &raster, const std::vector<CompositeLayer> *composite,
                              const ColorRangeSpec &spec, ThreadPool &pool) {
  Coverage out{Mask(raster.width(), raster.height()), 255};
  pool.parallel_for(out.grid.tile_count(), [&](std::size_t i) {
    const int tx = static_cast<int>(i % static_cast<std::size_t>(out.grid.tiles_x()));
    const int ty = static_cast<int>(i / static_cast<std::size_t>(out.grid.tiles_x()));
    const IRect rect = out.grid.tile_rect(tx, ty);
    const IRect local = local_of(rect, tx, ty);
    const std::uint8_t *src = nullptr;
    thread_local ScratchBuffer<std::uint8_t> composed_buffer;
    ScratchLease<std::uint8_t> composed(composed_buffer);
    if (composite) {
      composed.assign(kTileBytes, 0);
      composite_tile(*composite, tx, ty, rect,
                     composed.data() + static_cast<std::size_t>(local.y) * kTileStride +
                         static_cast<std::size_t>(local.x) * 4,
                     kTileStride);
      src = composed.data();
    } else if (const Tile *t = raster.tile(tx, ty)) {
      src = t->px;
    }
    if (!src) {
      return;
    }
    auto tile = new_mask_tile();
    for (int y = local.y; y < local.bottom(); ++y) {
      const std::uint8_t *p = src + static_cast<std::size_t>(y) * kTileStride;
      std::uint8_t *d = tile->px + static_cast<std::size_t>(y) * kTileSize;
      for (int x = local.x; x < local.right(); ++x) {
        const std::uint8_t *q = p + static_cast<std::size_t>(x) * 4;
        if (q[3] == 0) {
          continue;
        }
        const float v = color_range_value(spec, q[0], q[1], q[2]) * (q[3] / 255.0f);
        d[x] = static_cast<std::uint8_t>(std::lround(v * 255.0f));
      }
    }
    out.grid.set_tile(tx, ty, finish_mask_tile(std::move(tile), local));
  });
  return out;
}

Coverage alpha_coverage(const Raster &raster, ThreadPool &pool) {
  Coverage out{Mask(raster.width(), raster.height()), 255};
  pool.parallel_for(out.grid.tile_count(), [&](std::size_t i) {
    int tx = static_cast<int>(i % static_cast<std::size_t>(out.grid.tiles_x()));
    int ty = static_cast<int>(i / static_cast<std::size_t>(out.grid.tiles_x()));
    const Tile *src = raster.tile(tx, ty);
    if (!src || src->bounds.empty()) {
      return;
    }
    auto tile = new_mask_tile();
    const IRect local = local_of(out.grid.tile_rect(tx, ty), tx, ty);
    for (int y = local.y; y < local.bottom(); ++y) {
      const std::uint8_t *p = src->px + static_cast<std::size_t>(y) * kTileStride;
      std::uint8_t *d = tile->px + static_cast<std::size_t>(y) * kTileSize;
      for (int x = local.x; x < local.right(); ++x) {
        d[x] = p[static_cast<std::size_t>(x) * 4 + 3];
      }
    }
    out.grid.set_tile(tx, ty, finish_mask_tile(std::move(tile), local));
  });
  return out;
}

Coverage opaque_coverage(const Raster &raster, const Mask &within, ThreadPool &pool) {
  Coverage out{Mask(raster.width(), raster.height()), 255};
  pool.parallel_for(out.grid.tile_count(), [&](std::size_t i) {
    int tx = static_cast<int>(i % static_cast<std::size_t>(out.grid.tiles_x()));
    int ty = static_cast<int>(i / static_cast<std::size_t>(out.grid.tiles_x()));
    const Tile *src = raster.tile(tx, ty);
    if (!within.tile(tx, ty) || !src || src->bounds.empty()) {
      return;
    }
    auto tile = new_mask_tile();
    const IRect local = local_of(out.grid.tile_rect(tx, ty), tx, ty);
    for (int y = local.y; y < local.bottom(); ++y) {
      const std::uint8_t *p = src->px + static_cast<std::size_t>(y) * kTileStride;
      std::uint8_t *d = tile->px + static_cast<std::size_t>(y) * kTileSize;
      for (int x = local.x; x < local.right(); ++x) {
        d[x] = p[static_cast<std::size_t>(x) * 4 + 3] ? 255 : 0;
      }
    }
    out.grid.set_tile(tx, ty, finish_mask_tile(std::move(tile), local));
  });
  return out;
}

SelectionPtr invert_selection(const Mask *existing, int width, int height, ThreadPool &pool) {
  Mask out(width, height);
  if (existing && (existing->width() != width || existing->height() != height)) {
    existing = nullptr;
  }
  pool.parallel_for(out.tile_count(), [&](std::size_t i) {
    int tx = static_cast<int>(i % static_cast<std::size_t>(out.tiles_x()));
    int ty = static_cast<int>(i / static_cast<std::size_t>(out.tiles_x()));
    const IRect local = local_of(out.tile_rect(tx, ty), tx, ty);
    const MaskTile *e = existing ? existing->tile(tx, ty) : nullptr;
    if (!e) {
      out.set_tile(tx, ty, uniform_tile(255, local));
      return;
    }
    if (e->uniform == 255) {
      return;
    }
    auto tile = new_mask_tile();
    for (int y = local.y; y < local.bottom(); ++y) {
      const std::size_t row = static_cast<std::size_t>(y) * kTileSize;
      for (int x = local.x; x < local.right(); ++x) {
        tile->px[row + static_cast<std::size_t>(x)] =
            static_cast<std::uint8_t>(255 - e->px[row + static_cast<std::size_t>(x)]);
      }
    }
    out.set_tile(tx, ty, finish_mask_tile(std::move(tile), local));
  });
  return finish_selection(std::move(out));
}

SelectionPtr translate_selection(const Mask &existing, int dx, int dy, ThreadPool &pool) {
  const int width = existing.width();
  const int height = existing.height();
  Mask out(width, height);
  pool.parallel_for(out.tile_count(), [&](std::size_t i) {
    int tx = static_cast<int>(i % static_cast<std::size_t>(out.tiles_x()));
    int ty = static_cast<int>(i / static_cast<std::size_t>(out.tiles_x()));
    const IRect dest = out.tile_rect(tx, ty);
    const IRect local = local_of(dest, tx, ty);
    IRect source = clip_rect64(static_cast<std::int64_t>(dest.x) - dx, static_cast<std::int64_t>(dest.y) - dy, dest.w,
                               dest.h, existing.canvas());
    if (source.empty()) {
      return;
    }
    if (complete_tile(local) && source.w == kTileSize && source.h == kTileSize && source.x % kTileSize == 0 &&
        source.y % kTileSize == 0) {
      out.set_tile(tx, ty, existing.tile_ptr(source.x / kTileSize, source.y / kTileSize));
      return;
    }
    std::shared_ptr<MaskTile> tile;
    for (int sy = source.y / kTileSize; sy <= (source.bottom() - 1) / kTileSize; ++sy) {
      for (int sx = source.x / kTileSize; sx <= (source.right() - 1) / kTileSize; ++sx) {
        const MaskTile *src = existing.tile(sx, sy);
        if (!src) {
          continue;
        }
        IRect part = intersect(source, existing.tile_rect(sx, sy));
        if (!tile) {
          tile = new_mask_tile();
        }
        for (int y = part.y; y < part.bottom(); ++y) {
          std::memcpy(tile->px + static_cast<std::size_t>(y + dy - ty * kTileSize) * kTileSize +
                          static_cast<std::size_t>(part.x + dx - tx * kTileSize),
                      mask_row(*src, part.x - sx * kTileSize, y - sy * kTileSize), static_cast<std::size_t>(part.w));
        }
      }
    }
    if (tile) {
      out.set_tile(tx, ty, finish_mask_tile(std::move(tile), local));
    }
  });
  return finish_selection(std::move(out));
}

void read_selection(const Mask &mask, const IRect &rect, std::uint8_t *dst, std::size_t stride, ThreadPool &pool,
                    std::uint8_t null_value) {
  IRect r = intersect(rect, mask.canvas());
  std::vector<std::size_t> list = tiles_in(mask, r);
  pool.parallel_for(list.size(), [&](std::size_t k) {
    int tx = static_cast<int>(list[k] % static_cast<std::size_t>(mask.tiles_x()));
    int ty = static_cast<int>(list[k] / static_cast<std::size_t>(mask.tiles_x()));
    IRect sub = intersect(mask.tile_rect(tx, ty), r);
    const MaskTile *t = mask.tile(tx, ty);
    for (int y = sub.y; y < sub.bottom(); ++y) {
      std::uint8_t *o = dst + static_cast<std::size_t>(y - rect.y) * stride + static_cast<std::size_t>(sub.x - rect.x);
      if (t) {
        std::memcpy(o, mask_row(*t, sub.x - tx * kTileSize, y - ty * kTileSize), static_cast<std::size_t>(sub.w));
      } else {
        std::memset(o, null_value, static_cast<std::size_t>(sub.w));
      }
    }
  });
}

}
