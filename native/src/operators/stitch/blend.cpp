#include "stitch_internal.hpp"

#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/interrupt.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <atomic>
#include <functional>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <memory>
#include <vector>

namespace editor::stitch {

namespace {

struct Plane {
  int w = 0;
  int h = 0;
  int ch = 0;
  std::vector<float> v;
  Plane() = default;
  Plane(int width, int height, int channels)
      : w(width), h(height), ch(channels),
        v(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * static_cast<std::size_t>(channels), 0.0f) {}
  float *at(int x, int y) {
    return v.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * static_cast<std::size_t>(ch);
  }
  const float *at(int x, int y) const {
    return v.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * static_cast<std::size_t>(ch);
  }
};

Plane down(const Plane &src) {
  const int ow = std::max(1, (src.w + 1) / 2);
  const int oh = std::max(1, (src.h + 1) / 2);
  const int c = src.ch;
  Plane tmp(ow, src.h, c);
  const float k[5] = {1.0f / 16, 4.0f / 16, 6.0f / 16, 4.0f / 16, 1.0f / 16};
  const int inner0 = std::min(ow, 1);
  const int inner1 = std::max(inner0, std::min(ow, (src.w - 3) / 2 + 1));
  for (int y = 0; y < src.h; ++y) {
    auto edge = [&](int x) {
      float *o = tmp.at(x, y);
      for (int t = -2; t <= 2; ++t) {
        const int sx = std::clamp(2 * x + t, 0, src.w - 1);
        const float *s = src.at(sx, y);
        for (int q = 0; q < c; ++q) {
          o[q] += k[t + 2] * s[q];
        }
      }
    };
    for (int x = 0; x < inner0; ++x) {
      edge(x);
    }
    const float *row = src.at(0, y);
    for (int x = inner0; x < inner1; ++x) {
      float *o = tmp.at(x, y);
      const float *s = row + static_cast<std::size_t>(2 * x - 2) * static_cast<std::size_t>(c);
      for (int q = 0; q < c; ++q) {
        o[q] = k[0] * s[q] + k[1] * s[c + q] + k[2] * s[2 * c + q] + k[3] * s[3 * c + q] + k[4] * s[4 * c + q];
      }
    }
    for (int x = inner1; x < ow; ++x) {
      edge(x);
    }
  }
  Plane out(ow, oh, c);
  for (int y = 0; y < oh; ++y) {
    for (int t = -2; t <= 2; ++t) {
      const int sy = std::clamp(2 * y + t, 0, src.h - 1);
      const float *s = tmp.at(0, sy);
      float *o = out.at(0, y);
      const float kt = k[t + 2];
      for (int i = 0; i < ow * c; ++i) {
        o[i] += kt * s[i];
      }
    }
  }
  return out;
}

Plane up(const Plane &src, int tw, int th) {
  const int c = src.ch;
  Plane tmp(tw, src.h, c);
  for (int y = 0; y < src.h; ++y) {
    for (int x = 0; x < tw; ++x) {
      float *o = tmp.at(x, y);
      const int kx = x / 2;
      if ((x & 1) == 0) {
        const float *a = src.at(std::clamp(kx - 1, 0, src.w - 1), y);
        const float *b = src.at(std::clamp(kx, 0, src.w - 1), y);
        const float *d = src.at(std::clamp(kx + 1, 0, src.w - 1), y);
        for (int q = 0; q < c; ++q) {
          o[q] = (a[q] + 6.0f * b[q] + d[q]) * 0.125f;
        }
      } else {
        const float *a = src.at(std::clamp(kx, 0, src.w - 1), y);
        const float *b = src.at(std::clamp(kx + 1, 0, src.w - 1), y);
        for (int q = 0; q < c; ++q) {
          o[q] = (a[q] + b[q]) * 0.5f;
        }
      }
    }
  }
  Plane out(tw, th, c);
  for (int y = 0; y < th; ++y) {
    const int ky = y / 2;
    float *o = out.at(0, y);
    const int n = tw * c;
    if ((y & 1) == 0) {
      const float *a = tmp.at(0, std::clamp(ky - 1, 0, src.h - 1));
      const float *b = tmp.at(0, std::clamp(ky, 0, src.h - 1));
      const float *d = tmp.at(0, std::clamp(ky + 1, 0, src.h - 1));
      for (int i = 0; i < n; ++i) {
        o[i] = (a[i] + 6.0f * b[i] + d[i]) * 0.125f;
      }
    } else {
      const float *a = tmp.at(0, std::clamp(ky, 0, src.h - 1));
      const float *b = tmp.at(0, std::clamp(ky + 1, 0, src.h - 1));
      for (int i = 0; i < n; ++i) {
        o[i] = (a[i] + b[i]) * 0.5f;
      }
    }
  }
  return out;
}

Plane fill_holes(const Plane &p) {
  Plane out(p.w, p.h, 3);
  bool complete = true;
  for (int y = 0; y < p.h; ++y) {
    for (int x = 0; x < p.w; ++x) {
      if (p.at(x, y)[3] < 0.999f) {
        complete = false;
      }
    }
  }
  if (complete || (p.w <= 1 && p.h <= 1)) {
    for (int y = 0; y < p.h; ++y) {
      for (int x = 0; x < p.w; ++x) {
        const float *s = p.at(x, y);
        float *o = out.at(x, y);
        const float a = s[3];
        for (int q = 0; q < 3; ++q) {
          o[q] = a > 1e-6f ? s[q] / a : 0.0f;
        }
      }
    }
    return out;
  }
  const Plane coarse = fill_holes(down(p));
  const Plane u = up(coarse, p.w, p.h);
  for (int y = 0; y < p.h; ++y) {
    for (int x = 0; x < p.w; ++x) {
      const float *s = p.at(x, y);
      const float *f = u.at(x, y);
      float *o = out.at(x, y);
      const float a = std::clamp(s[3], 0.0f, 1.0f);
      for (int q = 0; q < 3; ++q) {
        o[q] = s[q] + (1.0f - a) * f[q];
      }
    }
  }
  return out;
}

void read_rgba(const Raster &r, const IRect &roi, Plane &out) {
  out = Plane(roi.w, roi.h, 4);
  for (int y = 0; y < roi.h; ++y) {
    const int sy = roi.y + y;
    if (sy < 0 || sy >= r.height()) {
      continue;
    }
    for (int x = 0; x < roi.w;) {
      const int sx = roi.x + x;
      if (sx < 0 || sx >= r.width()) {
        ++x;
        continue;
      }
      const int tx = sx / kTileSize;
      const int span = std::min(roi.w - x, std::min((tx + 1) * kTileSize, r.width()) - sx);
      const Tile *t = r.tile(tx, sy / kTileSize);
      if (t) {
        const std::uint8_t *p = t->px + static_cast<std::size_t>(sy % kTileSize) * kTileStride + static_cast<std::size_t>(sx % kTileSize) * 4;
        float *o = out.at(x, y);
        for (int i = 0; i < span; ++i) {
          const float a = p[3] / 255.0f;
          o[0] = p[0] * a;
          o[1] = p[1] * a;
          o[2] = p[2] * a;
          o[3] = a;
          p += 4;
          o += 4;
        }
      }
      x += span;
    }
  }
}

constexpr float kInvalidWeight = 1e-3f;

struct Pyramids {
  int levels = 0;
  int fine = 0;
  int wp = 0;
  int hp = 0;
  std::vector<IRect> aligned;
  std::vector<Plane> fk;
  Plane ck;
};

Plane crop(const Plane &src, int sx0, int sy0, int x0, int y0, int w, int h) {
  Plane out(w, h, src.ch);
  for (int y = 0; y < h; ++y) {
    const int yy = std::clamp(y0 + y - sy0, 0, src.h - 1);
    for (int x = 0; x < w; ++x) {
      const int xx = std::clamp(x0 + x - sx0, 0, src.w - 1);
      std::memcpy(out.at(x, y), src.at(xx, yy), sizeof(float) * static_cast<std::size_t>(src.ch));
    }
  }
  return out;
}

IRect align_out(const IRect &r, int unit, int wp, int hp) {
  const int x0 = std::max(0, (r.x / unit) * unit);
  const int y0 = std::max(0, (r.y / unit) * unit);
  const int x1 = std::min(wp, ((r.right() + unit - 1) / unit) * unit);
  const int y1 = std::min(hp, ((r.bottom() + unit - 1) / unit) * unit);
  return {x0, y0, x1 - x0, y1 - y0};
}

std::vector<IRect> core_tiles(const std::vector<IRect> &boxes, int width, int height, int core) {
  std::vector<IRect> out;
  IRect all;
  for (const IRect &b : boxes) {
    if (b.empty()) {
      continue;
    }
    all = all.empty() ? b : IRect{std::min(all.x, b.x), std::min(all.y, b.y), std::max(all.right(), b.right()) - std::min(all.x, b.x),
                                  std::max(all.bottom(), b.bottom()) - std::min(all.y, b.y)};
  }
  all = intersect(all, IRect{0, 0, width, height});
  if (all.empty()) {
    return out;
  }
  for (int y = (all.y / core) * core; y < all.bottom(); y += core) {
    for (int x = (all.x / core) * core; x < all.right(); x += core) {
      const IRect c{x, y, core, core};
      for (const IRect &b : boxes) {
        if (!intersect(c, b).empty()) {
          out.push_back(c);
          break;
        }
      }
    }
  }
  return out;
}

void roi_labels(const SeamLabels &seams, const std::vector<const Raster *> &layers, const std::vector<IRect> &boxes,
                const IRect &roi, int width, int height, std::vector<std::uint8_t> &out) {
  out.assign(static_cast<std::size_t>(roi.w) * static_cast<std::size_t>(roi.h), 255);
  const IRect inside = intersect(roi, IRect{0, 0, width, height});
  if (inside.empty()) {
    return;
  }
  std::vector<std::uint8_t> tmp(static_cast<std::size_t>(inside.w) * static_cast<std::size_t>(inside.h));
  label_rect(seams, layers, boxes, inside, tmp.data());
  for (int y = 0; y < inside.h; ++y) {
    std::memcpy(out.data() + static_cast<std::size_t>(inside.y - roi.y + y) * static_cast<std::size_t>(roi.w) + static_cast<std::size_t>(inside.x - roi.x),
                tmp.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(inside.w), static_cast<std::size_t>(inside.w));
  }
}

}

void label_rect(const SeamLabels &seams, const std::vector<const Raster *> &layers, const std::vector<IRect> &boxes,
                const IRect &rect, std::uint8_t *out) {
  const int n = static_cast<int>(layers.size());
  int cache_k = -1;
  int cache_tx = -1;
  int cache_ty = -1;
  const Tile *cache_tile = nullptr;
  auto alpha = [&](int k, int x, int y) -> int {
    const IRect &b = boxes[static_cast<std::size_t>(k)];
    if (x < b.x || y < b.y || x >= b.right() || y >= b.bottom()) {
      return 0;
    }
    const int tx = x / kTileSize;
    const int ty = y / kTileSize;
    if (k != cache_k || tx != cache_tx || ty != cache_ty) {
      cache_k = k;
      cache_tx = tx;
      cache_ty = ty;
      cache_tile = layers[static_cast<std::size_t>(k)]->tile(tx, ty);
    }
    if (!cache_tile) {
      return 0;
    }
    return cache_tile->px[static_cast<std::size_t>(y - ty * kTileSize) * kTileStride + static_cast<std::size_t>(x - tx * kTileSize) * 4 + 3];
  };
  for (int y = rect.y; y < rect.bottom(); ++y) {
    const double ly = (y + 0.5) * seams.r - 0.5;
    const int y0 = static_cast<int>(std::floor(ly));
    const float fy = static_cast<float>(ly - y0);
    const int ya = std::clamp(y0, 0, seams.height - 1);
    const int yb = std::clamp(y0 + 1, 0, seams.height - 1);
    for (int x = rect.x; x < rect.right(); ++x) {
      const double lx = (x + 0.5) * seams.r - 0.5;
      const int x0 = static_cast<int>(std::floor(lx));
      const float fx = static_cast<float>(lx - x0);
      const int xa = std::clamp(x0, 0, seams.width - 1);
      const int xb = std::clamp(x0 + 1, 0, seams.width - 1);
      const std::uint8_t l[4] = {seams.labels[static_cast<std::size_t>(ya) * static_cast<std::size_t>(seams.width) + static_cast<std::size_t>(xa)],
                                 seams.labels[static_cast<std::size_t>(ya) * static_cast<std::size_t>(seams.width) + static_cast<std::size_t>(xb)],
                                 seams.labels[static_cast<std::size_t>(yb) * static_cast<std::size_t>(seams.width) + static_cast<std::size_t>(xa)],
                                 seams.labels[static_cast<std::size_t>(yb) * static_cast<std::size_t>(seams.width) + static_cast<std::size_t>(xb)]};
      const float w[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
      std::uint8_t chosen = 255;
      if (l[0] == l[1] && l[0] == l[2] && l[0] == l[3] && l[0] != 255 && alpha(l[0], x, y) > 0) {
        chosen = l[0];
      } else {
        std::uint8_t cand[4];
        float score[4];
        int nc = 0;
        for (int t = 0; t < 4; ++t) {
          if (l[t] == 255) {
            continue;
          }
          int found = -1;
          for (int c = 0; c < nc; ++c) {
            if (cand[c] == l[t]) {
              found = c;
            }
          }
          if (found < 0) {
            cand[nc] = l[t];
            score[nc] = w[t];
            ++nc;
          } else {
            score[found] += w[t];
          }
        }
        float best = -1.0f;
        for (int c = 0; c < nc; ++c) {
          if ((score[c] > best || (score[c] == best && cand[c] < chosen)) && alpha(cand[c], x, y) > 0) {
            best = score[c];
            chosen = cand[c];
          }
        }
        if (chosen == 255) {
          int best_a = 0;
          for (int k = 0; k < n; ++k) {
            const int a = alpha(k, x, y);
            if (a > best_a) {
              best_a = a;
              chosen = static_cast<std::uint8_t>(k);
            }
          }
        }
      }
      out[static_cast<std::size_t>(y - rect.y) * static_cast<std::size_t>(rect.w) + static_cast<std::size_t>(x - rect.x)] = chosen;
    }
  }
}

BlendOutcome blend_layers(std::vector<Raster> &layers, std::vector<MaskPtr> &masks, const std::vector<IRect> &boxes,
                          const SeamLabels &seams, int width, int height, int bands, bool blend, ThreadPool &pool,
                          const std::function<void(double)> &progress) {
  BlendOutcome outcome;
  const int n = static_cast<int>(layers.size());
  const std::vector<Raster> orig = layers;
  std::vector<const Raster *> views(static_cast<std::size_t>(n));
  for (int k = 0; k < n; ++k) {
    views[static_cast<std::size_t>(k)] = &orig[static_cast<std::size_t>(k)];
  }
  std::vector<std::shared_ptr<Mask>> grids(static_cast<std::size_t>(n));
  for (int k = 0; k < n; ++k) {
    if (!boxes[static_cast<std::size_t>(k)].empty()) {
      grids[static_cast<std::size_t>(k)] = std::make_shared<Mask>(width, height);
    }
  }
  const int levels = blend ? std::max(0, bands) : 0;
  const int fine = std::min(levels, 4);
  outcome.bands = levels;
  Pyramids pyr;
  pyr.levels = levels;
  pyr.fine = fine;
  const int unit = 1 << levels;
  pyr.wp = ((width + unit - 1) / unit) * unit;
  pyr.hp = ((height + unit - 1) / unit) * unit;
  constexpr int kCore = 256;
  const std::vector<IRect> cores = core_tiles(boxes, width, height, kCore);
  if (levels > 0) {
    for (int k = 0; k < n; ++k) {
      pyr.aligned.push_back(boxes[static_cast<std::size_t>(k)].empty() ? IRect{} : align_out(boxes[static_cast<std::size_t>(k)], unit, pyr.wp, pyr.hp));
    }
    const int fu = 1 << fine;
    std::vector<Plane> pk(static_cast<std::size_t>(n));
    std::vector<Plane> wk(static_cast<std::size_t>(n));
    for (int k = 0; k < n; ++k) {
      const IRect &a = pyr.aligned[static_cast<std::size_t>(k)];
      if (!a.empty()) {
        pk[static_cast<std::size_t>(k)] = Plane(a.w / fu, a.h / fu, 4);
        wk[static_cast<std::size_t>(k)] = Plane(a.w / fu, a.h / fu, 1);
      }
    }
    const std::vector<IRect> down_cores = core_tiles(pyr.aligned, pyr.wp, pyr.hp, kCore);
    std::atomic<std::size_t> done_down{0};
    pool.parallel_for(down_cores.size(), [&](std::size_t ci) {
      const IRect core = down_cores[ci];
      const IRect roi = intersect(IRect{core.x - 32, core.y - 32, core.w + 64, core.h + 64}, IRect{0, 0, pyr.wp, pyr.hp});
      std::vector<std::uint8_t> lab;
      roi_labels(seams, views, boxes, roi, width, height, lab);
      for (int k = 0; k < n; ++k) {
        const IRect &a = pyr.aligned[static_cast<std::size_t>(k)];
        const IRect part = intersect(core, a);
        if (part.empty()) {
          continue;
        }
        Plane p;
        read_rgba(orig[static_cast<std::size_t>(k)], roi, p);
        Plane m(roi.w, roi.h, 1);
        for (std::size_t i = 0; i < lab.size(); ++i) {
          m.v[i] = lab[i] == k ? 1.0f : 0.0f;
        }
        for (int l = 0; l < fine; ++l) {
          p = down(p);
          m = down(m);
        }
        Plane &dst = pk[static_cast<std::size_t>(k)];
        Plane &dw = wk[static_cast<std::size_t>(k)];
        for (int y = part.y / fu; y < part.bottom() / fu; ++y) {
          for (int x = part.x / fu; x < part.right() / fu; ++x) {
            const float *s = p.at(x - roi.x / fu, y - roi.y / fu);
            std::memcpy(dst.at(x - a.x / fu, y - a.y / fu), s, sizeof(float) * 4);
            *dw.at(x - a.x / fu, y - a.y / fu) = *m.at(x - roi.x / fu, y - roi.y / fu);
          }
        }
      }
      const std::size_t d = ++done_down;
      if (progress) {
        progress(0.3 * static_cast<double>(d) / static_cast<double>(down_cores.size()));
      }
    });
    Interrupt::check();
    std::vector<Plane> num;
    std::vector<Plane> den;
    for (int l = fine; l <= levels; ++l) {
      num.emplace_back(pyr.wp >> l, pyr.hp >> l, 3);
      den.emplace_back(pyr.wp >> l, pyr.hp >> l, 1);
    }
    pyr.fk.resize(static_cast<std::size_t>(n));
    std::vector<std::vector<Plane>> laps(static_cast<std::size_t>(n));
    std::vector<std::vector<Plane>> weights(static_cast<std::size_t>(n));
    std::vector<std::vector<Plane>> covers(static_cast<std::size_t>(n));
    pool.parallel_for(static_cast<std::size_t>(n), [&](std::size_t k) {
      const IRect &a = pyr.aligned[k];
      if (a.empty()) {
        return;
      }
      std::vector<Plane> ps{pk[k]};
      std::vector<Plane> ws{wk[k]};
      for (int l = fine; l < levels; ++l) {
        ps.push_back(down(ps.back()));
        ws.push_back(down(ws.back()));
      }
      const int top = levels - fine;
      std::vector<Plane> fs(static_cast<std::size_t>(top + 1));
      const Plane fill = fill_holes(ps[static_cast<std::size_t>(top)]);
      Plane &ft = fs[static_cast<std::size_t>(top)];
      ft = Plane(fill.w, fill.h, 3);
      for (int i = 0; i < fill.w * fill.h; ++i) {
        const float *s = ps[static_cast<std::size_t>(top)].v.data() + static_cast<std::size_t>(i) * 4;
        for (int q = 0; q < 3; ++q) {
          ft.v[static_cast<std::size_t>(i) * 3 + static_cast<std::size_t>(q)] =
              s[q] + (1.0f - std::clamp(s[3], 0.0f, 1.0f)) * fill.v[static_cast<std::size_t>(i) * 3 + static_cast<std::size_t>(q)];
        }
      }
      std::vector<Plane> lap(static_cast<std::size_t>(top + 1));
      lap[static_cast<std::size_t>(top)] = ft;
      for (int t = top - 1; t >= 0; --t) {
        const Plane &p = ps[static_cast<std::size_t>(t)];
        const Plane u = up(fs[static_cast<std::size_t>(t + 1)], p.w, p.h);
        Plane f(p.w, p.h, 3);
        Plane lp(p.w, p.h, 3);
        for (int i = 0; i < p.w * p.h; ++i) {
          const float *s = p.v.data() + static_cast<std::size_t>(i) * 4;
          for (int q = 0; q < 3; ++q) {
            const std::size_t o = static_cast<std::size_t>(i) * 3 + static_cast<std::size_t>(q);
            f.v[o] = s[q] + (1.0f - std::clamp(s[3], 0.0f, 1.0f)) * u.v[o];
            lp.v[o] = f.v[o] - u.v[o];
          }
        }
        fs[static_cast<std::size_t>(t)] = std::move(f);
        lap[static_cast<std::size_t>(t)] = std::move(lp);
      }
      pyr.fk[k] = fs[0];
      laps[k] = std::move(lap);
      weights[k] = std::move(ws);
      std::vector<Plane> cv;
      for (const Plane &p : ps) {
        Plane c1(p.w, p.h, 1);
        for (int i = 0; i < p.w * p.h; ++i) {
          c1.v[static_cast<std::size_t>(i)] = p.v[static_cast<std::size_t>(i) * 4 + 3];
        }
        cv.push_back(std::move(c1));
      }
      covers[k] = std::move(cv);
    });
    Interrupt::check();
    for (int k = 0; k < n; ++k) {
      const IRect &a = pyr.aligned[static_cast<std::size_t>(k)];
      if (a.empty()) {
        continue;
      }
      for (int t = 0; t <= levels - fine; ++t) {
        const int l = fine + t;
        const Plane &lp = laps[static_cast<std::size_t>(k)][static_cast<std::size_t>(t)];
        const Plane &wp = weights[static_cast<std::size_t>(k)][static_cast<std::size_t>(t)];
        const Plane &cov = covers[static_cast<std::size_t>(k)][static_cast<std::size_t>(t)];
        const Plane *next = t < levels - fine ? &covers[static_cast<std::size_t>(k)][static_cast<std::size_t>(t + 1)] : nullptr;
        Plane &nm = num[static_cast<std::size_t>(t)];
        Plane &dn = den[static_cast<std::size_t>(t)];
        const int ox = a.x >> l;
        const int oy = a.y >> l;
        for (int y = 0; y < lp.h; ++y) {
          for (int x = 0; x < lp.w; ++x) {
            float wv = *wp.at(x, y);
            if (wv <= 0.0f) {
              continue;
            }
            float valid = std::clamp(*cov.at(x, y), 0.0f, 1.0f);
            if (next) {
              valid = std::min(valid, std::clamp(*next->at(std::min(x / 2, next->w - 1), std::min(y / 2, next->h - 1)), 0.0f, 1.0f));
            }
            for (int sq = 0; sq < 5; ++sq) {
              valid *= valid;
            }
            wv *= kInvalidWeight + valid;
            float *o = nm.at(ox + x, oy + y);
            const float *s = lp.at(x, y);
            for (int q = 0; q < 3; ++q) {
              o[q] += wv * s[q];
            }
            *dn.at(ox + x, oy + y) += wv;
          }
        }
      }
    }
    for (std::size_t t = 0; t < num.size(); ++t) {
      for (int i = 0; i < num[t].w * num[t].h; ++i) {
        const float d = den[t].v[static_cast<std::size_t>(i)];
        for (int q = 0; q < 3; ++q) {
          float &v = num[t].v[static_cast<std::size_t>(i) * 3 + static_cast<std::size_t>(q)];
          v = d > 1e-6f ? v / d : 0.0f;
        }
      }
    }
    Plane c = num.back();
    for (int t = static_cast<int>(num.size()) - 2; t >= 0; --t) {
      const Plane &lv = num[static_cast<std::size_t>(t)];
      Plane u = up(c, lv.w, lv.h);
      for (std::size_t i = 0; i < u.v.size(); ++i) {
        u.v[i] += lv.v[i];
      }
      c = std::move(u);
    }
    pyr.ck = std::move(c);
  }
  Interrupt::check();
  int blended = 0;
  int corrected = 0;
  std::vector<std::uint8_t> touched(cores.size(), 0);
  std::atomic<std::size_t> done_main{0};
  pool.parallel_for(cores.size(), [&](std::size_t ci) {
    struct Tick {
      std::atomic<std::size_t> &done;
      const std::function<void(double)> &progress;
      std::size_t total;
      ~Tick() {
        const std::size_t d = ++done;
        if (progress) {
          progress(0.35 + 0.65 * static_cast<double>(d) / static_cast<double>(total));
        }
      }
    } tick{done_main, progress, cores.size()};
    const IRect core = cores[ci];
    const IRect inside = intersect(core, IRect{0, 0, width, height});
    constexpr int kMargin = 128;
    IRect roi = core;
    if (levels > 0) {
      roi = intersect(IRect{core.x - kMargin, core.y - kMargin, core.w + 2 * kMargin, core.h + 2 * kMargin}, IRect{0, 0, pyr.wp, pyr.hp});
    }
    std::vector<std::uint8_t> lab;
    roi_labels(seams, views, boxes, roi, width, height, lab);
    std::vector<int> present;
    {
      std::vector<std::uint8_t> seen(static_cast<std::size_t>(n), 0);
      for (std::uint8_t v : lab) {
        if (v != 255 && !seen[v]) {
          seen[v] = 1;
          present.push_back(v);
        }
      }
      std::sort(present.begin(), present.end());
    }
    auto core_label = [&](int x, int y) {
      return lab[static_cast<std::size_t>(y - roi.y) * static_cast<std::size_t>(roi.w) + static_cast<std::size_t>(x - roi.x)];
    };
    for (int ty = inside.y / kTileSize; ty <= (inside.bottom() - 1) / kTileSize; ++ty) {
      for (int tx = inside.x / kTileSize; tx <= (inside.right() - 1) / kTileSize; ++tx) {
        const IRect cell = intersect(IRect{tx * kTileSize, ty * kTileSize, kTileSize, kTileSize}, inside);
        for (int k : present) {
          if (!grids[static_cast<std::size_t>(k)]) {
            continue;
          }
          auto mt = std::make_shared<MaskTile>();
          std::memset(mt->px, 0, sizeof(mt->px));
          bool any = false;
          for (int y = cell.y; y < cell.bottom(); ++y) {
            for (int x = cell.x; x < cell.right(); ++x) {
              if (core_label(x, y) == k) {
                mt->px[static_cast<std::size_t>(y - ty * kTileSize) * kTileSize + static_cast<std::size_t>(x - tx * kTileSize)] = 255;
                any = true;
              }
            }
          }
          if (any) {
            const IRect local{cell.x - tx * kTileSize, cell.y - ty * kTileSize, cell.w, cell.h};
            grids[static_cast<std::size_t>(k)]->set_tile(tx, ty, finish_mask_tile(std::move(mt), local, 0));
          }
        }
      }
    }
    if (levels == 0 || present.empty()) {
      return;
    }
    const int fu = 1 << fine;
    const IRect rk{roi.x / fu, roi.y / fu, roi.w / fu, roi.h / fu};
    Plane result;
    if (present.size() == 1) {
      const int k = present[0];
      const IRect &a = pyr.aligned[static_cast<std::size_t>(k)];
      const Plane c = crop(pyr.ck, 0, 0, rk.x, rk.y, rk.w, rk.h);
      const Plane f = crop(pyr.fk[static_cast<std::size_t>(k)], a.x / fu, a.y / fu, rk.x, rk.y, rk.w, rk.h);
      Plane d(rk.w, rk.h, 3);
      float peak = 0.0f;
      for (std::size_t i = 0; i < d.v.size(); ++i) {
        d.v[i] = c.v[i] - f.v[i];
        peak = std::max(peak, std::fabs(d.v[i]));
      }
      if (peak < 0.25f) {
        return;
      }
      for (int l = fine - 1; l >= 0; --l) {
        d = up(d, roi.w >> l, roi.h >> l);
      }
      result = std::move(d);
      touched[ci] = 1;
    } else {
      std::vector<Plane> num;
      std::vector<Plane> den;
      for (int l = 0; l < fine; ++l) {
        num.emplace_back(roi.w >> l, roi.h >> l, 3);
        den.emplace_back(roi.w >> l, roi.h >> l, 1);
      }
      for (int k : present) {
        const IRect &a = pyr.aligned[static_cast<std::size_t>(k)];
        std::vector<Plane> ps(1);
        read_rgba(orig[static_cast<std::size_t>(k)], roi, ps[0]);
        Plane m(roi.w, roi.h, 1);
        for (std::size_t i = 0; i < lab.size(); ++i) {
          m.v[i] = lab[i] == k ? 1.0f : 0.0f;
        }
        std::vector<Plane> ms{m};
        for (int l = 1; l < fine; ++l) {
          ps.push_back(down(ps.back()));
          ms.push_back(down(ms.back()));
        }
        Plane f = crop(pyr.fk[static_cast<std::size_t>(k)], a.x / fu, a.y / fu, rk.x, rk.y, rk.w, rk.h);
        for (int l = fine - 1; l >= 0; --l) {
          const Plane &p = ps[static_cast<std::size_t>(l)];
          const Plane u = up(f, p.w, p.h);
          Plane fl(p.w, p.h, 3);
          const Plane &wl = ms[static_cast<std::size_t>(l)];
          Plane &nm = num[static_cast<std::size_t>(l)];
          Plane &dn = den[static_cast<std::size_t>(l)];
          for (int i = 0; i < p.w * p.h; ++i) {
            const float *s = p.v.data() + static_cast<std::size_t>(i) * 4;
            const float wv = wl.v[static_cast<std::size_t>(i)];
            for (int q = 0; q < 3; ++q) {
              const std::size_t o = static_cast<std::size_t>(i) * 3 + static_cast<std::size_t>(q);
              fl.v[o] = s[q] + (1.0f - std::clamp(s[3], 0.0f, 1.0f)) * u.v[o];
              nm.v[o] += wv * (fl.v[o] - u.v[o]);
            }
            dn.v[static_cast<std::size_t>(i)] += wv;
          }
          f = std::move(fl);
        }
      }
      Plane c = crop(pyr.ck, 0, 0, rk.x, rk.y, rk.w, rk.h);
      for (int l = fine - 1; l >= 0; --l) {
        Plane u = up(c, roi.w >> l, roi.h >> l);
        const Plane &nm = num[static_cast<std::size_t>(l)];
        const Plane &dn = den[static_cast<std::size_t>(l)];
        for (int i = 0; i < u.w * u.h; ++i) {
          const float d = dn.v[static_cast<std::size_t>(i)];
          for (int q = 0; q < 3; ++q) {
            const std::size_t o = static_cast<std::size_t>(i) * 3 + static_cast<std::size_t>(q);
            u.v[o] += d > 1e-6f ? nm.v[o] / d : 0.0f;
          }
        }
        c = std::move(u);
      }
      result = std::move(c);
      touched[ci] = 2;
    }
    for (int ty = inside.y / kTileSize; ty <= (inside.bottom() - 1) / kTileSize; ++ty) {
      for (int tx = inside.x / kTileSize; tx <= (inside.right() - 1) / kTileSize; ++tx) {
        const IRect cell = intersect(IRect{tx * kTileSize, ty * kTileSize, kTileSize, kTileSize}, inside);
        for (int k : present) {
          bool any = false;
          for (int y = cell.y; y < cell.bottom() && !any; ++y) {
            for (int x = cell.x; x < cell.right(); ++x) {
              if (core_label(x, y) == k) {
                any = true;
                break;
              }
            }
          }
          if (!any || !orig[static_cast<std::size_t>(k)].tile(tx, ty)) {
            continue;
          }
          Tile &t = layers[static_cast<std::size_t>(k)].writable(tx, ty);
          for (int y = cell.y; y < cell.bottom(); ++y) {
            for (int x = cell.x; x < cell.right(); ++x) {
              if (core_label(x, y) != k) {
                continue;
              }
              std::uint8_t *p = t.px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride + static_cast<std::size_t>(x - tx * kTileSize) * 4;
              const float *b = result.at(x - roi.x, y - roi.y);
              for (int q = 0; q < 3; ++q) {
                const float v = present.size() == 1 ? p[q] + b[q] : b[q];
                p[q] = static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 255.0f)));
              }
            }
          }
          layers[static_cast<std::size_t>(k)].finish(tx, ty);
        }
      }
    }
  });
  for (std::uint8_t t : touched) {
    blended += t == 2;
    corrected += t == 1;
  }
  outcome.blended_tiles = blended;
  outcome.corrected_tiles = corrected;
  for (int k = 0; k < n; ++k) {
    masks[static_cast<std::size_t>(k)] = grids[static_cast<std::size_t>(k)];
  }
  return outcome;
}

}
