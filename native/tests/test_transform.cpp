#include "harness.hpp"
#include "service_env.hpp"

#include "editor/blend.hpp"
#include "editor/raster_ops.hpp"
#include "editor/resize.hpp"
#include "editor/thread_pool.hpp"
#include "editor/transform.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>

using namespace editor;

namespace {

ThreadPool &pool() {
  static ThreadPool p(4);
  return p;
}

using Px = std::array<int, 4>;

Px px(const Raster &r, int x, int y) {
  const std::uint8_t *p = r.pixel(x, y);
  if (!p) {
    return {0, 0, 0, 0};
  }
  return {p[0], p[1], p[2], p[3]};
}

Raster with_block(int cw, int ch, int x, int y, int w, int h, const std::vector<std::uint8_t> &data) {
  Raster r(cw, ch);
  write_pixels(r, x, y, data.data(), w, h, static_cast<std::size_t>(w) * 4, pool());
  return r;
}

std::vector<std::uint8_t> dump(const Raster &r) {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(r.width()) * static_cast<std::size_t>(r.height()) * 4);
  read_pixels(r, r.canvas(), out.data(), static_cast<std::size_t>(r.width()) * 4, pool());
  return out;
}

std::vector<std::uint8_t> random_pixels(int w, int h, unsigned seed) {
  std::mt19937 rng(seed);
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  for (std::size_t i = 0; i < px.size(); i += 4) {
    for (int c = 0; c < 3; ++c) {
      px[i + static_cast<std::size_t>(c)] = static_cast<std::uint8_t>(rng() % 256);
    }
    px[i + 3] = static_cast<std::uint8_t>(rng() % 4 == 0 ? 0 : rng() % 256);
  }
  return px;
}

Affine rotation(double degrees, double scale, double cx, double cy, double tx, double ty) {
  const double r = degrees * 3.14159265358979323846 / 180.0;
  Affine m;
  m.a = std::cos(r) * scale;
  m.b = std::sin(r) * scale;
  m.c = -std::sin(r) * scale;
  m.d = std::cos(r) * scale;
  m.e = tx - (m.a * cx + m.c * cy);
  m.f = ty - (m.b * cx + m.d * cy);
  return m;
}

std::vector<std::uint8_t> naive_transform(const Raster &src, const Affine &m, Resample mode) {
  const int w = src.width();
  const int h = src.height();
  std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 0);
  const double det = m.a * m.d - m.b * m.c;
  const double ixx = m.d / det;
  const double ixy = -m.c / det;
  const double iyx = -m.b / det;
  const double iyy = m.a / det;
  const double kx0 = std::sqrt(ixx * ixx + ixy * ixy);
  const double ky0 = std::sqrt(iyx * iyx + iyy * iyy);
  const double kx = kx0 > 2.0 ? kx0 : 1.0;
  const double ky = ky0 > 2.0 ? ky0 : 1.0;
  const double base = mode == Resample::Bicubic ? 2.0 : 1.0;
  auto q8 = [](double v) { return static_cast<int>(std::floor(std::clamp(v, 0.0, 1.0) * 255.0 + 0.5)); };
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const double px0 = x + 0.5 - m.e;
      const double py0 = y + 0.5 - m.f;
      const double sx = ixx * px0 + ixy * py0 - 0.5;
      const double sy = iyx * px0 + iyy * py0 - 0.5;
      double acc[4] = {0, 0, 0, 0};
      double sumx = 0.0;
      double sumy = 0.0;
      const int i0 = static_cast<int>(std::ceil(sx - base * kx));
      const int i1 = static_cast<int>(std::floor(sx + base * kx));
      const int j0 = static_cast<int>(std::ceil(sy - base * ky));
      const int j1 = static_cast<int>(std::floor(sy + base * ky));
      for (int i = i0; i <= i1; ++i) {
        sumx += resample_kernel(mode, (i - sx) / kx);
      }
      for (int j = j0; j <= j1; ++j) {
        double wy = resample_kernel(mode, (j - sy) / ky);
        sumy += wy;
        if (j < 0 || j >= h) {
          continue;
        }
        for (int i = std::max(i0, 0); i <= std::min(i1, w - 1); ++i) {
          const std::uint8_t *p = src.pixel(i, j);
          if (!p) {
            continue;
          }
          double wgt = wy * resample_kernel(mode, (i - sx) / kx);
          double a = p[3] / 255.0;
          acc[0] += wgt * p[0] / 255.0 * a;
          acc[1] += wgt * p[1] / 255.0 * a;
          acc[2] += wgt * p[2] / 255.0 * a;
          acc[3] += wgt * a;
        }
      }
      const double a = acc[3] / (sumx * sumy);
      std::uint8_t *o = out.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      if (a > 0.0 && q8(a) > 0) {
        o[0] = static_cast<std::uint8_t>(q8(acc[0] / acc[3]));
        o[1] = static_cast<std::uint8_t>(q8(acc[1] / acc[3]));
        o[2] = static_cast<std::uint8_t>(q8(acc[2] / acc[3]));
        o[3] = static_cast<std::uint8_t>(q8(a));
      }
    }
  }
  return out;
}

