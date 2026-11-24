#include "filter_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace editor {

using namespace filter_internal;

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Rng {
  std::uint32_t s;
  double next() {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return (s & 0xffffffu) / 16777216.0;
  }
  double range(double lo, double hi) { return lo + (hi - lo) * next(); }
};

struct Style {
  int depth;
  double spread;
  double shrink;
  double taper;
  int children;
  std::array<double, 3> bark;
  std::array<double, 3> leaf;
  std::array<double, 3> leaf_jitter;
  double leaf_aspect;
  bool conifer;
  bool blossom;
  bool bare;
};

Style style_of(TreeKind kind) {
  switch (kind) {
  case TreeKind::Maple:
    return {7, 0.55, 0.76, 0.68, 2, {0.33, 0.22, 0.15}, {0.86, 0.36, 0.10}, {0.10, 0.12, 0.05}, 0.85, false, false, false};
  case TreeKind::Birch:
    return {7, 0.32, 0.78, 0.66, 2, {0.86, 0.84, 0.80}, {0.55, 0.74, 0.28}, {0.08, 0.08, 0.06}, 0.6, false, false, false};
  case TreeKind::Pine:
    return {0, 0.0, 0.0, 0.0, 0, {0.30, 0.20, 0.13}, {0.10, 0.30, 0.15}, {0.04, 0.06, 0.04}, 0.16, true, false, false};
  case TreeKind::Cherry:
    return {7, 0.62, 0.74, 0.66, 2, {0.30, 0.20, 0.18}, {0.98, 0.76, 0.84}, {0.02, 0.05, 0.04}, 1.0, false, true, false};
  case TreeKind::Bare:
    return {8, 0.5, 0.75, 0.66, 2, {0.28, 0.22, 0.18}, {0, 0, 0}, {0, 0, 0}, 1.0, false, false, true};
  case TreeKind::Oak:
  default:
    return {7, 0.5, 0.74, 0.68, 2, {0.30, 0.22, 0.15}, {0.26, 0.48, 0.16}, {0.06, 0.10, 0.05}, 0.62, false, false, false};
  }
}

struct Canvas {
  int w;
  int h;
  std::vector<float> px;
  void over(int x, int y, const std::array<double, 3> &c, double a) {
    if (a <= 0.0) {
      return;
    }
    float *p = px.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
    const float k = static_cast<float>(std::min(1.0, a));
    for (int i = 0; i < 3; ++i) {
      p[i] = p[i] * (1.0f - k) + static_cast<float>(c[i]) * k;
    }
    p[3] = p[3] * (1.0f - k) + k;
  }
};

double clamp01(double v) { return std::clamp(v, 0.0, 1.0); }

IRect tree_region(const Raster &raster, const Mask *selection) {
  IRect region = raster.canvas();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  return region;
}

void branch_shape(Canvas &cv, double ax, double ay, double bx, double by, double ra, double rb,
                  const std::array<double, 3> &bark, double lx) {
  const double x0 = std::floor(std::min(ax - ra, bx - rb)) - 1;
  const double x1 = std::ceil(std::max(ax + ra, bx + rb)) + 1;
  const double y0 = std::floor(std::min(ay - ra, by - rb)) - 1;
  const double y1 = std::ceil(std::max(ay + ra, by + rb)) + 1;
  const double dx = bx - ax;
  const double dy = by - ay;
  const double len2 = dx * dx + dy * dy;
  if (len2 < 1e-6) {
    return;
  }
  const double len = std::sqrt(len2);
  const double nx = -dy / len;
  for (int y = std::max(0, static_cast<int>(y0)); y <= std::min(cv.h - 1, static_cast<int>(y1)); ++y) {
    for (int x = std::max(0, static_cast<int>(x0)); x <= std::min(cv.w - 1, static_cast<int>(x1)); ++x) {
      const double px = x + 0.5 - ax;
      const double py = y + 0.5 - ay;
      const double t = std::clamp((px * dx + py * dy) / len2, 0.0, 1.0);
      const double r = ra + (rb - ra) * t;
      const double qx = px - dx * t;
      const double qy = py - dy * t;
      const double d = std::sqrt(qx * qx + qy * qy) - r;
      const double cover = clamp01(0.5 - d);
      if (cover <= 0.0) {
        continue;
      }
      const double side = r > 0 ? std::clamp((qx * nx + qy * (dx / len)) / r, -1.0, 1.0) : 0.0;
      const double shade = 0.78 + 0.32 * side * lx;
      cv.over(x, y, {clamp01(bark[0] * shade), clamp01(bark[1] * shade), clamp01(bark[2] * shade)}, cover);
    }
  }
}

