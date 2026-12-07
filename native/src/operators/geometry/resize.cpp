#include "editor/operators/geometry/resize.hpp"

#include "editor/base/scratch.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

#if defined(__clang__)
#define EDITOR_VECTORIZE_LOOP _Pragma("clang loop vectorize(enable) interleave(enable)")
#define EDITOR_NO_VECTORIZE_LOOP _Pragma("clang loop vectorize(disable)")
#else
#define EDITOR_VECTORIZE_LOOP
#define EDITOR_NO_VECTORIZE_LOOP
#endif

namespace editor {

namespace {

using UniformSet = std::unordered_set<const Tile *>;

struct TileItem {
  std::size_t layer = 0;
  int tx = 0;
  int ty = 0;
};

std::vector<TileItem> tile_items(std::size_t layers, int tiles_x, int tiles_y) {
  std::vector<TileItem> out;
  out.reserve(layers * static_cast<std::size_t>(tiles_x) * static_cast<std::size_t>(tiles_y));
  for (std::size_t li = 0; li < layers; ++li) {
    for (int ty = 0; ty < tiles_y; ++ty) {
      for (int tx = 0; tx < tiles_x; ++tx) {
        out.push_back({li, tx, ty});
      }
    }
  }
  return out;
}

bool tile_is_uniform(const Tile &tile) {
  std::uint32_t first;
  std::memcpy(&first, tile.px, 4);
  std::uint64_t pair = (static_cast<std::uint64_t>(first) << 32) | first;
  for (std::size_t i = 0; i < kTileBytes; i += 8) {
    std::uint64_t word;
    std::memcpy(&word, tile.px + i, 8);
    if (word != pair) {
      return false;
    }
  }
  return true;
}

UniformSet shared_uniform_tiles(const std::vector<const Raster *> &layers, ThreadPool &pool) {
  std::unordered_map<const Tile *, int> seen;
  for (const Raster *r : layers) {
    for (int ty = 0; ty < r->tiles_y(); ++ty) {
      for (int tx = 0; tx < r->tiles_x(); ++tx) {
        const Tile *t = r->tile(tx, ty);
        if (t && r->tile_rect(tx, ty).w == kTileSize && r->tile_rect(tx, ty).h == kTileSize) {
          ++seen[t];
        }
      }
    }
  }
  std::vector<const Tile *> shared;
  for (const auto &kv : seen) {
    if (kv.second > 1) {
      shared.push_back(kv.first);
    }
  }
  std::vector<std::uint8_t> uniform(shared.size(), 0);
  pool.parallel_for(shared.size(), [&](std::size_t i) { uniform[i] = tile_is_uniform(*shared[i]) ? 1 : 0; });
  UniformSet out;
  for (std::size_t i = 0; i < shared.size(); ++i) {
    if (uniform[i]) {
      out.insert(shared[i]);
    }
  }
  return out;
}

const TilePtr *same_source_tile(const Raster &src, int sx0, int sy0, int sx1, int sy1) {
  const TilePtr *first = &src.tile_ptr(sx0 / kTileSize, sy0 / kTileSize);
  for (int ty = sy0 / kTileSize; ty <= sy1 / kTileSize; ++ty) {
    for (int tx = sx0 / kTileSize; tx <= sx1 / kTileSize; ++tx) {
      if (src.tile_ptr(tx, ty) != *first) {
        return nullptr;
      }
    }
  }
  return first;
}

bool all_null(const Raster &src, int sx0, int sy0, int sx1, int sy1) {
  for (int ty = sy0 / kTileSize; ty <= sy1 / kTileSize; ++ty) {
    for (int tx = sx0 / kTileSize; tx <= sx1 / kTileSize; ++tx) {
      if (src.tile(tx, ty)) {
        return false;
      }
    }
  }
  return true;
}

inline std::uint8_t *at(Tile &tile, const IRect &cell, int x, int y) {
  return tile.px + static_cast<std::size_t>(y - cell.y) * kTileStride + static_cast<std::size_t>(x - cell.x) * 4;
}

void fill_run(std::uint8_t *p, int n, const Rgba8 &color) {
  for (int i = 0; i < n; ++i, p += 4) {
    std::memcpy(p, color.data(), 4);
  }
}

struct CanvasJob {
  int width = 0;
  int height = 0;
  int dx = 0;
  int dy = 0;
  const Rgba8 *fill = nullptr;
  TilePtr fill_tile;
  const UniformSet *uniform = nullptr;
};

void canvas_tile(const CanvasJob &job, const Raster &src, Raster &out, bool bottom, int tx, int ty) {
  const IRect cell{tx * kTileSize, ty * kTileSize, kTileSize, kTileSize};
  const IRect dest = out.tile_rect(tx, ty);
  const IRect moved = intersect({job.dx, job.dy, src.width(), src.height()}, out.canvas());
  const IRect part = intersect(dest, moved);
  const bool fill = bottom && job.fill != nullptr;
  const bool full = dest.w == kTileSize && dest.h == kTileSize;
  if (part.empty()) {
    if (!fill) {
      return;
    }
    if (full && job.fill_tile) {
      out.set_tile(tx, ty, job.fill_tile);
      return;
    }
    TilePtr t = make_zero_tile();
    for (int y = dest.y; y < dest.bottom(); ++y) {
      fill_run(at(*t, cell, dest.x, y), dest.w, *job.fill);
    }
    if (!update_tile_bounds(*t)) {
      out.set_tile(tx, ty, std::move(t));
    }
    return;
  }
  const bool exposed = part != dest;
  const int sx0 = part.x - job.dx;
  const int sy0 = part.y - job.dy;
  const int sx1 = part.right() - 1 - job.dx;
  const int sy1 = part.bottom() - 1 - job.dy;
  if (!(fill && exposed)) {
    if (all_null(src, sx0, sy0, sx1, sy1)) {
      return;
    }
    if (job.dx % kTileSize == 0 && job.dy % kTileSize == 0) {
      int stx = tx - job.dx / kTileSize;
      int sty = ty - job.dy / kTileSize;
      IRect valid = src.tile_rect(stx, sty);
      valid.x += job.dx;
      valid.y += job.dy;
      if (valid == part) {
        out.set_tile(tx, ty, src.tile_ptr(stx, sty));
        return;
      }
    } else if (full && part == dest) {
      const TilePtr *same = same_source_tile(src, sx0, sy0, sx1, sy1);
      if (same && job.uniform->count(same->get())) {
        out.set_tile(tx, ty, *same);
        return;
      }
    }
  }
  TilePtr t = make_zero_tile();
  for (int sty = sy0 / kTileSize; sty <= sy1 / kTileSize; ++sty) {
    for (int stx = sx0 / kTileSize; stx <= sx1 / kTileSize; ++stx) {
      const Tile *s = src.tile(stx, sty);
      if (!s) {
        continue;
      }
      const IRect scell{stx * kTileSize, sty * kTileSize, kTileSize, kTileSize};
      IRect span = intersect(scell, {sx0, sy0, sx1 - sx0 + 1, sy1 - sy0 + 1});
      for (int y = span.y; y < span.bottom(); ++y) {
        const std::uint8_t *from = s->px + static_cast<std::size_t>(y - scell.y) * kTileStride +
                                   static_cast<std::size_t>(span.x - scell.x) * 4;
        std::memcpy(at(*t, cell, span.x + job.dx, y + job.dy), from, static_cast<std::size_t>(span.w) * 4);
      }
    }
  }
  if (fill && exposed) {
    for (int y = dest.y; y < dest.bottom(); ++y) {
      if (y < part.y || y >= part.bottom()) {
        fill_run(at(*t, cell, dest.x, y), dest.w, *job.fill);
        continue;
      }
      fill_run(at(*t, cell, dest.x, y), part.x - dest.x, *job.fill);
      fill_run(at(*t, cell, part.right(), y), dest.right() - part.right(), *job.fill);
    }
  }
  if (!update_tile_bounds(*t)) {
    out.set_tile(tx, ty, std::move(t));
  }
}

struct Contrib {
  std::vector<std::size_t> start;
  std::vector<int> dst;
  std::vector<float> weight;
};

Contrib transpose_axis(const ResampleAxis &axis, int src) {
  Contrib c;
  c.start.assign(static_cast<std::size_t>(src) + 1, 0);
  const std::size_t n = axis.first.size();
  for (std::size_t y = 0; y < n; ++y) {
    for (int k = 0; k < axis.count[y]; ++k) {
      ++c.start[static_cast<std::size_t>(axis.first[y] + k) + 1];
    }
  }
  for (std::size_t s = 0; s < static_cast<std::size_t>(src); ++s) {
    c.start[s + 1] += c.start[s];
  }
  c.dst.resize(c.start.back());
  c.weight.resize(c.start.back());
  std::vector<std::size_t> fill(c.start.begin(), c.start.end() - 1);
  for (std::size_t y = 0; y < n; ++y) {
    for (int k = 0; k < axis.count[y]; ++k) {
      std::size_t s = static_cast<std::size_t>(axis.first[y] + k);
      c.dst[fill[s]] = static_cast<int>(y);
      c.weight[fill[s]] = axis.weight[axis.offset[y] + static_cast<std::size_t>(k)];
      ++fill[s];
    }
  }
  return c;
}

struct ResampleJob {
  Resample mode = Resample::Bilinear;
  int width = 0;
  int height = 0;
  ResampleAxis ax;
  ResampleAxis ay;
  Contrib cy;
  std::vector<int> nx;
  std::vector<int> ny;
  const UniformSet *uniform = nullptr;
};

void premultiply_row(const Raster &src, int sy, int x0, int x1, float *__restrict out, bool &any) {
  const int ty = sy / kTileSize;
  const std::size_t row = static_cast<std::size_t>(sy - ty * kTileSize) * kTileStride;
  for (int tx = x0 / kTileSize; tx <= x1 / kTileSize; ++tx) {
    const int a0 = std::max(x0, tx * kTileSize);
    const int a1 = std::min(x1, tx * kTileSize + kTileSize - 1);
    float *o = out + static_cast<std::size_t>(a0 - x0) * 4;
    const int n = a1 - a0 + 1;
    const Tile *t = src.tile(tx, ty);
    if (!t) {
      std::memset(o, 0, static_cast<std::size_t>(n) * 4 * sizeof(float));
      continue;
    }
    any = true;
    const std::uint8_t *p = t->px + row + static_cast<std::size_t>(a0 - tx * kTileSize) * 4;
    EDITOR_VECTORIZE_LOOP
    for (int i = 0; i < n; ++i) {
      float a = static_cast<float>(p[i * 4 + 3]) / 255.0f;
      o[i * 4] = static_cast<float>(p[i * 4]) / 255.0f * a;
      o[i * 4 + 1] = static_cast<float>(p[i * 4 + 1]) / 255.0f * a;
      o[i * 4 + 2] = static_cast<float>(p[i * 4 + 2]) / 255.0f * a;
      o[i * 4 + 3] = a;
    }
  }
}

void horizontal(const ResampleAxis &ax, int dx0, int n, int xmin, const float *__restrict prow, float *__restrict out) {
  for (int i = 0; i < n; ++i) {
    const std::size_t x = static_cast<std::size_t>(dx0 + i);
    const float *w = ax.weight.data() + ax.offset[x];
    const float *p = prow + static_cast<std::size_t>(ax.first[x] - xmin) * 4;
    const int m = ax.count[x];
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 0.0f;
    EDITOR_NO_VECTORIZE_LOOP
    for (int k = 0; k < m; ++k) {
      float wk = w[k];
      r += wk * p[k * 4];
      g += wk * p[k * 4 + 1];
      b += wk * p[k * 4 + 2];
      a += wk * p[k * 4 + 3];
    }
    out[i * 4] = r;
    out[i * 4 + 1] = g;
    out[i * 4 + 2] = b;
    out[i * 4 + 3] = a;
  }
}

void axpy(float *__restrict acc, const float *__restrict v, float w, int n) {
  for (int i = 0; i < n; ++i) {
    acc[i] += w * v[i];
  }
}

void unpremultiply_row(const float *__restrict acc, std::uint8_t *__restrict px, int n) {
  std::uint8_t q[4][kTileSize];
  EDITOR_VECTORIZE_LOOP
  for (int i = 0; i < n; ++i) {
    const float a = acc[i * 4 + 3];
    const std::uint8_t a8 = quantize8(a);
    const bool keep = a > 0.0f && a8 != 0;
    const float d = keep ? a : 1.0f;
    q[0][i] = keep ? quantize8(acc[i * 4] / d) : 0;
    q[1][i] = keep ? quantize8(acc[i * 4 + 1] / d) : 0;
    q[2][i] = keep ? quantize8(acc[i * 4 + 2] / d) : 0;
    q[3][i] = keep ? a8 : 0;
  }
  for (int i = 0; i < n; ++i) {
    px[i * 4] = q[0][i];
    px[i * 4 + 1] = q[1][i];
    px[i * 4 + 2] = q[2][i];
    px[i * 4 + 3] = q[3][i];
  }
}

int axis_last(const ResampleAxis &ax, int x0, int x1) {
  int last = 0;
  for (int x = x0; x < x1; ++x) {
    last = std::max(last, ax.first[static_cast<std::size_t>(x)] + ax.count[static_cast<std::size_t>(x)] - 1);
  }
  return last;
}

void nearest_tile(const ResampleJob &job, const Raster &src, Tile &tile, const IRect &cell, const IRect &dest) {
  const int stiles = src.tiles_x();
  thread_local ScratchBuffer<const std::uint8_t *> rows_buffer;
  ScratchLease<const std::uint8_t *> rows(rows_buffer);
  rows.assign(static_cast<std::size_t>(stiles), nullptr);
  for (int y = dest.y; y < dest.bottom(); ++y) {
    const int sy = job.ny[static_cast<std::size_t>(y)];
    const int sty = sy / kTileSize;
    for (int stx = 0; stx < stiles; ++stx) {
      const Tile *t = src.tile(stx, sty);
      rows[static_cast<std::size_t>(stx)] =
          t ? t->px + static_cast<std::size_t>(sy - sty * kTileSize) * kTileStride : nullptr;
    }
    std::uint8_t *d = at(tile, cell, dest.x, y);
    for (int x = dest.x; x < dest.right(); ++x, d += 4) {
      const int sx = job.nx[static_cast<std::size_t>(x)];
      const std::uint8_t *row = rows[static_cast<std::size_t>(sx / kTileSize)];
      if (!row) {
        continue;
      }
      const std::uint8_t *p = row + static_cast<std::size_t>(sx % kTileSize) * 4;
      if (p[3] != 0) {
        std::memcpy(d, p, 4);
      }
    }
  }
}

void filter_tile(const ResampleJob &job, const Raster &src, Tile &tile, const IRect &cell, const IRect &dest, int xmin,
                 int xmax, int ymin, int ymax) {
  const int tw = dest.w;
  const std::size_t row_floats = static_cast<std::size_t>(tw) * 4;
  thread_local ScratchBuffer<float> acc_buffer;
  ScratchLease<float> acc(acc_buffer);
  thread_local ScratchBuffer<float> prow_buffer;
  ScratchLease<float> prow(prow_buffer);
  thread_local ScratchBuffer<float> hrow_buffer;
  ScratchLease<float> hrow(hrow_buffer);
  acc.assign(row_floats * static_cast<std::size_t>(dest.h), 0.0f);
  prow.resize(static_cast<std::size_t>(xmax - xmin + 1) * 4);
  hrow.resize(row_floats);
  for (int s = ymin; s <= ymax; ++s) {
    const std::size_t b = job.cy.start[static_cast<std::size_t>(s)];
    const std::size_t e = job.cy.start[static_cast<std::size_t>(s) + 1];
    const int *lo = std::lower_bound(job.cy.dst.data() + b, job.cy.dst.data() + e, dest.y);
    std::size_t k = static_cast<std::size_t>(lo - job.cy.dst.data());
    if (k >= e || job.cy.dst[k] >= dest.bottom()) {
      continue;
    }
    bool any = false;
    premultiply_row(src, s, xmin, xmax, prow.data(), any);
    if (!any) {
      continue;
    }
    horizontal(job.ax, dest.x, tw, xmin, prow.data(), hrow.data());
    for (; k < e && job.cy.dst[k] < dest.bottom(); ++k) {
      axpy(acc.data() + static_cast<std::size_t>(job.cy.dst[k] - dest.y) * row_floats, hrow.data(), job.cy.weight[k],
           static_cast<int>(row_floats));
    }
  }
  for (int y = dest.y; y < dest.bottom(); ++y) {
    unpremultiply_row(acc.data() + static_cast<std::size_t>(y - dest.y) * row_floats, at(tile, cell, dest.x, y), tw);
  }
}

void resample_tile(const ResampleJob &job, const Raster &src, Raster &out, int tx, int ty) {
  const IRect cell{tx * kTileSize, ty * kTileSize, kTileSize, kTileSize};
  const IRect dest = out.tile_rect(tx, ty);
  int xmin;
  int xmax;
  int ymin;
  int ymax;
  if (job.mode == Resample::Nearest) {
    xmin = job.nx[static_cast<std::size_t>(dest.x)];
    xmax = job.nx[static_cast<std::size_t>(dest.right() - 1)];
    ymin = job.ny[static_cast<std::size_t>(dest.y)];
    ymax = job.ny[static_cast<std::size_t>(dest.bottom() - 1)];
  } else {
    xmin = job.ax.first[static_cast<std::size_t>(dest.x)];
    xmax = axis_last(job.ax, dest.x, dest.right());
    ymin = job.ay.first[static_cast<std::size_t>(dest.y)];
    ymax = axis_last(job.ay, dest.y, dest.bottom());
  }
  if (all_null(src, xmin, ymin, xmax, ymax)) {
    return;
  }
  if (dest.w == kTileSize && dest.h == kTileSize) {
    const TilePtr *same = same_source_tile(src, xmin, ymin, xmax, ymax);
    if (same && (*same)->px[3] != 0 && job.uniform->count(same->get())) {
      out.set_tile(tx, ty, *same);
      return;
    }
  }
  TilePtr t = make_zero_tile();
  if (job.mode == Resample::Nearest) {
    nearest_tile(job, src, *t, cell, dest);
  } else {
    filter_tile(job, src, *t, cell, dest, xmin, xmax, ymin, ymax);
  }
  if (!update_tile_bounds(*t)) {
    out.set_tile(tx, ty, std::move(t));
  }
}

}

int anchor_offset(int new_size, int old_size, double anchor) {
  return static_cast<int>(std::floor(static_cast<double>(new_size - old_size) * anchor + 0.5));
}

double resample_kernel(Resample mode, double t) {
  t = std::fabs(t);
  if (mode == Resample::Bilinear) {
    return t < 1.0 ? 1.0 - t : 0.0;
  }
  if (mode == Resample::Nearest) {
    return t < 0.5 ? 1.0 : 0.0;
  }
  const double a = -0.5;
  if (t < 1.0) {
    return ((a + 2.0) * t - (a + 3.0)) * t * t + 1.0;
  }
  if (t < 2.0) {
    return ((a * t - 5.0 * a) * t + 8.0 * a) * t - 4.0 * a;
  }
  return 0.0;
}

int nearest_index(int x, int src, int dst) {
  std::int64_t i = (2 * static_cast<std::int64_t>(x) + 1) * src / (2 * static_cast<std::int64_t>(dst));
  return static_cast<int>(std::min<std::int64_t>(i, src - 1));
}

ResampleTaps resample_taps(int src, int dst, Resample mode) {
  ResampleTaps axis;
  const double scale = static_cast<double>(src) / static_cast<double>(dst);
  const double widen = scale > 2.0 ? scale : 1.0;
  const double radius = (mode == Resample::Bicubic ? 2.0 : 1.0) * widen;
  axis.first.resize(static_cast<std::size_t>(dst));
  axis.count.resize(static_cast<std::size_t>(dst));
  axis.offset.resize(static_cast<std::size_t>(dst));
  std::vector<double> w;
  for (int x = 0; x < dst; ++x) {
    const double u = (static_cast<double>(x) + 0.5) * static_cast<double>(src) / static_cast<double>(dst) - 0.5;
    const std::int64_t lo = static_cast<std::int64_t>(std::ceil(u - radius));
    const std::int64_t hi = static_cast<std::int64_t>(std::floor(u + radius));
    const int clo = static_cast<int>(std::clamp<std::int64_t>(lo, 0, src - 1));
    const int chi = static_cast<int>(std::clamp<std::int64_t>(hi, 0, src - 1));
    w.assign(static_cast<std::size_t>(chi - clo + 1), 0.0);
    for (std::int64_t i = lo; i <= hi; ++i) {
      double wi = resample_kernel(mode, (static_cast<double>(i) - u) / widen);
      if (wi == 0.0) {
        continue;
      }
      int idx = static_cast<int>(std::clamp<std::int64_t>(i, 0, src - 1));
      w[static_cast<std::size_t>(idx - clo)] += wi;
    }
    std::size_t b = 0;
    std::size_t e = w.size();
    while (b + 1 < e && w[b] == 0.0) {
      ++b;
    }
    while (e > b + 1 && w[e - 1] == 0.0) {
      --e;
    }
    double sum = 0.0;
    for (std::size_t i = b; i < e; ++i) {
      sum += w[i];
    }
    axis.first[static_cast<std::size_t>(x)] = clo + static_cast<int>(b);
    axis.count[static_cast<std::size_t>(x)] = static_cast<int>(e - b);
    axis.offset[static_cast<std::size_t>(x)] = axis.weight.size();
    for (std::size_t i = b; i < e; ++i) {
      axis.weight.push_back(sum != 0.0 ? w[i] / sum : w[i]);
    }
  }
  return axis;
}

ResampleAxis resample_axis(int src, int dst, Resample mode) {
  ResampleTaps taps = resample_taps(src, dst, mode);
  ResampleAxis axis;
  axis.first = std::move(taps.first);
  axis.count = std::move(taps.count);
  axis.offset = std::move(taps.offset);
  axis.weight.assign(taps.weight.begin(), taps.weight.end());
  return axis;
}

std::vector<Raster> resize_canvas(const std::vector<const Raster *> &layers, int width, int height, int dx, int dy,
                                  const Rgba8 *bottom_fill, ThreadPool &pool) {
  std::vector<Raster> out(layers.size(), Raster(width, height));
  if (layers.empty()) {
    return out;
  }
  CanvasJob job;
  job.width = width;
  job.height = height;
  job.dx = dx;
  job.dy = dy;
  UniformSet uniform = shared_uniform_tiles(layers, pool);
  job.uniform = &uniform;
  Rgba8 fill{};
  if (bottom_fill && (*bottom_fill)[0] | (*bottom_fill)[1] | (*bottom_fill)[2] | (*bottom_fill)[3]) {
    fill = *bottom_fill;
    job.fill = &fill;
    TilePtr t = make_zero_tile();
    fill_run(t->px, kTileSize * kTileSize, fill);
    update_tile_bounds(*t);
    job.fill_tile = std::move(t);
  }
  std::vector<TileItem> items = tile_items(layers.size(), out[0].tiles_x(), out[0].tiles_y());
  pool.parallel_for(items.size(), [&](std::size_t i) {
    const TileItem &it = items[i];
    canvas_tile(job, *layers[it.layer], out[it.layer], it.layer == 0, it.tx, it.ty);
  });
  return out;
}

std::vector<Raster> resample_layers(const std::vector<const Raster *> &layers, int width, int height, Resample mode,
                                    ThreadPool &pool) {
  std::vector<Raster> out(layers.size(), Raster(width, height));
  if (layers.empty()) {
    return out;
  }
  const int sw = layers[0]->width();
  const int sh = layers[0]->height();
  ResampleJob job;
  job.mode = mode;
  job.width = width;
  job.height = height;
  if (mode == Resample::Nearest) {
    job.nx.resize(static_cast<std::size_t>(width));
    job.ny.resize(static_cast<std::size_t>(height));
    for (int x = 0; x < width; ++x) {
      job.nx[static_cast<std::size_t>(x)] = nearest_index(x, sw, width);
    }
    for (int y = 0; y < height; ++y) {
      job.ny[static_cast<std::size_t>(y)] = nearest_index(y, sh, height);
    }
  } else {
    job.ax = resample_axis(sw, width, mode);
    job.ay = resample_axis(sh, height, mode);
    job.cy = transpose_axis(job.ay, sh);
  }
  UniformSet uniform = shared_uniform_tiles(layers, pool);
  job.uniform = &uniform;
  std::vector<TileItem> items = tile_items(layers.size(), out[0].tiles_x(), out[0].tiles_y());
  pool.parallel_for(items.size(), [&](std::size_t i) {
    const TileItem &it = items[i];
    resample_tile(job, *layers[it.layer], out[it.layer], it.tx, it.ty);
  });
  return out;
}

}
