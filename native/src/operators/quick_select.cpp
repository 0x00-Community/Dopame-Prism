// Ported from PhotoCraft crates/algo/src/segment/quick.rs (e22facf45).
// Copyright (c) 2026 ArtCraft Team and the PhotoCraft contributors. MIT OR Apache-2.0; see NOTICE.

#include "editor/operators/quick_select.hpp"

#include "segment_internal.hpp"

#include "editor/operators/max_flow.hpp"
#include "editor/scheduler/interrupt.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <atomic>
#include <cstring>
#include <functional>

namespace editor {

namespace {

constexpr int kStripRows = 256;

}

WorkImage read_working(const RgbaReader &read, const IRect &win, int step, const Mask *existing,
                       std::vector<std::uint8_t> *selected, ThreadPool &pool) {
  WorkImage img;
  img.w = (win.w + step - 1) / step;
  img.h = (win.h + step - 1) / step;
  img.px.assign(static_cast<std::size_t>(img.w) * img.h * 3, 0.0f);
  if (selected) {
    selected->assign(static_cast<std::size_t>(img.w) * img.h, 0);
  }
  const int strip_rows = std::max(step, kStripRows / step * step);
  std::vector<std::uint8_t> rgba(static_cast<std::size_t>(win.w) * strip_rows * 4);
  std::vector<std::uint8_t> sel(existing ? static_cast<std::size_t>(win.w) * strip_rows : 0);
  for (int y0 = 0; y0 < win.h; y0 += strip_rows) {
    const int rows = std::min(strip_rows, win.h - y0);
    const IRect strip{win.x, win.y + y0, win.w, rows};
    read(strip, rgba.data(), static_cast<std::size_t>(win.w) * 4);
    if (existing) {
      read_selection(*existing, strip, sel.data(), static_cast<std::size_t>(win.w), pool);
    }
    const int oy0 = y0 / step;
    const int oy1 = (y0 + rows + step - 1) / step;
    pool.parallel_for(static_cast<std::size_t>(oy1 - oy0), [&](std::size_t k) {
      const int oy = oy0 + static_cast<int>(k);
      const int ry0 = oy * step - y0;
      const int ry1 = std::min(rows, ry0 + step);
      for (int ox = 0; ox < img.w; ++ox) {
        const int rx0 = ox * step;
        const int rx1 = std::min(win.w, rx0 + step);
        float acc[3] = {0.0f, 0.0f, 0.0f};
        int sacc = 0;
        int count = 0;
        for (int ry = ry0; ry < ry1; ++ry) {
          const std::uint8_t *row = rgba.data() + static_cast<std::size_t>(ry) * win.w * 4;
          for (int rx = rx0; rx < rx1; ++rx) {
            const std::uint8_t *p = row + static_cast<std::size_t>(rx) * 4;
            const float a = p[3] / 255.0f;
            for (int c = 0; c < 3; ++c) {
              acc[c] += p[c] / 255.0f * a + 0.5f * (1.0f - a);
            }
            if (existing) {
              sacc += sel[static_cast<std::size_t>(ry) * win.w + rx];
            }
            ++count;
          }
        }
        const std::size_t o = static_cast<std::size_t>(oy) * img.w + ox;
        for (int c = 0; c < 3; ++c) {
          img.px[o * 3 + c] = acc[c] / static_cast<float>(count);
        }
        if (selected) {
          (*selected)[o] = sacc >= 128 * count ? 1 : 0;
        }
      }
    });
  }
  return img;
}

namespace {

constexpr std::uint8_t kFree = 0;
constexpr std::uint8_t kFg = 1;
constexpr std::uint8_t kBg = 2;
constexpr float kBand = 3.0f;
constexpr float kFreeReach = 4.0f;

using Rgb = WorkImage;

double ms_since(std::chrono::steady_clock::time_point t0) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void distance_1d(const double *f, int n, double *d, int *v, double *z) {
  int k = 0;
  v[0] = 0;
  z[0] = -1e30;
  z[1] = 1e30;
  for (int q = 1; q < n; ++q) {
    double s = ((f[q] + static_cast<double>(q) * q) - (f[v[k]] + static_cast<double>(v[k]) * v[k])) / (2.0 * q - 2.0 * v[k]);
    while (k > 0 && s <= z[k]) {
      --k;
      s = ((f[q] + static_cast<double>(q) * q) - (f[v[k]] + static_cast<double>(v[k]) * v[k])) / (2.0 * q - 2.0 * v[k]);
    }
    ++k;
    v[k] = q;
    z[k] = s;
    z[k + 1] = 1e30;
  }
  k = 0;
  for (int q = 0; q < n; ++q) {
    while (z[k + 1] < q) {
      ++k;
    }
    const double dq = static_cast<double>(q) - v[k];
    d[q] = dq * dq + f[v[k]];
  }
}

std::vector<std::uint8_t> stroke_mask(const std::vector<double> &pts, double radius, int w, int h) {
  std::vector<std::uint8_t> m(static_cast<std::size_t>(w) * h, 0);
  const std::size_t n = pts.size() / 2;
  const std::size_t segs = n == 1 ? 1 : n - 1;
  for (std::size_t s = 0; s < segs; ++s) {
    const double ax = pts[s * 2];
    const double ay = pts[s * 2 + 1];
    const double bx = n == 1 ? ax : pts[s * 2 + 2];
    const double by = n == 1 ? ay : pts[s * 2 + 3];
    const int x0 = std::max(0, static_cast<int>(std::floor(std::min(ax, bx) - radius)));
    const int y0 = std::max(0, static_cast<int>(std::floor(std::min(ay, by) - radius)));
    const int x1 = std::min(w, static_cast<int>(std::ceil(std::max(ax, bx) + radius)));
    const int y1 = std::min(h, static_cast<int>(std::ceil(std::max(ay, by) + radius)));
    const double dx = bx - ax;
    const double dy = by - ay;
    const double len2 = dx * dx + dy * dy;
    for (int y = y0; y < y1; ++y) {
      for (int x = x0; x < x1; ++x) {
        const double px = x + 0.5;
        const double py = y + 0.5;
        const double t = len2 > 0.0 ? std::clamp(((px - ax) * dx + (py - ay) * dy) / len2, 0.0, 1.0) : 0.0;
        const double qx = ax + t * dx - px;
        const double qy = ay + t * dy - py;
        if (qx * qx + qy * qy <= radius * radius) {
          m[static_cast<std::size_t>(y) * w + x] = 1;
        }
      }
    }
  }
  for (std::size_t i = 0; i < n; ++i) {
    const double x = pts[i * 2];
    const double y = pts[i * 2 + 1];
    if (x >= 0.0 && y >= 0.0 && x < w && y < h) {
      m[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)] = 1;
    }
  }
  return m;
}

Rgb downsample2(const Rgb &img) {
  Rgb out;
  out.w = (img.w + 1) / 2;
  out.h = (img.h + 1) / 2;
  out.px.assign(static_cast<std::size_t>(out.w) * out.h * 3, 0.0f);
  for (int oy = 0; oy < out.h; ++oy) {
    for (int ox = 0; ox < out.w; ++ox) {
      float acc[3] = {0.0f, 0.0f, 0.0f};
      int n = 0;
      for (int y = oy * 2; y < std::min(img.h, oy * 2 + 2); ++y) {
        for (int x = ox * 2; x < std::min(img.w, ox * 2 + 2); ++x) {
          const float *p = img.px.data() + (static_cast<std::size_t>(y) * img.w + x) * 3;
          acc[0] += p[0];
          acc[1] += p[1];
          acc[2] += p[2];
          ++n;
        }
      }
      float *o = out.px.data() + (static_cast<std::size_t>(oy) * out.w + ox) * 3;
      for (int c = 0; c < 3; ++c) {
        o[c] = acc[c] / static_cast<float>(n);
      }
    }
  }
  return out;
}

struct Cutter {
  const QuickTuning &t;
  std::function<bool()> cancel;
  std::size_t nodes = 0;
  bool aborted = false;
  std::vector<float> lut;
  float lut_scale = 0.0f;

