#include "editor/layer_mask.hpp"

#include "editor/blend.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace editor {

namespace {

IRect local_of(const IRect &r, int tx, int ty) { return {r.x - tx * kTileSize, r.y - ty * kTileSize, r.w, r.h}; }

bool complete(const IRect &local) { return local.w == kTileSize && local.h == kTileSize; }

std::shared_ptr<MaskTile> blank_tile(std::uint8_t value, const IRect &local) {
  auto tile = std::make_shared<MaskTile>();
  std::memset(tile->px, 0, kMaskTilePixels);
  for (int y = local.y; y < local.bottom(); ++y) {
    std::memset(tile->px + static_cast<std::size_t>(y) * kTileSize + static_cast<std::size_t>(local.x), value,
                static_cast<std::size_t>(local.w));
  }
  tile->bounds = {};
  return tile;
}

void tile_xy(const Mask &grid, std::size_t i, int &tx, int &ty) {
  tx = static_cast<int>(i % static_cast<std::size_t>(grid.tiles_x()));
  ty = static_cast<int>(i / static_cast<std::size_t>(grid.tiles_x()));
}

bool any_stored(const Mask &grid, const IRect &rect) {
  IRect r = intersect(rect, grid.canvas());
  if (r.empty()) {
    return false;
  }
  for (int ty = r.y / kTileSize; ty <= (r.bottom() - 1) / kTileSize; ++ty) {
    for (int tx = r.x / kTileSize; tx <= (r.right() - 1) / kTileSize; ++tx) {
      if (grid.tile(tx, ty)) {
        return true;
      }
    }
  }
  return false;
}

int uniform_value(const Mask &grid, std::uint8_t value, const IRect &rect, bool with_default) {
  int same = with_default ? value : -2;
  for (int ty = rect.y / kTileSize; ty <= (rect.bottom() - 1) / kTileSize; ++ty) {
    for (int tx = rect.x / kTileSize; tx <= (rect.right() - 1) / kTileSize; ++tx) {
      const MaskTile *t = grid.tile(tx, ty);
      int v = t ? t->uniform : value;
      if (v < 0 || (same != -2 && v != same)) {
        return -1;
      }
      same = v;
    }
  }
  return same;
}

void read_row(const Mask &grid, std::uint8_t value, int y, int x0, int x1, std::uint8_t *out) {
  if (y < 0 || y >= grid.height()) {
    std::memset(out, value, static_cast<std::size_t>(x1 - x0 + 1));
    return;
  }
  int x = x0;
  while (x <= x1) {
    if (x < 0 || x >= grid.width()) {
      out[x - x0] = value;
      ++x;
      continue;
    }
    int tx = x / kTileSize;
    int end = std::min(x1, std::min(grid.width() - 1, tx * kTileSize + kTileSize - 1));
    const MaskTile *t = grid.tile(tx, y / kTileSize);
    if (t) {
      std::memcpy(out + (x - x0), mask_row(*t, x - tx * kTileSize, y % kTileSize),
                  static_cast<std::size_t>(end - x + 1));
    } else {
      std::memset(out + (x - x0), value, static_cast<std::size_t>(end - x + 1));
    }
    x = end + 1;
  }
}

inline double quantize_unit(double v) {
  double c = v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
  return std::floor(c * 255.0 + 0.5);
}

struct AxisTaps {
  int first = 0;
  int n = 0;
  double sum = 0.0;
  std::vector<double> w;
};

void mask_taps(Resample mode, double s, double widen, double radius, AxisTaps &t) {
  const double lo = std::ceil(s - radius);
  const double hi = std::floor(s + radius);
  t.first = static_cast<int>(lo);
  t.n = static_cast<int>(hi - lo) + 1;
  if (t.w.size() < static_cast<std::size_t>(std::max(t.n, 1))) {
    t.w.resize(static_cast<std::size_t>(std::max(t.n, 1)));
  }
  t.sum = 0.0;
  for (int k = 0; k < t.n; ++k) {
    double v = resample_kernel(mode, (lo + k - s) / widen);
    t.w[static_cast<std::size_t>(k)] = v;
    t.sum += v;
  }
}

}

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

