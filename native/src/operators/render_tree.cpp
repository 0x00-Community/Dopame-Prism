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
  std::uint32_t s = 0;
  double next() {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return (s & 0xffffffu) / 16777216.0;
  }
  double range(double lo, double hi) { return lo + (hi - lo) * next(); }
};

struct Style {
  int depth = 0;
  double spread = 0;
  double shrink = 0;
  double taper = 0;
  int children = 0;
  std::array<double, 3> bark{};
  std::array<double, 3> leaf{};
  std::array<double, 3> leaf_jitter{};
  double leaf_aspect = 0;
  bool conifer = false;
  bool blossom = false;
  bool bare = false;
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
  int w = 0;
  int h = 0;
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
  double x = 0;
  double y = 0;
  double angle = 0;
};

struct Grower {
  const TreeParams &p;
  Style st;
  Rng rng;
  Canvas &cv;
  std::vector<Leaf> leaves;
  double lx = 0;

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

struct PerimeterPoint {
  double x = 0;
  double y = 0;
  double nx = 0;
  double ny = 0;
};

PerimeterPoint perimeter_at(double x0, double y0, double x1, double y1, double d) {
  const double w = x1 - x0;
  const double h = y1 - y0;
  const double total = 2 * (w + h);
  d = std::fmod(std::fmod(d, total) + total, total);
  if (d < w) {
    return {x0 + d, y0, 0, -1};
  }
  d -= w;
  if (d < h) {
    return {x1, y0 + d, 1, 0};
  }
  d -= h;
  if (d < w) {
    return {x1 - d, y1, 0, 1};
  }
  d -= w;
  return {x0, y1 - d, -1, 0};
}

std::array<double, 3> unit_rgb(const std::array<std::uint8_t, 3> &c, double k = 1.0) {
  return {clamp01(c[0] / 255.0 * k), clamp01(c[1] / 255.0 * k), clamp01(c[2] / 255.0 * k)};
}

void draw_bevel(Canvas &cv, const FrameParams &f, double m, double s) {
  const double bw = s * 2.5;
  const std::array<double, 3> base = unit_rgb(f.color);
  for (int y = 0; y < cv.h; ++y) {
    for (int x = 0; x < cv.w; ++x) {
      const double px = x + 0.5;
      const double py = y + 0.5;
      const double d[4] = {py - m, (cv.w - m) - px, (cv.h - m) - py, px - m};
      int side = 0;
      for (int i = 1; i < 4; ++i) {
        if (d[i] < d[side]) {
          side = i;
        }
      }
      const double inside = d[side];
      const double cover = clamp01(inside + 0.5) * clamp01(bw - inside + 0.5);
      if (cover <= 0.0) {
        continue;
      }
      const double u = std::clamp(inside / bw, 0.0, 1.0);
      const double lit = side == 0 || side == 3 ? 1.25 : 0.72;
      const double ridge = 0.85 + 0.3 * std::sin(kPi * u);
      cv.over(x, y, {clamp01(base[0] * lit * ridge), clamp01(base[1] * lit * ridge), clamp01(base[2] * lit * ridge)}, cover);
    }
  }
}

void draw_vine(Canvas &cv, const FrameParams &f, double m, double s) {
  Rng rng{f.seed * 2246822519u + 0x85ebca6bu};
  const double x0 = m + s * 2;
  const double y0 = m + s * 2;
  const double x1 = cv.w - m - s * 2;
  const double y1 = cv.h - m - s * 2;
  if (x1 <= x0 || y1 <= y0) {
    return;
  }
  const double total = 2 * ((x1 - x0) + (y1 - y0));
  const double amp = s * 1.1;
  const double wave = s * 14.0;
  const double step = std::max(1.0, s * 0.5);
  const std::array<double, 3> stem = unit_rgb(f.color, 0.8);
  auto at = [&](double d) {
    const PerimeterPoint p = perimeter_at(x0, y0, x1, y1, d);
    const double o = amp * std::sin(2 * kPi * d / wave);
    return std::array<double, 4>{p.x + p.nx * o, p.y + p.ny * o, p.nx, p.ny};
  };
  for (double d = 0; d < total; d += step) {
    const auto a = at(d);
    const auto b = at(d + step);
    branch_shape(cv, a[0], a[1], b[0], b[1], s * 0.32, s * 0.32, stem, 0.6);
  }
  const double gap = s * (7.0 - 5.0 * f.density / 100.0);
  int k = 0;
  for (double d = gap * 0.5; d < total; d += gap, ++k) {
    const auto p = at(d);
    const auto q = at(d + 1.0);
    const double tangent = std::atan2(q[1] - p[1], q[0] - p[0]);
    if (f.style == FrameStyle::Dots) {
      const double r = s * (k % 2 ? 0.55 : 0.9);
      leaf_shape(cv, p[0], p[1], r, r, 0.0, unit_rgb(f.accent), 1.0);
      continue;
    }
    const double sideways = k % 2 ? 1.0 : -1.0;
    const double lx = p[0] + p[2] * sideways * s * 1.1;
    const double ly = p[1] + p[3] * sideways * s * 1.1;
    const double leaf_angle = tangent + sideways * rng.range(0.5, 1.0);
    const double shade = rng.range(0.9, 1.2);
    leaf_shape(cv, lx, ly, s * 1.5, s * 0.6, leaf_angle, unit_rgb(f.color, shade), 1.0);
    if (f.style == FrameStyle::Flowers && k % 3 == 0) {
      const double fx = p[0] - p[2] * sideways * s * 0.9;
      const double fy = p[1] - p[3] * sideways * s * 0.9;
      const double turn = rng.range(0, 2 * kPi);
      for (int petal = 0; petal < 5; ++petal) {
        const double a = turn + petal * 2 * kPi / 5;
        leaf_shape(cv, fx + std::cos(a) * s * 0.9, fy + std::sin(a) * s * 0.9, s * 0.95, s * 0.6, a,
                   unit_rgb(f.accent, rng.range(0.9, 1.1)), 1.0);
      }
      leaf_shape(cv, fx, fy, s * 0.5, s * 0.5, 0.0, {1.0, 0.85, 0.25}, 1.0);
    }
  }
}

void flame_at(Canvas &cv, const FlameParams &f, double bx, double by, double dx, double dy, double len, double wid,
              std::uint32_t seed) {
  const double nx = -dy;
  const double ny = dx;
  const double reach = len + wid;
  const int x0 = std::max(0, static_cast<int>(std::floor(bx - reach)));
  const int x1 = std::min(cv.w - 1, static_cast<int>(std::ceil(bx + reach)));
  const int y0 = std::max(0, static_cast<int>(std::floor(by - reach)));
  const int y1 = std::min(cv.h - 1, static_cast<int>(std::ceil(by + reach)));
  const double turb = f.turbulence / 100.0;
  const std::array<double, 3> custom = unit_rgb(f.color);
  for (int y = y0; y <= y1; ++y) {
    for (int x = x0; x <= x1; ++x) {
      const double rx = x + 0.5 - bx;
      const double ry = y + 0.5 - by;
      const double a = (rx * dx + ry * dy) / len;
      if (a < -0.1 || a > 1.0) {
        continue;
      }
      const double wobble =
          (fbm_value(seed, static_cast<float>(a * 2.5), static_cast<float>(seed % 97)) - 0.5) * turb * wid * 1.4 * std::max(0.0, a);
      const double c = rx * nx + ry * ny - wobble;
      const double ramp = std::clamp((a + 0.08) / 0.14, 0.0, 1.0);
      const double hw = wid * 0.5 * std::pow(1.0 - std::clamp(a, 0.0, 1.0), 0.7) * ramp * ramp * (3 - 2 * ramp);
      if (hw <= 0.05) {
        continue;
      }
      const double d = std::fabs(c) / hw;
      if (d >= 1.0) {
        continue;
      }
      const double lines =
          0.75 + 0.25 * std::sin(c / hw * 7.0 + fbm_value(seed ^ 0x5bd1e995u, static_cast<float>(a * 4.0), 3.0f) * 6.0);
      const double intensity = std::pow(1.0 - d, 0.8) * lines * std::pow(1.0 - std::clamp(a, 0.0, 1.0), 0.3);
      const double h = std::clamp(intensity * (1.15 - a * 0.7), 0.0, 1.0);
      std::array<double, 3> col;
      if (f.custom) {
        const double k = std::clamp((h - 0.45) / 0.45, 0.0, 1.0);
        for (int i = 0; i < 3; ++i) {
          col[i] = custom[i] + (1.0 - custom[i]) * k;
        }
      } else if (h > 0.75) {
        const double k = (h - 0.75) / 0.25;
        col = {1.0, 0.88 + 0.12 * k, 0.35 + 0.55 * k};
      } else if (h > 0.45) {
        const double k = (h - 0.45) / 0.3;
        col = {1.0, 0.5 + 0.38 * k, 0.08 + 0.27 * k};
      } else {
        const double k = h / 0.45;
        col = {0.7 + 0.3 * k, 0.08 + 0.42 * k, 0.02 + 0.06 * k};
      }
      cv.over(x, y, col, std::clamp(h * 2.4, 0.0, 1.0));
    }
  }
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

IRect apply_frame(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect region = tree_region(raster, selection);
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  const IRect canvas = raster.canvas();
  const FrameParams &f = params.frame;
  Canvas cv{canvas.w, canvas.h, std::vector<float>(static_cast<std::size_t>(canvas.w) * static_cast<std::size_t>(canvas.h) * 4, 0.0f)};
  const double unit = std::min(canvas.w, canvas.h);
  const double m = unit * f.margin / 100.0;
  const double s = std::max(1.0, unit * 0.012 * f.size / 100.0);
  if (f.style == FrameStyle::Bevel) {
    draw_bevel(cv, f, m, s);
  } else {
    draw_vine(cv, f, m, s);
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

IRect apply_flame(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect region = tree_region(raster, selection);
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  const IRect canvas = raster.canvas();
  const FlameParams &f = params.flame;
  Canvas cv{canvas.w, canvas.h, std::vector<float>(static_cast<std::size_t>(canvas.w) * static_cast<std::size_t>(canvas.h) * 4, 0.0f)};
  Rng rng{f.seed * 3266489917u + 0x27d4eb2fu};
  const double up = f.angle * kPi / 180.0;
  std::uint32_t n = 0;
  if (f.style == FlameStyle::Candle) {
    const std::vector<double> &pts = f.path.front();
    flame_at(cv, f, pts[0], pts[1], std::cos(up), std::sin(up), f.length * 0.5, f.width * 0.35, f.seed);
  } else {
    const double gap = f.style == FlameStyle::Along ? std::max(2.0, f.width * 0.35) : f.interval;
    for (const std::vector<double> &pts : f.path) {
      double carry = 0.0;
      for (std::size_t i = 0; i + 3 < pts.size(); i += 2) {
        const double ax = pts[i];
        const double ay = pts[i + 1];
        const double sx = pts[i + 2] - ax;
        const double sy = pts[i + 3] - ay;
        const double seg = std::hypot(sx, sy);
        if (seg < 1e-6) {
          continue;
        }
        double t = carry;
        while (t <= seg) {
          const double bx = ax + sx * t / seg;
          const double by = ay + sy * t / seg;
          double dx = std::cos(up);
          double dy = std::sin(up);
          if (f.style == FlameStyle::Directed) {
            dx = sy / seg;
            dy = -sx / seg;
          }
          const double vary = f.style == FlameStyle::Along ? rng.range(0.75, 1.1) : rng.range(0.6, 1.15);
          flame_at(cv, f, bx, by, dx, dy, f.length * vary, f.width * rng.range(0.85, 1.1), f.seed + 7919u * ++n);
          t += gap;
        }
        carry = t - seg;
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
