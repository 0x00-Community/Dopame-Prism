#include "editor/transform.hpp"

#include "editor/blend.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#if defined(__clang__)
#define EDITOR_VECTORIZE_LOOP _Pragma("clang loop vectorize(enable) interleave(enable)")
#define EDITOR_NO_VECTORIZE_LOOP _Pragma("clang loop vectorize(disable)")
#else
#define EDITOR_VECTORIZE_LOOP
#define EDITOR_NO_VECTORIZE_LOOP
#endif

namespace editor {

namespace {

using F4 = float __attribute__((vector_size(16)));

inline F4 load4(const float *p) {
  F4 v;
  std::memcpy(&v, p, sizeof(v));
  return v;
}

constexpr double kSingular = 1e-8;
constexpr double kMaxFootprint = static_cast<double>(1 << 19);

struct Job {
  const Raster *src = nullptr;
  Affine fwd;
  InverseAffine inv;
  // Projective transforms: per-pixel source points through `hinv`; each block takes
  // its filter widening from the local Jacobian.
  bool proj = false;
  Projective hfwd;
  Projective hinv;
  Resample mode = Resample::Bilinear;
  IRect clip;
  double rx = 1.0;
  double ry = 1.0;
  int block = 64;
  bool direct = false;
};

struct Taps {
  int first = 0;
  int n = 0;
  float sum = 0.0f;
  std::vector<float> w;
};

template <int N> inline float fixed_weights(double s, int &first, float *w) {
  const double fl = std::floor(s);
  const float f = static_cast<float>(s - fl);
  if constexpr (N == 2) {
    first = static_cast<int>(fl);
    w[0] = 1.0f - f;
    w[1] = f;
    return w[0] + w[1];
  } else {
    first = static_cast<int>(fl) - 1;
    w[0] = ((-0.5f * f + 1.0f) * f - 0.5f) * f;
    w[1] = (1.5f * f - 2.5f) * f * f + 1.0f;
    w[2] = ((-1.5f * f + 2.0f) * f + 0.5f) * f;
    w[3] = (0.5f * f - 0.5f) * f * f;
    return ((w[0] + w[1]) + w[2]) + w[3];
  }
}

void axis_taps(Resample mode, double s, double widen, double radius, Taps &t) {
  if (widen == 1.0 && mode == Resample::Bilinear) {
    t.n = 2;
    t.sum = fixed_weights<2>(s, t.first, t.w.data());
    return;
  }
  if (widen == 1.0 && mode == Resample::Bicubic) {
    t.n = 4;
    t.sum = fixed_weights<4>(s, t.first, t.w.data());
    return;
  }
  const double lo = std::ceil(s - radius);
  const double hi = std::floor(s + radius);
  t.first = static_cast<int>(lo);
  t.n = static_cast<int>(hi - lo) + 1;
  if (t.w.size() < static_cast<std::size_t>(t.n)) {
    t.w.resize(static_cast<std::size_t>(t.n));
  }
  double sum = 0.0;
  for (int k = 0; k < t.n; ++k) {
    double v = resample_kernel(mode, (lo + k - s) / widen);
    t.w[static_cast<std::size_t>(k)] = static_cast<float>(v);
    sum += v;
  }
  t.sum = static_cast<float>(sum);
}

void fill_premultiplied(const Raster &src, const IRect &region, const IRect &clip, float *buf) {
  const IRect live = intersect(region, clip);
  const std::size_t row_bytes = static_cast<std::size_t>(region.w) * 4 * sizeof(float);
  auto zero = [](float *p, int n) { std::memset(p, 0, static_cast<std::size_t>(n) * 4 * sizeof(float)); };
  for (int y = region.y; y < region.bottom(); ++y) {
    float *line = buf + static_cast<std::size_t>(y - region.y) * static_cast<std::size_t>(region.w) * 4;
    if (y < live.y || y >= live.bottom()) {
      std::memset(line, 0, row_bytes);
      continue;
    }
    zero(line, live.x - region.x);
    zero(line + static_cast<std::size_t>(live.right() - region.x) * 4, region.right() - live.right());
    const int ty = y / kTileSize;
    const std::size_t row = static_cast<std::size_t>(y - ty * kTileSize) * kTileStride;
    float *out = line + static_cast<std::size_t>(live.x - region.x) * 4;
    for (int tx = live.x / kTileSize; tx <= (live.right() - 1) / kTileSize; ++tx) {
      const Tile *t = src.tile(tx, ty);
      const int a0 = std::max(live.x, tx * kTileSize);
      const int a1 = std::min(live.right(), tx * kTileSize + kTileSize);
      float *o = out + static_cast<std::size_t>(a0 - live.x) * 4;
      const int n = a1 - a0;
      if (!t) {
        zero(o, n);
        continue;
      }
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
}

inline void store_pixel(std::uint8_t *d, const float acc[4], float norm) {
  const float a = acc[3] / norm;
  const std::uint8_t a8 = quantize8(a);
  if (!(a > 0.0f) || a8 == 0) {
    std::memset(d, 0, 4);
    return;
  }
  d[0] = quantize8(acc[0] / acc[3]);
  d[1] = quantize8(acc[1] / acc[3]);
  d[2] = quantize8(acc[2] / acc[3]);
  d[3] = a8;
}

// The source point of destination pixel (x, y); false past a projective map's horizon
// (w <= 0), where nothing is drawn.
bool source_point(const Job &job, int x, int y, double &qx, double &qy) {
  const double px = static_cast<double>(x) + 0.5;
  const double py = static_cast<double>(y) + 0.5;
  if (job.proj) {
    const double *h = job.hinv.m;
    const double w = h[6] * px + h[7] * py + h[8];
    if (!(w > 1.0e-12)) {
      return false;
    }
    qx = (h[0] * px + h[1] * py + h[2]) / w;
    qy = (h[3] * px + h[4] * py + h[5]) / w;
    return std::isfinite(qx) && std::isfinite(qy) && std::fabs(qx) < 1.0e9 && std::fabs(qy) < 1.0e9;
  }
  const InverseAffine &inv = job.inv;
  qx = inv.xx * px + inv.xy * py + inv.tx;
  qy = inv.yx * px + inv.yy * py + inv.ty;
  return true;
}

void sample_buffered(const Job &job, const IRect &region, const float *buf, double sx, double sy, Taps &tx, Taps &ty,
                     float out[4]) {
  axis_taps(job.mode, sx, job.inv.widen_x, job.rx, tx);
  axis_taps(job.mode, sy, job.inv.widen_y, job.ry, ty);
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  const float *base =
      buf + static_cast<std::size_t>(ty.first - region.y) * stride + static_cast<std::size_t>(tx.first - region.x) * 4;
  const float *wx = tx.w.data();
  F4 acc = {0.0f, 0.0f, 0.0f, 0.0f};
  for (int j = 0; j < ty.n; ++j) {
    const float *p = base + static_cast<std::size_t>(j) * stride;
    F4 row = {0.0f, 0.0f, 0.0f, 0.0f};
    EDITOR_NO_VECTORIZE_LOOP
    for (int i = 0; i < tx.n; ++i) {
      row += wx[i] * load4(p + i * 4);
    }
    acc += ty.w[static_cast<std::size_t>(j)] * row;
  }
  std::memcpy(out, &acc, sizeof(acc));
}

void sample_direct(const Job &job, double sx, double sy, Taps &tx, Taps &ty, float out[4]) {
  axis_taps(job.mode, sx, job.inv.widen_x, job.rx, tx);
  axis_taps(job.mode, sy, job.inv.widen_y, job.ry, ty);
  const int i0 = std::max(tx.first, job.clip.x);
  const int i1 = std::min(tx.first + tx.n, job.clip.right());
  const int j0 = std::max(ty.first, job.clip.y);
  const int j1 = std::min(ty.first + ty.n, job.clip.bottom());
  float acc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  for (int j = j0; j < j1; ++j) {
    float row[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (int i = i0; i < i1; ++i) {
      const std::uint8_t *p = job.src->pixel(i, j);
      if (!p || p[3] == 0) {
        continue;
      }
      const float w = tx.w[static_cast<std::size_t>(i - tx.first)];
      const float al = unorm8(p[3]);
      row[0] += w * (unorm8(p[0]) * al);
      row[1] += w * (unorm8(p[1]) * al);
      row[2] += w * (unorm8(p[2]) * al);
      row[3] += w * al;
    }
    const float wy = ty.w[static_cast<std::size_t>(j - ty.first)];
    for (int c = 0; c < 4; ++c) {
      acc[c] += wy * row[c];
    }
  }
  std::copy(acc, acc + 4, out);
}

bool outside_clip(const Job &job, double sx, double sy) {
  return sx + job.rx < job.clip.x || sx - job.rx > job.clip.right() - 1 || sy + job.ry < job.clip.y ||
         sy - job.ry > job.clip.bottom() - 1;
}

IRect block_footprint(const Job &job, const IRect &block) {
  double xs[4];
  double ys[4];
  const int cx[2] = {block.x, block.right() - 1};
  const int cy[2] = {block.y, block.bottom() - 1};
  for (int k = 0; k < 4; ++k) {
    if (!source_point(job, cx[k & 1], cy[k >> 1], xs[k], ys[k])) {
      return {0, 0, 1 << 30, 1 << 30}; // straddles the horizon: too big to buffer
    }
  }
  const double x0 = *std::min_element(xs, xs + 4) - 0.5 - job.rx;
  const double x1 = *std::max_element(xs, xs + 4) - 0.5 + job.rx;
  const double y0 = *std::min_element(ys, ys + 4) - 0.5 - job.ry;
  const double y1 = *std::max_element(ys, ys + 4) - 0.5 + job.ry;
  const double lim = 1.0e9;
  const double fx0 = std::clamp(std::floor(x0) - 2.0, -lim, lim);
  const double fy0 = std::clamp(std::floor(y0) - 2.0, -lim, lim);
  const double fx1 = std::clamp(std::ceil(x1) + 3.0, -lim, lim);
  const double fy1 = std::clamp(std::ceil(y1) + 3.0, -lim, lim);
  return {static_cast<int>(fx0), static_cast<int>(fy0), static_cast<int>(fx1 - fx0), static_cast<int>(fy1 - fy0)};
}

template <int N>
void fixed_block(const Job &job, const IRect &block, const IRect &region, const float *buf, Tile &tile,
                 const IRect &cell) {
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  for (int y = block.y; y < block.bottom(); ++y) {
    std::uint8_t *d =
        tile.px + static_cast<std::size_t>(y - cell.y) * kTileStride + static_cast<std::size_t>(block.x - cell.x) * 4;
    for (int x = block.x; x < block.right(); ++x, d += 4) {
      double qx;
      double qy;
      if (!source_point(job, x, y, qx, qy)) {
        continue;
      }
      const double sx = qx - 0.5;
      const double sy = qy - 0.5;
      if (outside_clip(job, sx, sy)) {
        continue;
      }
      int ix;
      int iy;
      float wx[N];
      float wy[N];
      const float sum = fixed_weights<N>(sx, ix, wx) * fixed_weights<N>(sy, iy, wy);
      const float *base =
          buf + static_cast<std::size_t>(iy - region.y) * stride + static_cast<std::size_t>(ix - region.x) * 4;
      F4 acc = {0.0f, 0.0f, 0.0f, 0.0f};
      for (int j = 0; j < N; ++j) {
        const float *p = base + static_cast<std::size_t>(j) * stride;
        F4 row = {0.0f, 0.0f, 0.0f, 0.0f};
        for (int i = 0; i < N; ++i) {
          row += wx[i] * load4(p + i * 4);
        }
        acc += wy[j] * row;
      }
      float out[4];
      std::memcpy(out, &acc, sizeof(acc));
      store_pixel(d, out, sum);
    }
  }
}

void filter_block(const Job &job, const IRect &block, Tile &tile, const IRect &cell);

// Projective blocks: widen the filter by the inverse map's local Jacobian at the
// block centre (as invert_affine does for the whole layer), and sample directly when
// the block's footprint is too big to buffer (near the horizon).
void projective_block(const Job &job, const IRect &block, Tile &tile, const IRect &cell) {
  Job local = job;
  const double *h = job.hinv.m;
  const double px = block.x + block.w * 0.5;
  const double py = block.y + block.h * 0.5;
  const double w = h[6] * px + h[7] * py + h[8];
  double kx = 1.0;
  double ky = 1.0;
  if (w > 1.0e-12) {
    const double X = h[0] * px + h[1] * py + h[2];
    const double Y = h[3] * px + h[4] * py + h[5];
    const double w2 = w * w;
    const double j00 = (h[0] * w - X * h[6]) / w2;
    const double j01 = (h[1] * w - X * h[7]) / w2;
    const double j10 = (h[3] * w - Y * h[6]) / w2;
    const double j11 = (h[4] * w - Y * h[7]) / w2;
    kx = std::sqrt(j00 * j00 + j01 * j01);
    ky = std::sqrt(j10 * j10 + j11 * j11);
  }
  local.inv.widen_x = kx > 2.0 && std::isfinite(kx) ? std::min(kx, 32.0) : 1.0;
  local.inv.widen_y = ky > 2.0 && std::isfinite(ky) ? std::min(ky, 32.0) : 1.0;
  const double base = job.mode == Resample::Bicubic ? 2.0 : 1.0;
  local.rx = base * local.inv.widen_x;
  local.ry = base * local.inv.widen_y;
  const IRect foot = block_footprint(local, block);
  local.direct = static_cast<double>(foot.w) * static_cast<double>(foot.h) > kMaxFootprint;
  filter_block(local, block, tile, cell);
}

void filter_block(const Job &job, const IRect &block, Tile &tile, const IRect &cell) {
  thread_local Taps tx;
  thread_local Taps ty;
  thread_local std::vector<float> buf;
  if (tx.w.size() < 4) {
    tx.w.resize(4);
    ty.w.resize(4);
  }
  IRect region;
  if (!job.direct) {
    region = block_footprint(job, block);
    if (intersect(region, job.clip).empty()) {
      return;
    }
    buf.resize(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h) * 4);
    fill_premultiplied(*job.src, region, job.clip, buf.data());
    if (job.inv.widen_x == 1.0 && job.inv.widen_y == 1.0) {
      if (job.mode == Resample::Bicubic) {
        fixed_block<4>(job, block, region, buf.data(), tile, cell);
      } else {
        fixed_block<2>(job, block, region, buf.data(), tile, cell);
      }
      return;
    }
  }
  float acc[4];
  for (int y = block.y; y < block.bottom(); ++y) {
    std::uint8_t *d =
        tile.px + static_cast<std::size_t>(y - cell.y) * kTileStride + static_cast<std::size_t>(block.x - cell.x) * 4;
    for (int x = block.x; x < block.right(); ++x, d += 4) {
      double qx;
      double qy;
      if (!source_point(job, x, y, qx, qy)) {
        continue;
      }
      const double sx = qx - 0.5;
      const double sy = qy - 0.5;
      if (outside_clip(job, sx, sy)) {
        continue;
      }
      if (job.direct) {
        sample_direct(job, sx, sy, tx, ty, acc);
      } else {
        sample_buffered(job, region, buf.data(), sx, sy, tx, ty, acc);
      }
      store_pixel(d, acc, tx.sum * ty.sum);
    }
  }
}

void nearest_block(const Job &job, const IRect &block, Tile &tile, const IRect &cell) {
  for (int y = block.y; y < block.bottom(); ++y) {
    std::uint8_t *d =
        tile.px + static_cast<std::size_t>(y - cell.y) * kTileStride + static_cast<std::size_t>(block.x - cell.x) * 4;
    for (int x = block.x; x < block.right(); ++x, d += 4) {
      double qx;
      double qy;
      if (!source_point(job, x, y, qx, qy)) {
        continue;
      }
      const double fx = std::floor(qx);
      const double fy = std::floor(qy);
      if (fx < job.clip.x || fx >= job.clip.right() || fy < job.clip.y || fy >= job.clip.bottom()) {
        continue;
      }
      const std::uint8_t *p = job.src->pixel(static_cast<int>(fx), static_cast<int>(fy));
      if (p && p[3] != 0) {
        std::memcpy(d, p, 4);
      }
    }
  }
}

IRect destination_region(const Job &job, const IRect &canvas);

// Where a projective map can put the source's corners; the whole canvas when the
// source crosses the horizon.
IRect projective_region(const Job &job, const IRect &canvas) {
  const double m = job.mode == Resample::Nearest ? 0.0 : 2.0;
  const double qx[2] = {job.clip.x - m, job.clip.right() + m};
  const double qy[2] = {job.clip.y - m, job.clip.bottom() + m};
  const double *h = job.hfwd.m;
  double x0 = 1e300;
  double x1 = -1e300;
  double y0 = 1e300;
  double y1 = -1e300;
  for (int k = 0; k < 4; ++k) {
    const double u = qx[k & 1];
    const double v = qy[k >> 1];
    const double w = h[6] * u + h[7] * v + h[8];
    if (!(w > 1.0e-12)) {
      return canvas;
    }
    const double px = (h[0] * u + h[1] * v + h[2]) / w;
    const double py = (h[3] * u + h[4] * v + h[5]) / w;
    x0 = std::min(x0, px);
    x1 = std::max(x1, px);
    y0 = std::min(y0, py);
    y1 = std::max(y1, py);
  }
  const double lim = 1.0e9;
  const double rx0 = std::clamp(std::floor(x0) - 2.0, -lim, lim);
  const double ry0 = std::clamp(std::floor(y0) - 2.0, -lim, lim);
  const double rx1 = std::clamp(std::ceil(x1) + 2.0, -lim, lim);
  const double ry1 = std::clamp(std::ceil(y1) + 2.0, -lim, lim);
  return clip_rect64(static_cast<std::int64_t>(rx0), static_cast<std::int64_t>(ry0),
                     static_cast<std::int64_t>(rx1 - rx0), static_cast<std::int64_t>(ry1 - ry0), canvas);
}

IRect destination_region(const Job &job, const IRect &canvas) {
  double qx0 = job.clip.x;
  double qx1 = job.clip.right();
  double qy0 = job.clip.y;
  double qy1 = job.clip.bottom();
  if (job.mode != Resample::Nearest) {
    qx0 += 0.5 - job.rx;
    qx1 += -0.5 + job.rx;
    qy0 += 0.5 - job.ry;
    qy1 += -0.5 + job.ry;
  }
  const double qx[2] = {qx0, qx1};
  const double qy[2] = {qy0, qy1};
  double x0 = 1e300;
  double x1 = -1e300;
  double y0 = 1e300;
  double y1 = -1e300;
  for (int k = 0; k < 4; ++k) {
    const double u = qx[k & 1];
    const double v = qy[k >> 1];
    const double px = job.fwd.a * u + job.fwd.c * v + job.fwd.e;
    const double py = job.fwd.b * u + job.fwd.d * v + job.fwd.f;
    x0 = std::min(x0, px);
    x1 = std::max(x1, px);
    y0 = std::min(y0, py);
    y1 = std::max(y1, py);
  }
  const double lim = 1.0e9;
  const double rx0 = std::clamp(std::floor(x0 - 0.5) - 1.0, -lim, lim);
  const double ry0 = std::clamp(std::floor(y0 - 0.5) - 1.0, -lim, lim);
  const double rx1 = std::clamp(std::ceil(x1 - 0.5) + 2.0, -lim, lim);
  const double ry1 = std::clamp(std::ceil(y1 - 0.5) + 2.0, -lim, lim);
  return clip_rect64(static_cast<std::int64_t>(rx0), static_cast<std::int64_t>(ry0),
                     static_cast<std::int64_t>(rx1 - rx0), static_cast<std::int64_t>(ry1 - ry0), canvas);
}

int choose_block(const Job &job, bool &direct) {
  const double gx = std::fabs(job.inv.xx) + std::fabs(job.inv.xy);
  const double gy = std::fabs(job.inv.yx) + std::fabs(job.inv.yy);
  for (int b = 64; b >= 1; b /= 2) {
    const double w = b * gx + 2.0 * job.rx + 6.0;
    const double h = b * gy + 2.0 * job.ry + 6.0;
    if (w * h <= kMaxFootprint) {
      direct = false;
      return b;
    }
  }
  direct = true;
  return 16;
}

}

bool affine_singular(const Affine &m) {
  const double det = m.a * m.d - m.b * m.c;
  return !std::isfinite(det) || std::fabs(det) < kSingular;
}

InverseAffine invert_affine(const Affine &m) {
  InverseAffine inv;
  const double det = m.a * m.d - m.b * m.c;
  inv.xx = m.d / det;
  inv.xy = -m.c / det;
  inv.yx = -m.b / det;
  inv.yy = m.a / det;
  inv.tx = -(inv.xx * m.e + inv.xy * m.f);
  inv.ty = -(inv.yx * m.e + inv.yy * m.f);
  const double kx = std::sqrt(inv.xx * inv.xx + inv.xy * inv.xy);
  const double ky = std::sqrt(inv.yx * inv.yx + inv.yy * inv.yy);
  inv.widen_x = kx > 2.0 ? kx : 1.0;
  inv.widen_y = ky > 2.0 ? ky : 1.0;
  return inv;
}

namespace {

Raster run_transform(Job &job, ThreadPool &pool);

}

Raster transform_raster(const Raster &src, const Affine &m, Resample mode, ThreadPool &pool) {
  Job job;
  job.src = &src;
  job.fwd = m;
  job.inv = invert_affine(m);
  job.mode = mode;
  job.clip = intersect(src.bounds(), src.canvas());
  if (job.clip.empty()) {
    return Raster(src.width(), src.height());
  }
  const double base = mode == Resample::Bicubic ? 2.0 : 1.0;
  job.rx = mode == Resample::Nearest ? 0.0 : base * job.inv.widen_x;
  job.ry = mode == Resample::Nearest ? 0.0 : base * job.inv.widen_y;
  job.block = mode == Resample::Nearest ? 64 : choose_block(job, job.direct);
  return run_transform(job, pool);
}

bool projective_singular(const Projective &h) {
  const double *m = h.m;
  const double det =
      m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
  return !std::isfinite(det) || std::fabs(det) < kSingular;
}

Projective invert_projective(const Projective &h) {
  const double *m = h.m;
  Projective r;
  double *o = r.m;
  o[0] = m[4] * m[8] - m[5] * m[7];
  o[1] = m[2] * m[7] - m[1] * m[8];
  o[2] = m[1] * m[5] - m[2] * m[4];
  o[3] = m[5] * m[6] - m[3] * m[8];
  o[4] = m[0] * m[8] - m[2] * m[6];
  o[5] = m[2] * m[3] - m[0] * m[5];
  o[6] = m[3] * m[7] - m[4] * m[6];
  o[7] = m[1] * m[6] - m[0] * m[7];
  o[8] = m[0] * m[4] - m[1] * m[3];
  const double det = m[0] * o[0] + m[1] * o[3] + m[2] * o[6];
  // Keep the homogeneous scale positive where the map is drawn (w > 0 in front).
  const double s = 1.0 / det;
  for (double &v : r.m) {
    v *= s;
  }
  return r;
}

Raster transform_raster_projective(const Raster &src, const Projective &h, Resample mode, ThreadPool &pool) {
  Job job;
  job.src = &src;
  job.proj = true;
  job.hfwd = h;
  job.hinv = invert_projective(h);
  job.mode = mode;
  job.clip = intersect(src.bounds(), src.canvas());
  if (job.clip.empty()) {
    return Raster(src.width(), src.height());
  }
  const double base = mode == Resample::Bicubic ? 2.0 : 1.0;
  job.rx = mode == Resample::Nearest ? 0.0 : base;
  job.ry = job.rx;
  job.block = 32;
  return run_transform(job, pool);
}

namespace {

Raster run_transform(Job &job, ThreadPool &pool) {
  const Raster &src = *job.src;
  Raster out(src.width(), src.height());
  const IRect region = job.proj ? projective_region(job, out.canvas()) : destination_region(job, out.canvas());
  if (region.empty()) {
    return out;
  }
  const int tx0 = region.x / kTileSize;
  const int ty0 = region.y / kTileSize;
  const int tx1 = (region.right() - 1) / kTileSize;
  const int ty1 = (region.bottom() - 1) / kTileSize;
  const int ntx = tx1 - tx0 + 1;
  std::vector<TilePtr> tiles(static_cast<std::size_t>(ntx) * static_cast<std::size_t>(ty1 - ty0 + 1));
  for (TilePtr &t : tiles) {
    t = make_zero_tile();
  }
  struct Block {
    IRect rect;
    std::size_t tile = 0;
  };
  std::vector<Block> blocks;
  const int b = job.block;
  for (int y = (region.y / b) * b; y < region.bottom(); y += b) {
    for (int x = (region.x / b) * b; x < region.right(); x += b) {
      IRect r = intersect({x, y, b, b}, region);
      if (r.empty()) {
        continue;
      }
      std::size_t ti = static_cast<std::size_t>(y / kTileSize - ty0) * static_cast<std::size_t>(ntx) +
                       static_cast<std::size_t>(x / kTileSize - tx0);
      blocks.push_back({r, ti});
    }
  }
  pool.parallel_for(blocks.size(), [&](std::size_t i) {
    const Block &blk = blocks[i];
    const int tx = blk.rect.x / kTileSize;
    const int ty = blk.rect.y / kTileSize;
    const IRect cell{tx * kTileSize, ty * kTileSize, kTileSize, kTileSize};
    Tile &tile = *tiles[blk.tile];
    if (job.mode == Resample::Nearest) {
      nearest_block(job, blk.rect, tile, cell);
    } else if (job.proj) {
      projective_block(job, blk.rect, tile, cell);
    } else {
      filter_block(job, blk.rect, tile, cell);
    }
  });
  pool.parallel_for(tiles.size(), [&](std::size_t i) {
    const int tx = tx0 + static_cast<int>(i % static_cast<std::size_t>(ntx));
    const int ty = ty0 + static_cast<int>(i / static_cast<std::size_t>(ntx));
    if (!update_tile_bounds(*tiles[i])) {
      out.set_tile(tx, ty, std::move(tiles[i]));
    }
  });
  return out;
}

}

}