void leaf_shape(Canvas &cv, double cx, double cy, double a, double b, double angle, const std::array<double, 3> &color,
                double alpha) {
  const double ext = std::max(a, b) + 1.5;
  const double ca = std::cos(angle);
  const double sa = std::sin(angle);
  const double m = std::min(a, b);
  for (int y = std::max(0, static_cast<int>(std::floor(cy - ext))); y <= std::min(cv.h - 1, static_cast<int>(std::ceil(cy + ext))); ++y) {
    for (int x = std::max(0, static_cast<int>(std::floor(cx - ext))); x <= std::min(cv.w - 1, static_cast<int>(std::ceil(cx + ext))); ++x) {
      const double px = x + 0.5 - cx;
      const double py = y + 0.5 - cy;
      const double u = (px * ca + py * sa) / a;
      const double v = (-px * sa + py * ca) / b;
      const double d = (std::sqrt(u * u + v * v) - 1.0) * m;
      cv.over(x, y, color, clamp01(0.5 - d) * alpha);
    }
  }
}

struct Leaf {
  double x;
  double y;
  double angle;
};

struct Grower {
  const TreeParams &p;
  Style st;
  Rng rng;
  Canvas &cv;
  std::vector<Leaf> leaves;
  double lx;

  void grow(double x, double y, double angle, double length, double radius, int depth) {
    const double ex = x + std::cos(angle) * length;
    const double ey = y + std::sin(angle) * length;
    const double end_radius = std::max(0.6, radius * st.taper);
    branch_shape(cv, x, y, ex, ey, radius, end_radius, st.bark, lx);
    if (depth == 3 && !st.bare) {
      leaves.push_back({ex, ey, angle});
    }
    if (depth <= 2 && !st.bare) {
      leaves.push_back({ex, ey, angle});
      if (depth <= 1) {
        leaves.push_back({(x + ex) / 2, (y + ey) / 2, angle});
      }
    }
    if (depth == 0 || length < 2.0) {
      return;
    }
    const int kids = st.children + (rng.next() < 0.35 ? 1 : 0);
    for (int k = 0; k < kids; ++k) {
      const double t = kids == 1 ? 0.0 : (static_cast<double>(k) / (kids - 1)) * 2.0 - 1.0;
      const double a = angle + t * st.spread + rng.range(-0.18, 0.18) - 0.04 * std::cos(angle);
      const double l = length * st.shrink * rng.range(0.82, 1.08);
      grow(ex, ey, a, l, end_radius * rng.range(0.82, 0.95), depth - 1);
    }
  }

  void conifer(double base_x, double base_y, double height, double radius) {
    const double top = base_y - height;
    branch_shape(cv, base_x, base_y, base_x, top, radius, radius * 0.15, st.bark, lx);
    const int tiers = std::max(6, static_cast<int>(height / std::max(4.0, radius * 1.4)));
    for (int i = 2; i < tiers; ++i) {
      const double f = static_cast<double>(i) / tiers;
      const double y = base_y - height * (0.18 + 0.82 * f);
      const double span = height * 0.36 * (1.0 - f) * rng.range(0.85, 1.1);
      for (int s = -1; s <= 1; s += 2) {
        const double a = (s < 0 ? kPi : 0.0) + s * rng.range(0.15, 0.35);
        const double ex = base_x + std::cos(a) * span;
        const double ey = y + std::sin(a) * span;
        branch_shape(cv, base_x, y, ex, ey, std::max(0.8, radius * 0.3 * (1.0 - f)), 0.6, st.bark, lx);
        const int clusters = std::max(2, static_cast<int>(span / 4.0));
        for (int c = 0; c < clusters; ++c) {
          const double t = (c + 1.0) / clusters;
          leaves.push_back({base_x + (ex - base_x) * t, y + (ey - y) * t, a});
        }
      }
    }
  }
};

}

