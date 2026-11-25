#include "editor/operators/mask_transform.hpp"

#include "editor/base/tile_grid.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include "layer_mask_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace editor {

using namespace mask_internal;

namespace {

int uniform_value(const Mask &grid, std::uint8_t value, const IRect &rect, bool with_default) {
  int same = with_default ? value : -2;
  const TileRange tiles = tile_range(rect);
  for (int ty = tiles.ty0; ty <= tiles.ty1; ++ty) {
    for (int tx = tiles.tx0; tx <= tiles.tx1; ++tx) {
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
    if (complete_tile(local) && source.w == kTileSize && source.h == kTileSize && source.x % kTileSize == 0 &&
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

}
