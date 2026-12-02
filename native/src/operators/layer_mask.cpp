#include "editor/operators/layer_mask.hpp"

#include "editor/operators/blend.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/operators/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include "layer_mask_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace editor {

using namespace mask_internal;

bool parse_mask_source(const std::string &name, MaskSource &source) {
  if (name == "reveal_all") {
    source = MaskSource::RevealAll;
  } else if (name == "hide_all") {
    source = MaskSource::HideAll;
  } else if (name == "selection") {
    source = MaskSource::Selection;
  } else if (name == "selection_inverse") {
    source = MaskSource::SelectionInverse;
  } else {
    return false;
  }
  return true;
}

LayerMask make_layer_mask(MaskSource source, const MaskPtr &selection, int width, int height, ThreadPool &pool) {
  const bool has_selection = selection && selection->width() == width && selection->height() == height;
  if (source == MaskSource::Selection && !has_selection) {
    source = MaskSource::RevealAll;
  } else if (source == MaskSource::SelectionInverse && !has_selection) {
    source = MaskSource::HideAll;
  }
  LayerMask out;
  switch (source) {
  case MaskSource::RevealAll:
    out.value = 255;
    out.grid = std::make_shared<const Mask>(width, height);
    break;
  case MaskSource::HideAll:
    out.value = 0;
    out.grid = std::make_shared<const Mask>(width, height);
    break;
  case MaskSource::Selection:
    out.value = 0;
    out.grid = selection;
    break;
  case MaskSource::SelectionInverse: {
    out.value = 255;
    Mask grid(width, height);
    const Mask &sel = *selection;
    pool.parallel_for(grid.tile_count(), [&](std::size_t i) {
      int tx = 0;
      int ty = 0;
      tile_xy(grid, i, tx, ty);
      const MaskTile *e = sel.tile(tx, ty);
      if (!e) {
        return;
      }
      const IRect local = local_of(grid.tile_rect(tx, ty), tx, ty);
      auto tile = blank_tile(0, local);
      for (int y = local.y; y < local.bottom(); ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * kTileSize;
        for (int x = local.x; x < local.right(); ++x) {
          tile->px[row + static_cast<std::size_t>(x)] =
              static_cast<std::uint8_t>(255 - e->px[row + static_cast<std::size_t>(x)]);
        }
      }
      grid.set_tile(tx, ty, finish_mask_tile(std::move(tile), local, 255));
    });
    out.grid = std::make_shared<const Mask>(std::move(grid));
    break;
  }
  }
  return out;
}

const MaskTile *layer_mask_tile(const Mask &grid, std::uint8_t value, int tx, int ty) {
  const MaskTile *t = grid.tile(tx, ty);
  return t ? t : uniform_mask_tile(value).get();
}

std::uint8_t layer_mask_at(const LayerMask &mask, int x, int y) {
  const Mask &grid = *mask.grid;
  if (x < 0 || y < 0 || x >= grid.width() || y >= grid.height()) {
    return mask.value;
  }
  const MaskTile *t = grid.tile(x / kTileSize, y / kTileSize);
  return t ? *mask_row(*t, x % kTileSize, y % kTileSize) : mask.value;
}

IRect stored_bounds(const Mask &grid) {
  IRect out;
  for (int ty = 0; ty < grid.tiles_y(); ++ty) {
    for (int tx = 0; tx < grid.tiles_x(); ++tx) {
      if (grid.tile(tx, ty)) {
        out = unite(out, grid.tile_rect(tx, ty));
      }
    }
  }
  return out;
}

bool same_layer_mask(const LayerMask *a, const LayerMask *b) {
  if (!a || !b) {
    return !a && !b;
  }
  return a->value == b->value && a->enabled == b->enabled && same_selection(a->grid.get(), b->grid.get());
}

std::shared_ptr<MaskTile> editable_mask_tile(const Mask &grid, std::uint8_t value, int tx, int ty) {
  const MaskTile *t = grid.tile(tx, ty);
  if (!t) {
    return blank_tile(value, local_of(grid.tile_rect(tx, ty), tx, ty));
  }
  auto copy = std::make_shared<MaskTile>(*t);
  copy->digest_valid = false;
  return copy;
}

void read_layer_mask(const LayerMask &mask, const IRect &rect, std::uint8_t *dst, std::size_t stride,
                     ThreadPool &pool) {
  read_selection(*mask.grid, rect, dst, stride, pool, mask.value);
}

