#include "editor/operators/style/shape.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace editor {

namespace {


void rounded(std::vector<double> &pts, double x, double y, double w, double h, double r) {
  if (r < 0.5) {
    pts.insert(pts.end(), {x, y, x + w, y, x + w, y + h, x, y + h});
    return;
  }
  const int steps = std::clamp(static_cast<int>(std::ceil(r / 2.0)), 4, 32);
  const double cx[4] = {x + w - r, x + w - r, x + r, x + r};
  const double cy[4] = {y + r, y + h - r, y + h - r, y + r};
  for (int corner = 0; corner < 4; ++corner) {
    const double start = -kPi / 2.0 + corner * kPi / 2.0;
    for (int i = 0; i <= steps; ++i) {
      const double a = start + (kPi / 2.0) * i / steps;
      pts.push_back(cx[corner] + r * std::cos(a));
      pts.push_back(cy[corner] + r * std::sin(a));
    }
  }
}

}

void triangle_outline(std::vector<double> &pts, double x, double y, double w, double h, double radius, double d) {
  if (!(w > 0.0) || !(h > 0.0)) {
    return;
  }
  const double vx[3] = {x + w / 2.0, x + w, x};
  const double vy[3] = {y, y + h, y + h};
  const double side = std::hypot(w / 2.0, h);
  const double perimeter = w + 2.0 * side;
  const double ix = (w * vx[0] + side * vx[1] + side * vx[2]) / perimeter;
  const double iy = (w * vy[0] + side * vy[1] + side * vy[2]) / perimeter;
  const double rin = w * h / perimeter;
  const double r = std::clamp(radius, 0.0, rin);
  const double round = r + d;
  if (r > 0.0 && round > 0.0) {
    const double k = (rin - r) / rin;
    double cx[3];
    double cy[3];
    for (int i = 0; i < 3; ++i) {
      cx[i] = ix + (vx[i] - ix) * k;
      cy[i] = iy + (vy[i] - iy) * k;
    }
    double nx[3];
    double ny[3];
    for (int i = 0; i < 3; ++i) {
      const int j = (i + 1) % 3;
      const double ex = vx[j] - vx[i];
      const double ey = vy[j] - vy[i];
      const double len = std::hypot(ex, ey);
      nx[i] = ey / len;
      ny[i] = -ex / len;
      if ((vx[i] - ix) * nx[i] + (vy[i] - iy) * ny[i] < 0.0) {
        nx[i] = -nx[i];
        ny[i] = -ny[i];
      }
    }
    const int steps = std::clamp(static_cast<int>(std::ceil(round / 2.0)), 4, 32);
    for (int i = 0; i < 3; ++i) {
      const int prev = (i + 2) % 3;
      const double a0 = std::atan2(ny[prev], nx[prev]);
      double sweep = std::atan2(ny[i], nx[i]) - a0;
      while (sweep <= -kPi) {
        sweep += 2.0 * kPi;
      }
      while (sweep > kPi) {
        sweep -= 2.0 * kPi;
      }
      for (int t = 0; t <= steps; ++t) {
        const double a = a0 + sweep * t / steps;
        pts.push_back(cx[i] + round * std::cos(a));
        pts.push_back(cy[i] + round * std::sin(a));
      }
    }
    return;
  }
  const double k = (rin + d) / rin;
  if (!(k > 0.0)) {
    return;
  }
  for (int i = 0; i < 3; ++i) {
    pts.push_back(ix + (vx[i] - ix) * k);
    pts.push_back(iy + (vy[i] - iy) * k);
  }
}

