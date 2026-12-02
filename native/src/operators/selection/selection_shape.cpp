#include "editor/operators/selection/selection.hpp"

#include "editor/operators/composite/raster_ops.hpp"

#include "editor/base/sha256.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>

#include "selection_internal.hpp"

namespace editor {

using namespace selection_internal;

namespace {

IRect shape_box(const SelectionShape &shape, const IRect &canvas) {
  double x0 = 0.0;
  double y0 = 0.0;
  double x1 = 0.0;
  double y1 = 0.0;
  if (shape.kind == ShapeKind::Ellipse) {
    x0 = shape.x;
    y0 = shape.y;
    x1 = shape.x + shape.w;
    y1 = shape.y + shape.h;
  } else {
    x0 = x1 = shape.points[0];
    y0 = y1 = shape.points[1];
    for (std::size_t i = 0; i + 1 < shape.points.size(); i += 2) {
      x0 = std::min(x0, shape.points[i]);
      x1 = std::max(x1, shape.points[i]);
      y0 = std::min(y0, shape.points[i + 1]);
      y1 = std::max(y1, shape.points[i + 1]);
    }
  }
  const double lim = 1.0e9;
  double fx0 = std::clamp(std::floor(x0), -lim, lim);
  double fy0 = std::clamp(std::floor(y0), -lim, lim);
  double fx1 = std::clamp(std::ceil(x1), -lim, lim);
  double fy1 = std::clamp(std::ceil(y1), -lim, lim);
  return clip_rect64(static_cast<std::int64_t>(fx0), static_cast<std::int64_t>(fy0),
                     static_cast<std::int64_t>(fx1 - fx0), static_cast<std::int64_t>(fy1 - fy0), canvas);
}

int sub_index(double v, int n) {
  double s = std::ceil(v * n - 0.5);
  return static_cast<int>(std::clamp(s, -1.0e9, 1.0e9));
}

void ellipse_row(const SelectionShape &e, int n, double ys, int lo, int hi, std::vector<Span> &out) {
  const double rx = e.w / 2.0;
  const double ry = e.h / 2.0;
  const double cx = e.x + rx;
  const double cy = e.y + ry;
  const double dy = (ys - cy) / ry;
  const double dy2 = dy * dy;
  if (dy2 > 1.0) {
    return;
  }
  auto inside = [&](int s) {
    double xs = (static_cast<double>(s) + 0.5) / n;
    double dx = (xs - cx) / rx;
    return dx * dx + dy2 <= 1.0;
  };
  double hw = rx * std::sqrt(1.0 - dy2);
  int a = std::clamp(sub_index(cx - hw, n), lo - 1, hi + 1);
  int b = std::clamp(sub_index(cx + hw, n) - 1, lo - 1, hi + 1);
  int limit = std::min(b + 2, hi + 1);
  if (inside(a)) {
    while (a - 1 >= lo && inside(a - 1)) {
      --a;
    }
  } else {
    while (a <= limit && !inside(a)) {
      ++a;
    }
    if (a > limit) {
      return;
    }
  }
  if (b < a) {
    b = a;
  }
  if (inside(b)) {
    while (b + 1 <= hi && inside(b + 1)) {
      ++b;
    }
  } else {
    while (b > a && !inside(b)) {
      --b;
    }
  }
  a = std::max(a, lo);
  b = std::min(b, hi);
  if (a <= b) {
    out.push_back({a, b});
  }
}

struct Edge {
  double x0 = 0.0;
  double y0 = 0.0;
  double x1 = 0.0;
  double y1 = 0.0;
  double ymin = 0.0;
  double ymax = 0.0;
  int dir = 0;
};

void polygon_row(const std::vector<const Edge *> &edges, int n, double ys, int lo, int hi,
                 std::vector<std::pair<double, int>> &crossings, std::vector<Span> &out) {
  crossings.clear();
  for (const Edge *e : edges) {
    if (e->ymin <= ys && ys < e->ymax) {
      double xc = e->x0 + (ys - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0);
      crossings.emplace_back(xc, e->dir);
    }
  }
  std::sort(crossings.begin(), crossings.end(),
            [](const std::pair<double, int> &p, const std::pair<double, int> &q) { return p.first < q.first; });
  int winding = 0;
  for (std::size_t k = 0; k + 1 < crossings.size(); ++k) {
    winding += crossings[k].second;
    if (winding == 0) {
      continue;
    }
    int a = std::max(sub_index(crossings[k].first, n), lo);
    int b = std::min(sub_index(crossings[k + 1].first, n) - 1, hi);
    if (a <= b) {
      if (!out.empty() && out.back().b + 1 >= a) {
        out.back().b = std::max(out.back().b, b);
      } else {
        out.push_back({a, b});
      }
    }
  }
}

void accumulate(int *cnt, const Span &span, int n, int x0_sub, int x1_sub, int ox) {
  int a = std::max(span.a, x0_sub);
  int b = std::min(span.b, x1_sub);
  if (a > b) {
    return;
  }
  int p0 = a / n - ox;
  int p1 = b / n - ox;
  if (p0 == p1) {
    cnt[p0] += b - a + 1;
    return;
  }
  cnt[p0] += n - a % n;
  cnt[p1] += b % n + 1;
  for (int p = p0 + 1; p < p1; ++p) {
    cnt[p] += n;
  }
}

void build_tile(Mask &grid, const std::vector<std::vector<Span>> &rows, const IRect &box, int n, int tx, int ty) {
  IRect tr = grid.tile_rect(tx, ty);
  IRect sub = intersect(tr, box);
  if (sub.empty()) {
    return;
  }
  const IRect local = local_of(tr, tx, ty);
  const int x0_sub = tr.x * n;
  const int x1_sub = tr.right() * n - 1;
  const std::uint8_t max_value = n == 1 ? 255 : static_cast<std::uint8_t>(n * n);
  if (sub == tr) {
    bool all = true;
    bool none = true;
    for (int y = tr.y; y < tr.bottom() && (all || none); ++y) {
      for (int j = 0; j < n; ++j) {
        const std::vector<Span> &spans = rows[static_cast<std::size_t>(y - box.y) * n + static_cast<std::size_t>(j)];
        bool covered = false;
        for (const Span &s : spans) {
          covered = covered || (s.a <= x0_sub && s.b >= x1_sub);
          none = none && (s.b < x0_sub || s.a > x1_sub);
        }
        all = all && covered;
      }
    }
    if (none) {
      return;
    }
    if (all) {
      grid.set_tile(tx, ty, uniform_tile(max_value, local));
      return;
    }
  }
  std::shared_ptr<MaskTile> tile;
  int cnt[kTileSize];
  for (int y = sub.y; y < sub.bottom(); ++y) {
    std::fill(cnt, cnt + kTileSize, 0);
    bool any = false;
    for (int j = 0; j < n; ++j) {
      for (const Span &s : rows[static_cast<std::size_t>(y - box.y) * n + static_cast<std::size_t>(j)]) {
        if (s.b >= x0_sub && s.a <= x1_sub) {
          accumulate(cnt, s, n, x0_sub, x1_sub, tr.x);
          any = true;
        }
      }
    }
    if (!any) {
      continue;
    }
    if (!tile) {
      tile = new_mask_tile();
    }
    std::uint8_t *row =
        tile->px + static_cast<std::size_t>(y - ty * kTileSize) * kTileSize + static_cast<std::size_t>(local.x);
    for (int x = 0; x < tr.w; ++x) {
      row[x] = n == 1 ? (cnt[x] ? 255 : 0) : static_cast<std::uint8_t>(cnt[x]);
    }
  }
  if (tile) {
    grid.set_tile(tx, ty, finish_mask_tile(std::move(tile), local));
  }
}

}

double round_half_up(double v) { return std::floor(v + 0.5); }

IRect rect_shape_pixels(const SelectionShape &shape, const IRect &canvas) {
  if (shape.kind == ShapeKind::All) {
    return canvas;
  }
  const double lim = 1.0e9;
  double x0 = std::clamp(round_half_up(shape.x), -lim, lim);
  double y0 = std::clamp(round_half_up(shape.y), -lim, lim);
  double x1 = std::clamp(round_half_up(shape.x + shape.w), -lim, lim);
  double y1 = std::clamp(round_half_up(shape.y + shape.h), -lim, lim);
  return clip_rect64(static_cast<std::int64_t>(x0), static_cast<std::int64_t>(y0), static_cast<std::int64_t>(x1 - x0),
                     static_cast<std::int64_t>(y1 - y0), canvas);
}

Coverage rasterize_shape(const SelectionShape &shape, bool antialias, int width, int height, ThreadPool &pool) {
  Coverage out{Mask(width, height), 255};
  const IRect canvas{0, 0, width, height};
  if (shape.kind == ShapeKind::Rect || shape.kind == ShapeKind::All) {
    fill_rect(out.grid, rect_shape_pixels(shape, canvas), 255, pool);
    return out;
  }
  const int n = antialias ? 4 : 1;
  out.scale = antialias ? n * n : 255;
  const IRect box = shape_box(shape, canvas);
  if (box.empty()) {
    return out;
  }
  const int lo = box.x * n;
  const int hi = box.right() * n - 1;
  std::vector<std::vector<Span>> rows(static_cast<std::size_t>(box.h) * static_cast<std::size_t>(n));
  constexpr int kBand = 32;
  const std::size_t bands = static_cast<std::size_t>((box.h + kBand - 1) / kBand);
  std::vector<Edge> edges;
  if (shape.kind == ShapeKind::Polygon) {
    const std::size_t total = shape.points.size() / 2;
    std::vector<std::size_t> rings = shape.rings;
    if (rings.empty()) {
      rings.push_back(total);
    }
    std::size_t start = 0;
    for (std::size_t count : rings) {
      if (start + count > total) {
        break;
      }
      for (std::size_t i = 0; i < count; ++i) {
        const std::size_t a = start + i;
        const std::size_t b = start + (i + 1) % count;
        Edge e{shape.points[a * 2], shape.points[a * 2 + 1], shape.points[b * 2], shape.points[b * 2 + 1], 0, 0, 0};
        if (e.y0 == e.y1) {
          continue;
        }
        e.ymin = std::min(e.y0, e.y1);
        e.ymax = std::max(e.y0, e.y1);
        e.dir = e.y1 > e.y0 ? 1 : -1;
        edges.push_back(e);
      }
      start += count;
    }
  }
  pool.parallel_for(bands, [&](std::size_t band) {
    const int y0 = box.y + static_cast<int>(band) * kBand;
    const int y1 = std::min(box.bottom(), y0 + kBand);
    std::vector<const Edge *> local;
    std::vector<std::pair<double, int>> crossings;
    if (shape.kind == ShapeKind::Polygon) {
      for (const Edge &e : edges) {
        if (e.ymax > y0 && e.ymin < y1) {
          local.push_back(&e);
        }
      }
    }
    for (int y = y0; y < y1; ++y) {
      for (int j = 0; j < n; ++j) {
        double ys = static_cast<double>(y) + (static_cast<double>(j) + 0.5) / n;
        std::vector<Span> &spans = rows[static_cast<std::size_t>(y - box.y) * n + static_cast<std::size_t>(j)];
        if (shape.kind == ShapeKind::Ellipse) {
          ellipse_row(shape, n, ys, lo, hi, spans);
        } else {
          polygon_row(local, n, ys, lo, hi, crossings, spans);
        }
      }
    }
  });
  std::vector<std::size_t> list = tiles_in(out.grid, box);
  pool.parallel_for(list.size(), [&](std::size_t k) {
    int tx = static_cast<int>(list[k] % static_cast<std::size_t>(out.grid.tiles_x()));
    int ty = static_cast<int>(list[k] / static_cast<std::size_t>(out.grid.tiles_x()));
    build_tile(out.grid, rows, box, n, tx, ty);
  });
  return out;
}

}