std::vector<std::uint8_t> mask_thumbnail(const LayerMask &mask, int max, int &out_width, int &out_height,
                                         ThreadPool &pool) {
  const Mask &grid = *mask.grid;
  const int w = grid.width();
  const int h = grid.height();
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
    std::vector<std::uint64_t> sums(static_cast<std::size_t>(tw), 0);
    std::vector<std::uint8_t> row(static_cast<std::size_t>(w));
    for (int y = y0; y < y1; ++y) {
      read_row(grid, mask.value, y, 0, w - 1, row.data());
      for (int x = 0; x < w; ++x) {
        sums[static_cast<std::size_t>(xmap[static_cast<std::size_t>(x)])] += row[static_cast<std::size_t>(x)];
      }
    }
    for (int ox = 0; ox < tw; ++ox) {
      int x0 = static_cast<int>(static_cast<std::int64_t>(ox) * w / tw);
      int x1 = static_cast<int>(static_cast<std::int64_t>(ox + 1) * w / tw);
      std::uint64_t count = static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0);
      std::uint8_t v = static_cast<std::uint8_t>((sums[static_cast<std::size_t>(ox)] + count / 2) / count);
      std::uint8_t *o =
          out.data() + (static_cast<std::size_t>(oy) * static_cast<std::size_t>(tw) + static_cast<std::size_t>(ox)) * 4;
      o[0] = v;
      o[1] = v;
      o[2] = v;
      o[3] = 255;
    }
  });
  return out;
}

MaskPtr mask_from_bytes(int width, int height, std::uint8_t value, const IRect &rect, const std::uint8_t *bytes,
                        std::size_t stride, ThreadPool &pool) {
  Mask out(width, height);
  const IRect area = intersect(rect, out.canvas());
  pool.parallel_for(out.tile_count(), [&](std::size_t i) {
    int tx = 0;
    int ty = 0;
    tile_xy(out, i, tx, ty);
    const IRect dest = out.tile_rect(tx, ty);
    const IRect part = intersect(dest, area);
    if (part.empty()) {
      return;
    }
    const IRect local = local_of(dest, tx, ty);
    auto tile = blank_tile(value, local);
    for (int y = part.y; y < part.bottom(); ++y) {
      std::memcpy(tile->px + static_cast<std::size_t>(y - ty * kTileSize) * kTileSize +
                      static_cast<std::size_t>(part.x - tx * kTileSize),
                  bytes + static_cast<std::size_t>(y - rect.y) * stride + static_cast<std::size_t>(part.x - rect.x),
                  static_cast<std::size_t>(part.w));
    }
    out.set_tile(tx, ty, finish_mask_tile(std::move(tile), local, value));
  });
  return std::make_shared<const Mask>(std::move(out));
}

IRect apply_mask_to_alpha(Raster &raster, const LayerMask &mask, ThreadPool &pool) {
  const Mask &grid = *mask.grid;
  std::vector<std::pair<int, int>> list;
  for (int ty = 0; ty < raster.tiles_y(); ++ty) {
    for (int tx = 0; tx < raster.tiles_x(); ++tx) {
      const Tile *t = raster.tile(tx, ty);
      if (t && !t->bounds.empty()) {
        list.emplace_back(tx, ty);
      }
    }
  }
  std::vector<IRect> boxes(list.size());
  pool.parallel_for(list.size(), [&](std::size_t i) {
    const int tx = list[i].first;
    const int ty = list[i].second;
    const MaskTile *m = layer_mask_tile(grid, mask.value, tx, ty);
    if (m->uniform == 255) {
      return;
    }
    const Tile *src = raster.tile(tx, ty);
    const IRect b = src->bounds;
    bool change = false;
    for (int y = b.y; y < b.bottom() && !change; ++y) {
      const std::uint8_t *p = src->px + static_cast<std::size_t>(y) * kTileStride;
      const std::uint8_t *k = mask_row(*m, 0, y);
      for (int x = b.x; x < b.right(); ++x) {
        if (p[static_cast<std::size_t>(x) * 4 + 3] != 0 && k[x] != 255) {
          change = true;
          break;
        }
      }
    }
    if (!change) {
      return;
    }
    Tile &tile = raster.writable(tx, ty);
    for (int y = b.y; y < b.bottom(); ++y) {
      std::uint8_t *p = tile.px + static_cast<std::size_t>(y) * kTileStride;
      const std::uint8_t *k = mask_row(*m, 0, y);
      for (int x = b.x; x < b.right(); ++x) {
        std::uint8_t &a = p[static_cast<std::size_t>(x) * 4 + 3];
        if (a != 0 && k[x] != 255) {
          a = quantize8(unorm8(a) * unorm8(k[x]));
        }
      }
    }
    raster.finish(tx, ty);
    boxes[i] = {b.x + tx * kTileSize, b.y + ty * kTileSize, b.w, b.h};
  });
  IRect out;
  for (const IRect &b : boxes) {
    out = unite(out, b);
  }
  return out;
}

