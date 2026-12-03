#include "editor/operators/geometry/liquify.hpp"

#include "editor/operators/composite/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace editor {

namespace {

constexpr int kBand = 64;
constexpr int kWarpIterations = 12;
constexpr double kWarpTolerance = 1e-3;

void sample(const Raster &src, double x, double y, float *out) {
  const double fx = x - 0.5;
  const double fy = y - 0.5;
  const int x0 = static_cast<int>(std::floor(fx));
  const int y0 = static_cast<int>(std::floor(fy));
  const double tx = fx - x0;
  const double ty = fy - y0;
  double acc[4] = {0, 0, 0, 0};
  const double w[4] = {(1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty};
  const std::uint8_t *taps[4] = {nullptr, nullptr, nullptr, nullptr};
  if (x0 >= 0 && y0 >= 0 && x0 + 1 < src.width() && y0 + 1 < src.height() && (x0 + 1) % kTileSize != 0 &&
      (y0 + 1) % kTileSize != 0) {
    if (const Tile *t = src.tile(x0 / kTileSize, y0 / kTileSize)) {
      taps[0] =
          t->px + static_cast<std::size_t>(y0 % kTileSize) * kTileStride + static_cast<std::size_t>(x0 % kTileSize) * 4;
      taps[1] = taps[0] + 4;
      taps[2] = taps[0] + kTileStride;
      taps[3] = taps[2] + 4;
    }
  } else {
    const int xs[4] = {x0, x0 + 1, x0, x0 + 1};
    const int ys[4] = {y0, y0, y0 + 1, y0 + 1};
    for (int k = 0; k < 4; ++k) {
      if (xs[k] >= 0 && ys[k] >= 0 && xs[k] < src.width() && ys[k] < src.height()) {
        taps[k] = src.pixel(xs[k], ys[k]);
      }
    }
  }
  for (int k = 0; k < 4; ++k) {
    const std::uint8_t *p = taps[k];
    if (!p) {
      continue;
    }
    const double a = p[3] * w[k];
    acc[0] += p[0] * a;
    acc[1] += p[1] * a;
    acc[2] += p[2] * a;
    acc[3] += a;
  }
  if (acc[3] <= 1e-9) {
    out[0] = out[1] = out[2] = out[3] = 0.0f;
    return;
  }
  out[0] = static_cast<float>(acc[0] / acc[3]);
  out[1] = static_cast<float>(acc[1] / acc[3]);
  out[2] = static_cast<float>(acc[2] / acc[3]);
  out[3] = static_cast<float>(acc[3]);
}

template <typename Row>
void render_rows(Raster &out, int cx0, int cy0, int cx1, int cy1, ThreadPool &pool, const Row &row) {
  const int tx0 = cx0 / kTileSize;
  const int ty0 = cy0 / kTileSize;
  const int ntx = (cx1 - 1) / kTileSize - tx0 + 1;
  const int nty = (cy1 - 1) / kTileSize - ty0 + 1;
  std::vector<Tile *> tiles(static_cast<std::size_t>(ntx) * static_cast<std::size_t>(nty));
  pool.parallel_for(tiles.size(), [&](std::size_t i) {
    tiles[i] = &out.writable(tx0 + static_cast<int>(i) % ntx, ty0 + static_cast<int>(i) / ntx);
  });
  const int bands = (cy1 - cy0 + kBand - 1) / kBand;
  pool.parallel_for(static_cast<std::size_t>(bands), [&](std::size_t b) {
    const int ya = cy0 + static_cast<int>(b) * kBand;
    const int yb = std::min(cy1, ya + kBand);
    std::vector<std::uint8_t *> line(static_cast<std::size_t>(tx0 + ntx), nullptr);
    for (int y = ya; y < yb; ++y) {
      Tile *const *strip = &tiles[static_cast<std::size_t>(y / kTileSize - ty0) * static_cast<std::size_t>(ntx)];
      for (int t = 0; t < ntx; ++t) {
        line[static_cast<std::size_t>(tx0 + t)] = strip[t]->px + static_cast<std::size_t>(y % kTileSize) * kTileStride;
      }
      row(y, line.data());
    }
  });
  pool.parallel_for(tiles.size(), [&](std::size_t i) {
    out.finish(tx0 + static_cast<int>(i) % ntx, ty0 + static_cast<int>(i) / ntx);
  });
}

std::uint8_t *pixel_in(std::uint8_t *const *line, int x) {
  return line[x / kTileSize] + static_cast<std::size_t>(x % kTileSize) * 4;
}

void bernstein(double t, double *b, double *d) {
  const double s = 1.0 - t;
  b[0] = s * s * s;
  b[1] = 3.0 * t * s * s;
  b[2] = 3.0 * t * t * s;
  b[3] = t * t * t;
  d[0] = -3.0 * s * s;
  d[1] = 3.0 * s * s - 6.0 * t * s;
  d[2] = 6.0 * t * s - 3.0 * t * t;
  d[3] = 3.0 * t * t;
}

enum class Root { Inside, Outside, None };

Root newton_root(const WarpPatch &patch, double x, double y, double eu, double ev, double &u, double &v) {
  for (int it = 0; it < kWarpIterations; ++it) {
    double bu[4], du[4], bv[4], dv[4];
    bernstein(u, bu, du);
    bernstein(v, bv, dv);
    double px = 0, py = 0, xu = 0, yu = 0, xv = 0, yv = 0;
    for (int j = 0; j < 4; ++j) {
      for (int i = 0; i < 4; ++i) {
        const double cx = patch.points[(j * 4 + i) * 2];
        const double cy = patch.points[(j * 4 + i) * 2 + 1];
        px += bu[i] * bv[j] * cx;
        py += bu[i] * bv[j] * cy;
        xu += du[i] * bv[j] * cx;
        yu += du[i] * bv[j] * cy;
        xv += bu[i] * dv[j] * cx;
        yv += bu[i] * dv[j] * cy;
      }
    }
    const double ex = px - x;
    const double ey = py - y;
    if (ex * ex + ey * ey < kWarpTolerance * kWarpTolerance) {
      return u >= -eu && u <= 1.0 + eu && v >= -ev && v <= 1.0 + ev ? Root::Inside : Root::Outside;
    }
    const double det = xu * yv - xv * yu;
    if (std::fabs(det) < 1e-12) {
      return Root::None;
    }
    u = std::clamp(u - (yv * ex - xv * ey) / det, -0.5, 1.5);
    v = std::clamp(v - (-yu * ex + xu * ey) / det, -0.5, 1.5);
  }
  return Root::None;
}

bool newton(const WarpPatch &patch, double x, double y, double eu, double ev, double &u, double &v) {
  return newton_root(patch, x, y, eu, ev, u, v) == Root::Inside;
}

bool warp_restart(const WarpPatch &patch, double x, double y, double eu, double ev, double &u, double &v) {
  for (int k = 0; k < 10; ++k) {
    u = k == 0 ? 0.5 : (1 + 2 * ((k - 1) % 3)) / 6.0;
    v = k == 0 ? 0.5 : (1 + 2 * ((k - 1) / 3)) / 6.0;
    if (newton(patch, x, y, eu, ev, u, v)) {
      return true;
    }
  }
  return false;
}

}

bool warp_solve(const WarpPatch &patch, double x, double y, double eu, double ev, double &u, double &v) {
  return newton(patch, x, y, eu, ev, u, v) || warp_restart(patch, x, y, eu, ev, u, v);
}

namespace {

constexpr int kWarpBin = 8;
constexpr double kWarpTie = 0.001;
constexpr double kWarpPieceSide = 32.0;
constexpr int kWarpMaxPieces = 16;
constexpr double kWarpSlack = 0.01;

struct WarpPiece {
  int cell;
  double x0, y0, x1, y1;
  double u, v;
};

void blossom(const double *p, std::size_t stride, double t0, double t1, double t2, double *out) {
  double q[3][2];
  for (int j = 0; j < 3; ++j) {
    for (int c = 0; c < 2; ++c) {
      q[j][c] = p[j * stride + c] + t0 * (p[(j + 1) * stride + c] - p[j * stride + c]);
    }
  }
  for (int j = 0; j < 2; ++j) {
    for (int c = 0; c < 2; ++c) {
      q[j][c] += t1 * (q[j + 1][c] - q[j][c]);
    }
  }
  for (int c = 0; c < 2; ++c) {
    out[c] = q[0][c] + t2 * (q[1][c] - q[0][c]);
  }
}

void restrict_cubic(const double *p, std::size_t stride, double a, double b, double *out, std::size_t out_stride) {
  blossom(p, stride, a, a, a, out);
  blossom(p, stride, a, a, b, out + out_stride);
  blossom(p, stride, a, b, b, out + 2 * out_stride);
  blossom(p, stride, b, b, b, out + 3 * out_stride);
}

void patch_pieces(const WarpPatch &patch, double eu, double ev, double side, int index, std::vector<WarpPiece> &out) {
  const int pieces = std::clamp(static_cast<int>(std::ceil(side / kWarpPieceSide)), 1, kWarpMaxPieces);
  const double ua = std::max(-0.5, -eu);
  const double ub = std::min(1.5, 1.0 + eu);
  const double va = std::max(-0.5, -ev);
  const double vb = std::min(1.5, 1.0 + ev);
  double band[32];
  double piece[32];
  for (int pj = 0; pj < pieces; ++pj) {
    const double v0 = va + (vb - va) * pj / pieces;
    const double v1 = va + (vb - va) * (pj + 1) / pieces;
    for (int i = 0; i < 4; ++i) {
      restrict_cubic(patch.points + i * 2, 8, v0, v1, band + i * 2, 8);
    }
    for (int pi = 0; pi < pieces; ++pi) {
      const double u0 = ua + (ub - ua) * pi / pieces;
      const double u1 = ua + (ub - ua) * (pi + 1) / pieces;
      for (int j = 0; j < 4; ++j) {
        restrict_cubic(band + j * 8, 2, u0, u1, piece + j * 8, 2);
      }
      WarpPiece b{index, piece[0], piece[1], piece[0], piece[1], 0.5 * (u0 + u1), 0.5 * (v0 + v1)};
      for (int q = 1; q < 16; ++q) {
        b.x0 = std::min(b.x0, piece[q * 2]);
        b.x1 = std::max(b.x1, piece[q * 2]);
        b.y0 = std::min(b.y0, piece[q * 2 + 1]);
        b.y1 = std::max(b.y1, piece[q * 2 + 1]);
      }
      b.x0 -= kWarpSlack;
      b.y0 -= kWarpSlack;
      b.x1 += kWarpSlack;
      b.y1 += kWarpSlack;
      out.push_back(b);
    }
  }
}

struct WarpBins {
  int nbx = 0;
  int nby = 0;
  std::vector<WarpPiece> pieces;
  std::vector<int> start;
  std::vector<int> list;