MaskPtr shift_mask(const Mask &src, std::uint8_t value, int width, int height, int dx, int dy, ThreadPool &pool) {
  Mask out(width, height);
  pool.parallel_for(out.tile_count(), [&](std::size_t i) {
    int tx = 0;
    int ty = 0;
    tile_xy(out, i, tx, ty);
    const IRect dest = out.tile_rect(tx, ty);
    const IRect local = local_of(dest, tx, ty);
    IRect source = clip_rect64(static_cast<std::int64_t>(dest.x) - dx, static_cast<std::int64_t>(dest.y) - dy, dest.w,
                               dest.h, src.canvas());
    if (source.empty()) {
      return;
    }
    if (complete(local) && source.w == kTileSize && source.h == kTileSize && source.x % kTileSize == 0 &&
        source.y % kTileSize == 0) {
      out.set_tile(tx, ty, src.tile_ptr(source.x / kTileSize, source.y / kTileSize));
      return;
    }
    if (!any_stored(src, source)) {
      return;
    }
    auto tile = blank_tile(value, local);
    for (int sy = source.y / kTileSize; sy <= (source.bottom() - 1) / kTileSize; ++sy) {
      for (int sx = source.x / kTileSize; sx <= (source.right() - 1) / kTileSize; ++sx) {
        const MaskTile *s = src.tile(sx, sy);
        if (!s) {
          continue;
        }
        IRect part = intersect(source, src.tile_rect(sx, sy));
        for (int y = part.y; y < part.bottom(); ++y) {
          std::memcpy(tile->px + static_cast<std::size_t>(y + dy - ty * kTileSize) * kTileSize +
                          static_cast<std::size_t>(part.x + dx - tx * kTileSize),
                      mask_row(*s, part.x - sx * kTileSize, y - sy * kTileSize), static_cast<std::size_t>(part.w));
        }
      }
    }
    out.set_tile(tx, ty, finish_mask_tile(std::move(tile), local, value));
  });
  return std::make_shared<const Mask>(std::move(out));
}