int max_diff(const std::vector<std::uint8_t> &a, const std::vector<std::uint8_t> &b) {
  int d = a.size() == b.size() ? 0 : 999;
  for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
    d = std::max(d, std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])));
  }
  return d;
}

}

TEST(transform_inverse_and_widening) {
  CHECK(affine_singular({1, 2, 2, 4, 0, 0}));
  CHECK(affine_singular({1e-5, 0, 0, 1e-5, 0, 0}));
  CHECK(!affine_singular({1e-3, 0, 0, 1e-3, 0, 0}));
  InverseAffine half = invert_affine({0.5, 0, 0, 0.5, 10, 20});
  CHECK_EQ(half.xx, 2.0);
  CHECK_EQ(half.tx, -20.0);
  CHECK_EQ(half.widen_x, 1.0);
  InverseAffine quarter = invert_affine({0.25, 0, 0, 0.5, 0, 0});
  CHECK_EQ(quarter.widen_x, 4.0);
  CHECK_EQ(quarter.widen_y, 1.0);
  InverseAffine rot = invert_affine(rotation(37, 0.2, 0, 0, 0, 0));
  CHECK_NEAR(rot.widen_x, 5.0, 1e-9);
  CHECK_NEAR(rot.widen_y, 5.0, 1e-9);
}

TEST(transform_rotate_90_exact) {
  std::vector<std::uint8_t> src;
  for (int i = 0; i < 6; ++i) {
    src.insert(src.end(), {static_cast<std::uint8_t>(10 + 40 * i), static_cast<std::uint8_t>(200 - 30 * i), 7,
                           static_cast<std::uint8_t>(i == 4 ? 128 : 255)});
  }
  Raster r = with_block(8, 8, 0, 0, 3, 2, src);
  Affine m{0, 1, -1, 0, 2, 0};
  for (Resample mode : {Resample::Nearest, Resample::Bilinear, Resample::Bicubic}) {
    Raster out = transform_raster(r, m, mode, pool());
    bool exact = true;
    for (int y = 0; y < 8; ++y) {
      for (int x = 0; x < 8; ++x) {
        Px want{0, 0, 0, 0};
        int sx = y;
        int sy = 1 - x;
        if (sx >= 0 && sx < 3 && sy >= 0 && sy < 2) {
          const std::uint8_t *p = src.data() + (static_cast<std::size_t>(sy) * 3 + sx) * 4;
          want = {p[0], p[1], p[2], p[3]};
        }
        exact = exact && px(out, x, y) == want;
      }
    }
    CHECK(exact);
    CHECK(out.bounds() == (IRect{0, 0, 2, 3}));
  }
}

