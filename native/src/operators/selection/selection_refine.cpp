#include "editor/operators/selection/selection_refine.hpp"

#include "editor/operators/kernels/box_blur.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace editor {

namespace {

std::vector<float> box_mean(const std::vector<float> &src, int w, int h, int r) {
  std::vector<float> tmp(src.size());
  std::vector<float> out(src.size());
  for (int y = 0; y < h; ++y) {
    box_line<BoxShrink, BoxDivide, double, 1>(src.data() + static_cast<std::size_t>(y) * w, 1,
                                              tmp.data() + static_cast<std::size_t>(y) * w, 1, w, r, r, nullptr);
  }
  for (int x = 0; x < w; ++x) {
    box_line<BoxShrink, BoxDivide, double, 1>(tmp.data() + x, static_cast<std::size_t>(w), out.data() + x,
                                              static_cast<std::size_t>(w), h, r, r, nullptr);
  }
  return out;
}

void gaussian(std::vector<float> &a, int w, int h, double sigma) {
  if (sigma <= 0.05) {
    return;
  }
  const int r = std::max(1, static_cast<int>(std::lround(std::sqrt(4.0 * sigma * sigma + 1.0) / 2.0)));
  for (int pass = 0; pass < 3; ++pass) {
    a = box_mean(a, w, h, r);
  }
}

}

