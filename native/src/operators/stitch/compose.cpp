#include "stitch_internal.hpp"

#include "editor/operators/segment/max_flow.hpp"
#include "editor/scheduler/interrupt.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "stitch_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <vector>

namespace editor::stitch {

namespace {

void read_row(const Raster &raster, int y, int x0, int w, std::uint8_t *out) {
  std::memset(out, 0, static_cast<std::size_t>(w) * 4);
  if (y < 0 || y >= raster.height()) {
    return;
  }
  int x = std::max(x0, 0);
  const int end = std::min(x0 + w, raster.width());
  while (x < end) {
    const int tx = x / kTileSize;
    const int next = std::min(end, (tx + 1) * kTileSize);
    const Tile *t = raster.tile(tx, y / kTileSize);
    if (t) {
      std::memcpy(out + static_cast<std::size_t>(x - x0) * 4,
                  t->px + static_cast<std::size_t>(y % kTileSize) * kTileStride +
                      static_cast<std::size_t>(x % kTileSize) * 4,
                  static_cast<std::size_t>(next - x) * 4);
    }
    x = next;
  }
}

constexpr float kSeamEdgeCost = 0.3f;

float luma(float r, float g, float b) { return 0.299f * r + 0.587f * g + 0.114f * b; }

float keys(float t) {
  t = std::fabs(t);
  if (t < 1.0f) {
    return (1.5f * t - 2.5f) * t * t + 1.0f;
  }
  if (t < 2.0f) {
    return ((-0.5f * t + 2.5f) * t - 4.0f) * t + 2.0f;
  }
  return 0.0f;
}

}

double correction_factor(const Correction &c, int channel, double radius) {
  const double r2 = radius * radius;
  const double v = std::exp(-(c.va * r2 + c.vb * r2 * r2));
  return std::clamp(c.gain[static_cast<std::size_t>(channel)] * v, 0.25, 4.0);
}

WorkImage make_work_image(const PanoSource &source, double work_pixels, ThreadPool &pool) {
  WorkImage w;
  const IRect r = source.rect;
  const double area = static_cast<double>(r.w) * static_cast<double>(r.h);
  w.factor = std::max(1, static_cast<int>(std::ceil(std::sqrt(area / std::max(work_pixels, 1.0)) - 1e-9)));
  const int f = w.factor;
  w.width = (r.w + f - 1) / f;
  w.height = (r.h + f - 1) / f;
  w.rgba.assign(static_cast<std::size_t>(w.width) * static_cast<std::size_t>(w.height) * 4, 0);
  w.gray.width = w.width;
  w.gray.height = w.height;
  w.gray.px.assign(static_cast<std::size_t>(w.width) * static_cast<std::size_t>(w.height), 0);
  pool.parallel_for(static_cast<std::size_t>(w.height), [&](std::size_t row) {
    std::vector<std::uint8_t> line(static_cast<std::size_t>(r.w) * 4);
    std::vector<double> acc(static_cast<std::size_t>(w.width) * 4, 0.0);
    std::vector<int> count(static_cast<std::size_t>(w.width), 0);
    const int y0 = static_cast<int>(row) * f;
    for (int y = y0; y < std::min(y0 + f, r.h); ++y) {
      read_row(*source.raster, r.y + y, r.x, r.w, line.data());
      for (int x = 0; x < r.w; ++x) {
        const std::uint8_t *p = line.data() + static_cast<std::size_t>(x) * 4;
        const std::size_t o = static_cast<std::size_t>(x / f);
        const double a = p[3] / 255.0;
        acc[o * 4] += p[0] * a;
        acc[o * 4 + 1] += p[1] * a;
        acc[o * 4 + 2] += p[2] * a;
        acc[o * 4 + 3] += a;
        ++count[o];
      }
    }
    for (int x = 0; x < w.width; ++x) {
      const std::size_t o = static_cast<std::size_t>(x);
      const double n = std::max(count[o], 1);
      const double a = acc[o * 4 + 3] / n;
      std::uint8_t *d = w.rgba.data() + (row * static_cast<std::size_t>(w.width) + o) * 4;
      float c[3] = {0, 0, 0};
      for (int k = 0; k < 3; ++k) {
        const double premul = acc[o * 4 + static_cast<std::size_t>(k)] / n;
        c[k] = static_cast<float>(premul);
        d[k] = static_cast<std::uint8_t>(std::lround(std::clamp(a > 1e-6 ? premul / a : 0.0, 0.0, 255.0)));
      }
      d[3] = static_cast<std::uint8_t>(std::lround(std::clamp(a * 255.0, 0.0, 255.0)));
      w.gray.px[row * static_cast<std::size_t>(w.width) + o] =
          static_cast<std::uint8_t>(std::lround(std::clamp(static_cast<double>(luma(c[0], c[1], c[2])), 0.0, 255.0)));
    }
  });
  return w;
}

LowImage warp_low(const PanoMap &map, int k, const WorkImage &work, double r, int low_w, int low_h,
                  const IRect &full_box, ThreadPool &pool) {
  LowImage low;
  const int x0 = std::max(0, static_cast<int>(std::floor(full_box.x * r)));
  const int y0 = std::max(0, static_cast<int>(std::floor(full_box.y * r)));
  const int x1 = std::min(low_w, static_cast<int>(std::ceil(full_box.right() * r)) + 1);
  const int y1 = std::min(low_h, static_cast<int>(std::ceil(full_box.bottom() * r)) + 1);
  low.box = {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
  const std::size_t n = static_cast<std::size_t>(low.box.w) * static_cast<std::size_t>(low.box.h);
  low.rgb.assign(n * 3, 0.0f);
  low.alpha.assign(n, 0);
  low.radius.assign(n, 0.0f);
  const PanoView &v = map.views[static_cast<std::size_t>(k)];
  const double half_diag = 0.5 * std::hypot(static_cast<double>(v.width), static_cast<double>(v.height));
  const double f = work.factor;
  pool.parallel_for(static_cast<std::size_t>(low.box.h), [&](std::size_t row) {
    const int ly = low.box.y + static_cast<int>(row);
    for (int lx = low.box.x; lx < low.box.right(); ++lx) {
      const double cx = (lx + 0.5) / r - 0.5;
      const double cy = (ly + 0.5) / r - 0.5;
      double sx = 0.0;
      double sy = 0.0;
      if (!map.to_source(k, cx, cy, sx, sy)) {
        continue;
      }
      const double wx = (sx + 0.5) / f - 0.5;
      const double wy = (sy + 0.5) / f - 0.5;
      const int ix = static_cast<int>(std::floor(wx));
      const int iy = static_cast<int>(std::floor(wy));
      const double ax = wx - ix;
      const double ay = wy - iy;
      double acc[4] = {0, 0, 0, 0};
      for (int t = 0; t < 4; ++t) {
        const int xx = ix + (t & 1);
        const int yy = iy + (t >> 1);
        if (xx < 0 || yy < 0 || xx >= work.width || yy >= work.height) {
          continue;
        }
        const double wgt = ((t & 1) ? ax : 1.0 - ax) * ((t >> 1) ? ay : 1.0 - ay);
        const std::uint8_t *p =
            work.rgba.data() + (static_cast<std::size_t>(yy) * static_cast<std::size_t>(work.width) + static_cast<std::size_t>(xx)) * 4;
        const double a = p[3] / 255.0 * wgt;
        acc[0] += p[0] * a;
        acc[1] += p[1] * a;
        acc[2] += p[2] * a;
        acc[3] += a;
      }
      if (acc[3] < 1e-4) {
        continue;
      }
      const std::size_t o = row * static_cast<std::size_t>(low.box.w) + static_cast<std::size_t>(lx - low.box.x);
      for (int c = 0; c < 3; ++c) {
        low.rgb[o * 3 + static_cast<std::size_t>(c)] = static_cast<float>(acc[c] / acc[3]);
      }
      low.alpha[o] = static_cast<std::uint8_t>(std::lround(std::clamp(acc[3], 0.0, 1.0) * 255.0));
      const double px = sx - 0.5 * (v.width - 1);
      const double py = sy - 0.5 * (v.height - 1);
      low.radius[o] = static_cast<float>(std::hypot(px, py) / half_diag);
    }
  });
  return low;
}

void correct_low(LowImage &low, const Correction &c) {
  for (std::size_t i = 0; i < low.alpha.size(); ++i) {
    if (low.alpha[i] == 0) {
      continue;
    }
    for (int ch = 0; ch < 3; ++ch) {
      float &v = low.rgb[i * 3 + static_cast<std::size_t>(ch)];
      v = static_cast<float>(std::clamp(v * correction_factor(c, ch, low.radius[i]), 0.0, 255.0));
    }
  }
}

namespace {

template <class Fn> void each_overlap(const std::vector<LowImage> &low, const std::vector<bool> &placed, int step, Fn &&fn) {
  const int n = static_cast<int>(low.size());
  for (int i = 0; i < n; ++i) {
    for (int j = i + 1; j < n; ++j) {
      if (!placed[static_cast<std::size_t>(i)] || !placed[static_cast<std::size_t>(j)]) {
        continue;
      }
      const LowImage &a = low[static_cast<std::size_t>(i)];
      const LowImage &b = low[static_cast<std::size_t>(j)];
      const IRect o = intersect(a.box, b.box);
      if (o.empty()) {
        continue;
      }
      for (int y = o.y; y < o.bottom(); y += step) {
        for (int x = o.x; x < o.right(); x += step) {
          const std::size_t ia = static_cast<std::size_t>(y - a.box.y) * static_cast<std::size_t>(a.box.w) +
                                 static_cast<std::size_t>(x - a.box.x);
          const std::size_t ib = static_cast<std::size_t>(y - b.box.y) * static_cast<std::size_t>(b.box.w) +
                                 static_cast<std::size_t>(x - b.box.x);
          if (a.alpha[ia] >= 250 && b.alpha[ib] >= 250) {
            fn(i, j, x, y, ia, ib);
          }
        }
      }
    }
  }
}

float low_luma(const LowImage &l, std::size_t i) { return luma(l.rgb[i * 3], l.rgb[i * 3 + 1], l.rgb[i * 3 + 2]); }

}

bool fit_vignette(const std::vector<LowImage> &low, const std::vector<bool> &placed, int reference, double &a,
                  double &b) {
  struct Sample {
    int i;
    int j;
    double d;
    double u;
    double v;
  };
  std::vector<Sample> samples;
  each_overlap(low, placed, 1, [&](int i, int j, int x, int y, std::size_t ia, std::size_t ib) {
    const LowImage &A = low[static_cast<std::size_t>(i)];
    const LowImage &B = low[static_cast<std::size_t>(j)];
    const float la = low_luma(A, ia);
    const float lb = low_luma(B, ib);
    if (la < 12.0f || la > 243.0f || lb < 12.0f || lb > 243.0f) {
      return;
    }
    if (x + 1 >= std::min(A.box.right(), B.box.right()) || y + 1 >= std::min(A.box.bottom(), B.box.bottom())) {
      return;
    }
    const float ga = std::fabs(low_luma(A, ia + 1) - la) + std::fabs(low_luma(A, ia + static_cast<std::size_t>(A.box.w)) - la);
    const float gb = std::fabs(low_luma(B, ib + 1) - lb) + std::fabs(low_luma(B, ib + static_cast<std::size_t>(B.box.w)) - lb);
    if (ga > 6.0f || gb > 6.0f) {
      return;
    }
    const double ra = A.radius[ia];
    const double rb = B.radius[ib];
    samples.push_back({i, j, std::log(la) - std::log(lb), ra * ra - rb * rb, ra * ra * ra * ra - rb * rb * rb * rb});
  });
  if (samples.size() < 200) {
    return false;
  }
  double mu = 0.0;
  for (const Sample &s : samples) {
    mu += s.u;
  }
  mu /= static_cast<double>(samples.size());
  double var = 0.0;
  for (const Sample &s : samples) {
    var += (s.u - mu) * (s.u - mu);
  }
  if (var / static_cast<double>(samples.size()) < 1e-3) {
    return false;
  }
  const int n = static_cast<int>(low.size());
  const int np = 2 + n;
  std::vector<double> x(static_cast<std::size_t>(np), 0.0);
  std::vector<double> w(samples.size(), 1.0);
  for (int round = 0; round < 4; ++round) {
    std::vector<double> ata(static_cast<std::size_t>(np * np), 0.0);
    std::vector<double> atb(static_cast<std::size_t>(np), 0.0);
    for (std::size_t s = 0; s < samples.size(); ++s) {
      const Sample &q = samples[s];
      std::vector<double> rv(static_cast<std::size_t>(np), 0.0);
      rv[0] = q.u;
      rv[1] = q.v;
      rv[static_cast<std::size_t>(2 + q.i)] = 1.0;
      rv[static_cast<std::size_t>(2 + q.j)] = -1.0;
      const int idx[4] = {0, 1, 2 + q.i, 2 + q.j};
      for (int p : idx) {
        atb[static_cast<std::size_t>(p)] += w[s] * rv[static_cast<std::size_t>(p)] * q.d;
        for (int r2 : idx) {
          ata[static_cast<std::size_t>(p * np + r2)] += w[s] * rv[static_cast<std::size_t>(p)] * rv[static_cast<std::size_t>(r2)];
        }
      }
    }
    for (int p = 0; p < np; ++p) {
      ata[static_cast<std::size_t>(p * np + p)] += p < 2 ? 1e-2 : 1e-6;
    }
    const std::size_t ref = static_cast<std::size_t>(2 + reference);
    for (int p = 0; p < np; ++p) {
      ata[ref * static_cast<std::size_t>(np) + static_cast<std::size_t>(p)] = 0.0;
      ata[static_cast<std::size_t>(p) * static_cast<std::size_t>(np) + ref] = 0.0;
    }
    ata[ref * static_cast<std::size_t>(np) + ref] = 1.0;
    atb[ref] = 0.0;
    std::vector<double> sol;
    if (!solve_dense(ata, atb, np, sol)) {
      return false;
    }
    x = sol;
    for (std::size_t s = 0; s < samples.size(); ++s) {
      const Sample &q = samples[s];
      const double res = q.d - (x[0] * q.u + x[1] * q.v + x[static_cast<std::size_t>(2 + q.i)] - x[static_cast<std::size_t>(2 + q.j)]);
      const double e = std::fabs(res);
      w[s] = e <= 0.03 ? 1.0 : 0.03 / e;
    }
  }
  a = x[0];
  b = x[1];
  const double edge = std::exp(-(a + b));
  if (!std::isfinite(edge) || edge < 0.3 || edge > 3.0) {
    a = 0.0;
    b = 0.0;
    return false;
  }
  return true;
}

std::vector<std::array<double, 3>> solve_gains(const std::vector<LowImage> &low, const std::vector<bool> &placed, int reference) {
  const int n = static_cast<int>(low.size());
  std::vector<double> count(static_cast<std::size_t>(n * n), 0.0);
  std::vector<double> sum(static_cast<std::size_t>(n * n * 3), 0.0);
  each_overlap(low, placed, 1, [&](int i, int j, int, int, std::size_t ia, std::size_t ib) {
    const LowImage &A = low[static_cast<std::size_t>(i)];
    const LowImage &B = low[static_cast<std::size_t>(j)];
    count[static_cast<std::size_t>(i * n + j)] += 1.0;
    count[static_cast<std::size_t>(j * n + i)] += 1.0;
    for (int c = 0; c < 3; ++c) {
      sum[static_cast<std::size_t>((i * n + j) * 3 + c)] += A.rgb[ia * 3 + static_cast<std::size_t>(c)];
      sum[static_cast<std::size_t>((j * n + i) * 3 + c)] += B.rgb[ib * 3 + static_cast<std::size_t>(c)];
    }
  });
  const double sn = 10.0;
  const double sg = 3.0;
  std::vector<std::array<double, 3>> gains(static_cast<std::size_t>(n), {1.0, 1.0, 1.0});
  for (int c = 0; c < 3; ++c) {
    std::vector<double> a(static_cast<std::size_t>(n * n), 0.0);
    std::vector<double> b(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
      bool any = false;
      for (int j = 0; j < n; ++j) {
        const double nij = count[static_cast<std::size_t>(i * n + j)];
        if (i == j || nij <= 0.0) {
          continue;
        }
        any = true;
        const double iij = sum[static_cast<std::size_t>((i * n + j) * 3 + c)] / nij;
        const double iji = sum[static_cast<std::size_t>((j * n + i) * 3 + c)] / nij;
        a[static_cast<std::size_t>(i * n + i)] += nij * (iij * iij / (sn * sn) + 1.0 / (sg * sg));
        a[static_cast<std::size_t>(i * n + j)] -= nij * iij * iji / (sn * sn);
        b[static_cast<std::size_t>(i)] += nij / (sg * sg);
      }
      if (!any) {
        a[static_cast<std::size_t>(i * n + i)] = 1.0;
        b[static_cast<std::size_t>(i)] = 1.0;
      }
    }
    std::vector<double> g;
    if (!solve_dense(a, b, n, g)) {
      continue;
    }
    const double anchor = g[static_cast<std::size_t>(reference)];
    if (!(anchor > 1e-6)) {
      continue;
    }
    for (int i = 0; i < n; ++i) {
      gains[static_cast<std::size_t>(i)][static_cast<std::size_t>(c)] = std::clamp(g[static_cast<std::size_t>(i)] / anchor, 0.25, 4.0);
    }
  }
  return gains;
}

std::vector<std::uint8_t> find_seams(const std::vector<LowImage> &low, const std::vector<bool> &placed, int low_w,
                                     int low_h, ThreadPool &pool) {
  const std::size_t total = static_cast<std::size_t>(low_w) * static_cast<std::size_t>(low_h);
  std::vector<std::uint8_t> labels(total, 255);
  const int n = static_cast<int>(low.size());
  auto index_in = [&](const LowImage &l, int x, int y) -> long {
    if (x < l.box.x || y < l.box.y || x >= l.box.right() || y >= l.box.bottom()) {
      return -1;
    }
    return static_cast<long>(y - l.box.y) * l.box.w + (x - l.box.x);
  };
  auto valid = [&](int k, int x, int y) {
    const long i = index_in(low[static_cast<std::size_t>(k)], x, y);
    return i >= 0 && low[static_cast<std::size_t>(k)].alpha[static_cast<std::size_t>(i)] >= 128;
  };
  pool.parallel_for(static_cast<std::size_t>(low_h), [&](std::size_t row) {
    const int y = static_cast<int>(row);
    for (int x = 0; x < low_w; ++x) {
      float best = 1e30f;
      int label = 255;
      for (int k = 0; k < n; ++k) {
        if (!placed[static_cast<std::size_t>(k)]) {
          continue;
        }
        const long i = index_in(low[static_cast<std::size_t>(k)], x, y);
        if (i < 0 || low[static_cast<std::size_t>(k)].alpha[static_cast<std::size_t>(i)] < 128) {
          continue;
        }
        const float r = low[static_cast<std::size_t>(k)].radius[static_cast<std::size_t>(i)];
        if (r < best) {
          best = r;
          label = k;
        }
      }
      labels[row * static_cast<std::size_t>(low_w) + static_cast<std::size_t>(x)] = static_cast<std::uint8_t>(label);
    }
  });
  Interrupt *interrupt = Interrupt::current();
  auto color = [&](int k, int x, int y, float out[3]) {
    const LowImage &l = low[static_cast<std::size_t>(k)];
    const long i = index_in(l, x, y);
    for (int c = 0; c < 3; ++c) {
      out[c] = i >= 0 ? l.rgb[static_cast<std::size_t>(i) * 3 + static_cast<std::size_t>(c)] / 255.0f : 0.0f;
    }
  };
  for (int i = 0; i < n; ++i) {
    for (int j = i + 1; j < n; ++j) {
      Interrupt::check();
      if (!placed[static_cast<std::size_t>(i)] || !placed[static_cast<std::size_t>(j)]) {
        continue;
      }
      const IRect o = intersect(low[static_cast<std::size_t>(i)].box, low[static_cast<std::size_t>(j)].box);
      if (o.empty()) {
        continue;
      }
      std::vector<int> node(static_cast<std::size_t>(o.w) * static_cast<std::size_t>(o.h), -1);
      int count = 0;
      for (int y = o.y; y < o.bottom(); ++y) {
        for (int x = o.x; x < o.right(); ++x) {
          const std::uint8_t lab = labels[static_cast<std::size_t>(y) * static_cast<std::size_t>(low_w) + static_cast<std::size_t>(x)];
          if ((lab == i || lab == j) && valid(i, x, y) && valid(j, x, y)) {
            node[static_cast<std::size_t>(y - o.y) * static_cast<std::size_t>(o.w) + static_cast<std::size_t>(x - o.x)] = count++;
          }
        }
      }
      if (count < 4) {
        continue;
      }
      std::vector<float> diff(static_cast<std::size_t>(count), 0.0f);
      std::vector<float> grad(static_cast<std::size_t>(count), 0.0f);
      for (int y = o.y; y < o.bottom(); ++y) {
        for (int x = o.x; x < o.right(); ++x) {
          const int id = node[static_cast<std::size_t>(y - o.y) * static_cast<std::size_t>(o.w) + static_cast<std::size_t>(x - o.x)];
          if (id < 0) {
            continue;
          }
          float ci[3];
          float cj[3];
          float ri[3];
          float rj[3];
          float di[3];
          float dj[3];
          color(i, x, y, ci);
          color(j, x, y, cj);
          color(i, std::min(x + 1, low_w - 1), y, ri);
          color(j, std::min(x + 1, low_w - 1), y, rj);
          color(i, x, std::min(y + 1, low_h - 1), di);
          color(j, x, std::min(y + 1, low_h - 1), dj);
          float d = 0.0f;
          float g = 0.0f;
          for (int c = 0; c < 3; ++c) {
            d += std::fabs(ci[c] - cj[c]);
            g += std::fabs(ri[c] - ci[c]) + std::fabs(di[c] - ci[c]) + std::fabs(rj[c] - cj[c]) + std::fabs(dj[c] - cj[c]);
          }
          diff[static_cast<std::size_t>(id)] = d / 3.0f;
          grad[static_cast<std::size_t>(id)] = g / 6.0f;
        }
      }
      std::vector<int> depth(static_cast<std::size_t>(count), -1);
      std::vector<int> queue;
      queue.reserve(static_cast<std::size_t>(count));
      for (int y = o.y; y < o.bottom(); ++y) {
        for (int x = o.x; x < o.right(); ++x) {
          const int id = node[static_cast<std::size_t>(y - o.y) * static_cast<std::size_t>(o.w) + static_cast<std::size_t>(x - o.x)];
          if (id < 0) {
            continue;
          }
          const bool edge = x == o.x || y == o.y || x == o.right() - 1 || y == o.bottom() - 1 ||
                            node[static_cast<std::size_t>(y - o.y) * static_cast<std::size_t>(o.w) + static_cast<std::size_t>(x - 1 - o.x)] < 0 ||
                            node[static_cast<std::size_t>(y - o.y) * static_cast<std::size_t>(o.w) + static_cast<std::size_t>(x + 1 - o.x)] < 0 ||
                            node[static_cast<std::size_t>(y - 1 - o.y) * static_cast<std::size_t>(o.w) + static_cast<std::size_t>(x - o.x)] < 0 ||
                            node[static_cast<std::size_t>(y + 1 - o.y) * static_cast<std::size_t>(o.w) + static_cast<std::size_t>(x - o.x)] < 0;
          if (edge) {
            depth[static_cast<std::size_t>(id)] = 0;
            queue.push_back((y - o.y) * o.w + (x - o.x));
          }
        }
      }
      int deepest = 0;
      for (std::size_t head = 0; head < queue.size(); ++head) {
        const int at = queue[head];
        const int cx = at % o.w;
        const int cy = at / o.w;
        const int d0 = depth[static_cast<std::size_t>(node[static_cast<std::size_t>(at)])];
        deepest = std::max(deepest, d0);
        const int nx[4] = {cx + 1, cx - 1, cx, cx};
        const int ny[4] = {cy, cy, cy + 1, cy - 1};
        for (int t = 0; t < 4; ++t) {
          if (nx[t] < 0 || ny[t] < 0 || nx[t] >= o.w || ny[t] >= o.h) {
            continue;
          }
          const int nat = ny[t] * o.w + nx[t];
          const int nid = node[static_cast<std::size_t>(nat)];
          if (nid >= 0 && depth[static_cast<std::size_t>(nid)] < 0) {
            depth[static_cast<std::size_t>(nid)] = d0 + 1;
            queue.push_back(nat);
          }
        }
      }
      const float reach = std::max(2.0f, 0.5f * static_cast<float>(deepest));
      auto margin_cost = [&](int id) {
        return kSeamEdgeCost * (1.0f - std::min(static_cast<float>(depth[static_cast<std::size_t>(id)]), reach) / reach);
      };
      FlowGraph graph(static_cast<std::size_t>(count), static_cast<std::size_t>(count) * 2);
      if (interrupt) {
        graph.set_cancel([interrupt] { return interrupt->requested(); });
      }
      int sources = 0;
      int sinks = 0;
      const float big = 64.0f;
      const int dx[4] = {1, -1, 0, 0};
      const int dy[4] = {0, 0, 1, -1};
      for (int y = o.y; y < o.bottom(); ++y) {
        for (int x = o.x; x < o.right(); ++x) {
          const int id = node[static_cast<std::size_t>(y - o.y) * static_cast<std::size_t>(o.w) + static_cast<std::size_t>(x - o.x)];
          if (id < 0) {
            continue;
          }
          bool to_i = false;
          bool to_j = false;
          for (int t = 0; t < 4; ++t) {
            const int nx = x + dx[t];
            const int ny = y + dy[t];
            if (nx < 0 || ny < 0 || nx >= low_w || ny >= low_h) {
              continue;
            }
            int nid = -1;
            if (nx >= o.x && ny >= o.y && nx < o.right() && ny < o.bottom()) {
              nid = node[static_cast<std::size_t>(ny - o.y) * static_cast<std::size_t>(o.w) + static_cast<std::size_t>(nx - o.x)];
            }
            if (nid >= 0) {
              if (t == 0 || t == 2) {
                const float wgt = (diff[static_cast<std::size_t>(id)] + diff[static_cast<std::size_t>(nid)]) /
                                      (0.1f + grad[static_cast<std::size_t>(id)] + grad[static_cast<std::size_t>(nid)]) +
                                  0.01f + 0.5f * (margin_cost(id) + margin_cost(nid));
                graph.add_edge(static_cast<std::uint32_t>(id), static_cast<std::uint32_t>(nid), wgt, wgt);
              }
              continue;
            }
            const std::uint8_t lab = labels[static_cast<std::size_t>(ny) * static_cast<std::size_t>(low_w) + static_cast<std::size_t>(nx)];
            if (lab == i) {
              to_i = true;
            } else if (lab == j) {
              to_j = true;
            }
          }
          if (to_i && !to_j) {
            graph.add_terminal(static_cast<std::uint32_t>(id), big, 0.0f);
            ++sources;
          } else if (to_j && !to_i) {
            graph.add_terminal(static_cast<std::uint32_t>(id), 0.0f, big);
            ++sinks;
          }
        }
      }
      if (sources == 0 || sinks == 0) {
        continue;
      }
      graph.solve();
      if (graph.cancelled()) {
        Interrupt::check();
        continue;
      }
      for (int y = o.y; y < o.bottom(); ++y) {
        for (int x = o.x; x < o.right(); ++x) {
          const int id = node[static_cast<std::size_t>(y - o.y) * static_cast<std::size_t>(o.w) + static_cast<std::size_t>(x - o.x)];
          if (id >= 0) {
            labels[static_cast<std::size_t>(y) * static_cast<std::size_t>(low_w) + static_cast<std::size_t>(x)] =
                static_cast<std::uint8_t>(graph.source_side(static_cast<std::uint32_t>(id)) ? i : j);
          }
        }
      }
    }
  }
  return labels;
}

Raster warp_full(const PanoMap &map, int k, const PanoSource &source, const Correction &c, const IRect &box, int width,
                 int height, ThreadPool &pool) {
  Raster out(width, height);
  const IRect area = intersect(box, IRect{0, 0, width, height});
  if (area.empty()) {
    return out;
  }
  const PanoView &v = map.views[static_cast<std::size_t>(k)];
  const double half_diag = 0.5 * std::hypot(static_cast<double>(v.width), static_cast<double>(v.height));
  const int tx0 = area.x / kTileSize;
  const int ty0 = area.y / kTileSize;
  const int tx1 = (area.right() - 1) / kTileSize;
  const int ty1 = (area.bottom() - 1) / kTileSize;
  const int ntx = tx1 - tx0 + 1;
  const int nty = ty1 - ty0 + 1;
  const bool corrected = c.gain[0] != 1.0 || c.gain[1] != 1.0 || c.gain[2] != 1.0 || c.va != 0.0 || c.vb != 0.0;
  const bool vignetted = c.va != 0.0 || c.vb != 0.0;
  const double cx = 0.5 * (v.width - 1);
  const double cy = 0.5 * (v.height - 1);
  std::vector<TilePtr> made(static_cast<std::size_t>(ntx * nty));
  pool.parallel_for(made.size(), [&](std::size_t ti) {
    const int tx = tx0 + static_cast<int>(ti % static_cast<std::size_t>(ntx));
    const int ty = ty0 + static_cast<int>(ti / static_cast<std::size_t>(ntx));
    const IRect rect = intersect(out.tile_rect(tx, ty), area);
    if (rect.empty()) {
      return;
    }
    constexpr int kStep = 8;
    const int gw = (rect.w + kStep - 1) / kStep + 1;
    const int gh = (rect.h + kStep - 1) / kStep + 1;
    std::vector<double> gx(static_cast<std::size_t>(gw * gh));
    std::vector<double> gy(gx.size());
    std::vector<std::uint8_t> gok(gx.size(), 0);
    double fx0 = 1e30;
    double fy0 = 1e30;
    double fx1 = -1e30;
    double fy1 = -1e30;
    for (int j = 0; j < gh; ++j) {
      for (int i = 0; i < gw; ++i) {
        double sx = 0.0;
        double sy = 0.0;
        const std::size_t g = static_cast<std::size_t>(j * gw + i);
        if (map.to_source(k, rect.x + i * kStep, rect.y + j * kStep, sx, sy)) {
          gx[g] = sx;
          gy[g] = sy;
          gok[g] = 1;
          fx0 = std::min(fx0, sx);
          fy0 = std::min(fy0, sy);
          fx1 = std::max(fx1, sx);
          fy1 = std::max(fy1, sy);
        }
      }
    }
    if (fx1 < fx0) {
      return;
    }
    const int bx0 = std::max(0, static_cast<int>(std::floor(fx0)) - 4);
    const int by0 = std::max(0, static_cast<int>(std::floor(fy0)) - 4);
    const int bx1 = std::min(source.rect.w, static_cast<int>(std::ceil(fx1)) + 5);
    const int by1 = std::min(source.rect.h, static_cast<int>(std::ceil(fy1)) + 5);
    if (bx1 <= bx0 || by1 <= by0) {
      return;
    }
    const int bw = bx1 - bx0;
    const int bh = by1 - by0;
    const bool buffered = static_cast<double>(bw) * static_cast<double>(bh) <= 4.0 * 1024.0 * 1024.0;
    std::vector<std::uint8_t> buf;
    if (buffered) {
      buf.resize(static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh) * 4);
      for (int y = 0; y < bh; ++y) {
        read_row(*source.raster, source.rect.y + by0 + y, source.rect.x + bx0, bw,
                 buf.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(bw) * 4);
      }
    }
    auto texel = [&](int x, int y) -> const std::uint8_t * {
      if (x < 0 || y < 0 || x >= source.rect.w || y >= source.rect.h) {
        return nullptr;
      }
      if (buffered) {
        if (x < bx0 || y < by0 || x >= bx1 || y >= by1) {
          return nullptr;
        }
        return buf.data() + (static_cast<std::size_t>(y - by0) * static_cast<std::size_t>(bw) + static_cast<std::size_t>(x - bx0)) * 4;
      }
      return source.raster->pixel(source.rect.x + x, source.rect.y + y);
    };
    TilePtr tile = make_zero_tile();
    const IRect cell = out.tile_rect(tx, ty);
    for (int y = rect.y; y < rect.bottom(); ++y) {
      const int j = (y - rect.y) / kStep;
      const double fy = static_cast<double>((y - rect.y) - j * kStep) / kStep;
      std::uint8_t *row = tile->px + static_cast<std::size_t>(y - cell.y) * kTileStride;
      for (int x = rect.x; x < rect.right(); ++x) {
        const int i = (x - rect.x) / kStep;
        const double fxw = static_cast<double>((x - rect.x) - i * kStep) / kStep;
        const std::size_t g00 = static_cast<std::size_t>(j * gw + i);
        const std::size_t g10 = g00 + 1;
        const std::size_t g01 = g00 + static_cast<std::size_t>(gw);
        const std::size_t g11 = g01 + 1;
        double sx = 0.0;
        double sy = 0.0;
        if (gok[g00] && gok[g10] && gok[g01] && gok[g11]) {
          const double top_x = gx[g00] + (gx[g10] - gx[g00]) * fxw;
          const double bot_x = gx[g01] + (gx[g11] - gx[g01]) * fxw;
          const double top_y = gy[g00] + (gy[g10] - gy[g00]) * fxw;
          const double bot_y = gy[g01] + (gy[g11] - gy[g01]) * fxw;
          sx = top_x + (bot_x - top_x) * fy;
          sy = top_y + (bot_y - top_y) * fy;
        } else if (!map.to_source(k, x, y, sx, sy)) {
          continue;
        }
        if (sx < -2.0 || sy < -2.0 || sx > source.rect.w + 1.0 || sy > source.rect.h + 1.0) {
          continue;
        }
        const int ix = static_cast<int>(std::floor(sx));
        const int iy = static_cast<int>(std::floor(sy));
        const float ax = static_cast<float>(sx - ix);
        const float ay = static_cast<float>(sy - iy);
        float wx[4];
        float wy[4];
        for (int t = 0; t < 4; ++t) {
          wx[t] = keys(ax - static_cast<float>(t - 1));
          wy[t] = keys(ay - static_cast<float>(t - 1));
        }
        float acc[4] = {0, 0, 0, 0};
        if (buffered && ix - 1 >= bx0 && iy - 1 >= by0 && ix + 2 < bx1 && iy + 2 < by1) {
          const std::size_t stride = static_cast<std::size_t>(bw) * 4;
          const std::uint8_t *base =
              buf.data() + static_cast<std::size_t>(iy - 1 - by0) * stride + static_cast<std::size_t>(ix - 1 - bx0) * 4;
          for (int ty2 = 0; ty2 < 4; ++ty2) {
            const std::uint8_t *p = base + static_cast<std::size_t>(ty2) * stride;
            for (int tx2 = 0; tx2 < 4; ++tx2, p += 4) {
              const float a = p[3] * (wx[tx2] * wy[ty2]);
              acc[0] += p[0] * a;
              acc[1] += p[1] * a;
              acc[2] += p[2] * a;
              acc[3] += a;
            }
          }
        } else {
          for (int ty2 = 0; ty2 < 4; ++ty2) {
            for (int tx2 = 0; tx2 < 4; ++tx2) {
              const std::uint8_t *p = texel(ix + tx2 - 1, iy + ty2 - 1);
              if (!p) {
                continue;
              }
              const float a = p[3] * (wx[tx2] * wy[ty2]);
              acc[0] += p[0] * a;
              acc[1] += p[1] * a;
              acc[2] += p[2] * a;
              acc[3] += a;
            }
          }
        }
        const float alpha = std::clamp(acc[3], 0.0f, 255.0f);
        if (alpha < 0.5f) {
          continue;
        }
        std::uint8_t *d = row + static_cast<std::size_t>(x - cell.x) * 4;
        double vig = 1.0;
        if (vignetted) {
          const double r2 = ((sx - cx) * (sx - cx) + (sy - cy) * (sy - cy)) / (half_diag * half_diag);
          vig = std::exp(-(c.va * r2 + c.vb * r2 * r2));
        }
        const float inv = 1.0f / acc[3];
        for (int ch = 0; ch < 3; ++ch) {
          double value = acc[ch] * inv;
          if (corrected) {
            value *= std::clamp(c.gain[static_cast<std::size_t>(ch)] * vig, 0.25, 4.0);
          }
          d[ch] = static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0, 255.0)));
        }
        d[3] = static_cast<std::uint8_t>(std::lround(alpha));
      }
    }
    if (!update_tile_bounds(*tile)) {
      made[ti] = std::move(tile);
    }
  });
  for (std::size_t ti = 0; ti < made.size(); ++ti) {
    if (made[ti]) {
      out.set_tile(tx0 + static_cast<int>(ti % static_cast<std::size_t>(ntx)),
                   ty0 + static_cast<int>(ti / static_cast<std::size_t>(ntx)), std::move(made[ti]));
    }
  }
  return out;
}

}