  Cutter(const QuickTuning &tuning, std::function<bool()> stop) : t(tuning), cancel(std::move(stop)) {
    const int n = 4096;
    lut.resize(static_cast<std::size_t>(n) + 2);
    lut_scale = static_cast<float>(n) / 1.75f;
    for (int i = 0; i < n + 2; ++i) {
      const float d = static_cast<float>(i) / lut_scale;
      lut[static_cast<std::size_t>(i)] = t.floor + 1.0f / (1.0f + std::pow(d / t.sigma, t.k));
    }
  }

  float weight(const float *a, const float *b) const {
    const float d0 = a[0] - b[0];
    const float d1 = a[1] - b[1];
    const float d2 = a[2] - b[2];
    const float f = std::sqrt(d0 * d0 + d1 * d1 + d2 * d2) * lut_scale;
    const int i = std::min(static_cast<int>(f), static_cast<int>(lut.size()) - 2);
    const float r = std::min(f - static_cast<float>(i), 1.0f);
    return lut[static_cast<std::size_t>(i)] + (lut[static_cast<std::size_t>(i) + 1] - lut[static_cast<std::size_t>(i)]) * r;
  }

  std::vector<std::uint8_t> grid(const Rgb &img, const std::vector<float> &cost, const std::vector<std::uint8_t> &fixed,
                                 const std::vector<std::uint8_t> &group, float scale) {
    const int w = img.w;
    const int h = img.h;
    const std::size_t n = static_cast<std::size_t>(w) * h;
    std::vector<std::uint32_t> idx(n, 0xffffffffu);
    std::vector<std::uint32_t> free;
    std::vector<std::uint8_t> out(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
      if (fixed[i] == kFree) {
        idx[i] = static_cast<std::uint32_t>(free.size());
        free.push_back(static_cast<std::uint32_t>(i));
      } else {
        out[i] = fixed[i] == kFg ? 1 : 0;
      }
    }
    const std::uint32_t count = static_cast<std::uint32_t>(free.size());
    if (count == 0) {
      return out;
    }
    nodes += count;
    FlowGraph g(count, static_cast<std::size_t>(count) * 4);
    static const int kNb[8][2] = {{1, 0}, {0, 1}, {1, 1}, {-1, 1}, {-1, 0}, {0, -1}, {-1, -1}, {1, -1}};
    static const float kInvLen[8] = {1.0f, 1.0f, 0.70710678f, 0.70710678f, 1.0f, 1.0f, 0.70710678f, 0.70710678f};
    const bool grouped = !group.empty();
    for (std::uint32_t node = 0; node < count; ++node) {
      const std::size_t i = free[node];
      const int x = static_cast<int>(i % static_cast<std::size_t>(w));
      const int y = static_cast<int>(i / static_cast<std::size_t>(w));
      float to_source = 0.0f;
      float to_sink = cost[i];
      for (int k = 0; k < 8; ++k) {
        const int nx = x + kNb[k][0];
        const int ny = y + kNb[k][1];
        if (nx < 0 || nx >= w || ny < 0 || ny >= h) {
          continue;
        }
        const std::size_t j = static_cast<std::size_t>(ny) * w + nx;
        const bool free_j = idx[j] != 0xffffffffu;
        if (free_j && k >= 4) {
          continue;
        }
        const float wt = grouped && group[i] && group[j]
                             ? 0.0f
                             : scale * weight(img.px.data() + i * 3, img.px.data() + j * 3) * kInvLen[k];
        if (free_j) {
          g.add_edge(node, idx[j], wt, wt);
        } else if (fixed[j] == kFg) {
          to_source += wt;
        } else {
          to_sink += wt;
        }
      }
      g.add_terminal(node, to_source, to_sink);
    }
    Interrupt::check();
    if (cancel) {
      g.set_cancel(cancel);
    }
    g.solve();
    if (g.cancelled()) {
      aborted = true;
      return out;
    }
    Interrupt::check();
    for (std::uint32_t node = 0; node < count; ++node) {
      out[free[node]] = g.source_side(node) ? 1 : 0;
    }
    return out;
  }