namespace {

std::vector<double> outline_points(const ShapeSpec &s, double d) {
  std::vector<double> pts;
  if (s.kind == ShapeLayerKind::Line) {
    const double len = std::hypot(s.w, s.h);
    const double weight = s.weight + 2.0 * d;
    if (!(len > 0.0) || !(weight > 0.0)) {
      return pts;
    }
    const double ux = s.w / len;
    const double uy = s.h / len;
    const double nx = -uy * weight / 2.0;
    const double ny = ux * weight / 2.0;
    const double ax = s.x - ux * std::max(0.0, d);
    const double ay = s.y - uy * std::max(0.0, d);
    const double bx = s.x + s.w + ux * std::max(0.0, d);
    const double by = s.y + s.h + uy * std::max(0.0, d);
    pts = {ax + nx, ay + ny, bx + nx, by + ny, bx - nx, by - ny, ax - nx, ay - ny};
    return pts;
  }
  const double x = s.x - d;
  const double y = s.y - d;
  const double w = s.w + 2.0 * d;
  const double h = s.h + 2.0 * d;
  if (s.kind == ShapeLayerKind::Triangle) {
    triangle_outline(pts, s.x, s.y, s.w, s.h, s.radius, d);
  } else if (!(w > 0.0) || !(h > 0.0)) {
    return pts;
  } else if (s.kind == ShapeLayerKind::Ellipse) {
    const int n = std::clamp(static_cast<int>(std::ceil((w + h) * kPi / 4.0)), 32, 1440);
    for (int i = 0; i < n; ++i) {
      const double a = 2.0 * kPi * i / n;
      pts.push_back(x + w / 2.0 + std::cos(a) * w / 2.0);
      pts.push_back(y + h / 2.0 + std::sin(a) * h / 2.0);
    }
  } else if (s.kind == ShapeLayerKind::Polygon) {
    const int n = std::clamp(s.sides, 3, 100);
    const int count = s.star > 0.0 ? n * 2 : n;
    for (int i = 0; i < count; ++i) {
      const double a = -kPi / 2.0 + 2.0 * kPi * i / count;
      const double k = s.star > 0.0 && i % 2 == 1 ? 1.0 - s.star : 1.0;
      pts.push_back(x + w / 2.0 + std::cos(a) * w / 2.0 * k);
      pts.push_back(y + h / 2.0 + std::sin(a) * h / 2.0 * k);
    }
  } else {
    const double base = s.kind == ShapeLayerKind::RoundedRect ? s.radius : 0.0;
    const double r = base > 0.0 ? std::min({std::max(0.0, base + d), w / 2.0, h / 2.0}) : 0.0;
    rounded(pts, x, y, w, h, r);
  }
  if (s.angle != 0.0) {
    const double cx = s.x + s.w / 2.0;
    const double cy = s.y + s.h / 2.0;
    const double c = std::cos(s.angle * kPi / 180.0);
    const double sn = std::sin(s.angle * kPi / 180.0);
    for (std::size_t i = 0; i + 1 < pts.size(); i += 2) {
      const double px = pts[i] - cx;
      const double py = pts[i + 1] - cy;
      pts[i] = cx + px * c - py * sn;
      pts[i + 1] = cy + px * sn + py * c;
    }
  }
  return pts;
}

void stroke_offsets(const ShapeSpec &s, double &outer, double &inner) {
  const double w = s.stroke;
  outer = s.align == StrokeAlign::Outside ? w : s.align == StrokeAlign::Center ? w / 2.0 : 0.0;
  inner = outer - w;
}

Coverage cover(const std::vector<double> &pts, int width, int height, ThreadPool &pool,
               std::vector<std::size_t> rings = {}) {
  SelectionShape shape;
  shape.kind = ShapeKind::Polygon;
  shape.points = pts;
  shape.rings = std::move(rings);
  return rasterize_shape(shape, true, width, height, pool);
}

struct Rings {
  std::vector<double> points;
  std::vector<std::size_t> sizes;

  void add(std::vector<double> ring) {
    const std::size_t n = ring.size() / 2;
    if (n < 3) {
      return;
    }
    double area = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
      const std::size_t j = (i + 1) % n;
      area += ring[i * 2] * ring[j * 2 + 1] - ring[j * 2] * ring[i * 2 + 1];
    }
    if (area < 0.0) {
      for (std::size_t i = 0; i < n / 2; ++i) {
        std::swap(ring[i * 2], ring[(n - 1 - i) * 2]);
        std::swap(ring[i * 2 + 1], ring[(n - 1 - i) * 2 + 1]);
      }
    }
    points.insert(points.end(), ring.begin(), ring.end());
    sizes.push_back(n);
  }

  void disc(double cx, double cy, double r) {
    const int n = std::clamp(static_cast<int>(std::ceil(r * kPi)), 16, 96);
    std::vector<double> ring;
    for (int i = 0; i < n; ++i) {
      const double a = 2.0 * kPi * i / n;
      ring.push_back(cx + r * std::cos(a));
      ring.push_back(cy + r * std::sin(a));
    }
    add(std::move(ring));
  }
};

constexpr double kMiterLimit = 4.0;