  bool covers(const int *row_start, int dx, double px, double py) const {
    const int bx = dx / kWarpBin;
    for (int q = row_start[bx]; q < row_start[bx + 1]; ++q) {
      const WarpPiece &p = pieces[static_cast<std::size_t>(list[static_cast<std::size_t>(q)])];
      if (px >= p.x0 && px <= p.x1 && py >= p.y0 && py <= p.y1) {
        return true;
      }
    }
    return false;
  }
};

WarpBins warp_bins(std::vector<WarpPiece> pieces, int cx0, int cy0, int cw, int ch) {
  WarpBins bins;
  bins.pieces = std::move(pieces);
  bins.nbx = (cw + kWarpBin - 1) / kWarpBin;
  bins.nby = (ch + kWarpBin - 1) / kWarpBin;
  const std::size_t count = static_cast<std::size_t>(bins.nbx) * static_cast<std::size_t>(bins.nby);
  bins.start.assign(count + 1, 0);
  const auto visit = [&](const auto &fn) {
    for (std::size_t p = 0; p < bins.pieces.size(); ++p) {
      const WarpPiece &b = bins.pieces[p];
      const int xa = static_cast<int>(std::ceil(b.x0 - 0.5)) - cx0;
      const int xb = static_cast<int>(std::floor(b.x1 - 0.5)) - cx0;
      const int ya = static_cast<int>(std::ceil(b.y0 - 0.5)) - cy0;
      const int yb = static_cast<int>(std::floor(b.y1 - 0.5)) - cy0;
      if (xb < 0 || yb < 0 || xa >= cw || ya >= ch || xb < xa || yb < ya) {
        continue;
      }
      for (int by = std::max(0, ya) / kWarpBin; by <= std::min(ch - 1, yb) / kWarpBin; ++by) {
        for (int bx = std::max(0, xa) / kWarpBin; bx <= std::min(cw - 1, xb) / kWarpBin; ++bx) {
          fn(static_cast<std::size_t>(by) * bins.nbx + bx, static_cast<int>(p));
        }
      }
    }
  };
  visit([&](std::size_t i, int) { ++bins.start[i + 1]; });
  for (std::size_t i = 0; i < count; ++i) {
    bins.start[i + 1] += bins.start[i];
  }
  bins.list.resize(static_cast<std::size_t>(bins.start[count]));
  std::vector<int> fill(bins.start.begin(), bins.start.end() - 1);
  visit([&](std::size_t i, int p) { bins.list[static_cast<std::size_t>(fill[i]++)] = p; });
  return bins;
}

}

Raster warp_raster(const Raster &src, const WarpPatch &patch, const IRect &box, ThreadPool &pool) {
  const int width = src.width();
  const int height = src.height();
  Raster out(width, height);
  double x0 = patch.points[0], x1 = x0, y0 = patch.points[1], y1 = y0;
  for (int k = 1; k < 16; ++k) {
    x0 = std::min(x0, patch.points[k * 2]);
    x1 = std::max(x1, patch.points[k * 2]);
    y0 = std::min(y0, patch.points[k * 2 + 1]);
    y1 = std::max(y1, patch.points[k * 2 + 1]);
  }
  const int cx0 = std::max(0, static_cast<int>(std::floor(x0)) - 2);
  const int cx1 = std::min(width, static_cast<int>(std::ceil(x1)) + 2);
  const int cy0 = std::max(0, static_cast<int>(std::floor(y0)) - 2);
  const int cy1 = std::min(height, static_cast<int>(std::ceil(y1)) + 2);
  if (cx1 <= cx0 || cy1 <= cy0) {
    return out;
  }
  const int cw = cx1 - cx0;
  const double eu = 1.0 / std::max(1, box.w);
  const double ev = 1.0 / std::max(1, box.h);
  std::vector<WarpPiece> pieces;
  patch_pieces(patch, eu, ev, std::max(x1 - x0, y1 - y0) + 4.0, 0, pieces);
  const WarpBins bins = warp_bins(std::move(pieces), cx0, cy0, cw, cy1 - cy0);
  render_rows(out, cx0, cy0, cx1, cy1, pool, [&](int y, std::uint8_t *const *line) {
    const int *row_start = &bins.start[static_cast<std::size_t>((y - cy0) / kWarpBin) * bins.nbx];
    double u = 0.5;
    double v = 0.5;
    for (int x = cx0; x < cx1; ++x) {
      if (!bins.covers(row_start, x - cx0, x + 0.5, y + 0.5) || !warp_solve(patch, x + 0.5, y + 0.5, eu, ev, u, v)) {
        u = 0.5;
        v = 0.5;
        continue;
      }
      float px[4];
      sample(src, box.x + u * box.w, box.y + v * box.h, px);
      std::uint8_t *o = pixel_in(line, x);
      for (int k = 0; k < 4; ++k) {
        o[k] = static_cast<std::uint8_t>(std::clamp(std::lround(px[k]), 0L, 255L));
      }
      if (o[3] == 0) {
        std::memset(o, 0, 4);
      }
    }
  });
  return out;
}

WarpPatch warp_grid_patch(const WarpGrid &grid, int i, int j) {
  WarpPatch patch{};
  const std::size_t stride = static_cast<std::size_t>(3 * grid.cols + 1);
  for (int b = 0; b < 4; ++b) {
    for (int a = 0; a < 4; ++a) {
      const std::size_t k = ((static_cast<std::size_t>(3 * j + b)) * stride + static_cast<std::size_t>(3 * i + a)) * 2;
      patch.points[(b * 4 + a) * 2] = grid.points[k];
      patch.points[(b * 4 + a) * 2 + 1] = grid.points[k + 1];
    }
  }
  return patch;
}

namespace {

constexpr double kWarpMargin = 2.0;

struct WarpCell {
  WarpPatch patch;
  double x0, y0, x1, y1;
  double s0, ds, t0, dt;
  double eu, ev;
};

std::vector<WarpCell> warp_cells(const WarpGrid &grid, const IRect &box) {
  std::vector<WarpCell> cells;
  cells.reserve(static_cast<std::size_t>(grid.cols) * static_cast<std::size_t>(grid.rows));
  for (int j = 0; j < grid.rows; ++j) {
    for (int i = 0; i < grid.cols; ++i) {
      WarpCell cell{};
      cell.patch = warp_grid_patch(grid, i, j);
      cell.x0 = cell.x1 = cell.patch.points[0];
      cell.y0 = cell.y1 = cell.patch.points[1];
      for (int k = 1; k < 16; ++k) {
        cell.x0 = std::min(cell.x0, cell.patch.points[k * 2]);
        cell.x1 = std::max(cell.x1, cell.patch.points[k * 2]);
        cell.y0 = std::min(cell.y0, cell.patch.points[k * 2 + 1]);
        cell.y1 = std::max(cell.y1, cell.patch.points[k * 2 + 1]);
      }
      cell.x0 -= kWarpMargin;
      cell.y0 -= kWarpMargin;
      cell.x1 += kWarpMargin;
      cell.y1 += kWarpMargin;
      cell.s0 = grid.us[static_cast<std::size_t>(i)];
      cell.ds = grid.us[static_cast<std::size_t>(i) + 1] - cell.s0;
      cell.t0 = grid.vs[static_cast<std::size_t>(j)];
      cell.dt = grid.vs[static_cast<std::size_t>(j) + 1] - cell.t0;
      cell.eu = 1.0 / std::max(1, box.w) / std::max(cell.ds, 1e-9);
      cell.ev = 1.0 / std::max(1, box.h) / std::max(cell.dt, 1e-9);
      cells.push_back(cell);
    }
  }
  return cells;
}

}

Raster warp_grid_raster(const Raster &src, const WarpGrid &grid, const IRect &box, ThreadPool &pool) {
  if (grid.cols == 1 && grid.rows == 1) {
    return warp_raster(src, warp_grid_patch(grid, 0, 0), box, pool);
  }
  const int width = src.width();
  const int height = src.height();
  Raster out(width, height);
  const std::vector<WarpCell> cells = warp_cells(grid, box);
  double x0 = cells[0].x0, x1 = cells[0].x1, y0 = cells[0].y0, y1 = cells[0].y1;
  for (const WarpCell &cell : cells) {
    x0 = std::min(x0, cell.x0);
    x1 = std::max(x1, cell.x1);
    y0 = std::min(y0, cell.y0);
    y1 = std::max(y1, cell.y1);
  }
  const int cx0 = std::max(0, static_cast<int>(std::floor(x0)));
  const int cx1 = std::min(width, static_cast<int>(std::ceil(x1)));
  const int cy0 = std::max(0, static_cast<int>(std::floor(y0)));
  const int cy1 = std::min(height, static_cast<int>(std::ceil(y1)));
  if (cx1 <= cx0 || cy1 <= cy0) {
    return out;
  }
  const int cw = cx1 - cx0;
  std::vector<WarpPiece> pieces;
  for (std::size_t k = 0; k < cells.size(); ++k) {
    const WarpCell &cell = cells[k];
    const double side = std::max(cell.x1 - cell.x0, cell.y1 - cell.y0);
    patch_pieces(cell.patch, cell.eu, cell.ev, side, static_cast<int>(k), pieces);
  }
  const WarpBins bins = warp_bins(std::move(pieces), cx0, cy0, cw, cy1 - cy0);
  render_rows(out, cx0, cy0, cx1, cy1, pool, [&](int y, std::uint8_t *const *line) {
    const double py = y + 0.5;
    const int *row_start = &bins.start[static_cast<std::size_t>((y - cy0) / kWarpBin) * bins.nbx];
    int last = -1;
    double lu = 0.5;
    double lv = 0.5;
    for (int x = cx0; x < cx1; ++x) {
      const double px = x + 0.5;
      const int bx = (x - cx0) / kWarpBin;
      int hit = -1;
      double u = 0.5;
      double v = 0.5;
      int started = -1;
      int tried = -1;
      const auto rescue = [&]() {
        const int k = std::exchange(tried, -1);
        const WarpCell *cell = k >= 0 ? &cells[static_cast<std::size_t>(k)] : nullptr;
        if (cell && warp_restart(cell->patch, px, py, cell->eu, cell->ev, u, v)) {
          hit = k;
        }
        return hit >= 0;
      };
      for (int q = row_start[bx]; q < row_start[bx + 1]; ++q) {
        const WarpPiece &piece = bins.pieces[static_cast<std::size_t>(bins.list[static_cast<std::size_t>(q)])];
        if (piece.cell != tried && rescue()) {
          break;
        }
        if (px < piece.x0 || px > piece.x1 || py < piece.y0 || py > piece.y1) {
          continue;
        }
        const WarpCell &cell = cells[static_cast<std::size_t>(piece.cell)];
        if (px < cell.x0 || px > cell.x1 || py < cell.y0 || py > cell.y1) {
          continue;
        }
        if (piece.cell != started) {
          started = piece.cell;
          u = lu;
          v = lv;
          if (started == last && newton(cell.patch, px, py, cell.eu, cell.ev, u, v)) {
            hit = piece.cell;
            break;
          }
          u = 0.5;
          v = 0.5;
          if (newton(cell.patch, px, py, cell.eu, cell.ev, u, v)) {
            hit = piece.cell;
            break;
          }
        }
        u = piece.u;
        v = piece.v;
        const Root root = newton_root(cell.patch, px, py, cell.eu, cell.ev, u, v);
        if (root == Root::Inside) {
          hit = piece.cell;
          break;
        }
        const double tu = cell.eu + kWarpTie;
        const double tv = cell.ev + kWarpTie;
        if (root == Root::None || (u >= -tu && u <= 1.0 + tu && v >= -tv && v <= 1.0 + tv)) {
          tried = piece.cell;
        }
      }
      if (hit < 0) {
        rescue();
      }
      last = hit;
      if (hit < 0) {
        continue;
      }
      lu = u;
      lv = v;
      const WarpCell &cell = cells[static_cast<std::size_t>(hit)];
      float sampled[4];
      sample(src, box.x + (cell.s0 + u * cell.ds) * box.w, box.y + (cell.t0 + v * cell.dt) * box.h, sampled);
      std::uint8_t *o = pixel_in(line, x);
      for (int k = 0; k < 4; ++k) {
        o[k] = static_cast<std::uint8_t>(std::clamp(std::lround(sampled[k]), 0L, 255L));
      }
      if (o[3] == 0) {
        std::memset(o, 0, 4);
      }
    }
  });
  return out;
}

Raster liquify_raster(const Raster &src, const float *field, int gw, int gh, ThreadPool &pool) {
  const int width = src.width();
  const int height = src.height();
  Raster out(width, height);
  const double sx = static_cast<double>(gw - 1) / std::max(1, width);
  const double sy = static_cast<double>(gh - 1) / std::max(1, height);
  auto displacement = [&](double x, double y, double &dx, double &dy) {
    const double gx = std::clamp(x * sx, 0.0, static_cast<double>(gw - 1));
    const double gy = std::clamp(y * sy, 0.0, static_cast<double>(gh - 1));
    const int i0 = std::min(static_cast<int>(gx), gw - 1);
    const int j0 = std::min(static_cast<int>(gy), gh - 1);
    const int i1 = std::min(i0 + 1, gw - 1);
    const int j1 = std::min(j0 + 1, gh - 1);
    const double tx = gx - i0;
    const double ty = gy - j0;
    auto at = [&](int i, int j, int c) {
      return static_cast<double>(field[(static_cast<std::size_t>(j) * gw + i) * 2 + c]);
    };
    for (int c = 0; c < 2; ++c) {
      const double v = at(i0, j0, c) * (1 - tx) * (1 - ty) + at(i1, j0, c) * tx * (1 - ty) +
                       at(i0, j1, c) * (1 - tx) * ty + at(i1, j1, c) * tx * ty;
      (c == 0 ? dx : dy) = v;
    }
  };
  const int bands = (height + kBand - 1) / kBand;
  std::vector<std::vector<std::uint8_t>> rows(static_cast<std::size_t>(bands));
  pool.parallel_for(static_cast<std::size_t>(bands), [&](std::size_t b) {
    const int y0 = static_cast<int>(b) * kBand;
    const int y1 = std::min(height, y0 + kBand);
    std::vector<std::uint8_t> &buf = rows[b];
    buf.assign(static_cast<std::size_t>(width) * (y1 - y0) * 4, 0);
    for (int y = y0; y < y1; ++y) {
      for (int x = 0; x < width; ++x) {
        double dx = 0;
        double dy = 0;
        displacement(x + 0.5, y + 0.5, dx, dy);
        std::uint8_t *o = buf.data() + (static_cast<std::size_t>(y - y0) * width + x) * 4;
        if (std::fabs(dx) < 1e-4 && std::fabs(dy) < 1e-4) {
          if (const std::uint8_t *p = src.pixel(x, y)) {
            std::memcpy(o, p, 4);
          }
          continue;
        }
        float px[4];
        sample(src, x + 0.5 + dx, y + 0.5 + dy, px);
        for (int k = 0; k < 4; ++k) {
          o[k] = static_cast<std::uint8_t>(std::clamp(std::lround(px[k]), 0L, 255L));
        }
        if (o[3] == 0) {
          std::memset(o, 0, 4);
        }
      }
    }
  });
  for (int b = 0; b < bands; ++b) {
    const int y0 = b * kBand;
    const int y1 = std::min(height, y0 + kBand);
    write_pixels(out, 0, y0, rows[static_cast<std::size_t>(b)].data(), width, y1 - y0,
                 static_cast<std::size_t>(width) * 4, pool);
  }
  return out;
}

}
