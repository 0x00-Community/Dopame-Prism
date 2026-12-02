#include "harness.hpp"

#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/paint/brush.hpp"
#include "editor/operators/paint/flood.hpp"
#include "editor/operators/paint/gradient.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <random>
#include <vector>

using namespace editor;

namespace {

ThreadPool &pool() {
  static ThreadPool p(4);
  return p;
}

using Bytes = std::vector<std::uint8_t>;

Bytes dense(const Mask *m, int w, int h) {
  Bytes out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
  if (m) {
    read_selection(*m, {0, 0, w, h}, out.data(), static_cast<std::size_t>(w), pool());
  }
  return out;
}

Bytes dense(const Coverage &c) { return dense(&c.grid, c.grid.width(), c.grid.height()); }

int at(const Bytes &b, int w, int x, int y) { return b[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x]; }

SelectionPtr make_mask(int w, int h, const Bytes &bytes) {
  Mask m(w, h);
  for (int ty = 0; ty < m.tiles_y(); ++ty) {
    for (int tx = 0; tx < m.tiles_x(); ++tx) {
      IRect tr = m.tile_rect(tx, ty);
      auto tile = std::make_shared<MaskTile>();
      std::memset(tile->px, 0, kMaskTilePixels);
      for (int y = tr.y; y < tr.bottom(); ++y) {
        for (int x = tr.x; x < tr.right(); ++x) {
          tile->px[static_cast<std::size_t>(y - tr.y) * kTileSize + static_cast<std::size_t>(x - tr.x)] =
              bytes[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x];
        }
      }
      m.set_tile(tx, ty, finish_mask_tile(std::move(tile), {0, 0, tr.w, tr.h}));
    }
  }
  return m.empty() ? nullptr : std::make_shared<const Mask>(std::move(m));
}

SelectionShape rect_shape(double x, double y, double w, double h) {
  SelectionShape s;
  s.kind = ShapeKind::Rect;
  s.x = x;
  s.y = y;
  s.w = w;
  s.h = h;
  return s;
}

SelectionShape ellipse_shape(double x, double y, double w, double h) {
  SelectionShape s = rect_shape(x, y, w, h);
  s.kind = ShapeKind::Ellipse;
  return s;
}

SelectionPtr select(const SelectionShape &shape, int w, int h, bool aa = true, double feather = 0.0,
                    const Mask *existing = nullptr, SelectMode mode = SelectMode::Replace) {
  return apply_coverage(existing, rasterize_shape(shape, aa, w, h, pool()), feather, mode, pool());
}

int ellipse_count(const SelectionShape &e, int x, int y, int n) {
  double rx = e.w / 2.0;
  double ry = e.h / 2.0;
  double cx = e.x + rx;
  double cy = e.y + ry;
  int count = 0;
  for (int j = 0; j < n; ++j) {
    for (int i = 0; i < n; ++i) {
      double px = x + (i + 0.5) / n;
      double py = y + (j + 0.5) / n;
      double dx = (px - cx) / rx;
      double dy = (py - cy) / ry;
      count += dx * dx + dy * dy <= 1.0 ? 1 : 0;
    }
  }
  return count;
}

int winding(const std::vector<double> &pts, double px, double py) {
  int wn = 0;
  std::size_t n = pts.size() / 2;
  for (std::size_t i = 0; i < n; ++i) {
    std::size_t j = (i + 1) % n;
    double x0 = pts[i * 2];
    double y0 = pts[i * 2 + 1];
    double x1 = pts[j * 2];
    double y1 = pts[j * 2 + 1];
    if (y0 == y1) {
      continue;
    }
    double lo = std::min(y0, y1);
    double hi = std::max(y0, y1);
    if (py < lo || py >= hi) {
      continue;
    }
    double xc = x0 + (py - y0) * (x1 - x0) / (y1 - y0);
    if (xc > px) {
      wn += y1 > y0 ? 1 : -1;
    }
  }
  return wn;
}

int polygon_count(const std::vector<double> &pts, int x, int y, int n) {
  int count = 0;
  for (int j = 0; j < n; ++j) {
    for (int i = 0; i < n; ++i) {
      count += winding(pts, x + (i + 0.5) / n, y + (j + 0.5) / n) != 0 ? 1 : 0;
    }
  }
  return count;
}

std::uint8_t store(float v) { return quantize8(v); }

Bytes reference_blur(const std::vector<float> &c, int w, int h, double radius) {
  std::vector<float> wts = gaussian_weights(radius);
  int r = static_cast<int>(wts.size() / 2);
  std::vector<float> hpass(c.size(), 0.0f);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      float acc = 0.0f;
      for (int j = 0; j < static_cast<int>(wts.size()); ++j) {
        int xx = x - r + j;
        float v = xx < 0 || xx >= w ? 0.0f : c[static_cast<std::size_t>(y) * w + xx];
        acc = acc + wts[static_cast<std::size_t>(j)] * v;
      }
      hpass[static_cast<std::size_t>(y) * w + x] = acc;
    }
  }
  Bytes out(c.size());
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      float acc = 0.0f;
      for (int j = 0; j < static_cast<int>(wts.size()); ++j) {
        int yy = y - r + j;
        float v = yy < 0 || yy >= h ? 0.0f : hpass[static_cast<std::size_t>(yy) * w + x];
        acc = acc + wts[static_cast<std::size_t>(j)] * v;
      }
      out[static_cast<std::size_t>(y) * w + x] = store(acc);
    }
  }
  return out;
}