void stroke_piece(const std::vector<double> &p, bool closed, double w, StrokeCap cap, StrokeJoin join, Rings &out) {
  const std::size_t n = p.size() / 2;
  const double h = w / 2.0;
  if (n == 0) {
    return;
  }
  auto point = [&](std::size_t i) { return std::make_pair(p[(i % n) * 2], p[(i % n) * 2 + 1]); };
  std::vector<std::array<double, 4>> segs;
  const std::size_t count = closed ? n : n - 1;
  for (std::size_t i = 0; i < count; ++i) {
    const auto a = point(i);
    const auto b = point(i + 1);
    const double dx = b.first - a.first;
    const double dy = b.second - a.second;
    const double len = std::hypot(dx, dy);
    if (len < 1e-9) {
      continue;
    }
    segs.push_back({a.first, a.second, dx / len, dy / len});
    const double nx = -dy / len * h;
    const double ny = dx / len * h;
    out.add({a.first + nx, a.second + ny, b.first + nx, b.second + ny, b.first - nx, b.second - ny, a.first - nx,
             a.second - ny});
  }
  auto end_cap = [&](double x, double y, double ux, double uy) {
    if (cap == StrokeCap::Round) {
      out.disc(x, y, h);
    } else if (cap == StrokeCap::Square) {
      const double nx = -uy * h;
      const double ny = ux * h;
      const double ex = x + ux * h;
      const double ey = y + uy * h;
      out.add({x + nx, y + ny, ex + nx, ey + ny, ex - nx, ey - ny, x - nx, y - ny});
    }
  };
  if (segs.empty()) {
    const auto a = point(0);
    if (cap == StrokeCap::Round) {
      out.disc(a.first, a.second, h);
    } else if (cap == StrokeCap::Square) {
      out.add({a.first - h, a.second - h, a.first + h, a.second - h, a.first + h, a.second + h, a.first - h,
               a.second + h});
    }
    return;
  }
  const std::size_t joins = closed ? segs.size() : segs.size() - 1;
  for (std::size_t k = 0; k < joins; ++k) {
    const auto &s0 = segs[k];
    const auto &s1 = segs[(k + 1) % segs.size()];
    const double vx = s1[0];
    const double vy = s1[1];
    const double cross = s0[2] * s1[3] - s0[3] * s1[2];
    const double dot = s0[2] * s1[2] + s0[3] * s1[3];
    if (std::fabs(cross) < 1e-9 && dot > 0.0) {
      continue;
    }
    if (join == StrokeJoin::Round) {
      out.disc(vx, vy, h);
      continue;
    }
    const double side = cross > 0.0 ? -1.0 : 1.0;
    const double ax = vx - s0[3] * h * side;
    const double ay = vy + s0[2] * h * side;
    const double bx = vx - s1[3] * h * side;
    const double by = vy + s1[2] * h * side;
    const double ratio = 1.0 / std::sqrt(std::max(1e-12, (1.0 + dot) / 2.0));
    if (join == StrokeJoin::Miter && ratio <= kMiterLimit) {
      const double mx = (-s0[3] - s1[3]) * side;
      const double my = (s0[2] + s1[2]) * side;
      const double ml = std::hypot(mx, my);
      const double reach = h * ratio;
      out.add({vx, vy, ax, ay, vx + mx / ml * reach, vy + my / ml * reach, bx, by});
    } else {
      out.add({vx, vy, ax, ay, bx, by});
    }
  }
  if (!closed) {
    end_cap(p[0], p[1], -segs.front()[2], -segs.front()[3]);
    const auto last = point(n - 1);
    end_cap(last.first, last.second, segs.back()[2], segs.back()[3]);
  }
}

void stroke_path(const std::vector<double> &pts, bool closed, double w, const std::vector<double> &dash, StrokeCap cap,
                 StrokeJoin join, Rings &out) {
  if (dash.empty()) {
    stroke_piece(pts, closed, w, cap, join, out);
    return;
  }
  const std::size_t n = pts.size() / 2;
  const std::size_t count = closed ? n : n - 1;
  std::size_t phase = 0;
  double left = dash[0] * w;
  bool on = true;
  std::vector<double> piece{pts[0], pts[1]};
  auto flush = [&]() {
    if (on && piece.size() >= 2) {
      stroke_piece(piece, false, w, cap, join, out);
    }
  };
  for (std::size_t i = 0; i < count; ++i) {
    double x0 = pts[i * 2];
    double y0 = pts[i * 2 + 1];
    const double x1 = pts[((i + 1) % n) * 2];
    const double y1 = pts[((i + 1) % n) * 2 + 1];
    double len = std::hypot(x1 - x0, y1 - y0);
    const double ux = len > 0.0 ? (x1 - x0) / len : 0.0;
    const double uy = len > 0.0 ? (y1 - y0) / len : 0.0;
    int guard = 0;
    while (len > left && guard++ < 100000) {
      x0 += ux * left;
      y0 += uy * left;
      len -= left;
      if (on) {
        piece.insert(piece.end(), {x0, y0});
      }
      flush();
      on = !on;
      phase = (phase + 1) % dash.size();
      left = dash[phase] * w;
      piece.assign({x0, y0});
    }
    left -= len;
    if (on) {
      piece.insert(piece.end(), {x1, y1});
    }
  }
  flush();
}