TEST(transform_scale_2x_bilinear_golden) {
  std::vector<std::uint8_t> src = {0, 0, 100, 255, 255, 0, 100, 255, 0, 255, 100, 255, 255, 255, 100, 255};
  Raster out = transform_raster(with_block(8, 8, 0, 0, 2, 2, src), {2, 0, 0, 2, 0, 0}, Resample::Bilinear, pool());
  const int ramp[5] = {0, 64, 191, 255, 255};
  const float cover[5] = {0.75f, 1.0f, 1.0f, 0.75f, 0.25f};
  for (int y = 0; y < 8; ++y) {
    for (int x = 0; x < 8; ++x) {
      Px p = px(out, x, y);
      if (x > 4 || y > 4) {
        CHECK(p == (Px{0, 0, 0, 0}));
        continue;
      }
      CHECK_EQ(p[0], ramp[x]);
      CHECK_EQ(p[1], ramp[y]);
      CHECK_EQ(p[2], 100);
      CHECK_EQ(p[3], static_cast<int>(quantize8(cover[x] * cover[y])));
    }
  }
  CHECK_EQ(px(out, 0, 0)[3], 143);
  CHECK_EQ(px(out, 4, 4)[3], 16);
  CHECK(out.bounds() == (IRect{0, 0, 5, 5}));
}

TEST(transform_matches_naive_reference) {
  struct Case {
    Affine m;
    Resample mode;
  };
  const Case cases[] = {
      {rotation(30, 1.0, 150, 135, 260, 250), Resample::Bilinear},
      {rotation(30, 1.0, 150, 135, 260, 250), Resample::Bicubic},
      {rotation(-20, 0.3, 150, 135, 200, 200), Resample::Bicubic},
      {rotation(73, 1.7, 150, 135, 250, 240), Resample::Bicubic},
      {{1.0, 0.0, 0.6, 0.9, 40.5, 30.25}, Resample::Bilinear},
      {{0.11, 0.0, 0.0, 1.3, 7.0, 3.0}, Resample::Bilinear},
      {rotation(30, 1.0, 150, 135, 260, 250), Resample::Nearest},
  };
  Raster src = with_block(520, 500, 40, 30, 300, 270, random_pixels(300, 270, 5));
  for (const Case &k : cases) {
    Raster out = transform_raster(src, k.m, k.mode, pool());
    std::vector<std::uint8_t> want;
    if (k.mode == Resample::Nearest) {
      want.assign(static_cast<std::size_t>(520) * 500 * 4, 0);
      InverseAffine inv = invert_affine(k.m);
      for (int y = 0; y < 500; ++y) {
        for (int x = 0; x < 520; ++x) {
          double qx = inv.xx * (x + 0.5) + inv.xy * (y + 0.5) + inv.tx;
          double qy = inv.yx * (x + 0.5) + inv.yy * (y + 0.5) + inv.ty;
          int ix = static_cast<int>(std::floor(qx));
          int iy = static_cast<int>(std::floor(qy));
          if (ix < 0 || iy < 0 || ix >= 520 || iy >= 500) {
            continue;
          }
          const std::uint8_t *p = src.pixel(ix, iy);
          if (p && p[3] != 0) {
            std::copy(p, p + 4,
                      want.begin() + static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y) * 520 + x) * 4));
          }
        }
      }
      CHECK(dump(out) == want);
    } else {
      CHECK(max_diff(dump(out), naive_transform(src, k.m, k.mode)) <= 1);
    }
  }
}

TEST(transform_downscale_antialias) {
  std::vector<std::uint8_t> checker(64 * 64 * 4);
  for (int y = 0; y < 64; ++y) {
    for (int x = 0; x < 64; ++x) {
      std::uint8_t v = (x + y) % 2 ? 255 : 0;
      std::uint8_t *p = checker.data() + (static_cast<std::size_t>(y) * 64 + x) * 4;
      p[0] = p[1] = p[2] = v;
      p[3] = 255;
    }
  }
  Raster src = with_block(64, 64, 0, 0, 64, 64, checker);
  for (Resample mode : {Resample::Bilinear, Resample::Bicubic}) {
    Raster r = transform_raster(src, {0.25, 0, 0, 0.25, 0, 0}, mode, pool());
    for (int y = 3; y <= 12; ++y) {
      for (int x = 3; x <= 12; ++x) {
        Px p = px(r, x, y);
        CHECK(std::abs(p[0] - 128) <= 1);
        CHECK_EQ(p[3], 255);
      }
    }
    CHECK(px(r, 17, 3)[3] == 0);
  }
  Raster n = transform_raster(src, {0.25, 0, 0, 0.25, 0, 0}, Resample::Nearest, pool());
  int first = px(n, 0, 0)[0];
  bool flat = true;
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 16; ++x) {
      flat = flat && px(n, x, y)[0] == first;
    }
  }
  CHECK(flat);
}