Raster from_pixels(int w, int h, const Bytes &data) {
  Raster r(w, h);
  write_pixels(r, 0, 0, data.data(), w, h, static_cast<std::size_t>(w) * 4, pool());
  return r;
}

Bytes dump(const Raster &r) {
  Bytes out(static_cast<std::size_t>(r.width()) * static_cast<std::size_t>(r.height()) * 4);
  read_pixels(r, r.canvas(), out.data(), static_cast<std::size_t>(r.width()) * 4, pool());
  return out;
}

Bytes solid(int w, int h, std::array<std::uint8_t, 4> c) {
  Bytes out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  for (std::size_t i = 0; i < out.size(); i += 4) {
    std::memcpy(out.data() + i, c.data(), 4);
  }
  return out;
}

struct HalfMask {
  int w = 600;
  int h = 560;
  Bytes bytes;
  SelectionPtr mask;
};

HalfMask half_mask() {
  HalfMask hm;
  hm.bytes.assign(static_cast<std::size_t>(hm.w) * hm.h, 0);
  for (int y = 0; y < hm.h; ++y) {
    for (int x = 0; x < hm.w; ++x) {
      std::uint8_t v = 0;
      if (y >= 20 && y < 540) {
        v = x < 100 ? 0 : (x < 200 ? 128 : 255);
      }
      hm.bytes[static_cast<std::size_t>(y) * hm.w + x] = v;
    }
  }
  hm.mask = make_mask(hm.w, hm.h, hm.bytes);
  return hm;
}

void check_masked_result(const Bytes &before, const Bytes &masked, const Bytes &unmasked, const HalfMask &hm,
                         const char *what) {
  int identical_outside = 0;
  int full_equal = 0;
  int bad = 0;
  for (int y = 0; y < hm.h; ++y) {
    for (int x = 0; x < hm.w; ++x) {
      std::size_t i = (static_cast<std::size_t>(y) * hm.w + x) * 4;
      std::uint8_t k = hm.bytes[static_cast<std::size_t>(y) * hm.w + x];
      if (k == 0) {
        identical_outside += std::memcmp(before.data() + i, masked.data() + i, 4) == 0 ? 1 : 0;
        bad += std::memcmp(before.data() + i, masked.data() + i, 4) != 0 ? 1 : 0;
      } else if (k == 255) {
        full_equal += std::memcmp(unmasked.data() + i, masked.data() + i, 4) == 0 ? 1 : 0;
        bad += std::memcmp(unmasked.data() + i, masked.data() + i, 4) != 0 ? 1 : 0;
      }
    }
  }
  if (bad != 0) {
    std::fprintf(stderr, "  %s: %d pixels differ outside / in the fully selected part\n", what, bad);
  }
  CHECK_EQ(bad, 0);
  CHECK(identical_outside > 0);
  CHECK(full_equal > 0);
}

}

