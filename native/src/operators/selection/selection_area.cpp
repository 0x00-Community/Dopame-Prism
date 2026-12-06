#include "editor/operators/selection/selection.hpp"

#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "selection_internal.hpp"

namespace editor {

using namespace selection_internal;

namespace {

constexpr int kAreaBand = 32;

struct Piece {
  double x0 = 0.0;
  double y0 = 0.0;
  double x1 = 0.0;
  double y1 = 0.0;
  double dir = 0.0;
};

void push_piece(std::vector<Piece> &out, double x0, double y0, double x1, double y1, double left, double right) {
  if (y0 == y1) {
    return;
  }
  x0 = std::clamp(x0, left, right);
  x1 = std::clamp(x1, left, right);
  if (y0 < y1) {
    out.push_back({x0, y0, x1, y1, 1.0});
  } else {
    out.push_back({x1, y1, x0, y0, -1.0});
  }
}

void add_edge(std::vector<Piece> &out, double x0, double y0, double x1, double y1, double left, double right) {
  double cuts[2];
  int n = 0;
  for (const double at : {left, right}) {
    if ((x0 < at && at < x1) || (x1 < at && at < x0)) {
      cuts[n++] = (at - x0) / (x1 - x0);
    }
  }
  if (n == 2 && cuts[1] < cuts[0]) {
    std::swap(cuts[0], cuts[1]);
  }
  double px = x0;
  double py = y0;
  for (int k = 0; k < n; ++k) {
    const double qx = x0 + (x1 - x0) * cuts[k];
    const double qy = y0 + (y1 - y0) * cuts[k];
    push_piece(out, px, py, qx, qy, left, right);
    px = qx;
    py = qy;
  }
  push_piece(out, px, py, x1, y1, left, right);
}

void accumulate_piece(const Piece &p, double left, int top, int rows, int stride, double *acc) {
  const double ys = std::max(p.y0, static_cast<double>(top));
  const double ye = std::min(p.y1, static_cast<double>(top + rows));
  if (ys >= ye) {
    return;
  }
  const double dxdy = (p.x1 - p.x0) / (p.y1 - p.y0);
  double x = p.x0 - left + (ys - p.y0) * dxdy;
  const int r0 = static_cast<int>(std::floor(ys));
  const int r1 = static_cast<int>(std::ceil(ye));
  for (int r = r0; r < r1; ++r) {
    const double dy = std::min(static_cast<double>(r + 1), ye) - std::max(static_cast<double>(r), ys);
    const double xnext = x + dxdy * dy;
    const double d = dy * p.dir;
    double *line = acc + static_cast<std::size_t>(r - top) * static_cast<std::size_t>(stride);
    const double xa = std::min(x, xnext);
    const double xb = std::max(x, xnext);
    const double xa_floor = std::floor(xa);
    const int ia = static_cast<int>(xa_floor);
    const int ib = static_cast<int>(std::ceil(xb));
    if (ib <= ia + 1) {
      const double mid = 0.5 * (x + xnext) - xa_floor;
      line[ia] += d - d * mid;
      line[ia + 1] += d * mid;
    } else {
      const double s = 1.0 / (xb - xa);
      const double fa = xa - xa_floor;
      const double a0 = 0.5 * s * (1.0 - fa) * (1.0 - fa);
      const double fb = xb - std::ceil(xb) + 1.0;
      const double am = 0.5 * s * fb * fb;
      line[ia] += d * a0;
      if (ib == ia + 2) {
        line[ia + 1] += d * (1.0 - a0 - am);
      } else {
        const double a1 = s * (1.5 - fa);
        line[ia + 1] += d * (a1 - a0);
        for (int i = ia + 2; i < ib - 1; ++i) {
          line[i] += d * s;
        }
        const double a2 = a1 + static_cast<double>(ib - ia - 3) * s;
        line[ib - 1] += d * (1.0 - a2 - am);
      }
      line[ib] += d * am;
    }
    x = xnext;
  }
}

std::uint8_t coverage_byte(double sum) {
  const double c = std::min(std::fabs(sum), 1.0);
  return static_cast<std::uint8_t>(std::lround(c * 255.0));
}

}

Coverage rasterize_area(const std::vector<double> &points, const std::vector<std::size_t> &rings, int width,
                        int height, ThreadPool &pool) {
  Coverage out{Mask(width, height), 255};
  const std::size_t total = points.size() / 2;
  if (total < 3) {
    return out;
  }
  double x0 = points[0];
  double x1 = points[0];
  double y0 = points[1];
  double y1 = points[1];
  for (std::size_t i = 0; i < total; ++i) {
    x0 = std::min(x0, points[i * 2]);
    x1 = std::max(x1, points[i * 2]);
    y0 = std::min(y0, points[i * 2 + 1]);
    y1 = std::max(y1, points[i * 2 + 1]);
  }
  const IRect canvas{0, 0, width, height};
  const double lim = 1.0e9;
  const double bx0 = std::clamp(std::floor(x0), -lim, lim);
  const double by0 = std::clamp(std::floor(y0), -lim, lim);
  const IRect box =
      clip_rect64(static_cast<std::int64_t>(bx0), static_cast<std::int64_t>(by0),
                  static_cast<std::int64_t>(std::clamp(std::ceil(x1), -lim, lim) - bx0),
                  static_cast<std::int64_t>(std::clamp(std::ceil(y1), -lim, lim) - by0), canvas);
  if (box.empty()) {
    return out;
  }
  const double left = box.x;
  const double right = box.right();
  std::vector<Piece> pieces;
  std::vector<std::size_t> sizes = rings;
  if (sizes.empty()) {
    sizes.push_back(total);
  }
  std::size_t start = 0;
  for (const std::size_t count : sizes) {
    if (start + count > total) {
      break;
    }
    for (std::size_t i = 0; i < count; ++i) {
      const std::size_t a = start + i;
      const std::size_t b = start + (i + 1) % count;
      add_edge(pieces, points[a * 2], points[a * 2 + 1], points[b * 2], points[b * 2 + 1], left, right);
    }
    start += count;
  }
  const int stride = box.w + 2;
  const int ty0 = box.y / kTileSize;
  const int ty1 = (box.bottom() - 1) / kTileSize;
  const int tx0 = box.x / kTileSize;
  const int tx1 = (box.right() - 1) / kTileSize;
  pool.parallel_for(static_cast<std::size_t>(ty1 - ty0 + 1), [&](std::size_t k) {
    const int ty = ty0 + static_cast<int>(k);
    const IRect band = intersect(IRect{box.x, ty * kTileSize, box.w, kTileSize}, box);
    const std::size_t columns = static_cast<std::size_t>(tx1 - tx0 + 1);
    std::vector<const Piece *> local;
    std::vector<char> touched(columns, 0);
    for (const Piece &p : pieces) {
      if (p.y1 > band.y && p.y0 < band.bottom()) {
        local.push_back(&p);
        const int a = static_cast<int>(std::floor(std::min(p.x0, p.x1))) / kTileSize;
        const int b = static_cast<int>(std::ceil(std::max(p.x0, p.x1))) / kTileSize;
        for (int tx = std::max(a, tx0); tx <= std::min(b, tx1); ++tx) {
          touched[static_cast<std::size_t>(tx - tx0)] = 1;
        }
      }
    }
    std::vector<std::shared_ptr<MaskTile>> tiles(columns);
    std::vector<std::uint8_t> level(columns * static_cast<std::size_t>(kTileSize), 0);
    std::vector<double> acc(static_cast<std::size_t>(stride) * kAreaBand, 0.0);
    for (int top = band.y; top < band.bottom(); top += kAreaBand) {
      const int rows = std::min(kAreaBand, band.bottom() - top);
      for (const Piece *p : local) {
        accumulate_piece(*p, left, top, rows, stride, acc.data());
      }
      for (int r = 0; r < rows; ++r) {
        double *line = acc.data() + static_cast<std::size_t>(r) * static_cast<std::size_t>(stride);
        const int y = top + r;
        const std::size_t row = static_cast<std::size_t>(y - ty * kTileSize) * kTileSize;
        double sum = 0.0;
        for (int tx = tx0; tx <= tx1; ++tx) {
          const std::size_t c = static_cast<std::size_t>(tx - tx0);
          const int x0 = std::max(box.x, tx * kTileSize);
          const int x1 = std::min(box.right(), (tx + 1) * kTileSize);
          if (!touched[c]) {
            level[c * kTileSize + static_cast<std::size_t>(y - band.y)] = coverage_byte(sum);
            continue;
          }
          std::shared_ptr<MaskTile> &tile = tiles[c];
          for (int x = x0; x < x1; ++x) {
            double &cell = line[x - box.x];
            sum += cell;
            cell = 0.0;
            const std::uint8_t v = coverage_byte(sum);
            if (v == 0) {
              continue;
            }
            if (!tile) {
              tile = new_mask_tile();
            }
            tile->px[row + static_cast<std::size_t>(x - tx * kTileSize)] = v;
          }
        }
        line[box.w] = 0.0;
        line[box.w + 1] = 0.0;
      }
    }
    for (int tx = tx0; tx <= tx1; ++tx) {
      const std::size_t c = static_cast<std::size_t>(tx - tx0);
      const IRect tr = out.grid.tile_rect(tx, ty);
      if (touched[c]) {
        if (tiles[c]) {
          out.grid.set_tile(tx, ty, finish_mask_tile(std::move(tiles[c]), local_of(tr, tx, ty)));
        }
        continue;
      }
      const IRect part = local_of(intersect(tr, band), tx, ty);
      const std::uint8_t *rows = level.data() + c * kTileSize;
      if (complete_tile(part) && std::all_of(rows, rows + part.h, [&](std::uint8_t v) { return v == rows[0]; })) {
        out.grid.set_tile(tx, ty, uniform_tile(rows[0], part));
        continue;
      }
      auto tile = new_mask_tile();
      for (int r = 0; r < part.h; ++r) {
        std::memset(tile->px + static_cast<std::size_t>(part.y + r) * kTileSize + static_cast<std::size_t>(part.x), rows[r],
                    static_cast<std::size_t>(part.w));
      }
      out.grid.set_tile(tx, ty, finish_mask_tile(std::move(tile), local_of(tr, tx, ty)));
    }
  });
  return out;
}

}