namespace {

struct StrokeBox {
  const RefineStroke *stroke = nullptr;
  IRect box;
  double r = 0.5;
  double spacing = 1.0;
};

std::vector<StrokeBox> stroke_boxes(const std::vector<RefineStroke> &strokes) {
  std::vector<StrokeBox> out;
  for (const RefineStroke &s : strokes) {
    if (s.points.size() < 2) {
      continue;
    }
    StrokeBox b;
    b.stroke = &s;
    b.r = std::max(0.5, s.size / 2.0);
    b.spacing = std::max(0.5, s.size * 0.1);
    double x0 = s.points[0];
    double y0 = s.points[1];
    double x1 = x0;
    double y1 = y0;
    for (std::size_t i = 0; i + 1 < s.points.size(); i += 2) {
      x0 = std::min(x0, s.points[i]);
      x1 = std::max(x1, s.points[i]);
      y0 = std::min(y0, s.points[i + 1]);
      y1 = std::max(y1, s.points[i + 1]);
    }
    const int pad = static_cast<int>(std::ceil(b.r)) + 1;
    b.box = IRect{static_cast<int>(std::floor(x0)) - pad, static_cast<int>(std::floor(y0)) - pad,
                  static_cast<int>(std::ceil(x1 - std::floor(x0))) + 2 * pad + 1,
                  static_cast<int>(std::ceil(y1 - std::floor(y0))) + 2 * pad + 1};
    out.push_back(b);
  }
  return out;
}

void stamp_dab(float *cov, const IRect &e, double cx, double cy, double r) {
  const int x0 = std::max(e.x, static_cast<int>(std::floor(cx - r - 1)));
  const int y0 = std::max(e.y, static_cast<int>(std::floor(cy - r - 1)));
  const int x1 = std::min(e.right(), static_cast<int>(std::ceil(cx + r + 1)));
  const int y1 = std::min(e.bottom(), static_cast<int>(std::ceil(cy + r + 1)));
  for (int y = y0; y < y1; ++y) {
    float *row = cov + static_cast<std::size_t>(y - e.y) * e.w;
    const double dy = y + 0.5 - cy;
    for (int x = x0; x < x1; ++x) {
      const double dx = x + 0.5 - cx;
      const float c = static_cast<float>(std::clamp(0.5 - (std::sqrt(dx * dx + dy * dy) - r), 0.0, 1.0));
      float &dst = row[x - e.x];
      dst = std::max(dst, c);
    }
  }
}

void stamp_stroke(const StrokeBox &b, const IRect &e, float *cov) {
  const IRect hit = intersect(b.box, e);
  if (hit.empty()) {
    return;
  }
  const std::vector<double> &p = b.stroke->points;
  const IRect grown{e.x - static_cast<int>(b.r) - 2, e.y - static_cast<int>(b.r) - 2, e.w + 2 * static_cast<int>(b.r) + 4,
                    e.h + 2 * static_cast<int>(b.r) + 4};
  auto inside = [&](double x, double y) {
    return x >= grown.x && y >= grown.y && x < grown.right() && y < grown.bottom();
  };
  if (p.size() == 2) {
    stamp_dab(cov, e, p[0], p[1], b.r);
    return;
  }
  for (std::size_t i = 0; i + 3 < p.size(); i += 2) {
    const double ax = p[i];
    const double ay = p[i + 1];
    const double bx = p[i + 2];
    const double by = p[i + 3];
    const double len = std::hypot(bx - ax, by - ay);
    const int n = std::max(1, static_cast<int>(std::ceil(len / b.spacing)));
    for (int k = i == 0 ? 0 : 1; k <= n; ++k) {
      const double t = static_cast<double>(k) / n;
      const double x = ax + (bx - ax) * t;
      const double y = ay + (by - ay) * t;
      if (inside(x, y)) {
        stamp_dab(cov, e, x, y, b.r);
      }
    }
  }
}

void read_mask_region(const Mask &m, const IRect &r, std::uint8_t *dst) {
  const int tx0 = r.x / kTileSize;
  const int ty0 = r.y / kTileSize;
  const int tx1 = (r.right() - 1) / kTileSize;
  const int ty1 = (r.bottom() - 1) / kTileSize;
  for (int ty = ty0; ty <= ty1; ++ty) {
    for (int tx = tx0; tx <= tx1; ++tx) {
      const IRect part = intersect(m.tile_rect(tx, ty), r);
      if (part.empty()) {
        continue;
      }
      const MaskTile *t = m.tile(tx, ty);
      for (int y = part.y; y < part.bottom(); ++y) {
        std::uint8_t *out = dst + static_cast<std::size_t>(y - r.y) * r.w + (part.x - r.x);
        if (!t) {
          std::memset(out, 0, static_cast<std::size_t>(part.w));
        } else if (t->uniform >= 0) {
          std::memset(out, t->uniform, static_cast<std::size_t>(part.w));
        } else {
          std::memcpy(out,
                      t->px + static_cast<std::size_t>(y - ty * kTileSize) * kTileSize +
                          static_cast<std::size_t>(part.x - tx * kTileSize),
                      static_cast<std::size_t>(part.w));
        }
      }
    }
  }
}

int tile_class(const Mask &m, int tx, int ty) {
  const MaskTile *t = m.tile(tx, ty);
  return t ? t->uniform : 0;
}

float pointwise(float v, const RefineParams &p) {
  if (p.smooth > 0.0) {
    const float k = static_cast<float>(1.0 + 2.0 * p.smooth / 100.0);
    v = std::clamp((v - 0.5f) * k + 0.5f, 0.0f, 1.0f);
  }
  if (p.contrast > 0.0) {
    const float k = static_cast<float>(1.0 / std::max(0.01, 1.0 - p.contrast / 100.0));
    v = std::clamp((v - 0.5f) * k + 0.5f, 0.0f, 1.0f);
  }
  if (p.shift != 0.0) {
    const double g = p.shift > 0.0 ? 1.0 / (1.0 + p.shift / 50.0) : 1.0 - p.shift / 50.0;
    v = static_cast<float>(std::pow(std::clamp(v, 0.0f, 1.0f), g));
  }
  return v;
}

constexpr double kSmartFloor = 0.015;
constexpr double kConfidence = 0.1;
constexpr double kColorReach = 0.2;
constexpr double kSmartSpan = 0.05;

struct Plan {
  int post = 0;
  int window = 0;
  int halo = 0;
  bool matting = false;
  double brush = 0.0;
};

Plan plan_of(const RefineParams &p) {
  Plan out;
  out.post = static_cast<int>(std::ceil(p.smooth / 100.0 * 12.0)) + static_cast<int>(std::ceil(3.0 * p.feather)) + 2;
  for (const RefineStroke &s : p.strokes) {
    if (s.kind == RefineStrokeKind::Refine) {
      out.brush = std::max(out.brush, s.size);
    }
  }
  out.matting = p.radius > 0 || out.brush > 0.0 || p.decontaminate > 0.0;
  if (out.matting) {
    out.window = std::max({2 * p.radius, static_cast<int>(std::ceil(out.brush)), 8});
  }
  out.halo = out.post + (out.matting ? p.radius + out.window + (p.smart_radius ? p.radius : 0) : 0);
  return out;
}

struct Means {
  std::vector<float> fw, gw;
  std::array<std::vector<float>, 3> fm, gm;
};

Means local_means(const std::vector<std::uint8_t> &known, const std::uint8_t *rgba, int w, int h, int window) {
  const std::size_t n = static_cast<std::size_t>(w) * h;
  Means out;
  std::vector<float> f(n), g(n);
  std::array<std::vector<float>, 3> fc, gc;
  for (int c = 0; c < 3; ++c) {
    fc[static_cast<std::size_t>(c)].assign(n, 0.0f);
    gc[static_cast<std::size_t>(c)].assign(n, 0.0f);
  }
  for (std::size_t i = 0; i < n; ++i) {
    f[i] = known[i] == 1 ? 1.0f : 0.0f;
    g[i] = known[i] == 2 ? 1.0f : 0.0f;
    for (int c = 0; c < 3; ++c) {
      const float v = rgba[i * 4 + static_cast<std::size_t>(c)] / 255.0f;
      fc[static_cast<std::size_t>(c)][i] = f[i] * v;
      gc[static_cast<std::size_t>(c)][i] = g[i] * v;
    }
  }
  out.fw = box_mean(f, w, h, window);
  out.gw = box_mean(g, w, h, window);
  for (int c = 0; c < 3; ++c) {
    out.fm[static_cast<std::size_t>(c)] = box_mean(fc[static_cast<std::size_t>(c)], w, h, window);
    out.gm[static_cast<std::size_t>(c)] = box_mean(gc[static_cast<std::size_t>(c)], w, h, window);
  }
  return out;
}

}