  std::vector<std::uint8_t> levels(const Rgb &img, const std::vector<std::uint8_t> &fixed,
                                   const std::vector<float> &cost, const std::vector<std::uint8_t> &group, float scale) {
    const int w = img.w;
    const int h = img.h;
    const std::size_t n = static_cast<std::size_t>(w) * h;
    if (n <= std::max<std::size_t>(t.direct_px, 1024) || w < 8 || h < 8) {
      return grid(img, cost, fixed, group, scale);
    }
    const int cw = (w + 1) / 2;
    const int ch = (h + 1) / 2;
    const Rgb coarse_img = downsample2(img);
    std::vector<std::uint8_t> cfix(static_cast<std::size_t>(cw) * ch, kFree);
    std::vector<float> ccost(cfix.size(), 0.0f);
    std::vector<std::uint8_t> cgroup(group.empty() ? 0 : cfix.size(), 1);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const std::size_t c = static_cast<std::size_t>(y / 2) * cw + x / 2;
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        ccost[c] += cost[i];
        if (fixed[i] == kFg) {
          cfix[c] = kFg;
        } else if (fixed[i] == kBg && cfix[c] == kFree) {
          cfix[c] = kBg;
        }
        if (!group.empty() && !group[i]) {
          cgroup[c] = 0;
        }
      }
    }
    const std::vector<std::uint8_t> coarse = levels(coarse_img, cfix, ccost, cgroup, scale * 2.0f);
    if (aborted) {
      return coarse;
    }
    std::vector<std::uint8_t> proj(n);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        proj[static_cast<std::size_t>(y) * w + x] = coarse[static_cast<std::size_t>(y / 2) * cw + x / 2];
      }
    }
    std::vector<std::uint8_t> edge(n, 0);
    bool any = false;
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        const std::uint8_t v = proj[i];
        if ((x > 0 && proj[i - 1] != v) || (x + 1 < w && proj[i + 1] != v) ||
            (y > 0 && proj[i - static_cast<std::size_t>(w)] != v) ||
            (y + 1 < h && proj[i + static_cast<std::size_t>(w)] != v)) {
          edge[i] = 1;
          any = true;
        }
      }
    }
    if (!any) {
      for (std::size_t i = 0; i < n; ++i) {
        proj[i] = proj[i] || fixed[i] == kFg ? 1 : 0;
      }
      return proj;
    }
    std::vector<std::uint8_t> banded(n);
    for (std::size_t i = 0; i < n; ++i) {
      banded[i] = fixed[i] != kFree ? fixed[i] : proj[i] ? kFg : kBg;
    }
    const int reach = static_cast<int>(kBand);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        if (!edge[static_cast<std::size_t>(y) * w + x]) {
          continue;
        }
        for (int dy = -reach; dy <= reach; ++dy) {
          const int yy = y + dy;
          if (yy < 0 || yy >= h) {
            continue;
          }
          for (int dx = -reach; dx <= reach; ++dx) {
            const int xx = x + dx;
            if (xx < 0 || xx >= w || static_cast<float>(dx * dx + dy * dy) > kBand * kBand) {
              continue;
            }
            const std::size_t j = static_cast<std::size_t>(yy) * w + xx;
            if (fixed[j] == kFree) {
              banded[j] = kFree;
            }
          }
        }
      }
    }
    return grid(img, cost, banded, group, scale);
  }
};

}