TEST(transform_drops_offcanvas_and_empty) {
  Raster src = with_block(300, 300, 10, 10, 20, 20, std::vector<std::uint8_t>(20 * 20 * 4, 200));
  Raster gone = transform_raster(src, {1.5, 0, 0, 1.5, 1000.25, 0}, Resample::Bicubic, pool());
  CHECK(gone.bounds().empty());
  Raster empty(300, 300);
  CHECK(transform_raster(empty, rotation(10, 1, 0, 0, 0, 0), Resample::Bilinear, pool()).bounds().empty());
  Raster big(600, 600);
  fill_raw(big, {{255, 255, 255, 255}});
  Raster shrunk = transform_raster(big, {0.001, 0, 0, 0.001, 100, 100}, Resample::Bilinear, pool());
  Px p = px(shrunk, 100, 100);
  CHECK_EQ(p[0], 255);
  CHECK(p[3] > 0);
  CHECK(shrunk.bounds().w <= 4);
}

namespace {

// The projective map taking the four points `s` to `d` (8x8 Gaussian elimination).
Projective homography(const double s[8], const double d[8]) {
  double a[8][9] = {};
  for (int i = 0; i < 4; ++i) {
    const double x = s[i * 2];
    const double y = s[i * 2 + 1];
    const double u = d[i * 2];
    const double v = d[i * 2 + 1];
    const double r0[9] = {x, y, 1, 0, 0, 0, -u * x, -u * y, u};
    const double r1[9] = {0, 0, 0, x, y, 1, -v * x, -v * y, v};
    std::copy(r0, r0 + 9, a[i * 2]);
    std::copy(r1, r1 + 9, a[i * 2 + 1]);
  }
  for (int c = 0; c < 8; ++c) {
    int p = c;
    for (int r = c + 1; r < 8; ++r) {
      if (std::fabs(a[r][c]) > std::fabs(a[p][c])) {
        p = r;
      }
    }
    std::swap(a[c], a[p]);
    for (int r = 0; r < 8; ++r) {
      if (r != c) {
        const double f = a[r][c] / a[c][c];
        for (int k = c; k < 9; ++k) {
          a[r][k] -= f * a[c][k];
        }
      }
    }
  }
  Projective h;
  for (int i = 0; i < 8; ++i) {
    h.m[i] = a[i][8] / a[i][i];
  }
  h.m[8] = 1.0;
  return h;
}

} // namespace

// An affine map written as a projective one resamples bit-identically.
TEST(transform_projective_affine_matches) {
  Raster src = with_block(400, 300, 50, 40, 160, 120, random_pixels(160, 120, 11));
  for (Resample mode : {Resample::Bilinear, Resample::Bicubic, Resample::Nearest}) {
    for (double scale : {1.3, 0.35}) {
      const Affine m = rotation(17, scale, 130, 100, 20.25, -7.5);
      Projective h;
      const double v[9] = {m.a, m.c, m.e, m.b, m.d, m.f, 0.0, 0.0, 1.0};
      std::copy(v, v + 9, h.m);
      const std::vector<std::uint8_t> a = dump(transform_raster(src, m, mode, pool()));
      const std::vector<std::uint8_t> b = dump(transform_raster_projective(src, h, mode, pool()));
      int worst = 0;
      for (std::size_t i = 0; i < a.size(); ++i) {
        worst = std::max(worst, std::abs(a[i] - b[i]));
      }
      // Magnified: the same fixed taps (identical); minified: the widening is the
      // per-block Jacobian, equal to the affine one here.
      CHECK(worst <= 1);
    }
  }
}