bool custom_stroke(const ShapeSpec &s) {
  return s.kind != ShapeLayerKind::Line && (!s.dash.empty() || s.join != StrokeJoin::Miter);
}

double fraction(const Coverage &c, int x, int y) {
  const MaskTile *t = c.grid.tile(x / kTileSize, y / kTileSize);
  if (!t) {
    return 0.0;
  }
  const int v =
      t->uniform >= 0
          ? t->uniform
          : t->px[static_cast<std::size_t>(y % kTileSize) * kTileSize + static_cast<std::size_t>(x % kTileSize)];
  return std::min(v, c.scale) / static_cast<double>(c.scale);
}

}

bool transform_spec(ShapeSpec &s, const double m[6]) {
  auto map = [&](double x, double y, double &ox, double &oy) {
    ox = m[0] * x + m[2] * y + m[4];
    oy = m[1] * x + m[3] * y + m[5];
  };
  if (s.kind == ShapeLayerKind::Line) {
    double ax = 0, ay = 0, bx = 0, by = 0;
    map(s.x, s.y, ax, ay);
    map(s.x + s.w, s.y + s.h, bx, by);
    s.weight *= std::sqrt(std::fabs(m[0] * m[3] - m[1] * m[2]));
    s.x = ax;
    s.y = ay;
    s.w = bx - ax;
    s.h = by - ay;
    return true;
  }
  const double t = s.angle * kPi / 180.0;
  const double ux = std::cos(t) * s.w, uy = std::sin(t) * s.w;
  const double vx = -std::sin(t) * s.h, vy = std::cos(t) * s.h;
  const double ux2 = m[0] * ux + m[2] * uy, uy2 = m[1] * ux + m[3] * uy;
  const double vx2 = m[0] * vx + m[2] * vy, vy2 = m[1] * vx + m[3] * vy;
  const double w = std::hypot(ux2, uy2);
  const double h = std::hypot(vx2, vy2);
  if (!(w > 0.0) || !(h > 0.0) || std::fabs(ux2 * vx2 + uy2 * vy2) > 1e-6 * w * h) {
    return false;
  }
  double cx = 0, cy = 0;
  map(s.x + s.w / 2.0, s.y + s.h / 2.0, cx, cy);
  double angle = std::atan2(uy2, ux2) * 180.0 / kPi;
  angle = std::fmod(angle + 360.0, 360.0);
  if (std::fabs(angle) < 1e-9 || std::fabs(angle - 360.0) < 1e-9) {
    angle = 0.0;
  }
  const double k = std::min(s.w > 0.0 ? w / s.w : 1.0, s.h > 0.0 ? h / s.h : 1.0);
  s.radius *= k;
  s.w = w;
  s.h = h;
  s.angle = angle;
  if (s.kind != ShapeLayerKind::Polygon && s.kind != ShapeLayerKind::Triangle) {
    const double q = std::fmod(angle, 180.0);
    if (std::fabs(q) < 1e-6 || std::fabs(q - 180.0) < 1e-6) {
      s.angle = 0.0;
    } else if (std::fabs(q - 90.0) < 1e-6) {
      std::swap(s.w, s.h);
      s.angle = 0.0;
    }
  }
  s.x = cx - s.w / 2.0;
  s.y = cy - s.h / 2.0;
  return true;
}