void upsample(const std::vector<std::uint8_t> &low, int lw, int lh, int step, int w, int h,
              std::vector<std::uint8_t> &out, ThreadPool &pool) {
  out.assign(static_cast<std::size_t>(w) * h, 0);
  if (step == 1) {
    for (std::size_t i = 0; i < out.size(); ++i) {
      out[i] = low[i] ? 255 : 0;
    }
    return;
  }
  const float s = static_cast<float>(step);
  auto at = [&](int x, int y) -> float {
    x = std::clamp(x, 0, lw - 1);
    y = std::clamp(y, 0, lh - 1);
    return low[static_cast<std::size_t>(y) * lw + x] ? 1.0f : 0.0f;
  };
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t yy) {
    const int y = static_cast<int>(yy);
    const float fy = (y + 0.5f) / s - 0.5f;
    const int iy = static_cast<int>(std::floor(fy));
    const float ty = fy - static_cast<float>(iy);
    for (int x = 0; x < w; ++x) {
      const float fx = (x + 0.5f) / s - 0.5f;
      const int ix = static_cast<int>(std::floor(fx));
      const float tx = fx - static_cast<float>(ix);
      const float v = (at(ix, iy) * (1.0f - tx) + at(ix + 1, iy) * tx) * (1.0f - ty) +
                      (at(ix, iy + 1) * (1.0f - tx) + at(ix + 1, iy + 1) * tx) * ty;
      out[static_cast<std::size_t>(y) * w + x] = static_cast<std::uint8_t>(std::lround(v * 255.0f));
    }
  });
}

int quick_working_step(int width, int height) {
  return static_cast<std::int64_t>(width) * height <= 512 * 512 ? 1 : 2;
}

