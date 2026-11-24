#include "harness.hpp"

#include "editor/filter.hpp"
#include "editor/raster_ops.hpp"
#include "editor/thread_pool.hpp"

#include <cmath>
#include <vector>

using namespace editor;

namespace {

using Bytes = std::vector<std::uint8_t>;

ThreadPool &vpool() {
  static ThreadPool p(4);
  return p;
}

Raster rows_raster(int w, int h) {
  Bytes px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      p[0] = static_cast<std::uint8_t>(y * 20);
      p[1] = static_cast<std::uint8_t>(x * 10);
      p[2] = 60;
      p[3] = 255;
    }
  }
  Raster r(w, h);
  write_pixels(r, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, vpool());
  return r;
}

const std::uint8_t *at(const Raster &r, int x, int y) { return r.pixel(x, y); }

}

TEST(filter_de_interlace_replaces_one_field) {
  Raster r = rows_raster(8, 8);
  FilterParams p;
  p.kind = FilterKind::DeInterlace;
  p.odd_field = true;
  p.interpolate = true;
  apply_filter(r, p, vpool());
  CHECK_EQ(static_cast<int>(at(r, 3, 2)[0]), 40);
  CHECK_EQ(static_cast<int>(at(r, 3, 3)[0]), 60);
  CHECK_EQ(static_cast<int>(at(r, 3, 7)[0]), 120);
  Raster d = rows_raster(8, 8);
  p.interpolate = false;
  p.odd_field = false;
  apply_filter(d, p, vpool());
  CHECK_EQ(static_cast<int>(at(d, 3, 1)[0]), 20);
  CHECK_EQ(static_cast<int>(at(d, 3, 2)[0]), 20);
  CHECK_EQ(static_cast<int>(at(d, 3, 0)[0]), 20);
}

TEST(filter_ntsc_colors_limits_chroma_only_where_needed) {
  const std::uint8_t red[4] = {255, 0, 0, 255};
  const std::uint8_t grey[4] = {120, 120, 120, 255};
  Raster r(2, 1);
  write_pixels(r, 0, 0, red, 1, 1, 4, vpool());
  write_pixels(r, 1, 0, grey, 1, 1, 4, vpool());
  FilterParams p;
  p.kind = FilterKind::NtscColors;
  apply_filter(r, p, vpool());
  const std::uint8_t *a = at(r, 0, 0);
  const std::uint8_t *b = at(r, 1, 0);
  CHECK(a[0] < 255 && a[1] > 0);
  const double y = (0.299 * a[0] + 0.587 * a[1] + 0.114 * a[2]) / 255.0;
  CHECK(std::abs(y - 0.299) < 0.01);
  CHECK_EQ(static_cast<int>(b[0]), 120);
  CHECK_EQ(static_cast<int>(b[1]), 120);
}

TEST(filter_shear_follows_the_curve_and_wraps) {
  CHECK(std::abs(shear_offset({{0.0, 0.0}, {1.0, 0.0}}, 0.5)) < 1e-12);
  CHECK(std::abs(shear_offset({{0.0, 0.25}, {1.0, 0.25}}, 0.3) - 0.25) < 1e-12);
  CHECK(std::abs(shear_offset({{0.0, 0.0}, {0.5, 0.1}, {1.0, 0.0}}, 0.5) - 0.1) < 1e-12);
  Raster r = rows_raster(8, 4);
  FilterParams p;
  p.kind = FilterKind::Shear;
  p.curve = {{0.0, 0.25}, {1.0, 0.25}};
  p.wrap = true;
  apply_filter(r, p, vpool());
  CHECK_EQ(static_cast<int>(at(r, 2, 1)[1]), 0);
  CHECK_EQ(static_cast<int>(at(r, 0, 1)[1]), 60);
  Raster e = rows_raster(8, 4);
  p.wrap = false;
  apply_filter(e, p, vpool());
  CHECK_EQ(static_cast<int>(at(e, 0, 1)[1]), 0);
}

TEST(filter_sharpen_edges_keeps_flat_areas) {
  Bytes px(16 * 16 * 4);
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 16; ++x) {
      std::uint8_t *q = px.data() + (static_cast<std::size_t>(y) * 16 + x) * 4;
      const std::uint8_t v = x < 8 ? 60 : 190;
      q[0] = q[1] = q[2] = v;
      q[3] = 255;
    }
  }
  Raster r(16, 16);
  write_pixels(r, 0, 0, px.data(), 16, 16, 64, vpool());
  FilterParams p;
  p.kind = FilterKind::SharpenEdges;
  apply_filter(r, p, vpool());
  CHECK_EQ(static_cast<int>(at(r, 2, 8)[0]), 60);
  CHECK_EQ(static_cast<int>(at(r, 13, 8)[0]), 190);
  CHECK(at(r, 7, 8)[0] < 60);
  CHECK(at(r, 8, 8)[0] > 190);
}
