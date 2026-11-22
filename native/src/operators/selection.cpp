#include "editor/selection.hpp"
#include "editor/raster_ops.hpp"

#include "editor/blend.hpp"
#include "editor/sha256.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>

namespace editor {

namespace {

struct Span {
  int a = 0;
  int b = 0;
};

enum class Field : std::uint8_t { Zero, One, Values };

std::shared_ptr<MaskTile> new_mask_tile() {
  auto tile = std::make_shared<MaskTile>();
  std::memset(tile->px, 0, kMaskTilePixels);
  tile->bounds = {};
  return tile;
}

IRect local_of(const IRect &tile_rect, int tx, int ty) {
  return {tile_rect.x - tx * kTileSize, tile_rect.y - ty * kTileSize, tile_rect.w, tile_rect.h};
}

bool complete(const IRect &local) { return local.w == kTileSize && local.h == kTileSize; }

MaskTilePtr shared_uniform_tile(std::uint8_t value) {
  static std::mutex mutex;
  static std::array<MaskTilePtr, 256> tiles;
  std::lock_guard<std::mutex> lock(mutex);
  MaskTilePtr &slot = tiles[value];
  if (!slot) {
    auto tile = std::make_shared<MaskTile>();
    std::memset(tile->px, value, kMaskTilePixels);
    tile->bounds = value != 0 ? IRect{0, 0, kTileSize, kTileSize} : IRect{};
    tile->uniform = value;
    tile->digest = sha256(tile->px, kMaskTilePixels);
    tile->digest_valid = true;
    slot = std::move(tile);
  }
  return slot;
}

MaskTilePtr uniform_tile(std::uint8_t value, const IRect &local) {
  if (value == 0) {
    return nullptr;
  }
  if (complete(local)) {
    return value == 255 ? full_mask_tile() : shared_uniform_tile(value);
  }
  auto tile = new_mask_tile();
  for (int y = local.y; y < local.bottom(); ++y) {
    std::memset(tile->px + static_cast<std::size_t>(y) * kTileSize + static_cast<std::size_t>(local.x), value,
                static_cast<std::size_t>(local.w));
  }
  return finish_mask_tile(std::move(tile), local);
}

std::vector<std::size_t> tiles_in(const Mask &grid, const IRect &rect) {
  std::vector<std::size_t> out;
  IRect r = intersect(rect, grid.canvas());
  if (r.empty()) {
    return out;
  }
  for (int ty = r.y / kTileSize; ty <= (r.bottom() - 1) / kTileSize; ++ty) {
    for (int tx = r.x / kTileSize; tx <= (r.right() - 1) / kTileSize; ++tx) {
      out.push_back(static_cast<std::size_t>(ty) * static_cast<std::size_t>(grid.tiles_x()) +
                    static_cast<std::size_t>(tx));
    }
  }
  return out;
}

void fill_rect(Mask &grid, const IRect &rect, std::uint8_t value, ThreadPool &pool) {
  IRect r = intersect(rect, grid.canvas());
  std::vector<std::size_t> list = tiles_in(grid, r);
  pool.parallel_for(list.size(), [&](std::size_t k) {
    int tx = static_cast<int>(list[k] % static_cast<std::size_t>(grid.tiles_x()));
    int ty = static_cast<int>(list[k] / static_cast<std::size_t>(grid.tiles_x()));
    IRect tr = grid.tile_rect(tx, ty);
    IRect sub = intersect(tr, r);
    if (sub == tr) {
      grid.set_tile(tx, ty, uniform_tile(value, local_of(tr, tx, ty)));
      return;
    }
    auto tile = new_mask_tile();
    IRect l = local_of(sub, tx, ty);
    for (int y = l.y; y < l.bottom(); ++y) {
      std::memset(tile->px + static_cast<std::size_t>(y) * kTileSize + static_cast<std::size_t>(l.x), value,
                  static_cast<std::size_t>(l.w));
    }
    grid.set_tile(tx, ty, finish_mask_tile(std::move(tile), local_of(tr, tx, ty)));
  });
}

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

void blur_tile(const Mask &grid, const float *lut, int scale, const std::vector<float> &w, float s1, float s2, int tx,
               int ty, float *out) {
  const int r = static_cast<int>(w.size() / 2);
  const int win = 2 * r + 1;
  const IRect tr = grid.tile_rect(tx, ty);
  const int tw = tr.w;
  const int th = tr.h;
  const int hrows = th + 2 * r;
  const int span = tw + 2 * r;
  thread_local std::vector<float> hbuf;
  thread_local std::vector<std::uint8_t> hkind;
  thread_local std::vector<std::uint8_t> bytes;
  thread_local std::vector<float> in;
  thread_local std::vector<int> zp;
  thread_local std::vector<int> op;
  thread_local std::vector<std::uint8_t> need;
  hbuf.resize(static_cast<std::size_t>(hrows) * kTileSize);
  hkind.resize(static_cast<std::size_t>(hrows));
  bytes.resize(static_cast<std::size_t>(span));
  in.resize(static_cast<std::size_t>(span));
  zp.resize(static_cast<std::size_t>(span) + 1);
  op.resize(static_cast<std::size_t>(span) + 1);
  need.resize(kTileSize);
  const int x_first = tr.x - r;
  for (int hr = 0; hr < hrows; ++hr) {
    float *h = hbuf.data() + static_cast<std::size_t>(hr) * kTileSize;
    int yy = tr.y - r + hr;
    if (yy < 0 || yy >= grid.height()) {
      std::fill(h, h + tw, 0.0f);
      hkind[static_cast<std::size_t>(hr)] = 0;
      continue;
    }
    std::fill(bytes.begin(), bytes.end(), 0);
    int lo = std::max(x_first, 0);
    int hi = std::min(x_first + span, grid.width());
    for (int x = lo; x < hi;) {
      int gtx = x / kTileSize;
      int end = std::min(hi, (gtx + 1) * kTileSize);
      const MaskTile *t = grid.tile(gtx, yy / kTileSize);
      if (t) {
        std::memcpy(bytes.data() + (x - x_first), mask_row(*t, x - gtx * kTileSize, yy % kTileSize),
                    static_cast<std::size_t>(end - x));
      }
      x = end;
    }
    zp[0] = 0;
    op[0] = 0;
    for (int i = 0; i < span; ++i) {
      std::uint8_t b = bytes[static_cast<std::size_t>(i)];
      in[static_cast<std::size_t>(i)] = lut[b];
      zp[static_cast<std::size_t>(i) + 1] = zp[static_cast<std::size_t>(i)] + (b == 0 ? 1 : 0);
      op[static_cast<std::size_t>(i) + 1] = op[static_cast<std::size_t>(i)] + (b == scale ? 1 : 0);
    }
    if (zp[static_cast<std::size_t>(span)] == span) {
      std::fill(h, h + tw, 0.0f);
      hkind[static_cast<std::size_t>(hr)] = 0;
      continue;
    }
    if (op[static_cast<std::size_t>(span)] == span) {
      std::fill(h, h + tw, s1);
      hkind[static_cast<std::size_t>(hr)] = 1;
      continue;
    }
    hkind[static_cast<std::size_t>(hr)] = 2;
    for (int x = 0; x < tw; ++x) {
      int zc = zp[static_cast<std::size_t>(x + win)] - zp[static_cast<std::size_t>(x)];
      int oc = op[static_cast<std::size_t>(x + win)] - op[static_cast<std::size_t>(x)];
      need[static_cast<std::size_t>(x)] = 0;
      if (zc == win) {
        h[x] = 0.0f;
      } else if (oc == win) {
        h[x] = s1;
      } else {
        need[static_cast<std::size_t>(x)] = 1;
      }
    }
    for (int x = 0; x < tw;) {
      if (!need[static_cast<std::size_t>(x)]) {
        ++x;
        continue;
      }
      int x1 = x;
      while (x1 < tw && need[static_cast<std::size_t>(x1)]) {
        ++x1;
      }
      float *acc = h + x;
      const int n = x1 - x;
      std::fill(acc, acc + n, 0.0f);
      for (int j = 0; j < win; ++j) {
        const float wj = w[static_cast<std::size_t>(j)];
        const float *src = in.data() + x + j;
        for (int i = 0; i < n; ++i) {
          acc[i] = acc[i] + wj * src[i];
        }
      }
      x = x1;
    }
  }
  thread_local std::vector<int> zc;
  thread_local std::vector<int> sc;
  zc.assign(static_cast<std::size_t>(tw), 0);
  sc.assign(static_cast<std::size_t>(tw), 0);
  int zrows = 0;
  int srows = 0;
  auto add_row = [&](int hr, int delta) {
    std::uint8_t kind = hkind[static_cast<std::size_t>(hr)];
    if (kind == 0) {
      zrows += delta;
      return;
    }
    if (kind == 1) {
      srows += delta;
      return;
    }
    const float *h = hbuf.data() + static_cast<std::size_t>(hr) * kTileSize;
    for (int x = 0; x < tw; ++x) {
      zc[static_cast<std::size_t>(x)] += h[x] == 0.0f ? delta : 0;
      sc[static_cast<std::size_t>(x)] += h[x] == s1 ? delta : 0;
    }
  };
  for (int hr = 0; hr < win - 1; ++hr) {
    add_row(hr, 1);
  }
  for (int y = 0; y < th; ++y) {
    add_row(y + win - 1, 1);
    float *o = out + static_cast<std::size_t>(y) * kTileSize;
    if (zrows == win) {
      std::fill(o, o + tw, 0.0f);
    } else if (srows == win) {
      std::fill(o, o + tw, s2);
    } else {
      for (int x = 0; x < tw; ++x) {
        int z = zrows + zc[static_cast<std::size_t>(x)];
        int s = srows + sc[static_cast<std::size_t>(x)];
        need[static_cast<std::size_t>(x)] = 0;
        if (z == win) {
          o[x] = 0.0f;
        } else if (s == win) {
          o[x] = s2;
        } else {
          need[static_cast<std::size_t>(x)] = 1;
        }
      }
      for (int x = 0; x < tw;) {
        if (!need[static_cast<std::size_t>(x)]) {
          ++x;
          continue;
        }
        int x1 = x;
        while (x1 < tw && need[static_cast<std::size_t>(x1)]) {
          ++x1;
        }
        float *acc = o + x;
        const int n = x1 - x;
        std::fill(acc, acc + n, 0.0f);
        for (int j = 0; j < win; ++j) {
          int hr = y + j;
          std::uint8_t kind = hkind[static_cast<std::size_t>(hr)];
          if (kind == 0) {
            continue;
          }
          const float wj = w[static_cast<std::size_t>(j)];
          if (kind == 1) {
            const float v = wj * s1;
            for (int i = 0; i < n; ++i) {
              acc[i] = acc[i] + v;
            }
            continue;
          }
          const float *src = hbuf.data() + static_cast<std::size_t>(hr) * kTileSize + x;
          for (int i = 0; i < n; ++i) {
            acc[i] = acc[i] + wj * src[i];
          }
        }
        x = x1;
      }
    }
    add_row(y, -1);
  }
}

inline float combine(SelectMode mode, float e, float c) {
  switch (mode) {
  case SelectMode::Replace:
    return c;
  case SelectMode::Add:
    return e > c ? e : c;
  case SelectMode::Subtract: {
    float inv = 1.0f - c;
    return e < inv ? e : inv;
  }
  case SelectMode::Intersect:
    return e < c ? e : c;
  }
  return c;
}

MaskTilePtr combine_tile(const MaskTilePtr &existing, Field field, const float *c, SelectMode mode,
                         const IRect &local) {
  if (field == Field::Zero) {
    return mode == SelectMode::Add || mode == SelectMode::Subtract ? existing : nullptr;
  }
  if (field == Field::One) {
    if (mode == SelectMode::Subtract) {
      return nullptr;
    }
    return mode == SelectMode::Intersect ? existing : uniform_tile(255, local);
  }
  if (!existing && (mode == SelectMode::Subtract || mode == SelectMode::Intersect)) {
    return nullptr;
  }
  auto tile = new_mask_tile();
  for (int y = local.y; y < local.bottom(); ++y) {
    const std::size_t row = static_cast<std::size_t>(y) * kTileSize;
    const float *cr = c + row;
    std::uint8_t *dst = tile->px + row;
    if (existing) {
      const std::uint8_t *er = existing->px + row;
      for (int x = local.x; x < local.right(); ++x) {
        dst[x] = quantize8(combine(mode, unorm8(er[x]), cr[x]));
      }
    } else {
      for (int x = local.x; x < local.right(); ++x) {
        dst[x] = quantize8(combine(mode, 0.0f, cr[x]));
      }
    }
  }
  return finish_mask_tile(std::move(tile), local);
}

SelectionPtr finish_selection(Mask mask) {
  if (mask.empty()) {
    return nullptr;
  }
  return std::make_shared<const Mask>(std::move(mask));
}

SelectionPtr apply_grid(const Mask *existing, const Mask &grid, int scale, double feather, SelectMode mode,
                        ThreadPool &pool) {
  const int width = grid.width();
  const int height = grid.height();
  if (existing && (existing->width() != width || existing->height() != height)) {
    existing = nullptr;
  }
  float lut[256];
  for (int v = 0; v < 256; ++v) {
    lut[v] = static_cast<float>(v) / static_cast<float>(scale);
  }
  std::vector<float> weights;
  float s1 = 0.0f;
  float s2 = 0.0f;
  IRect influence;
  if (feather > 0.0) {
    weights = gaussian_weights(feather);
    int r = static_cast<int>(weights.size() / 2);
    for (float wj : weights) {
      s1 = s1 + wj * 1.0f;
    }
    for (float wj : weights) {
      s2 = s2 + wj * s1;
    }
    IRect b = grid.bounds();
    if (!b.empty()) {
      influence = intersect({b.x - r, b.y - r, b.w + 2 * r, b.h + 2 * r}, grid.canvas());
    }
  }
  Mask out(width, height);
  pool.parallel_for(out.tile_count(), [&](std::size_t i) {
    int tx = static_cast<int>(i % static_cast<std::size_t>(out.tiles_x()));
    int ty = static_cast<int>(i / static_cast<std::size_t>(out.tiles_x()));
    const IRect tr = out.tile_rect(tx, ty);
    const IRect local = local_of(tr, tx, ty);
    static const MaskTilePtr kNone;
    const MaskTilePtr &e = existing ? existing->tile_ptr(tx, ty) : kNone;
    thread_local std::vector<float> field_buf(kMaskTilePixels);
    Field field = Field::Values;
    if (feather > 0.0) {
      if (intersect(tr, influence).empty()) {
        field = Field::Zero;
      } else {
        blur_tile(grid, lut, scale, weights, s1, s2, tx, ty, field_buf.data() + local.y * kTileSize + local.x);
      }
    } else {
      const MaskTile *t = grid.tile(tx, ty);
      if (!t) {
        field = Field::Zero;
      } else if (t->uniform == scale) {
        field = Field::One;
      } else {
        for (int y = local.y; y < local.bottom(); ++y) {
          const std::size_t row = static_cast<std::size_t>(y) * kTileSize;
          for (int x = local.x; x < local.right(); ++x) {
            field_buf[row + static_cast<std::size_t>(x)] = lut[t->px[row + static_cast<std::size_t>(x)]];
          }
        }
      }
    }
    out.set_tile(tx, ty, combine_tile(e, field, field_buf.data(), mode, local));
  });
  return finish_selection(std::move(out));
}

}

Mask::Mask(int width, int height)
    : width_(width), height_(height), tiles_x_((width + kTileSize - 1) / kTileSize),
      tiles_y_((height + kTileSize - 1) / kTileSize) {
  tiles_.resize(static_cast<std::size_t>(tiles_x_) * static_cast<std::size_t>(tiles_y_));
}

IRect Mask::tile_rect(int tx, int ty) const {
  return intersect({tx * kTileSize, ty * kTileSize, kTileSize, kTileSize}, canvas());
}

bool Mask::empty() const {
  for (const MaskTilePtr &t : tiles_) {
    if (t) {
      return false;
    }
  }
  return true;
}

IRect Mask::bounds() const {
  IRect out;
  for (int ty = 0; ty < tiles_y_; ++ty) {
    for (int tx = 0; tx < tiles_x_; ++tx) {
      if (const MaskTile *t = tile(tx, ty)) {
        out = unite(out, mask_tile_bounds(*t, tx, ty));
      }
    }
  }
  return out;
}

std::uint8_t Mask::at(int x, int y) const {
  if (x < 0 || y < 0 || x >= width_ || y >= height_) {
    return 0;
  }
  const MaskTile *t = tile(x / kTileSize, y / kTileSize);
  return t ? *mask_row(*t, x % kTileSize, y % kTileSize) : 0;
}

bool parse_select_mode(const std::string &name, SelectMode &mode) {
  if (name == "replace") {
    mode = SelectMode::Replace;
  } else if (name == "add") {
    mode = SelectMode::Add;
  } else if (name == "subtract") {
    mode = SelectMode::Subtract;
  } else if (name == "intersect") {
    mode = SelectMode::Intersect;
  } else {
    return false;
  }
  return true;
}

MaskTilePtr full_mask_tile() {
  static const MaskTilePtr tile = [] {
    auto t = std::make_shared<MaskTile>();
    std::memset(t->px, 255, kMaskTilePixels);
    t->bounds = {0, 0, kTileSize, kTileSize};
    t->uniform = 255;
    t->digest = sha256(t->px, kMaskTilePixels);
    t->digest_valid = true;
    return MaskTilePtr(std::move(t));
  }();
  return tile;
}

MaskTilePtr uniform_mask_tile(std::uint8_t value) {
  return value == 255 ? full_mask_tile() : shared_uniform_tile(value);
}

MaskTilePtr finish_mask_tile(std::shared_ptr<MaskTile> tile, const IRect &local, std::uint8_t null_value) {
  int x0 = kTileSize;
  int x1 = -1;
  int y0 = kTileSize;
  int y1 = -1;
  const std::size_t origin = static_cast<std::size_t>(local.y) * kTileSize + static_cast<std::size_t>(local.x);
  const std::uint8_t first = tile->px[origin];
  bool uniform = true;
  for (int y = local.y; y < local.bottom(); ++y) {
    const std::uint8_t *row = tile->px + static_cast<std::size_t>(y) * kTileSize;
    int lo = -1;
    int hi = -1;
    for (int x = local.x; x < local.right(); ++x) {
      if (row[x] != first) {
        uniform = false;
      }
      if (row[x] != 0) {
        if (lo < 0) {
          lo = x;
        }
        hi = x;
      }
    }
    if (lo >= 0) {
      x0 = std::min(x0, lo);
      x1 = std::max(x1, hi);
      y0 = std::min(y0, y);
      y1 = y;
    }
  }
  if (uniform && first == null_value) {
    return nullptr;
  }
  if (x1 < 0) {
    if (complete(local)) {
      return shared_uniform_tile(0);
    }
    tile->bounds = {};
    tile->uniform = 0;
    return tile;
  }
  if (uniform && first == 255 && complete(local)) {
    return full_mask_tile();
  }
  tile->bounds = {x0, y0, x1 - x0 + 1, y1 - y0 + 1};
  tile->uniform = uniform ? first : -1;
  return tile;
}

bool same_selection(const Mask *a, const Mask *b) {
  if (a == b) {
    return true;
  }
  if (!a || !b || a->width() != b->width() || a->height() != b->height()) {
    return false;
  }
  for (int ty = 0; ty < a->tiles_y(); ++ty) {
    for (int tx = 0; tx < a->tiles_x(); ++tx) {
      if (a->tile_ptr(tx, ty) != b->tile_ptr(tx, ty)) {
        return false;
      }
    }
  }
  return true;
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

std::vector<float> gaussian_weights(double radius) {
  const double sigma = radius / 2.0;
  const int r = static_cast<int>(std::ceil(3.0 * sigma));
  std::vector<double> w(static_cast<std::size_t>(2 * r + 1));
  double sum = 0.0;
  for (int j = -r; j <= r; ++j) {
    double v = std::exp(-static_cast<double>(j) * j / (2.0 * sigma * sigma));
    w[static_cast<std::size_t>(j + r)] = v;
    sum += v;
  }
  std::vector<float> out(w.size());
  for (std::size_t i = 0; i < w.size(); ++i) {
    out[i] = static_cast<float>(w[i] / sum);
  }
  return out;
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
    const std::size_t count = shape.points.size() / 2;
    for (std::size_t i = 0; i < count; ++i) {
      std::size_t j = (i + 1) % count;
      Edge e{shape.points[i * 2], shape.points[i * 2 + 1], shape.points[j * 2], shape.points[j * 2 + 1], 0, 0, 0};
      if (e.y0 == e.y1) {
        continue;
      }
      e.ymin = std::min(e.y0, e.y1);
      e.ymax = std::max(e.y0, e.y1);
      e.dir = e.y1 > e.y0 ? 1 : -1;
      edges.push_back(e);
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

namespace {

float color_range_value(const ColorRangeSpec &spec, int r, int g, int b) {
  using Range = ColorRangeSpec::Range;
  if (spec.range != Range::Sampled) {
    const float y = static_cast<float>(299 * r + 587 * g + 114 * b) / 1000.0f;
    switch (spec.range) {
    case Range::Shadows:
      return std::clamp((128.0f - y) / 64.0f, 0.0f, 1.0f);
    case Range::Highlights:
      return std::clamp((y - 128.0f) / 64.0f, 0.0f, 1.0f);
    default:
      return std::clamp(1.0f - (std::fabs(y - 128.0f) - 32.0f) / 32.0f, 0.0f, 1.0f);
    }
  }
  float best = 1e9f;
  for (const auto &c : spec.colors) {
    const float dr = static_cast<float>(r - c[0]);
    const float dg = static_cast<float>(g - c[1]);
    const float db = static_cast<float>(b - c[2]);
    best = std::min(best, std::sqrt(dr * dr + dg * dg + db * db));
  }
  const float f = static_cast<float>(spec.fuzziness);
  if (f <= 0.0f) {
    return best == 0.0f ? 1.0f : 0.0f;
  }
  return std::clamp((f - best) / (f / 2.0f), 0.0f, 1.0f);
}

}

Coverage color_range_coverage(const Raster &raster, const std::vector<CompositeLayer> *composite,
                              const ColorRangeSpec &spec, ThreadPool &pool) {
  Coverage out{Mask(raster.width(), raster.height()), 255};
  pool.parallel_for(out.grid.tile_count(), [&](std::size_t i) {
    const int tx = static_cast<int>(i % static_cast<std::size_t>(out.grid.tiles_x()));
    const int ty = static_cast<int>(i / static_cast<std::size_t>(out.grid.tiles_x()));
    const IRect rect = out.grid.tile_rect(tx, ty);
    const IRect local = local_of(rect, tx, ty);
    const std::uint8_t *src = nullptr;
    thread_local std::vector<std::uint8_t> composed;
    if (composite) {
      composed.assign(kTileBytes, 0);
      composite_tile(*composite, tx, ty, rect,
                     composed.data() + static_cast<std::size_t>(local.y) * kTileStride +
                         static_cast<std::size_t>(local.x) * 4,
                     kTileStride);
      src = composed.data();
    } else if (const Tile *t = raster.tile(tx, ty)) {
      src = t->px;
    }
    if (!src) {
      return;
    }
    auto tile = new_mask_tile();
    for (int y = local.y; y < local.bottom(); ++y) {
      const std::uint8_t *p = src + static_cast<std::size_t>(y) * kTileStride;
      std::uint8_t *d = tile->px + static_cast<std::size_t>(y) * kTileSize;
      for (int x = local.x; x < local.right(); ++x) {
        const std::uint8_t *q = p + static_cast<std::size_t>(x) * 4;
        if (q[3] == 0) {
          continue;
        }
        const float v = color_range_value(spec, q[0], q[1], q[2]) * (q[3] / 255.0f);
        d[x] = static_cast<std::uint8_t>(std::lround(v * 255.0f));
      }
    }
    out.grid.set_tile(tx, ty, finish_mask_tile(std::move(tile), local));
  });
  return out;
}

Coverage alpha_coverage(const Raster &raster, ThreadPool &pool) {
  Coverage out{Mask(raster.width(), raster.height()), 255};
  pool.parallel_for(out.grid.tile_count(), [&](std::size_t i) {
    int tx = static_cast<int>(i % static_cast<std::size_t>(out.grid.tiles_x()));
    int ty = static_cast<int>(i / static_cast<std::size_t>(out.grid.tiles_x()));
    const Tile *src = raster.tile(tx, ty);
    if (!src || src->bounds.empty()) {
      return;
    }
    auto tile = new_mask_tile();
    const IRect local = local_of(out.grid.tile_rect(tx, ty), tx, ty);
    for (int y = local.y; y < local.bottom(); ++y) {
      const std::uint8_t *p = src->px + static_cast<std::size_t>(y) * kTileStride;
      std::uint8_t *d = tile->px + static_cast<std::size_t>(y) * kTileSize;
      for (int x = local.x; x < local.right(); ++x) {
        d[x] = p[static_cast<std::size_t>(x) * 4 + 3];
      }
    }
    out.grid.set_tile(tx, ty, finish_mask_tile(std::move(tile), local));
  });
  return out;
}

SelectionPtr apply_coverage(const Mask *existing, const Coverage &coverage, double feather, SelectMode mode,
                            ThreadPool &pool) {
  return apply_grid(existing, coverage.grid, coverage.scale, feather, mode, pool);
}

SelectionPtr feather_selection(const Mask &existing, double radius, ThreadPool &pool) {
  return apply_grid(nullptr, existing, 255, radius, SelectMode::Replace, pool);
}

SelectionPtr invert_selection(const Mask *existing, int width, int height, ThreadPool &pool) {
  Mask out(width, height);
  if (existing && (existing->width() != width || existing->height() != height)) {
    existing = nullptr;
  }
  pool.parallel_for(out.tile_count(), [&](std::size_t i) {
    int tx = static_cast<int>(i % static_cast<std::size_t>(out.tiles_x()));
    int ty = static_cast<int>(i / static_cast<std::size_t>(out.tiles_x()));
    const IRect local = local_of(out.tile_rect(tx, ty), tx, ty);
    const MaskTile *e = existing ? existing->tile(tx, ty) : nullptr;
    if (!e) {
      out.set_tile(tx, ty, uniform_tile(255, local));
      return;
    }
    if (e->uniform == 255) {
      return;
    }
    auto tile = new_mask_tile();
    for (int y = local.y; y < local.bottom(); ++y) {
      const std::size_t row = static_cast<std::size_t>(y) * kTileSize;
      for (int x = local.x; x < local.right(); ++x) {
        tile->px[row + static_cast<std::size_t>(x)] =
            static_cast<std::uint8_t>(255 - e->px[row + static_cast<std::size_t>(x)]);
      }
    }
    out.set_tile(tx, ty, finish_mask_tile(std::move(tile), local));
  });
  return finish_selection(std::move(out));
}

SelectionPtr translate_selection(const Mask &existing, int dx, int dy, ThreadPool &pool) {
  const int width = existing.width();
  const int height = existing.height();
  Mask out(width, height);
  pool.parallel_for(out.tile_count(), [&](std::size_t i) {
    int tx = static_cast<int>(i % static_cast<std::size_t>(out.tiles_x()));
    int ty = static_cast<int>(i / static_cast<std::size_t>(out.tiles_x()));
    const IRect dest = out.tile_rect(tx, ty);
    const IRect local = local_of(dest, tx, ty);
    IRect source = clip_rect64(static_cast<std::int64_t>(dest.x) - dx, static_cast<std::int64_t>(dest.y) - dy, dest.w,
                               dest.h, existing.canvas());
    if (source.empty()) {
      return;
    }
    if (complete(local) && source.w == kTileSize && source.h == kTileSize && source.x % kTileSize == 0 &&
        source.y % kTileSize == 0) {
      out.set_tile(tx, ty, existing.tile_ptr(source.x / kTileSize, source.y / kTileSize));
      return;
    }
    std::shared_ptr<MaskTile> tile;
    for (int sy = source.y / kTileSize; sy <= (source.bottom() - 1) / kTileSize; ++sy) {
      for (int sx = source.x / kTileSize; sx <= (source.right() - 1) / kTileSize; ++sx) {
        const MaskTile *src = existing.tile(sx, sy);
        if (!src) {
          continue;
        }
        IRect part = intersect(source, existing.tile_rect(sx, sy));
        if (!tile) {
          tile = new_mask_tile();
        }
        for (int y = part.y; y < part.bottom(); ++y) {
          std::memcpy(tile->px + static_cast<std::size_t>(y + dy - ty * kTileSize) * kTileSize +
                          static_cast<std::size_t>(part.x + dx - tx * kTileSize),
                      mask_row(*src, part.x - sx * kTileSize, y - sy * kTileSize), static_cast<std::size_t>(part.w));
        }
      }
    }
    if (tile) {
      out.set_tile(tx, ty, finish_mask_tile(std::move(tile), local));
    }
  });
  return finish_selection(std::move(out));
}

void read_selection(const Mask &mask, const IRect &rect, std::uint8_t *dst, std::size_t stride, ThreadPool &pool,
                    std::uint8_t null_value) {
  IRect r = intersect(rect, mask.canvas());
  std::vector<std::size_t> list = tiles_in(mask, r);
  pool.parallel_for(list.size(), [&](std::size_t k) {
    int tx = static_cast<int>(list[k] % static_cast<std::size_t>(mask.tiles_x()));
    int ty = static_cast<int>(list[k] / static_cast<std::size_t>(mask.tiles_x()));
    IRect sub = intersect(mask.tile_rect(tx, ty), r);
    const MaskTile *t = mask.tile(tx, ty);
    for (int y = sub.y; y < sub.bottom(); ++y) {
      std::uint8_t *o = dst + static_cast<std::size_t>(y - rect.y) * stride + static_cast<std::size_t>(sub.x - rect.x);
      if (t) {
        std::memcpy(o, mask_row(*t, sub.x - tx * kTileSize, y - ty * kTileSize), static_cast<std::size_t>(sub.w));
      } else {
        std::memset(o, null_value, static_cast<std::size_t>(sub.w));
      }
    }
  });
}

}