std::vector<float> distance_to(const std::vector<std::uint8_t> &on, int w, int h, ThreadPool *pool) {
  const std::size_t n = static_cast<std::size_t>(w) * h;
  std::vector<double> grid(n);
  for (std::size_t i = 0; i < n; ++i) {
    grid[i] = on[i] ? 0.0 : 1e20;
  }
  const int m = std::max(w, h);
  constexpr int kChunk = 32;
  auto run = [&](int count, const std::function<void(int, std::vector<double> &, std::vector<double> &,
                                                     std::vector<int> &, std::vector<double> &)> &line) {
    const std::size_t chunks = static_cast<std::size_t>((count + kChunk - 1) / kChunk);
    auto body = [&](std::size_t c) {
      std::vector<double> f(static_cast<std::size_t>(m));
      std::vector<double> d(static_cast<std::size_t>(m));
      std::vector<int> v(static_cast<std::size_t>(m));
      std::vector<double> z(static_cast<std::size_t>(m) + 1);
      const int end = std::min(count, static_cast<int>(c + 1) * kChunk);
      for (int k = static_cast<int>(c) * kChunk; k < end; ++k) {
        line(k, f, d, v, z);
      }
    };
    if (pool) {
      pool->parallel_for(chunks, body);
    } else {
      for (std::size_t c = 0; c < chunks; ++c) {
        body(c);
      }
    }
  };
  run(w, [&](int x, std::vector<double> &f, std::vector<double> &d, std::vector<int> &v, std::vector<double> &z) {
    for (int y = 0; y < h; ++y) {
      f[static_cast<std::size_t>(y)] = grid[static_cast<std::size_t>(y) * w + x];
    }
    distance_1d(f.data(), h, d.data(), v.data(), z.data());
    for (int y = 0; y < h; ++y) {
      grid[static_cast<std::size_t>(y) * w + x] = d[static_cast<std::size_t>(y)];
    }
  });
  std::vector<float> out(n);
  run(h, [&](int y, std::vector<double> &, std::vector<double> &d, std::vector<int> &v, std::vector<double> &z) {
    const double *row = grid.data() + static_cast<std::size_t>(y) * w;
    distance_1d(row, w, d.data(), v.data(), z.data());
    for (int x = 0; x < w; ++x) {
      out[static_cast<std::size_t>(y) * w + x] = static_cast<float>(std::sqrt(d[static_cast<std::size_t>(x)]));
    }
  });
  return out;
}

namespace {

constexpr std::size_t kSpeculate = 3;

enum class Outcome : std::uint8_t { Cancelled, Touches, Done };

struct Attempt {
  Outcome outcome = Outcome::Cancelled;
  IRect win;
  int lw = 0;
  int lh = 0;
  std::vector<std::uint8_t> low;
  std::size_t nodes = 0;
};

IRect window_of(const IRect &bbox, int margin, int step, const IRect &canvas) {
  const IRect grown = intersect(IRect{bbox.x - margin, bbox.y - margin, bbox.w + 2 * margin, bbox.h + 2 * margin}, canvas);
  const int x0 = grown.x - grown.x % step;
  const int y0 = grown.y - grown.y % step;
  const int x1 = std::min(canvas.right(), (grown.right() + step - 1) / step * step);
  const int y1 = std::min(canvas.bottom(), (grown.bottom() + step - 1) / step * step);
  return {x0, y0, x1 - x0, y1 - y0};
}

}