MaskPtr resample_mask(const Mask &src, std::uint8_t value, int width, int height, Resample mode, ThreadPool &pool) {
  Mask out(width, height);
  const int sw = src.width();
  const int sh = src.height();
  if (mode == Resample::Nearest) {
    std::vector<int> nx(static_cast<std::size_t>(width));
    std::vector<int> ny(static_cast<std::size_t>(height));
    for (int x = 0; x < width; ++x) {
      nx[static_cast<std::size_t>(x)] = nearest_index(x, sw, width);
    }
    for (int y = 0; y < height; ++y) {
      ny[static_cast<std::size_t>(y)] = nearest_index(y, sh, height);
    }
    pool.parallel_for(out.tile_count(), [&](std::size_t i) {
      int tx = 0;
      int ty = 0;
      tile_xy(out, i, tx, ty);
      const IRect dest = out.tile_rect(tx, ty);
      const IRect local = local_of(dest, tx, ty);
      const int fx0 = nx[static_cast<std::size_t>(dest.x)];
      const int fx1 = nx[static_cast<std::size_t>(dest.right() - 1)];
      const int fy0 = ny[static_cast<std::size_t>(dest.y)];
      const int fy1 = ny[static_cast<std::size_t>(dest.bottom() - 1)];
      if (!any_stored(src, {fx0, fy0, fx1 - fx0 + 1, fy1 - fy0 + 1})) {
        return;
      }
      auto tile = blank_tile(value, local);
      std::vector<std::uint8_t> row(static_cast<std::size_t>(fx1 - fx0 + 1));
      for (int y = dest.y; y < dest.bottom(); ++y) {
        read_row(src, value, ny[static_cast<std::size_t>(y)], fx0, fx1, row.data());
        std::uint8_t *d = tile->px + static_cast<std::size_t>(y - ty * kTileSize) * kTileSize;
        for (int x = dest.x; x < dest.right(); ++x) {
          d[x - tx * kTileSize] = row[static_cast<std::size_t>(nx[static_cast<std::size_t>(x)] - fx0)];
        }
      }
      out.set_tile(tx, ty, finish_mask_tile(std::move(tile), local, value));
    });
    return std::make_shared<const Mask>(std::move(out));
  }
  const ResampleAxis ax = resample_axis(sw, width, mode);
  const ResampleAxis ay = resample_axis(sh, height, mode);
  pool.parallel_for(out.tile_count(), [&](std::size_t i) {
    int tx = 0;
    int ty = 0;
    tile_xy(out, i, tx, ty);
    const IRect dest = out.tile_rect(tx, ty);
    const IRect local = local_of(dest, tx, ty);
    int fx0 = sw;
    int fx1 = -1;
    for (int x = dest.x; x < dest.right(); ++x) {
      fx0 = std::min(fx0, ax.first[static_cast<std::size_t>(x)]);
      fx1 = std::max(fx1, ax.first[static_cast<std::size_t>(x)] + ax.count[static_cast<std::size_t>(x)] - 1);
    }
    int fy0 = sh;
    int fy1 = -1;
    for (int y = dest.y; y < dest.bottom(); ++y) {
      fy0 = std::min(fy0, ay.first[static_cast<std::size_t>(y)]);
      fy1 = std::max(fy1, ay.first[static_cast<std::size_t>(y)] + ay.count[static_cast<std::size_t>(y)] - 1);
    }
    if (!any_stored(src, {fx0, fy0, fx1 - fx0 + 1, fy1 - fy0 + 1})) {
      return;
    }
    const std::size_t cols = static_cast<std::size_t>(dest.w);
    std::vector<float> h(static_cast<std::size_t>(fy1 - fy0 + 1) * cols);
    std::vector<std::uint8_t> row(static_cast<std::size_t>(fx1 - fx0 + 1));
    for (int s = fy0; s <= fy1; ++s) {
      read_row(src, value, s, fx0, fx1, row.data());
      float *hr = h.data() + static_cast<std::size_t>(s - fy0) * cols;
      for (int x = dest.x; x < dest.right(); ++x) {
        const std::size_t xi = static_cast<std::size_t>(x);
        const float *w = ax.weight.data() + ax.offset[xi];
        const std::uint8_t *v = row.data() + (ax.first[xi] - fx0);
        float acc = 0.0f;
        for (int k = 0; k < ax.count[xi]; ++k) {
          acc = acc + w[k] * unorm8(v[k]);
        }
        hr[x - dest.x] = acc;
      }
    }
    auto tile = blank_tile(value, local);
    for (int y = dest.y; y < dest.bottom(); ++y) {
      const std::size_t yi = static_cast<std::size_t>(y);
      const float *w = ay.weight.data() + ay.offset[yi];
      const float *base = h.data() + static_cast<std::size_t>(ay.first[yi] - fy0) * cols;
      std::uint8_t *d = tile->px + static_cast<std::size_t>(y - ty * kTileSize) * kTileSize;
      for (int x = 0; x < dest.w; ++x) {
        float acc = 0.0f;
        for (int k = 0; k < ay.count[yi]; ++k) {
          acc = acc + w[k] * base[static_cast<std::size_t>(k) * cols + static_cast<std::size_t>(x)];
        }
        d[local.x + x] = quantize8(acc);
      }
    }
    out.set_tile(tx, ty, finish_mask_tile(std::move(tile), local, value));
  });
  return std::make_shared<const Mask>(std::move(out));
}