TEST(selection_rect_and_all_golden) {
  SelectionPtr s = select(rect_shape(10.4, 20.6, 30.2, 9.8), 300, 300);
  REQUIRE(s != nullptr);
  CHECK(s->bounds() == (IRect{10, 21, 31, 9}));
  Bytes b = dense(s.get(), 300, 300);
  CHECK_EQ(at(b, 300, 10, 21), 255);
  CHECK_EQ(at(b, 300, 40, 29), 255);
  CHECK_EQ(at(b, 300, 9, 21), 0);
  CHECK_EQ(at(b, 300, 41, 21), 0);
  CHECK_EQ(at(b, 300, 10, 20), 0);
  CHECK_EQ(at(b, 300, 10, 30), 0);
  int total = 0;
  for (std::uint8_t v : b) {
    total += v == 255 ? 1 : 0;
  }
  CHECK_EQ(total, 31 * 9);
  CHECK(round_half_up(-1.5) == -1.0);
  CHECK(round_half_up(2.5) == 3.0);

  SelectionShape all;
  all.kind = ShapeKind::All;
  SelectionPtr a = select(all, 600, 300);
  REQUIRE(a != nullptr);
  CHECK(a->bounds() == (IRect{0, 0, 600, 300}));
  CHECK(a->tile_ptr(0, 0) == full_mask_tile());
  CHECK(a->tile_ptr(1, 0) == full_mask_tile());
  CHECK(a->tile_ptr(2, 0) != full_mask_tile());
  CHECK(a->full(2, 0));
  CHECK(a->full(0, 1));
  const MaskTile *edge = a->tile(2, 1);
  REQUIRE(edge != nullptr);
  CHECK_EQ(static_cast<int>(edge->px[0]), 255);
  CHECK_EQ(static_cast<int>(edge->px[87]), 255);
  CHECK_EQ(static_cast<int>(edge->px[88]), 0);
  CHECK_EQ(static_cast<int>(edge->px[43 * kTileSize]), 255);
  CHECK_EQ(static_cast<int>(edge->px[44 * kTileSize]), 0);
  CHECK(select(rect_shape(400, 400, 10, 10), 300, 300) == nullptr);
  CHECK(select(rect_shape(10, 10, 0.4, 5), 300, 300) == nullptr);
}

TEST(selection_ellipse_antialias_golden) {
  SelectionShape e = ellipse_shape(0, 0, 8, 8);
  SelectionPtr aa = select(e, 16, 16, true);
  REQUIRE(aa != nullptr);
  Bytes b = dense(aa.get(), 16, 16);
  CHECK_EQ(at(b, 16, 3, 3), 255);
  CHECK_EQ(at(b, 16, 0, 0), 0);
  CHECK_EQ(at(b, 16, 0, 2), 175);
  CHECK_EQ(at(b, 16, 2, 0), 175);
  CHECK_EQ(at(b, 16, 7, 2), 175);
  CHECK_EQ(at(b, 16, 2, 7), 175);
  CHECK_EQ(at(b, 16, 0, 5), 175);
  CHECK_EQ(at(b, 16, 0, 1), 48);
  CHECK_EQ(at(b, 16, 8, 3), 0);
  for (int y = 0; y < 8; ++y) {
    for (int x = 0; x < 8; ++x) {
      CHECK_EQ(at(b, 16, x, y), at(b, 16, 7 - x, y));
      CHECK_EQ(at(b, 16, x, y), at(b, 16, x, 7 - y));
      CHECK_EQ(at(b, 16, x, y), at(b, 16, y, x));
    }
  }
  SelectionPtr hard = select(e, 16, 16, false);
  Bytes hb = dense(hard.get(), 16, 16);
  CHECK_EQ(at(hb, 16, 0, 2), 255);
  CHECK_EQ(at(hb, 16, 0, 1), 0);
  CHECK_EQ(at(hb, 16, 3, 3), 255);

  const int w = 600;
  const int h = 520;
  SelectionShape big = ellipse_shape(13.3, -40.7, 511.9, 530.2);
  Coverage cov = rasterize_shape(big, true, w, h, pool());
  CHECK_EQ(cov.scale, 16);
  Bytes counts = dense(cov);
  Bytes mask = dense(apply_coverage(nullptr, cov, 0.0, SelectMode::Replace, pool()).get(), w, h);
  int mismatches = 0;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      int n = ellipse_count(big, x, y, 4);
      mismatches += at(counts, w, x, y) != n ? 1 : 0;
      mismatches += at(mask, w, x, y) != store(static_cast<float>(n) / 16.0f) ? 1 : 0;
    }
  }
  CHECK_EQ(mismatches, 0);
}

TEST(selection_polygon_nonzero_winding_matches_reference) {
  const int w = 530;
  const int h = 300;
  std::vector<double> star;
  for (int k = 0; k < 5; ++k) {
    const double pi = 3.14159265358979323846;
    double a = -pi / 2 + k * 4.0 * pi / 5.0;
    star.push_back(265.3 + 140.7 * std::cos(a));
    star.push_back(150.2 + 140.7 * std::sin(a));
  }
  SelectionShape s;
  s.kind = ShapeKind::Polygon;
  s.points = star;
  for (bool aa : {true, false}) {
    int n = aa ? 4 : 1;
    Coverage cov = rasterize_shape(s, aa, w, h, pool());
    Bytes got = dense(cov);
    int mismatches = 0;
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        int c = polygon_count(star, x, y, n);
        int expect = aa ? c : (c ? 255 : 0);
        mismatches += at(got, w, x, y) != expect ? 1 : 0;
      }
    }
    CHECK_EQ(mismatches, 0);
    CHECK_EQ(at(got, w, 265, 150), aa ? 16 : 255);
  }
  SelectionShape tri;
  tri.kind = ShapeKind::Polygon;
  tri.points = {-50.5, -20.25, 700.75, 130.5, 20.125, 400.0};
  Coverage cov = rasterize_shape(tri, true, w, h, pool());
  Bytes got = dense(cov);
  int mismatches = 0;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      mismatches += at(got, w, x, y) != polygon_count(tri.points, x, y, 4) ? 1 : 0;
    }
  }
  CHECK_EQ(mismatches, 0);
}