void read_level_mask(const LayerMask &mask, int width, int height, const IRect &rect, int level, std::uint8_t *dst,
                     std::size_t stride, ThreadPool &pool) {
  const int n = 1 << level;
  constexpr int kBandRows = 64;
  for (int band = rect.y; band < rect.bottom(); band += kBandRows) {
    const int rows = std::min(kBandRows, rect.bottom() - band);
    const IRect src = clip_rect64(static_cast<std::int64_t>(rect.x) * n, static_cast<std::int64_t>(band) * n,
                                  static_cast<std::int64_t>(rect.w) * n, static_cast<std::int64_t>(rows) * n,
                                  IRect{0, 0, width, height});
    std::vector<std::uint8_t> full(static_cast<std::size_t>(src.w) * static_cast<std::size_t>(src.h));
    read_layer_mask(mask, src, full.data(), static_cast<std::size_t>(src.w), pool);
    pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t i) {
      const int oy = band + static_cast<int>(i);
      std::uint8_t *row = dst + static_cast<std::size_t>(oy - rect.y) * stride;
      const int y0 = oy * n - src.y;
      const int y1 = std::min(src.h, y0 + n);
      for (int ox = rect.x; ox < rect.right(); ++ox) {
        const int x0 = ox * n - src.x;
        const int x1 = std::min(src.w, x0 + n);
        std::uint64_t sum = 0;
        for (int y = y0; y < y1; ++y) {
          const std::uint8_t *p = full.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(src.w);
          for (int x = x0; x < x1; ++x) {
            sum += p[x];
          }
        }
        const std::uint64_t count = static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0);
        row[ox - rect.x] = static_cast<std::uint8_t>(count ? (2 * sum + count) / (2 * count) : mask.value);
      }
    });
  }
}

bool mask_uniform(const LayerMask &mask, int width, int height, const IRect &rect, int level, std::uint8_t &out) {
  const IRect base = clip_rect64(static_cast<std::int64_t>(rect.x) << level, static_cast<std::int64_t>(rect.y) << level,
                                 static_cast<std::int64_t>(rect.w) << level, static_cast<std::int64_t>(rect.h) << level,
                                 IRect{0, 0, width, height});
  if (base.empty()) {
    return false;
  }
  const Mask &grid = *mask.grid;
  bool first = true;
  for (int ty = base.y / kTileSize; ty * kTileSize < base.bottom(); ++ty) {
    for (int tx = base.x / kTileSize; tx * kTileSize < base.right(); ++tx) {
      const MaskTile *tile = layer_mask_tile(grid, mask.value, tx, ty);
      std::uint8_t value = 0;
      if (tile->uniform >= 0) {
        value = static_cast<std::uint8_t>(tile->uniform);
      } else {
        const IRect sub = intersect(base, grid.tile_rect(tx, ty));
        const std::uint8_t *origin = tile->px + static_cast<std::size_t>(sub.y - ty * kTileSize) * kTileSize +
                                     static_cast<std::size_t>(sub.x - tx * kTileSize);
        if (!span_uniform(origin, kTileSize, sub.w, sub.h, 1, &value)) {
          return false;
        }
      }
      if (first) {
        out = value;
        first = false;
      } else if (value != out) {
        return false;
      }
    }
  }
  return true;
}

void refresh_mask_display(LayerMask &mask, int width, int height, ThreadPool &pool) {
  if (mask.density >= 1.0 && mask.feather <= 0.0) {
    mask.shown.reset();
    mask.shown_from.reset();
    return;
  }
  if (mask.shown && mask.shown_from == mask.grid && mask.shown_density == mask.density &&
      mask.shown_feather == mask.feather) {
    return;
  }
  const IRect canvas{0, 0, width, height};
  const std::size_t n = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
  std::vector<std::uint8_t> bytes(n);
  read_layer_mask(mask, canvas, bytes.data(), static_cast<std::size_t>(width), pool);
  if (mask.feather > 0.0) {
    const int pad = static_cast<int>(std::ceil(mask.feather * 3.0)) + 1;
    const int pw = width + 2 * pad;
    const int ph = height + 2 * pad;
    std::vector<std::uint8_t> padded(static_cast<std::size_t>(pw) * static_cast<std::size_t>(ph));
    for (int y = 0; y < ph; ++y) {
      const int sy = std::clamp(y - pad, 0, height - 1);
      for (int x = 0; x < pw; ++x) {
        const int sx = std::clamp(x - pad, 0, width - 1);
        padded[static_cast<std::size_t>(y) * pw + x] = bytes[static_cast<std::size_t>(sy) * width + sx];
      }
    }
    const IRect whole{0, 0, pw, ph};
    MaskPtr raw = mask_from_bytes(pw, ph, 0, whole, padded.data(), static_cast<std::size_t>(pw), pool);
    LayerMask soft;
    soft.grid = feather_selection(*raw, mask.feather, pool);
    soft.value = 0;
    if (soft.grid) {
      read_layer_mask(soft, {pad, pad, width, height}, bytes.data(), static_cast<std::size_t>(width), pool);
    } else {
      std::fill(bytes.begin(), bytes.end(), std::uint8_t{0});
    }
  }
  const double d = std::clamp(mask.density, 0.0, 1.0);
  auto dense = [d](std::uint8_t v) { return static_cast<std::uint8_t>(std::lround(255.0 - d * (255.0 - v))); };
  if (d < 1.0) {
    for (std::uint8_t &v : bytes) {
      v = dense(v);
    }
  }
  mask.shown_value = dense(mask.value);
  mask.shown =
      mask_from_bytes(width, height, mask.shown_value, canvas, bytes.data(), static_cast<std::size_t>(width), pool);
  mask.shown_from = mask.grid;
  mask.shown_density = mask.density;
  mask.shown_feather = mask.feather;
}

}