int refine_margin(const RefineParams &params) {
  return params.radius + plan_of(params).post;
}

int refine_halo(const RefineParams &params) { return plan_of(params).halo; }

std::vector<float> guided_filter(const std::vector<float> &guide_rgb, const std::vector<float> &input, int w, int h,
                                 int radius, float eps) {
  const std::size_t n = static_cast<std::size_t>(w) * h;
  std::array<std::vector<float>, 3> ch;
  for (int c = 0; c < 3; ++c) {
    ch[static_cast<std::size_t>(c)].resize(n);
    for (std::size_t i = 0; i < n; ++i) {
      ch[static_cast<std::size_t>(c)][i] = guide_rgb[i * 3 + c];
    }
  }
  auto product = [&](const std::vector<float> &a, const std::vector<float> &b) {
    std::vector<float> out(n);
    for (std::size_t i = 0; i < n; ++i) {
      out[i] = a[i] * b[i];
    }
    return out;
  };
  const auto mr = box_mean(ch[0], w, h, radius);
  const auto mg = box_mean(ch[1], w, h, radius);
  const auto mb = box_mean(ch[2], w, h, radius);
  const auto mp = box_mean(input, w, h, radius);
  const auto rr = box_mean(product(ch[0], ch[0]), w, h, radius);
  const auto rg = box_mean(product(ch[0], ch[1]), w, h, radius);
  const auto rb = box_mean(product(ch[0], ch[2]), w, h, radius);
  const auto gg = box_mean(product(ch[1], ch[1]), w, h, radius);
  const auto gb = box_mean(product(ch[1], ch[2]), w, h, radius);
  const auto bb = box_mean(product(ch[2], ch[2]), w, h, radius);
  const auto rp = box_mean(product(ch[0], input), w, h, radius);
  const auto gp = box_mean(product(ch[1], input), w, h, radius);
  const auto bp = box_mean(product(ch[2], input), w, h, radius);
  std::vector<float> a0(n), a1(n), a2(n), b(n);
  for (std::size_t i = 0; i < n; ++i) {
    const double s00 = rr[i] - mr[i] * mr[i] + eps;
    const double s01 = rg[i] - mr[i] * mg[i];
    const double s02 = rb[i] - mr[i] * mb[i];
    const double s11 = gg[i] - mg[i] * mg[i] + eps;
    const double s12 = gb[i] - mg[i] * mb[i];
    const double s22 = bb[i] - mb[i] * mb[i] + eps;
    const double c0 = rp[i] - mr[i] * mp[i];
    const double c1 = gp[i] - mg[i] * mp[i];
    const double c2 = bp[i] - mb[i] * mp[i];
    const double i00 = s11 * s22 - s12 * s12;
    const double i01 = s02 * s12 - s01 * s22;
    const double i02 = s01 * s12 - s02 * s11;
    const double i11 = s00 * s22 - s02 * s02;
    const double i12 = s01 * s02 - s00 * s12;
    const double i22 = s00 * s11 - s01 * s01;
    const double det = s00 * i00 + s01 * i01 + s02 * i02;
    const double k = std::fabs(det) > 1e-18 ? 1.0 / det : 0.0;
    const double x0 = (i00 * c0 + i01 * c1 + i02 * c2) * k;
    const double x1 = (i01 * c0 + i11 * c1 + i12 * c2) * k;
    const double x2 = (i02 * c0 + i12 * c1 + i22 * c2) * k;
    a0[i] = static_cast<float>(x0);
    a1[i] = static_cast<float>(x1);
    a2[i] = static_cast<float>(x2);
    b[i] = static_cast<float>(mp[i] - x0 * mr[i] - x1 * mg[i] - x2 * mb[i]);
  }
  const auto ma0 = box_mean(a0, w, h, radius);
  const auto ma1 = box_mean(a1, w, h, radius);
  const auto ma2 = box_mean(a2, w, h, radius);
  const auto mbb = box_mean(b, w, h, radius);
  std::vector<float> q(n);
  for (std::size_t i = 0; i < n; ++i) {
    q[i] = ma0[i] * ch[0][i] + ma1[i] * ch[1][i] + ma2[i] * ch[2][i] + mbb[i];
  }
  return q;
}