TEST(selection_feather_symmetry_and_reference) {
  SelectionPtr f = select(rect_shape(30, 30, 41, 41), 101, 101, true, 10.0);
  REQUIRE(f != nullptr);
  Bytes b = dense(f.get(), 101, 101);
  int asym = 0;
  for (int y = 0; y < 101; ++y) {
    for (int x = 0; x < 101; ++x) {
      int v = at(b, 101, x, y);
      asym += v != at(b, 101, 100 - x, y) ? 1 : 0;
      asym += v != at(b, 101, x, 100 - y) ? 1 : 0;
      asym += v != at(b, 101, y, x) ? 1 : 0;
    }
  }
  CHECK_EQ(asym, 0);
  CHECK_EQ(at(b, 101, 50, 50), 255);
  CHECK_EQ(at(b, 101, 0, 0), 0);
  CHECK(at(b, 101, 30, 50) > 128 && at(b, 101, 30, 50) < 140);
  CHECK(at(b, 101, 29, 50) > 115 && at(b, 101, 29, 50) < 128);
  CHECK(std::abs(at(b, 101, 29, 50) + at(b, 101, 30, 50) - 255) <= 1);
  IRect fb = f->bounds();
  CHECK(intersect(fb, {15, 15, 71, 71}) == fb);
  CHECK(intersect(fb, {30, 30, 41, 41}) == (IRect{30, 30, 41, 41}));

  std::vector<float> w = gaussian_weights(10.0);
  CHECK_EQ(w.size(), static_cast<std::size_t>(31));
  double sum = 0.0;
  for (float v : w) {
    sum += v;
  }
  CHECK_NEAR(sum, 1.0, 1e-6);
  CHECK(w[15] > w[14] && w[14] == w[16]);
  CHECK_EQ(gaussian_weights(1.0).size(), static_cast<std::size_t>(5));

  const int cw = 620;
  const int ch = 300;
  SelectionShape e = ellipse_shape(40.3, 20.1, 520.4, 210.7);
  Coverage cov = rasterize_shape(e, true, cw, ch, pool());
  Bytes counts = dense(cov);
  std::vector<float> c(counts.size());
  for (std::size_t i = 0; i < c.size(); ++i) {
    c[i] = static_cast<float>(counts[i]) / 16.0f;
  }
  for (double radius : {12.0, 40.0}) {
    Bytes ref = reference_blur(c, cw, ch, radius);
    Bytes got = dense(apply_coverage(nullptr, cov, radius, SelectMode::Replace, pool()).get(), cw, ch);
    int diff = 0;
    for (std::size_t i = 0; i < ref.size(); ++i) {
      diff += ref[i] != got[i] ? 1 : 0;
    }
    CHECK_EQ(diff, 0);
  }

  SelectionShape all;
  all.kind = ShapeKind::All;
  SelectionPtr every = select(all, 300, 300);
  SelectionPtr soft = feather_selection(*every, 20.0, pool());
  Bytes sb = dense(soft.get(), 300, 300);
  CHECK_EQ(at(sb, 300, 150, 150), 255);
  CHECK(at(sb, 300, 0, 0) < 80 && at(sb, 300, 0, 0) > 50);
  CHECK(at(sb, 300, 0, 150) > 120 && at(sb, 300, 0, 150) < 160);
  std::vector<float> ones(300 * 300, 1.0f);
  CHECK(sb == reference_blur(ones, 300, 300, 20.0));
}