IRect shape_bounds(const ShapeSpec &shape) {
  double outer = 0.0;
  double inner = 0.0;
  stroke_offsets(shape, outer, inner);
  const double grow = custom_stroke(shape) ? shape.stroke * kMiterLimit : 0.0;
  const std::vector<double> pts =
      outline_points(shape, shape.stroke > 0.0 ? std::max(0.0, outer) + grow : 0.0);
  if (pts.empty()) {
    return {};
  }
  double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
  for (std::size_t i = 0; i + 1 < pts.size(); i += 2) {
    x0 = std::min(x0, pts[i]);
    x1 = std::max(x1, pts[i]);
    y0 = std::min(y0, pts[i + 1]);
    y1 = std::max(y1, pts[i + 1]);
  }
  return {static_cast<int>(std::floor(x0)) - 1, static_cast<int>(std::floor(y0)) - 1,
          static_cast<int>(std::ceil(x1) - std::floor(x0)) + 2, static_cast<int>(std::ceil(y1) - std::floor(y0)) + 2};
}

Raster render_shape(const ShapeSpec &shape, int width, int height, ThreadPool &pool) {
  Raster out(width, height);
  const bool line = shape.kind == ShapeLayerKind::Line;
  if (line ? !(shape.weight > 0.0) || !(std::hypot(shape.w, shape.h) > 0.0) : !(shape.w > 0.0) || !(shape.h > 0.0)) {
    return out;
  }
  const bool filled = shape.fill_on;
  const bool stroked = shape.stroke > 0.0;
  if (!filled && !stroked) {
    return out;
  }
  Coverage fill;
  Coverage outer;
  Coverage inner;
  bool has_inner = false;
  if (filled) {
    fill = cover(outline_points(shape, 0.0), width, height, pool);
  }
  if (stroked && custom_stroke(shape)) {
    double o = 0.0;
    double i = 0.0;
    stroke_offsets(shape, o, i);
    const std::vector<double> centre = outline_points(shape, (o + i) / 2.0);
    Rings rings;
    if (centre.size() >= 6) {
      stroke_path(centre, true, shape.stroke, shape.dash, shape.cap, shape.join, rings);
    }
    outer = cover(rings.points, width, height, pool, rings.sizes);
  } else if (stroked) {
    double o = 0.0;
    double i = 0.0;
    stroke_offsets(shape, o, i);
    outer = cover(outline_points(shape, o), width, height, pool);
    const std::vector<double> in = outline_points(shape, i);
    has_inner = !in.empty();
    if (has_inner) {
      inner = cover(in, width, height, pool);
    }
  }
  const std::size_t count = static_cast<std::size_t>(out.tiles_x()) * static_cast<std::size_t>(out.tiles_y());
  std::vector<TilePtr> tiles(count);
  pool.parallel_for(count, [&](std::size_t idx) {
    const int tx = static_cast<int>(idx % static_cast<std::size_t>(out.tiles_x()));
    const int ty = static_cast<int>(idx / static_cast<std::size_t>(out.tiles_x()));
    const bool any = (filled && fill.grid.tile(tx, ty)) || (stroked && outer.grid.tile(tx, ty));
    if (!any) {
      return;
    }
    const IRect r = out.tile_rect(tx, ty);
    TilePtr tile = make_zero_tile();
    for (int y = 0; y < r.h; ++y) {
      for (int x = 0; x < r.w; ++x) {
        const int gx = r.x + x;
        const int gy = r.y + y;
        const double fa = filled ? fraction(fill, gx, gy) : 0.0;
        const double sa =
            stroked ? std::max(0.0, fraction(outer, gx, gy) - (has_inner ? fraction(inner, gx, gy) : 0.0)) : 0.0;
        const double a = sa + fa * (1.0 - sa);
        if (a <= 0.0) {
          continue;
        }
        std::uint8_t *px = tile->px + (static_cast<std::size_t>(y) * kTileSize + static_cast<std::size_t>(x)) * 4;
        for (int ch = 0; ch < 3; ++ch) {
          const double v = (shape.stroke_rgb[ch] * sa + shape.fill[ch] * fa * (1.0 - sa)) / a;
          px[ch] = static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0, 255.0)));
        }
        px[3] = static_cast<std::uint8_t>(std::lround(std::clamp(a, 0.0, 1.0) * 255.0));
      }
    }
    if (!update_tile_bounds(*tile)) {
      tiles[idx] = std::move(tile);
    }
  });
  for (std::size_t idx = 0; idx < count; ++idx) {
    if (tiles[idx]) {
      out.set_tile(static_cast<int>(idx % static_cast<std::size_t>(out.tiles_x())),
                   static_cast<int>(idx / static_cast<std::size_t>(out.tiles_x())), std::move(tiles[idx]));
    }
  }
  return out;
}

}