MaskPtr transform_mask(const Mask &src, std::uint8_t value, const Affine &m, Resample mode, ThreadPool &pool) {
  const int sw = src.width();
  const int sh = src.height();
  Mask out(sw, sh);
  const InverseAffine inv = invert_affine(m);
  const double base = mode == Resample::Bicubic ? 2.0 : 1.0;
  const double rx = mode == Resample::Nearest ? 0.0 : base * inv.widen_x;
  const double ry = mode == Resample::Nearest ? 0.0 : base * inv.widen_y;
  const double dv = static_cast<double>(value) / 255.0;
  pool.parallel_for(out.tile_count(), [&](std::size_t i) {
    int tx = 0;
    int ty = 0;
    tile_xy(out, i, tx, ty);
    const IRect dest = out.tile_rect(tx, ty);
    const IRect local = local_of(dest, tx, ty);
    double qx0 = 1e300;
    double qx1 = -1e300;
    double qy0 = 1e300;
    double qy1 = -1e300;
    for (int c = 0; c < 4; ++c) {
      double px = static_cast<double>((c & 1) ? dest.right() : dest.x);
      double py = static_cast<double>((c & 2) ? dest.bottom() : dest.y);
      double qx = inv.xx * px + inv.xy * py + inv.tx;
      double qy = inv.yx * px + inv.yy * py + inv.ty;
      qx0 = std::min(qx0, qx);
      qx1 = std::max(qx1, qx);
      qy0 = std::min(qy0, qy);
      qy1 = std::max(qy1, qy);
    }
    const double lim = 1.0e9;
    double fx0 = std::clamp(std::floor(qx0 - rx - 2.0), -lim, lim);
    double fx1 = std::clamp(std::ceil(qx1 + rx + 2.0), -lim, lim);
    double fy0 = std::clamp(std::floor(qy0 - ry - 2.0), -lim, lim);
    double fy1 = std::clamp(std::ceil(qy1 + ry + 2.0), -lim, lim);
    IRect foot = clip_rect64(static_cast<std::int64_t>(fx0), static_cast<std::int64_t>(fy0),
                             static_cast<std::int64_t>(fx1 - fx0), static_cast<std::int64_t>(fy1 - fy0), src.canvas());
    if (!any_stored(src, foot)) {
      return;
    }
    const bool inside = foot.x == fx0 && foot.y == fy0 && foot.right() == fx1 && foot.bottom() == fy1;
    int same = uniform_value(src, value, foot, !inside);
    if (same >= 0) {
      out.set_tile(tx, ty, finish_mask_tile(blank_tile(static_cast<std::uint8_t>(same), local), local, value));
      return;
    }
    auto tile = blank_tile(value, local);
    thread_local AxisTaps tx_taps;
    thread_local AxisTaps ty_taps;
    for (int y = dest.y; y < dest.bottom(); ++y) {
      std::uint8_t *d = tile->px + static_cast<std::size_t>(y - ty * kTileSize) * kTileSize;
      const double py = static_cast<double>(y) + 0.5;
      for (int x = dest.x; x < dest.right(); ++x) {
        const double px = static_cast<double>(x) + 0.5;
        const double qx = inv.xx * px + inv.xy * py + inv.tx;
        const double qy = inv.yx * px + inv.yy * py + inv.ty;
        std::uint8_t &o = d[x - tx * kTileSize];
        if (mode == Resample::Nearest) {
          double fx = std::floor(qx);
          double fy = std::floor(qy);
          if (fx < 0.0 || fy < 0.0 || fx >= sw || fy >= sh) {
            o = value;
            continue;
          }
          int ix = static_cast<int>(fx);
          int iy = static_cast<int>(fy);
          const MaskTile *t = src.tile(ix / kTileSize, iy / kTileSize);
          o = t ? *mask_row(*t, ix % kTileSize, iy % kTileSize) : value;
          continue;
        }
        const double sx = qx - 0.5;
        const double sy = qy - 0.5;
        if (sx + rx < -1.0 || sy + ry < -1.0 || sx - rx > sw || sy - ry > sh) {
          o = value;
          continue;
        }
        mask_taps(mode, sx, inv.widen_x, rx, tx_taps);
        mask_taps(mode, sy, inv.widen_y, ry, ty_taps);
        const int ix0 = std::max(tx_taps.first, 0);
        const int ix1 = std::min(tx_taps.first + tx_taps.n - 1, sw - 1);
        const int iy0 = std::max(ty_taps.first, 0);
        const int iy1 = std::min(ty_taps.first + ty_taps.n - 1, sh - 1);
        double acc = 0.0;
        for (int iy = iy0; iy <= iy1; ++iy) {
          const double wy = ty_taps.w[static_cast<std::size_t>(iy - ty_taps.first)];
          if (wy == 0.0) {
            continue;
          }
          double racc = 0.0;
          int ix = ix0;
          while (ix <= ix1) {
            const int stx = ix / kTileSize;
            const int end = std::min(ix1, stx * kTileSize + kTileSize - 1);
            const MaskTile *t = src.tile(stx, iy / kTileSize);
            if (t) {
              const std::uint8_t *r = mask_row(*t, 0, iy % kTileSize);
              for (int k = ix; k <= end; ++k) {
                racc += tx_taps.w[static_cast<std::size_t>(k - tx_taps.first)] *
                        (static_cast<double>(r[k - stx * kTileSize]) / 255.0 - dv);
              }
            }
            ix = end + 1;
          }
          acc += wy * racc;
        }
        const double norm = tx_taps.sum * ty_taps.sum;
        const double v = norm != 0.0 ? dv + acc / norm : dv;
        o = static_cast<std::uint8_t>(quantize_unit(v));
      }
    }
    out.set_tile(tx, ty, finish_mask_tile(std::move(tile), local, value));
  });
  return std::make_shared<const Mask>(std::move(out));
}