TEST(selection_combine_modes) {
  const int w = 40;
  const int h = 20;
  SelectionPtr a = select(rect_shape(0, 0, 20, 10), w, h);
  auto row = [&](const SelectionPtr &s) {
    Bytes b = dense(s.get(), w, h);
    std::string out;
    for (int x = 0; x < w; x += 5) {
      out += at(b, w, x, 5) == 255 ? '#' : (at(b, w, x, 5) == 0 ? '.' : '?');
    }
    return out;
  };
  SelectionShape b = rect_shape(10, 0, 20, 10);
  CHECK_EQ(row(select(b, w, h, true, 0.0, a.get(), SelectMode::Replace)), std::string("..####.."));
  CHECK_EQ(row(select(b, w, h, true, 0.0, a.get(), SelectMode::Add)), std::string("######.."));
  CHECK_EQ(row(select(b, w, h, true, 0.0, a.get(), SelectMode::Subtract)), std::string("##......"));
  CHECK_EQ(row(select(b, w, h, true, 0.0, a.get(), SelectMode::Intersect)), std::string("..##...."));
  CHECK(select(b, w, h, true, 0.0, nullptr, SelectMode::Subtract) == nullptr);
  CHECK(select(b, w, h, true, 0.0, nullptr, SelectMode::Intersect) == nullptr);
  CHECK(select(rect_shape(0, 0, 40, 20), w, h, true, 0.0, a.get(), SelectMode::Subtract) == nullptr);
  CHECK(select(rect_shape(30, 15, 5, 5), w, h, true, 0.0, a.get(), SelectMode::Intersect) == nullptr);
  SelectionPtr same = select(rect_shape(100, 100, 5, 5), w, h, true, 0.0, a.get(), SelectMode::Add);
  CHECK(same_selection(same.get(), a.get()));

  const int cw = 300;
  const int ch = 270;
  SelectionPtr existing = select(ellipse_shape(20.2, 10.7, 200.3, 230.9), cw, ch);
  Bytes eb = dense(existing.get(), cw, ch);
  SelectionShape next = ellipse_shape(110.6, 60.4, 170.1, 190.2);
  Bytes cnt = dense(rasterize_shape(next, true, cw, ch, pool()));
  for (SelectMode mode : {SelectMode::Replace, SelectMode::Add, SelectMode::Subtract, SelectMode::Intersect}) {
    Bytes got = dense(select(next, cw, ch, true, 0.0, existing.get(), mode).get(), cw, ch);
    int bad = 0;
    for (std::size_t i = 0; i < got.size(); ++i) {
      float e = unorm8(eb[i]);
      float c = static_cast<float>(cnt[i]) / 16.0f;
      float v = mode == SelectMode::Replace    ? c
                : mode == SelectMode::Add      ? std::max(e, c)
                : mode == SelectMode::Subtract ? std::min(e, 1.0f - c)
                                               : std::min(e, c);
      bad += got[i] != quantize8(v) ? 1 : 0;
    }
    CHECK_EQ(bad, 0);
  }
  Bytes inter = dense(select(next, cw, ch, true, 0.0, existing.get(), SelectMode::Intersect).get(), cw, ch);
  bool fractional = false;
  for (std::uint8_t v : inter) {
    fractional = fractional || (v > 0 && v < 255);
  }
  CHECK(fractional);
}

TEST(selection_wand_contiguous_and_global) {
  const int w = 400;
  const int h = 300;
  Bytes px = solid(w, h, {255, 255, 255, 255});
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      bool red = (x >= 20 && x < 120 && y >= 20 && y < 120) || (x >= 250 && x < 380 && y >= 200 && y < 290);
      if (red) {
        std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
        p[0] = 250;
        p[1] = 10;
        p[2] = 10;
      }
    }
  }
  px[(static_cast<std::size_t>(50) * w + 50) * 4 + 1] = 40;
  Raster layer = from_pixels(w, h, px);
  FloodParams p;
  p.x = 30;
  p.y = 30;
  p.tolerance = 0;
  p.contiguous = true;
  Coverage c1{flood_select(layer, p, nullptr, pool()), 255};
  SelectionPtr s1 = apply_coverage(nullptr, c1, 0.0, SelectMode::Replace, pool());
  REQUIRE(s1 != nullptr);
  CHECK(s1->bounds() == (IRect{20, 20, 100, 100}));
  CHECK_EQ(static_cast<int>(s1->at(50, 50)), 0);
  CHECK_EQ(static_cast<int>(s1->at(51, 50)), 255);
  CHECK_EQ(static_cast<int>(s1->at(300, 250)), 0);
  p.tolerance = 30;
  Coverage c2{flood_select(layer, p, nullptr, pool()), 255};
  CHECK_EQ(static_cast<int>(apply_coverage(nullptr, c2, 0.0, SelectMode::Replace, pool())->at(50, 50)), 255);
  p.contiguous = false;
  Coverage c3{flood_select(layer, p, nullptr, pool()), 255};
  SelectionPtr s3 = apply_coverage(nullptr, c3, 0.0, SelectMode::Replace, pool());
  CHECK(s3->bounds() == (IRect{20, 20, 360, 270}));
  CHECK_EQ(static_cast<int>(s3->at(300, 250)), 255);
  CHECK_EQ(static_cast<int>(s3->at(200, 150)), 0);
  p.x = 5;
  p.y = 5;
  p.contiguous = true;
  Coverage c4{flood_select(layer, p, nullptr, pool()), 255};
  SelectionPtr s4 = apply_coverage(s1.get(), c4, 0.0, SelectMode::Add, pool());
  int selected = 0;
  Bytes b4 = dense(s4.get(), w, h);
  for (std::uint8_t v : b4) {
    selected += v == 255 ? 1 : 0;
  }
  CHECK_EQ(selected, w * h - 130 * 90 - 1);
  CHECK(s4->tile_ptr(0, 0) != nullptr);
}