namespace filter_internal {

IRect apply_tree(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect region = tree_region(raster, selection);
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  const IRect canvas = raster.canvas();
  const TreeParams &tp = params.tree;
  Canvas cv{canvas.w, canvas.h, std::vector<float>(static_cast<std::size_t>(canvas.w) * static_cast<std::size_t>(canvas.h) * 4, 0.0f)};
  const double light = tp.light * kPi / 180.0;
  Grower g{tp, style_of(tp.kind), Rng{tp.seed * 2654435761u + 0x9e3779b9u}, cv, {}, std::cos(light)};
  const double scale = std::min(canvas.h, canvas.w * 4 / 3);
  const double base_x = canvas.w * 0.5;
  const double base_y = canvas.h * 0.97;
  const double trunk = scale * 0.24 * tp.height / 100.0;
  const double radius = std::max(1.5, scale * 0.022 * tp.thickness / 100.0);
  if (g.st.conifer) {
    g.conifer(base_x, base_y, scale * 0.85 * tp.height / 100.0, radius);
  } else {
    g.grow(base_x, base_y, -kPi / 2, trunk, radius, g.st.depth);
  }
  if (!g.st.bare && tp.leaves > 0.0) {
    const double size = scale * 0.011 * tp.leaf_size / 100.0;
    const int per = std::max(1, static_cast<int>(std::lround(tp.leaves / 100.0 * (g.st.conifer ? 5.0 : 9.0))));
    double cx = 0;
    double cy = 0;
    for (const Leaf &l : g.leaves) {
      cx += l.x;
      cy += l.y;
    }
    cx /= std::max<std::size_t>(1, g.leaves.size());
    cy /= std::max<std::size_t>(1, g.leaves.size());
    const double lx = std::cos(light);
    const double ly = -std::sin(light);
    for (const Leaf &l : g.leaves) {
      for (int k = 0; k < per; ++k) {
        const double r = size * (g.st.conifer ? 1.4 : 2.6) * std::sqrt(g.rng.next());
        const double t = g.rng.range(0, 2 * kPi);
        const double x = l.x + std::cos(t) * r;
        const double y = l.y + std::sin(t) * r;
        const double dist = std::hypot(x - cx, y - cy) + 1e-6;
        const double lit = ((x - cx) * lx + (y - cy) * ly) / dist;
        const double shade = g.st.blossom ? 0.93 + 0.1 * lit + g.rng.range(-0.03, 0.03) : 0.82 + 0.28 * lit + g.rng.range(-0.06, 0.06);
        std::array<double, 3> c;
        for (int i = 0; i < 3; ++i) {
          c[i] = clamp01((g.st.leaf[i] + g.rng.range(-g.st.leaf_jitter[i], g.st.leaf_jitter[i])) * shade);
        }
        const double a = size * g.rng.range(0.8, 1.2) * (g.st.conifer ? 1.3 : 1.0);
        const double angle = g.st.conifer ? l.angle + g.rng.range(-0.9, 0.9) : g.rng.range(0, kPi);
        leaf_shape(cv, x, y, a, a * g.st.leaf_aspect, angle, c, 0.95);
        if (g.st.blossom && g.rng.next() < 0.35) {
          leaf_shape(cv, x, y, a * 0.35, a * 0.35, 0.0, {1.0, 0.93, 0.95}, 0.9);
        }
      }
    }
  }
  const int w = canvas.w;
  return run_pixel_filter(raster, source, region, pool, selection, [&](int x, int y, const std::uint8_t *src, float *filtered) {
    const float *t = cv.px.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
    const float ta = t[3];
    const float sa = unorm8(src[3]);
    const float a = ta + sa * (1.0f - ta);
    filtered[3] = a;
    for (int c = 0; c < 3; ++c) {
      filtered[c] = a > 0.0f ? (t[c] * ta + unorm8(src[c]) * sa * (1.0f - ta)) / a : 0.0f;
    }
  });
}

}

}