MaskPtr transform_mask_projective(const Mask &src, std::uint8_t value, const Projective &h, Resample mode,
                                  ThreadPool &pool) {
  const int sw = src.width();
  const int sh = src.height();
  Mask out(sw, sh);
  const Projective inv = invert_projective(h);
  const double *m = inv.m;
  auto at = [&](int x, int y) -> double {
    if (x < 0 || y < 0 || x >= sw || y >= sh) {
      return value;
    }
    const MaskTile *t = src.tile(x / kTileSize, y / kTileSize);
    return t ? *mask_row(*t, x % kTileSize, y % kTileSize) : value;
  };
  pool.parallel_for(out.tile_count(), [&](std::size_t i) {
    int tx = 0;
    int ty = 0;
    tile_xy(out, i, tx, ty);
    const IRect dest = out.tile_rect(tx, ty);
    const IRect local = local_of(dest, tx, ty);
    auto tile = blank_tile(value, local);
    for (int y = dest.y; y < dest.bottom(); ++y) {
      std::uint8_t *d = tile->px + static_cast<std::size_t>(y - ty * kTileSize) * kTileSize;
      const double py = static_cast<double>(y) + 0.5;
      for (int x = dest.x; x < dest.right(); ++x) {
        const double px = static_cast<double>(x) + 0.5;
        const double w = m[6] * px + m[7] * py + m[8];
        std::uint8_t &o = d[x - tx * kTileSize];
        if (!(w > 1.0e-12)) {
          o = value;
          continue;
        }
        const double qx = (m[0] * px + m[1] * py + m[2]) / w;
        const double qy = (m[3] * px + m[4] * py + m[5]) / w;
        if (!(std::fabs(qx) < 1.0e9 && std::fabs(qy) < 1.0e9)) {
          o = value;
          continue;
        }
        if (mode == Resample::Nearest) {
          o = static_cast<std::uint8_t>(at(static_cast<int>(std::floor(qx)), static_cast<int>(std::floor(qy))));
          continue;
        }
        const double sx = qx - 0.5;
        const double sy = qy - 0.5;
        const double fx = std::floor(sx);
        const double fy = std::floor(sy);
        const double ax = sx - fx;
        const double ay = sy - fy;
        const int ix = static_cast<int>(fx);
        const int iy = static_cast<int>(fy);
        const double top = at(ix, iy) * (1.0 - ax) + at(ix + 1, iy) * ax;
        const double bottom = at(ix, iy + 1) * (1.0 - ax) + at(ix + 1, iy + 1) * ax;
        o = static_cast<std::uint8_t>(quantize_unit((top * (1.0 - ay) + bottom * ay) / 255.0));
      }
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

MaskLut fill_mask_lut(const Rgba8 &color) {
  MaskLut lut(256 * 256);
  const float g = mask_grey(color[0], color[1], color[2]);
  const float s = unorm8(color[3]);
  for (int k = 0; k < 256; ++k) {
    const float sk = s * unorm8(static_cast<std::uint8_t>(k));
    for (int n = 0; n < 256; ++n) {
      std::uint8_t &o = lut[static_cast<std::size_t>(k) * 256 + static_cast<std::size_t>(n)];
      o = sk == 0.0f ? static_cast<std::uint8_t>(n)
                     : quantize8(mask_paint(unorm8(static_cast<std::uint8_t>(n)), g, sk));
    }
  }
  return lut;
}

MaskLut adjust_mask_lut(const AdjustParams &params, ThreadPool &pool) {
  MaskLut lut(256 * 256);
  float target[256];
  for (int n = 0; n < 256; ++n) {
    std::uint8_t rgb[3] = {static_cast<std::uint8_t>(n), static_cast<std::uint8_t>(n), static_cast<std::uint8_t>(n)};
    float out[3];
    adjust_target(params, rgb, out);
    target[n] = out[0];
  }
  pool.parallel_for(256, [&](std::size_t k) {
    for (int n = 0; n < 256; ++n) {
      lut[k * 256 + static_cast<std::size_t>(n)] =
          adjust_store(static_cast<std::uint8_t>(n), target[n], static_cast<std::uint8_t>(k));
    }
  });
  return lut;
}

IRect apply_mask_lut(LayerMask &mask, const IRect &region, const MaskLut &lut, const Mask *selection, bool whole,
                     ThreadPool &pool) {
  const Mask &src = *mask.grid;
  Mask next = src;
  const std::uint8_t *row255 = lut.data() + 255 * 256;
  if (whole) {
    const std::uint8_t value = row255[mask.value];
    std::vector<std::size_t> stored;
    for (std::size_t i = 0; i < src.tile_count(); ++i) {
      int tx = 0;
      int ty = 0;
      tile_xy(src, i, tx, ty);
      if (src.tile(tx, ty)) {
        stored.push_back(i);
      }
    }
    pool.parallel_for(stored.size(), [&](std::size_t j) {
      int tx = 0;
      int ty = 0;
      tile_xy(src, stored[j], tx, ty);
      const IRect local = local_of(src.tile_rect(tx, ty), tx, ty);
      auto tile = editable_mask_tile(src, mask.value, tx, ty);
      for (int y = local.y; y < local.bottom(); ++y) {
        std::uint8_t *p = tile->px + static_cast<std::size_t>(y) * kTileSize;
        for (int x = local.x; x < local.right(); ++x) {
          p[x] = row255[p[x]];
        }
      }
      next.set_tile(tx, ty, finish_mask_tile(std::move(tile), local, value));
    });
    const IRect canvas = src.canvas();
    mask.value = value;
    mask.grid = std::make_shared<const Mask>(std::move(next));
    return canvas;
  }
  IRect r = intersect(region, src.canvas());
  if (selection) {
    r = intersect(r, selection->bounds());
  }
  if (r.empty()) {
    return {};
  }
  std::vector<std::pair<int, int>> list;
  for (int ty = r.y / kTileSize; ty <= (r.bottom() - 1) / kTileSize; ++ty) {
    for (int tx = r.x / kTileSize; tx <= (r.right() - 1) / kTileSize; ++tx) {
      list.emplace_back(tx, ty);
    }
  }
  std::vector<IRect> boxes(list.size());
  pool.parallel_for(list.size(), [&](std::size_t i) {
    const int tx = list[i].first;
    const int ty = list[i].second;
    IRect sub = intersect(src.tile_rect(tx, ty), r);
    const MaskTile *k = nullptr;
    if (selection) {
      k = selection->tile(tx, ty);
      if (!k) {
        return;
      }
      sub = intersect(sub, mask_tile_bounds(*k, tx, ty));
      if (sub.empty()) {
        return;
      }
      if (k->uniform == 255) {
        k = nullptr;
      }
    }
    const IRect ls = local_of(sub, tx, ty);
    auto tile = editable_mask_tile(src, mask.value, tx, ty);
    for (int y = ls.y; y < ls.bottom(); ++y) {
      std::uint8_t *p = tile->px + static_cast<std::size_t>(y) * kTileSize;
      const std::uint8_t *kr = k ? mask_row(*k, 0, y) : nullptr;
      for (int x = ls.x; x < ls.right(); ++x) {
        const std::size_t kk = kr ? kr[x] : 255;
        p[x] = lut[kk * 256 + p[x]];
      }
    }
    next.set_tile(tx, ty, finish_mask_tile(std::move(tile), local_of(src.tile_rect(tx, ty), tx, ty), mask.value));
    boxes[i] = sub;
  });
  IRect out;
  for (const IRect &b : boxes) {
    out = unite(out, b);
  }
  mask.grid = std::make_shared<const Mask>(std::move(next));
  return out;
}

}