TEST(selection_invert_translate_from_alpha) {
  const int w = 600;
  const int h = 300;
  SelectionPtr all = invert_selection(nullptr, w, h, pool());
  REQUIRE(all != nullptr);
  CHECK(all->bounds() == (IRect{0, 0, w, h}));
  CHECK(all->tile_ptr(0, 0) == full_mask_tile());
  CHECK(invert_selection(all.get(), w, h, pool()) == nullptr);
  SelectionPtr e = select(ellipse_shape(100.5, 30.25, 300.5, 200.75), w, h);
  Bytes eb = dense(e.get(), w, h);
  SelectionPtr inv = invert_selection(e.get(), w, h, pool());
  Bytes ib = dense(inv.get(), w, h);
  int bad = 0;
  for (std::size_t i = 0; i < eb.size(); ++i) {
    bad += ib[i] != 255 - eb[i] ? 1 : 0;
  }
  CHECK_EQ(bad, 0);
  CHECK(dense(invert_selection(inv.get(), w, h, pool()).get(), w, h) == eb);

  for (auto d : std::vector<std::pair<int, int>>{{5, -3}, {-130, 77}, {256, 0}, {0, 256}, {-256, -256}, {700, 0}}) {
    SelectionPtr t = translate_selection(*e, d.first, d.second, pool());
    Bytes tb = dense(t.get(), w, h);
    int wrong = 0;
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        int sx = x - d.first;
        int sy = y - d.second;
        int expect = sx >= 0 && sy >= 0 && sx < w && sy < h ? at(eb, w, sx, sy) : 0;
        wrong += at(tb, w, x, y) != expect ? 1 : 0;
      }
    }
    CHECK_EQ(wrong, 0);
  }
  SelectionPtr shifted = translate_selection(*all, 256, 0, pool());
  CHECK(shifted->tile_ptr(1, 0) == all->tile_ptr(0, 0));
  CHECK(shifted->bounds() == (IRect{256, 0, 344, 300}));

  Bytes px(static_cast<std::size_t>(w) * h * 4, 0);
  std::mt19937 rng(5);
  for (int y = 40; y < 280; ++y) {
    for (int x = 200; x < 520; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      p[0] = 200;
      p[3] = static_cast<std::uint8_t>(rng() % 256);
    }
  }
  Raster layer = from_pixels(w, h, px);
  SelectionPtr alpha = apply_coverage(nullptr, alpha_coverage(layer, pool()), 0.0, SelectMode::Replace, pool());
  Bytes ab = dense(alpha.get(), w, h);
  int mism = 0;
  for (std::size_t i = 0; i < ab.size(); ++i) {
    mism += ab[i] != px[i * 4 + 3] ? 1 : 0;
  }
  CHECK_EQ(mism, 0);
}