// Perspective: a square onto a trapezoid (Photoshop's Perspective drag).
TEST(transform_projective_trapezoid) {
  Raster src = with_block(100, 100, 20, 20, 60, 60, std::vector<std::uint8_t>(60 * 60 * 4, 255));
  const double s[8] = {20, 20, 80, 20, 80, 80, 20, 80};
  const double d[8] = {35, 20, 65, 20, 90, 80, 10, 80};
  const Projective h = homography(s, d);
  CHECK(!projective_singular(h));
  Raster out = transform_raster_projective(src, h, Resample::Bilinear, pool());
  CHECK_EQ(px(out, 50, 50)[3], 255);
  CHECK_EQ(px(out, 37, 22)[3], 255); // just inside the narrowed top-left corner
  CHECK_EQ(px(out, 25, 25)[3], 0);   // outside it
  CHECK_EQ(px(out, 12, 78)[3], 255); // the widened bottom-left corner
  CHECK_EQ(px(out, 85, 30)[3], 0);
  CHECK_EQ(px(out, 50, 85)[3], 0);
  const IRect b = out.bounds();
  CHECK(b.x >= 9 && b.x <= 11);
  CHECK(b.right() >= 89 && b.right() <= 91);
  CHECK(b.y >= 19 && b.y <= 21);
  CHECK(b.bottom() >= 79 && b.bottom() <= 81);
  // The inverse maps the destination corners back.
  const Projective inv = invert_projective(h);
  const double w = inv.m[6] * 90 + inv.m[7] * 80 + inv.m[8];
  CHECK(std::fabs((inv.m[0] * 90 + inv.m[1] * 80 + inv.m[2]) / w - 80) < 1e-6);
  CHECK(std::fabs((inv.m[3] * 90 + inv.m[4] * 80 + inv.m[5]) / w - 80) < 1e-6);
}

// A map whose horizon crosses the canvas draws only in front of it, without hanging.
TEST(transform_projective_horizon) {
  Raster src(200, 200);
  fill_raw(src, {{0, 128, 255, 255}});
  Projective h;
  const double v[9] = {1, 0, 0, 0, 1, 0, -0.008, 0, 1};
  std::copy(v, v + 9, h.m);
  Raster out = transform_raster_projective(src, h, Resample::Bicubic, pool());
  CHECK_EQ(px(out, 10, 100)[3], 255);
  CHECK_EQ(px(out, 10, 100)[2], 255);
  const IRect b = out.bounds();
  CHECK(!b.empty());
}

TEST(canvas_perspective_crop_maps_the_quad_to_the_new_canvas) {
  service_env::Env env;
  Json snap = env.create(100, 80);
  const std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    service_env::Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c.ok();
  };
  REQUIRE(commit({{{"op", "fill.apply"},
                   {"target_id", bg},
                   {"args", {{"color", {255, 0, 0, 255}}, {"rect", {{"x", 50}, {"y", 0}, {"w", 50}, {"h", 80}}}}}}}));
  auto a = [](double x, double y) { return Json::array({x, y, x, y, x, y}); };
  REQUIRE(commit({{{"op", "path.set"},
                   {"args", {{"subpaths", Json::array({Json{{"closed", false}, {"anchors", Json::array({a(30, 20), a(70, 40)})}}})}}}}}));
  Json matrix = Json::array({0.5, 0.0, -10.0, 0.0, 0.5, -5.0, 0.0, 0.0, 1.0});
  REQUIRE(commit({{{"op", "canvas.perspective_crop"}, {"args", {{"matrix", matrix}, {"width", 40}, {"height", 30}}}}}));
  const Json after = env.snapshot(doc);
  CHECK_EQ(after["width"].get<int>(), 40);
  CHECK_EQ(after["height"].get<int>(), 30);
  const std::vector<std::uint8_t> px = env.read_composite(doc);
  auto at = [&](int x, int y, int ch) { return static_cast<int>(px[(static_cast<std::size_t>(y) * 40 + x) * 4 + ch]); };
  CHECK_EQ(at(5, 10, 1), 255);
  CHECK_EQ(at(25, 10, 1), 0);
  CHECK_EQ(at(25, 10, 0), 255);
  const Json p = after["paths"][0]["subpaths"][0]["anchors"];
  CHECK_EQ(p[0][0].get<double>(), 5.0);
  CHECK_EQ(p[0][1].get<double>(), 5.0);
  CHECK_EQ(p[1][0].get<double>(), 25.0);
  CHECK(!commit({{{"op", "canvas.perspective_crop"}, {"args", {{"matrix", matrix}, {"width", 0}, {"height", 30}}}}}));
}