bool quick_select(const RgbaReader &read, int width, int height, const std::vector<double> &points, double size,
                  const Mask *existing, QuickBias bias, ThreadPool &pool, QuickRegion &out, QuickStats *stats,
                  const QuickTuning &t) {
  if (points.size() < 2 || width <= 0 || height <= 0) {
    return false;
  }
  const IRect canvas{0, 0, width, height};
  const double r = std::max(size, 1.0) / 2.0;
  double bx0 = 1e300;
  double by0 = 1e300;
  double bx1 = -1e300;
  double by1 = -1e300;
  for (std::size_t i = 0; i + 1 < points.size(); i += 2) {
    bx0 = std::min(bx0, points[i] - r);
    by0 = std::min(by0, points[i + 1] - r);
    bx1 = std::max(bx1, points[i] + r);
    by1 = std::max(by1, points[i + 1] + r);
  }
  auto clampi = [](double v) { return static_cast<int>(std::clamp(v, -1e9, 1e9)); };
  const int ix0 = clampi(std::floor(bx0));
  const int iy0 = clampi(std::floor(by0));
  const IRect bbox =
      intersect(IRect{ix0, iy0, clampi(std::ceil(bx1)) + 1 - ix0, clampi(std::ceil(by1)) + 1 - iy0}, canvas);
  if (bbox.empty()) {
    return false;
  }
  if (bias == QuickBias::Subtract && !existing) {
    return false;
  }
  const Mask *constraint = bias == QuickBias::None ? nullptr : existing;
  const int step = quick_working_step(width, height);
  const double rw = r / step;
  const float grow = std::max(0.0f, t.grow + t.grow_frac * static_cast<float>(rw));
  const float zone = grow + 2.0f * static_cast<float>(rw) + 4.0f;
  const float reach = kFreeReach * zone;
  int margin = static_cast<int>(std::max(48.0, 2.0 * rw)) * step;
  int tried = 0;
  for (;;) {
    std::vector<IRect> wins;
    for (int m = margin; wins.size() < kSpeculate; m *= 2) {
      wins.push_back(window_of(bbox, m, step, canvas));
      if (wins.back() == canvas) {
        break;
      }
    }
    const IRect big = wins.back();
    auto t0 = std::chrono::steady_clock::now();
    std::vector<std::uint8_t> big_selected;
    const Rgb whole = read_working(read, big, step, constraint, constraint ? &big_selected : nullptr, pool);
    if (stats) {
      stats->read_ms += ms_since(t0);
    }
    t0 = std::chrono::steady_clock::now();
    std::atomic<std::size_t> kept{wins.size()};
    std::vector<Attempt> attempts(wins.size());
    pool.parallel_for(wins.size(), [&](std::size_t k) {
      auto cancel = [&kept, k] { return kept.load(std::memory_order_relaxed) < k; };
      if (cancel()) {
        return;
      }
      Attempt &a = attempts[k];
      a.win = wins[k];
      a.lw = (a.win.w + step - 1) / step;
      a.lh = (a.win.h + step - 1) / step;
      const int ox = (a.win.x - big.x) / step;
      const int oy = (a.win.y - big.y) / step;
      const std::size_t n = static_cast<std::size_t>(a.lw) * a.lh;
      Rgb img;
      img.w = a.lw;
      img.h = a.lh;
      img.px.resize(n * 3);
      std::vector<std::uint8_t> selected(constraint ? n : 0);
      for (int y = 0; y < a.lh; ++y) {
        const std::size_t from = static_cast<std::size_t>(oy + y) * whole.w + ox;
        std::memcpy(img.px.data() + static_cast<std::size_t>(y) * a.lw * 3, whole.px.data() + from * 3,
                    static_cast<std::size_t>(a.lw) * 3 * sizeof(float));
        if (constraint) {
          std::memcpy(selected.data() + static_cast<std::size_t>(y) * a.lw, big_selected.data() + from,
                      static_cast<std::size_t>(a.lw));
        }
      }
      std::vector<double> pts(points.size());
      for (std::size_t i = 0; i + 1 < points.size(); i += 2) {
        pts[i] = (points[i] - a.win.x) / step;
        pts[i + 1] = (points[i + 1] - a.win.y) / step;
      }
      const std::vector<std::uint8_t> seeds = stroke_mask(pts, std::max(rw, 0.5), a.lw, a.lh);
      const std::vector<float> d = distance_to(seeds, a.lw, a.lh, &pool);
      std::vector<float> cost(n);
      std::vector<std::uint8_t> fixed(n);
      std::vector<std::uint8_t> counts(n, 1);
      std::vector<std::uint8_t> group(constraint ? n : 0, 0);
      const float far = static_cast<float>(a.lw + a.lh) + 2.0f;
      std::vector<float> ramp(static_cast<std::size_t>(far * 8.0f) + 2);
      for (std::size_t q = 0; q < ramp.size(); ++q) {
        ramp[q] = t.area * (1.0f + t.dist * std::pow(static_cast<float>(q) / 8.0f, t.pow));
      }
      for (std::size_t i = 0; i < n; ++i) {
        const float e = std::min(std::max(d[i] - grow, 0.0f), far) * 8.0f;
        const std::size_t q = static_cast<std::size_t>(e);
        cost[i] = ramp[q] + (ramp[q + 1] - ramp[q]) * (e - static_cast<float>(q));
        fixed[i] = d[i] <= grow ? kFg : kFree;
        if (constraint && (bias == QuickBias::Add) == (selected[i] != 0)) {
          group[i] = 1;
          counts[i] = 0;
          if (fixed[i] == kFree) {
            if (d[i] <= zone) {
              fixed[i] = kFg;
            } else if (d[i] <= reach) {
              cost[i] = 0.0f;
            } else {
              fixed[i] = kBg;
            }
          }
        }
      }
      Cutter cutter(t, cancel);
      a.low = cutter.levels(img, fixed, cost, group, 1.0f);
      a.nodes = cutter.nodes;
      if (cutter.aborted) {
        a.low.clear();
        return;
      }
      auto hit = [&](std::size_t i) { return a.low[i] && counts[i]; };
      bool touches = false;
      if (a.win.x > 0) {
        for (int y = 0; y < a.lh && !touches; ++y) {
          touches = hit(static_cast<std::size_t>(y) * a.lw);
        }
      }
      if (a.win.y > 0) {
        for (int x = 0; x < a.lw && !touches; ++x) {
          touches = hit(static_cast<std::size_t>(x));
        }
      }
      if (a.win.right() < width) {
        for (int y = 0; y < a.lh && !touches; ++y) {
          touches = hit(static_cast<std::size_t>(y) * a.lw + a.lw - 1);
        }
      }
      if (a.win.bottom() < height) {
        for (int x = 0; x < a.lw && !touches; ++x) {
          touches = hit(static_cast<std::size_t>(a.lh - 1) * a.lw + x);
        }
      }
      if (touches && a.win != canvas) {
        a.outcome = Outcome::Touches;
        return;
      }
      a.outcome = Outcome::Done;
      std::size_t cur = kept.load();
      while (k < cur && !kept.compare_exchange_weak(cur, k)) {
      }
    });
    Interrupt::check();
    if (stats) {
      stats->cut_ms += ms_since(t0);
    }
    for (std::size_t k = 0; k < attempts.size(); ++k) {
      ++tried;
      Attempt &a = attempts[k];
      if (a.outcome != Outcome::Done) {
        continue;
      }
      t0 = std::chrono::steady_clock::now();
      out.rect = a.win;
      out.step = step;
      out.windows = tried;
      out.nodes = a.nodes;
      upsample(a.low, a.lw, a.lh, step, a.win.w, a.win.h, out.cover, pool);
      if (stats) {
        stats->upsample_ms += ms_since(t0);
      }
      return true;
    }
    margin = margin << wins.size();
  }
}