TEST(selection_masks_brush_with_half_coverage) {
  HalfMask hm = half_mask();
  Bytes base = solid(hm.w, hm.h, {255, 255, 255, 255});
  base[(static_cast<std::size_t>(150) * hm.w + 50) * 4 + 3] = 0;
  Raster before = from_pixels(hm.w, hm.h, base);
  StrokeParams p;
  p.color = {{0, 0, 0}};
  p.size = 1000;
  p.hardness = 1.0f;
  p.dabs = {350.0f, 280.0f};
  Raster masked = before;
  Raster unmasked = before;
  IRect r = apply_stroke(masked, p, pool(), hm.mask.get());
  apply_stroke(unmasked, p, pool());
  CHECK(r == (IRect{100, 20, 500, 520}));
  Bytes mb = dump(masked);
  check_masked_result(base, mb, dump(unmasked), hm, "brush");
  const std::uint8_t *half = mb.data() + (static_cast<std::size_t>(100) * hm.w + 150) * 4;
  CHECK_EQ(static_cast<int>(half[0]), 127);
  CHECK_EQ(static_cast<int>(half[3]), 255);
  const std::uint8_t *full = mb.data() + (static_cast<std::size_t>(100) * hm.w + 250) * 4;
  CHECK_EQ(static_cast<int>(full[0]), 0);
  CHECK(hm.mask->full(1, 1));

  Raster erased = before;
  p.eraser = true;
  apply_stroke(erased, p, pool(), hm.mask.get());
  const std::uint8_t *ehalf = erased.pixel(150, 100);
  CHECK_EQ(static_cast<int>(ehalf[3]), 127);
  CHECK_EQ(static_cast<int>(ehalf[0]), 255);

  std::mt19937 rng(11);
  const int w = hm.w;
  const int h = hm.h;
  Bytes noise(static_cast<std::size_t>(w) * h * 4);
  for (auto &v : noise) {
    v = static_cast<std::uint8_t>(rng() % 256);
  }
  Bytes km(static_cast<std::size_t>(w) * h);
  for (auto &v : km) {
    v = static_cast<std::uint8_t>(rng() % 3 == 0 ? 0 : rng() % 256);
  }
  SelectionPtr rmask = make_mask(w, h, km);
  StrokeParams q;
  q.color = {{30, 200, 90}};
  q.size = 70;
  q.hardness = 0.4f;
  q.opacity = 0.8f;
  q.flow = 0.6f;
  for (int i = 0; i < 12; ++i) {
    q.dabs.push_back(static_cast<float>(rng() % 6000) / 10.0f);
    q.dabs.push_back(static_cast<float>(rng() % 5600) / 10.0f);
  }
  Raster layer = from_pixels(w, h, noise);
  apply_stroke(layer, q, pool(), rmask.get());
  Bytes got = dump(layer);
  float r0 = brush_radius(q.size);
  float inner = brush_inner(r0, q.hardness);
  float color[3] = {unorm8(30), unorm8(200), unorm8(90)};
  int wrong = 0;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      float prod = 1.0f;
      for (std::size_t i = 0; i < q.dabs.size(); i += 2) {
        float dx = (static_cast<float>(x) + 0.5f) - q.dabs[i];
        float dy = (static_cast<float>(y) + 0.5f) - q.dabs[i + 1];
        float d = std::sqrt(dx * dx + dy * dy) / r0;
        prod = prod * (1.0f - q.flow * brush_falloff(d, inner));
      }
      float s = (1.0f - prod) * q.opacity * unorm8(km[static_cast<std::size_t>(y) * w + x]);
      std::uint8_t expect[4];
      const std::uint8_t *src = noise.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      std::memcpy(expect, src, 4);
      if (s != 0.0f) {
        float al = unorm8(src[3]);
        float a = s + al * (1.0f - s);
        for (int c = 0; c < 3; ++c) {
          float v = a > 0.0f ? (color[c] * s + unorm8(src[c]) * al * (1.0f - s)) / a : 0.0f;
          expect[c] = quantize8(v);
        }
        expect[3] = quantize8(a);
      }
      wrong += std::memcmp(expect, got.data() + (static_cast<std::size_t>(y) * w + x) * 4, 4) != 0 ? 1 : 0;
    }
  }
  CHECK_EQ(wrong, 0);
}