namespace {

std::vector<std::pair<int, int>> active_tiles(const Mask &selection, const RefineParams &params, const Plan &plan,
                                              const std::vector<StrokeBox> &strokes, bool decon, const IRect &canvas) {
  const bool pointwise_on = params.smooth > 0.0 || params.contrast > 0.0 || params.shift != 0.0;
  const int tx_n = selection.tiles_x();
  const int ty_n = selection.tiles_y();
  std::vector<std::uint8_t> active(static_cast<std::size_t>(tx_n) * ty_n, 0);
  const int reach = params.radius + plan.post + 1;
  const int k = (reach + kTileSize - 1) / kTileSize;
  for (int ty = 0; ty < ty_n; ++ty) {
    for (int tx = 0; tx < tx_n; ++tx) {
      const int v = tile_class(selection, tx, ty);
      bool edge = v < 0 || (pointwise_on && v != 0 && v != 255) || (decon && v != 0 && v != 255);
      for (int dy = -1; dy <= 1 && !edge; ++dy) {
        for (int dx = -1; dx <= 1 && !edge; ++dx) {
          const int nx = tx + dx;
          const int ny = ty + dy;
          if (nx >= 0 && ny >= 0 && nx < tx_n && ny < ty_n && tile_class(selection, nx, ny) != v) {
            edge = true;
          }
        }
      }
      if (!edge) {
        continue;
      }
      for (int y = std::max(0, ty - k); y <= std::min(ty_n - 1, ty + k); ++y) {
        for (int x = std::max(0, tx - k); x <= std::min(tx_n - 1, tx + k); ++x) {
          active[static_cast<std::size_t>(y) * tx_n + x] = 1;
        }
      }
    }
  }
  for (const StrokeBox &b : strokes) {
    const IRect grown = intersect(IRect{b.box.x - reach, b.box.y - reach, b.box.w + 2 * reach, b.box.h + 2 * reach},
                                  canvas);
    if (grown.empty()) {
      continue;
    }
    for (int ty = grown.y / kTileSize; ty <= (grown.bottom() - 1) / kTileSize; ++ty) {
      for (int tx = grown.x / kTileSize; tx <= (grown.right() - 1) / kTileSize; ++tx) {
        active[static_cast<std::size_t>(ty) * tx_n + tx] = 1;
      }
    }
  }
  std::vector<std::pair<int, int>> list;
  for (int ty = 0; ty < ty_n; ++ty) {
    for (int tx = 0; tx < tx_n; ++tx) {
      if (active[static_cast<std::size_t>(ty) * tx_n + tx]) {
        list.emplace_back(tx, ty);
      }
    }
  }
  return list;
}

struct GuideCache {
  std::vector<int> index;
  std::vector<std::vector<std::uint8_t>> tiles;
};

GuideCache cache_guide(const Mask &selection, const Plan &plan, const GuideReader &guide,
                       const std::vector<std::pair<int, int>> &list, const IRect &canvas, std::size_t memory_budget,
                       ThreadPool &pool) {
  const int tx_n = selection.tiles_x();
  const int ty_n = selection.tiles_y();
  GuideCache gc;
  std::vector<int> &cache_index = gc.index;
  std::vector<std::vector<std::uint8_t>> &cache = gc.tiles;
  cache_index.assign(static_cast<std::size_t>(tx_n) * ty_n, -1);
  if (plan.matting && !list.empty()) {
    const int kh = (plan.halo + kTileSize - 1) / kTileSize;
    std::vector<std::pair<int, int>> wanted;
    for (const auto &t : list) {
      for (int y = std::max(0, t.second - kh); y <= std::min(ty_n - 1, t.second + kh); ++y) {
        for (int x = std::max(0, t.first - kh); x <= std::min(tx_n - 1, t.first + kh); ++x) {
          int &slot = cache_index[static_cast<std::size_t>(y) * tx_n + x];
          if (slot < 0) {
            slot = static_cast<int>(wanted.size());
            wanted.emplace_back(x, y);
          }
        }
      }
    }
    if (wanted.size() * kTileBytes <= memory_budget / 2) {
      cache.resize(wanted.size());
      pool.parallel_for(wanted.size(), [&](std::size_t i) {
        const IRect r = intersect(selection.tile_rect(wanted[i].first, wanted[i].second), canvas);
        cache[i].resize(static_cast<std::size_t>(r.w) * r.h * 4);
        guide(r, cache[i].data(), static_cast<std::size_t>(r.w) * 4);
      });
    } else {
      std::fill(cache_index.begin(), cache_index.end(), -1);
    }
  }
  return gc;
}

struct RefineJob {
  const Mask &selection;
  const RefineParams &params;
  const GuideReader &guide;
  const GuideReader *colors;
  const Plan &plan;
  const IRect &canvas;
  const std::vector<StrokeBox> &strokes;
  const GuideCache &gc;
  bool decon;
  int tx_n;
};

struct RefineTile {
  int tx = 0;
  int ty = 0;
  IRect t;
  IRect e;
  int w = 0;
  int h = 0;
  std::size_t n = 0;
  std::vector<std::uint8_t> m;
  std::vector<std::uint8_t> before;
  std::vector<float> refine_cov;
  std::vector<std::uint8_t> painted;
  std::vector<float> a;
  std::vector<std::uint8_t> in_band;
  std::vector<std::uint8_t> known;
};

void read_guide(const RefineJob &j, const IRect &e, std::uint8_t *dst) {
  const GuideReader &guide = j.guide;
  const Mask &selection = j.selection;
  const IRect &canvas = j.canvas;
  const std::vector<int> &cache_index = j.gc.index;
  const std::vector<std::vector<std::uint8_t>> &cache = j.gc.tiles;
  const int tx_n = j.tx_n;
  const std::size_t stride = static_cast<std::size_t>(e.w) * 4;
  if (cache.empty()) {
    guide(e, dst, stride);
    return;
  }
  for (int ty = e.y / kTileSize; ty <= (e.bottom() - 1) / kTileSize; ++ty) {
    for (int tx = e.x / kTileSize; tx <= (e.right() - 1) / kTileSize; ++tx) {
      const IRect r = intersect(selection.tile_rect(tx, ty), canvas);
      const IRect part = intersect(r, e);
      const int slot = cache_index[static_cast<std::size_t>(ty) * tx_n + tx];
      if (part.empty()) {
        continue;
      }
      if (slot < 0) {
        guide(part, dst + (static_cast<std::size_t>(part.y - e.y) * e.w + (part.x - e.x)) * 4, stride);
        continue;
      }
      const std::vector<std::uint8_t> &tile = cache[static_cast<std::size_t>(slot)];
      for (int y = part.y; y < part.bottom(); ++y) {
        std::memcpy(dst + (static_cast<std::size_t>(y - e.y) * e.w + (part.x - e.x)) * 4,
                    tile.data() + (static_cast<std::size_t>(y - r.y) * r.w + (part.x - r.x)) * 4,
                    static_cast<std::size_t>(part.w) * 4);
      }
    }
  }
}

void paint_strokes(const std::vector<StrokeBox> &strokes, RefineTile &s) {
  const IRect &e = s.e;
  const std::size_t n = s.n;
  std::vector<std::uint8_t> &m = s.m;
  std::vector<std::uint8_t> &before = s.before;
  std::vector<float> &refine_cov = s.refine_cov;
  std::vector<std::uint8_t> &painted = s.painted;
  std::vector<float> cov;
  for (const StrokeBox &b : strokes) {
    if (intersect(b.box, e).empty()) {
      continue;
    }
    if (b.stroke->kind == RefineStrokeKind::Refine) {
      if (refine_cov.empty()) {
        refine_cov.assign(n, 0.0f);
      }
      stamp_stroke(b, e, refine_cov.data());
      continue;
    }
    if (before.empty()) {
      before = m;
      painted.assign(n, 0);
    }
    cov.assign(n, 0.0f);
    stamp_stroke(b, e, cov.data());
    const bool add = b.stroke->kind == RefineStrokeKind::Add;
    for (std::size_t i = 0; i < n; ++i) {
      const int c = static_cast<int>(std::lround(cov[i] * 255.0f));
      m[i] = static_cast<std::uint8_t>(add ? std::max<int>(m[i], c) : std::min<int>(m[i], 255 - c));
      painted[i] = painted[i] || c > 0;
    }
  }
}

void solve_band(const Means &mm, const std::vector<std::uint8_t> &rgba, const std::vector<float> &inside,
                RefineTile &s) {
  const std::size_t n = s.n;
  const std::vector<std::uint8_t> &in_band = s.in_band;
  std::vector<float> &a = s.a;
  for (std::size_t i = 0; i < n; ++i) {
    if (!in_band[i]) {
      continue;
    }
    if (mm.fw[i] <= 0.0f) {
      a[i] = 0.0f;
      continue;
    }
    if (mm.gw[i] <= 0.0f) {
      a[i] = 1.0f;
      continue;
    }
    double num = 0.0;
    double den = 0.0;
    double F[3];
    double B[3];
    double I[3];
    for (int c = 0; c < 3; ++c) {
      F[c] = mm.fm[static_cast<std::size_t>(c)][i] / mm.fw[i];
      B[c] = mm.gm[static_cast<std::size_t>(c)][i] / mm.gw[i];
      I[c] = rgba[i * 4 + static_cast<std::size_t>(c)] / 255.0;
      num += (I[c] - B[c]) * (F[c] - B[c]);
      den += (F[c] - B[c]) * (F[c] - B[c]);
    }
    if (den <= 1e-4) {
      a[i] = inside[i];
      continue;
    }
    const double al = std::clamp(num / den, 0.0, 1.0);
    double res = 0.0;
    for (int c = 0; c < 3; ++c) {
      const double d = I[c] - B[c] - al * (F[c] - B[c]);
      res += d * d;
    }
    const double conf = std::exp(-res / (den * kConfidence));
    a[i] = static_cast<float>(conf * al + (1.0 - conf) * inside[i]);
  }
}

void limit_smart_radius(int R, const std::vector<float> &near, const std::vector<float> &inside, RefineTile &s) {
  const int w = s.w;
  const int h = s.h;
  const std::size_t n = s.n;
  const std::vector<float> &refine_cov = s.refine_cov;
  std::vector<float> &a = s.a;
  std::vector<std::uint8_t> &in_band = s.in_band;
  std::vector<float> soft(n), edge(n);
  for (std::size_t i = 0; i < n; ++i) {
    const bool plain = in_band[i] && (refine_cov.empty() || refine_cov[i] < 0.5f);
    const double d = std::fabs(near[i] - 0.5) * (2.0 * R + 1.0);
    edge[i] = plain ? 1.0f : 0.0f;
    soft[i] = plain && d > 1.5 ? std::fabs(a[i] - inside[i]) : 0.0f;
  }
  const std::vector<float> ms = box_mean(soft, w, h, R);
  const std::vector<float> me = box_mean(edge, w, h, R);
  for (std::size_t i = 0; i < n; ++i) {
    if (edge[i] == 0.0f) {
      continue;
    }
    const double phi = me[i] > 0.0f ? ms[i] / me[i] : 0.0;
    const double reach_px = std::max(2.0, R * std::clamp((phi - kSmartFloor) / kSmartSpan, 0.0, 1.0));
    const double d = std::fabs(near[i] - 0.5) * (2.0 * R + 1.0);
    if (d > reach_px) {
      a[i] = inside[i];
      in_band[i] = 0;
    }
  }
}

void matte_band(const RefineJob &j, RefineTile &s) {
  const RefineParams &params = j.params;
  const int R = params.radius;
  const int w = s.w;
  const int h = s.h;
  const std::size_t n = s.n;
  const std::vector<std::uint8_t> &m = s.m;
  const std::vector<std::uint8_t> &before = s.before;
  const std::vector<float> &refine_cov = s.refine_cov;
  const std::vector<std::uint8_t> &painted = s.painted;
  std::vector<std::uint8_t> &in_band = s.in_band;
  std::vector<std::uint8_t> &known = s.known;
  std::vector<float> inside(n);
  std::vector<float> edge_of(n);
  for (std::size_t i = 0; i < n; ++i) {
    inside[i] = m[i] >= 128 ? 1.0f : 0.0f;
    edge_of[i] = (before.empty() ? m[i] : before[i]) >= 128 ? 1.0f : 0.0f;
  }
  const std::vector<float> near = R > 0 ? box_mean(edge_of, w, h, R) : edge_of;
  bool any = false;
  for (std::size_t i = 0; i < n; ++i) {
    const bool b = ((R > 0 && near[i] > 0.0f && near[i] < 1.0f) || (!refine_cov.empty() && refine_cov[i] >= 0.5f)) &&
                   (painted.empty() || !painted[i]);
    in_band[i] = b ? 1 : 0;
    any = any || b;
  }
  known.assign(n, 0);
  for (std::size_t i = 0; i < n; ++i) {
    known[i] = in_band[i] ? 0 : (inside[i] > 0.5f ? 1 : 2);
  }
  if (any) {
    std::vector<std::uint8_t> rgba(n * 4);
    read_guide(j, s.e, rgba.data());
    const Means mm = local_means(known, rgba.data(), w, h, j.plan.window);
    solve_band(mm, rgba, inside, s);
    if (params.smart_radius && R > 0) {
      limit_smart_radius(R, near, inside, s);
    }
  }
}

void adjust_alpha(const RefineParams &params, RefineTile &s) {
  const int w = s.w;
  const int h = s.h;
  std::vector<float> &a = s.a;
  if (params.smooth > 0.0) {
    gaussian(a, w, h, params.smooth / 100.0 * 4.0);
    RefineParams only;
    only.smooth = params.smooth;
    for (float &v : a) {
      v = pointwise(v, only);
    }
  }
  if (params.feather > 0.0) {
    gaussian(a, w, h, params.feather);
  }
  if (params.contrast > 0.0 || params.shift != 0.0) {
    RefineParams only;
    only.contrast = params.contrast;
    only.shift = params.shift;
    for (float &v : a) {
      v = pointwise(v, only);
    }
  }
}

void decontaminate(const RefineJob &j, RefineTile &s, RefineColorTile &ct) {
  const RefineParams &params = j.params;
  const GuideReader *colors = j.colors;
  const Plan &plan = j.plan;
  const int tx = s.tx;
  const int ty = s.ty;
  const IRect &t = s.t;
  const IRect &e = s.e;
  const int w = s.w;
  const int h = s.h;
  const std::size_t n = s.n;
  const std::vector<std::uint8_t> &m = s.m;
  const std::vector<float> &a = s.a;
  std::vector<std::uint8_t> &known = s.known;
    std::vector<std::uint8_t> rgba(n * 4);
    (*colors)(e, rgba.data(), static_cast<std::size_t>(w) * 4);
    if (known.empty()) {
      known.assign(n, 0);
      for (std::size_t i = 0; i < n; ++i) {
        known[i] = m[i] >= 128 ? 1 : 2;
      }
    }
    for (std::size_t i = 0; i < n; ++i) {
      if (known[i] != 0 && rgba[i * 4 + 3] == 0) {
        known[i] = 0;
      }
    }
    const Means mm = local_means(known, rgba.data(), w, h, plan.window);
    const double amount = params.decontaminate / 100.0;
    ct.tx = tx;
    ct.ty = ty;
    ct.rgba.assign(kTileBytes, 0);
    for (int y = t.y; y < t.bottom(); ++y) {
      for (int x = t.x; x < t.right(); ++x) {
        const std::size_t si = static_cast<std::size_t>(y - e.y) * w + (x - e.x);
        std::uint8_t *dst = ct.rgba.data() + (static_cast<std::size_t>(y - ty * kTileSize) * kTileSize +
                                              static_cast<std::size_t>(x - tx * kTileSize)) * 4;
        const std::uint8_t *src = rgba.data() + si * 4;
        std::memcpy(dst, src, 4);
        const double al = std::clamp(static_cast<double>(a[si]), 0.0, 1.0);
        if (al >= 1.0 || src[3] == 0) {
          continue;
        }
        const bool has_b = mm.gw[si] > 0.0f;
        const bool has_f = mm.fw[si] > 0.0f;
        if (!has_b && !has_f) {
          continue;
        }
        const double t_solve = std::clamp((al - 0.1) / 0.4, 0.0, 1.0);
        double I[3];
        double Fm[3];
        double Fs[3];
        double dist = 0.0;
        for (int c = 0; c < 3; ++c) {
          I[c] = src[c] / 255.0;
          const double B = has_b ? mm.gm[static_cast<std::size_t>(c)][si] / mm.gw[si] : I[c];
          Fm[c] = has_f ? mm.fm[static_cast<std::size_t>(c)][si] / mm.fw[si] : I[c];
          Fs[c] = al > 1e-3 ? std::clamp((I[c] - (1.0 - al) * B) / al, 0.0, 1.0) : Fm[c];
          dist += (Fs[c] - Fm[c]) * (Fs[c] - Fm[c]);
        }
        const double reach = has_f && dist > kColorReach * kColorReach ? kColorReach / std::sqrt(dist) : 1.0;
        for (int c = 0; c < 3; ++c) {
          const double solved = Fm[c] + (Fs[c] - Fm[c]) * reach;
          const double F = has_b ? t_solve * solved + (1.0 - t_solve) * Fm[c] : Fm[c];
          dst[c] = static_cast<std::uint8_t>(std::lround(std::clamp(I[c] + amount * (F - I[c]), 0.0, 1.0) * 255.0));
        }
      }
    }
}

void refine_tile(const RefineJob &j, int tx, int ty, Mask &alpha, Mask &band, RefineColorTile *ct) {
  const Plan &plan = j.plan;
  RefineTile s;
  s.tx = tx;
  s.ty = ty;
  s.t = intersect(j.selection.tile_rect(tx, ty), j.canvas);
  const IRect &t = s.t;
  s.e = intersect(IRect{t.x - plan.halo, t.y - plan.halo, t.w + 2 * plan.halo, t.h + 2 * plan.halo}, j.canvas);
  s.w = s.e.w;
  s.h = s.e.h;
  s.n = static_cast<std::size_t>(s.w) * s.h;
  s.m.resize(s.n);
  read_mask_region(j.selection, s.e, s.m.data());
  paint_strokes(j.strokes, s);
  s.a.resize(s.n);
  for (std::size_t i = 0; i < s.n; ++i) {
    s.a[i] = s.m[i] / 255.0f;
  }
  s.in_band.assign(s.n, 0);
  if (plan.matting) {
    matte_band(j, s);
  }
  adjust_alpha(j.params, s);
  const IRect &e = s.e;
  const int w = s.w;
  const IRect local{t.x - tx * kTileSize, t.y - ty * kTileSize, t.w, t.h};
  auto tile = std::make_shared<MaskTile>();
  auto band_tile = std::make_shared<MaskTile>();
  for (int y = t.y; y < t.bottom(); ++y) {
    for (int x = t.x; x < t.right(); ++x) {
      const std::size_t si = static_cast<std::size_t>(y - e.y) * w + (x - e.x);
      const std::size_t di = static_cast<std::size_t>(y - ty * kTileSize) * kTileSize + (x - tx * kTileSize);
      tile->px[di] = static_cast<std::uint8_t>(std::lround(std::clamp(s.a[si], 0.0f, 1.0f) * 255.0f));
      band_tile->px[di] = s.in_band[si] ? 255 : 0;
    }
  }
  if (ct) {
    decontaminate(j, s, *ct);
  }
  alpha.set_tile(tx, ty, finish_mask_tile(std::move(tile), local, 0));
  band.set_tile(tx, ty, finish_mask_tile(std::move(band_tile), local, 0));
}

}