void enhance_rim(std::vector<std::uint8_t> &cover, int w, int h, float sigma, float depth) {
  const std::size_t n = static_cast<std::size_t>(w) * h;
  if (n == 0) {
    return;
  }
  const int radius = static_cast<int>(std::ceil(3.0f * sigma));
  std::vector<float> kernel(static_cast<std::size_t>(2 * radius + 1));
  float sum = 0.0f;
  for (int i = -radius; i <= radius; ++i) {
    const float v = std::exp(-0.5f * static_cast<float>(i * i) / (sigma * sigma));
    kernel[static_cast<std::size_t>(i + radius)] = v;
    sum += v;
  }
  for (float &v : kernel) {
    v /= sum;
  }
  std::vector<float> a(n);
  for (std::size_t i = 0; i < n; ++i) {
    a[i] = cover[i] / 255.0f;
  }
  std::vector<float> tmp(n);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      float acc = 0.0f;
      for (int k = -radius; k <= radius; ++k) {
        const int xx = std::clamp(x + k, 0, w - 1);
        acc += kernel[static_cast<std::size_t>(k + radius)] * a[static_cast<std::size_t>(y) * w + xx];
      }
      tmp[static_cast<std::size_t>(y) * w + x] = acc;
    }
  }
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * w + x;
      if (cover[i] == 0) {
        continue;
      }
      float near = 0.0f;
      for (int k = -radius; k <= radius; ++k) {
        const int yy = std::clamp(y + k, 0, h - 1);
        near += kernel[static_cast<std::size_t>(k + radius)] * tmp[static_cast<std::size_t>(yy) * w + x];
      }
      const float c = a[i];
      const float v = std::clamp(c - depth * (1.0f - near) * c, 0.0f, 1.0f);
      cover[i] = static_cast<std::uint8_t>(std::lround(v * 255.0f));
    }
  }
}

}