TEST(selection_masks_fill_clear_gradient_flood) {
  HalfMask hm = half_mask();
  Bytes white = solid(hm.w, hm.h, {255, 255, 255, 255});
  white[(static_cast<std::size_t>(150) * hm.w + 50) * 4 + 3] = 0;
  Raster before = from_pixels(hm.w, hm.h, white);
  const Rgba8 black{{0, 0, 0, 255}};

  Raster f1 = before;
  Raster f2 = before;
  IRect fr = fill_over(f1, before.canvas(), black, pool(), hm.mask.get());
  fill_over(f2, before.canvas(), black, pool());
  CHECK(fr == (IRect{100, 20, 500, 520}));
  check_masked_result(white, dump(f1), dump(f2), hm, "fill.apply");
  CHECK_EQ(static_cast<int>(f1.pixel(150, 100)[0]), 127);
  Raster empty(hm.w, hm.h);
  fill_over(empty, empty.canvas(), {{255, 0, 0, 255}}, pool(), hm.mask.get());
  CHECK((std::array<int, 4>{empty.pixel(150, 100)[0], empty.pixel(150, 100)[1], empty.pixel(150, 100)[2],
                            empty.pixel(150, 100)[3]} == std::array<int, 4>{255, 0, 0, 128}));
  const std::uint8_t *untouched = empty.pixel(50, 100);
  CHECK(untouched == nullptr || (untouched[0] == 0 && untouched[3] == 0));
  CHECK_EQ(static_cast<int>(empty.pixel(250, 100)[3]), 255);

  Raster c1 = before;
  Raster c2 = before;
  IRect cr = clear_pixels(c1, before.canvas(), pool(), hm.mask.get());
  clear_pixels(c2, before.canvas(), pool());
  CHECK(cr == (IRect{100, 20, 500, 520}));
  Bytes cb = dump(c1);
  const std::uint8_t *ch = c1.pixel(150, 100);
  CHECK((std::array<int, 4>{ch[0], ch[1], ch[2], ch[3]} == std::array<int, 4>{255, 255, 255, 127}));
  const std::uint8_t *cf = c1.pixel(250, 100);
  CHECK((std::array<int, 4>{cf[0], cf[1], cf[2], cf[3]} == std::array<int, 4>{255, 255, 255, 0}));
  int outside = 0;
  for (int y = 0; y < hm.h; ++y) {
    for (int x = 0; x < hm.w; ++x) {
      if (hm.bytes[static_cast<std::size_t>(y) * hm.w + x] == 0) {
        std::size_t i = (static_cast<std::size_t>(y) * hm.w + x) * 4;
        outside += std::memcmp(cb.data() + i, white.data() + i, 4) != 0 ? 1 : 0;
      }
    }
  }
  CHECK_EQ(outside, 0);

  GradientParams g;
  g.x0 = 0.0f;
  g.y0 = 0.0f;
  g.x1 = 300.0f;
  g.y1 = 0.0f;
  g.from = black;
  g.to = black;
  Raster g1 = before;
  Raster g2 = before;
  IRect gr = apply_gradient(g1, g, pool(), hm.mask.get());
  apply_gradient(g2, g, pool());
  CHECK(gr == (IRect{100, 20, 500, 520}));
  check_masked_result(white, dump(g1), dump(g2), hm, "gradient.apply");
  CHECK_EQ(static_cast<int>(g1.pixel(150, 100)[0]), 127);
  g.to = {{255, 255, 255, 255}};
  g.opacity = 0.7f;
  Raster g3 = before;
  Raster g4 = before;
  apply_gradient(g3, g, pool(), hm.mask.get());
  apply_gradient(g4, g, pool());
  check_masked_result(white, dump(g3), dump(g4), hm, "gradient.apply 0.7");

  FloodParams fp;
  fp.x = 10;
  fp.y = 10;
  fp.color = black;
  fp.tolerance = 0;
  Raster l1 = before;
  Raster l2 = before;
  IRect lr = flood_fill(l1, fp, nullptr, pool(), hm.mask.get());
  flood_fill(l2, fp, nullptr, pool());
  CHECK(lr == (IRect{100, 20, 500, 520}));
  check_masked_result(white, dump(l1), dump(l2), hm, "fill.flood");
  CHECK_EQ(static_cast<int>(l1.pixel(150, 100)[0]), 127);
  fp.color = {{0, 0, 255, 128}};
  fp.contiguous = false;
  Raster l3 = before;
  Raster l4 = before;
  flood_fill(l3, fp, nullptr, pool(), hm.mask.get());
  flood_fill(l4, fp, nullptr, pool());
  check_masked_result(white, dump(l3), dump(l4), hm, "fill.flood translucent global");
  const std::uint8_t *lh = l3.pixel(150, 100);
  float as = unorm8(128) * unorm8(128);
  float ao = as + 1.0f * (1.0f - as);
  CHECK_EQ(static_cast<int>(lh[2]), static_cast<int>(quantize8((as * 1.0f + 1.0f * 1.0f * (1.0f - as)) / ao)));
  CHECK_EQ(static_cast<int>(lh[0]), static_cast<int>(quantize8((as * 0.0f + 1.0f * 1.0f * (1.0f - as)) / ao)));

  Raster shared(512, 512);
  fill_raw(shared, {{255, 255, 255, 255}});
  SelectionPtr none_here = select(rect_shape(300, 300, 50, 50), 512, 512);
  Raster sf = shared;
  fp.color = black;
  fp.contiguous = true;
  flood_fill(sf, fp, nullptr, pool(), none_here.get());
  CHECK(sf.shares_tile(shared, 0, 0));
  CHECK(!sf.shares_tile(shared, 1, 1));
  CHECK_EQ(static_cast<int>(sf.pixel(320, 320)[0]), 0);
  CHECK_EQ(static_cast<int>(sf.pixel(290, 320)[0]), 255);
}