RefineOutput refine_selection_tiles(const Mask &selection, const RefineParams &params, const GuideReader &guide,
                                    const GuideReader *colors, int width, int height, ThreadPool &pool,
                                    std::size_t memory_budget) {
  const Plan plan = plan_of(params);
  const IRect canvas{0, 0, width, height};
  const std::vector<StrokeBox> strokes = stroke_boxes(params.strokes);
  const bool decon = colors != nullptr && params.decontaminate > 0.0;
  const std::vector<std::pair<int, int>> list = active_tiles(selection, params, plan, strokes, decon, canvas);
  RefineOutput out;
  out.active_tiles = list.size();
  const GuideCache gc = cache_guide(selection, plan, guide, list, canvas, memory_budget, pool);
  const RefineJob job{selection, params, guide, colors, plan, canvas, strokes, gc, decon, selection.tiles_x()};
  Mask alpha = selection;
  Mask band(width, height);
  std::vector<RefineColorTile> color_tiles(decon ? list.size() : 0);
  const std::size_t side = static_cast<std::size_t>(kTileSize + 2 * plan.halo);
  const std::size_t per_task = side * side * (plan.matting ? 120 : 24) + 1;
  const std::size_t batch = std::clamp<std::size_t>(memory_budget / per_task, 1, std::max<std::size_t>(1, list.size()));
  out.batch = batch;
  auto process = [&](std::size_t li) {
    refine_tile(job, list[li].first, list[li].second, alpha, band, decon ? &color_tiles[li] : nullptr);
  };
  for (std::size_t start = 0; start < list.size(); start += batch) {
    const std::size_t count = std::min(batch, list.size() - start);
    pool.parallel_for(count, [&](std::size_t i) { process(start + i); });
  }
  out.alpha = std::make_shared<const Mask>(std::move(alpha));
  out.band = std::make_shared<const Mask>(std::move(band));
  out.colors = std::move(color_tiles);
  return out;
}

MaskPtr refine_selection(const Mask &selection, const RefineParams &params, const GuideReader &guide, int width,
                         int height, ThreadPool &pool) {
  return refine_selection_tiles(selection, params, guide, nullptr, width, height, pool).alpha;
}

}
