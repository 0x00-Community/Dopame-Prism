#include "harness.hpp"

#include "editor/operators/composite/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <array>
#include <random>

using namespace editor;

namespace {

ThreadPool &pool() {
  static ThreadPool p(4);
  return p;
}

std::array<int, 4> px(const Raster &r, int x, int y) {
  const std::uint8_t *p = r.pixel(x, y);
  if (!p) {
    return {0, 0, 0, 0};
  }
  return {p[0], p[1], p[2], p[3]};
}

void put(Raster &r, int x, int y, std::array<std::uint8_t, 4> v) {
  std::uint8_t data[4] = {v[0], v[1], v[2], v[3]};
  write_pixels(r, x, y, data, 1, 1, 4, pool());
}

}

TEST(write_read_roundtrip_across_tiles) {
  Raster r(600, 300);
  std::vector<std::uint8_t> src(static_cast<std::size_t>(400) * 200 * 4);
  std::mt19937 rng(5);
  for (auto &b : src) {
    b = static_cast<std::uint8_t>(rng());
  }
  IRect w = write_pixels(r, 150, 50, src.data(), 400, 200, 400 * 4, pool());
  CHECK(w == (IRect{150, 50, 400, 200}));
  std::vector<std::uint8_t> back(src.size());
  read_pixels(r, {150, 50, 400, 200}, back.data(), 400 * 4, pool());
  CHECK(back == src);
  std::vector<std::uint8_t> corner(16 * 4);
  read_pixels(r, {0, 0, 4, 4}, corner.data(), 16, pool());
  CHECK(corner == std::vector<std::uint8_t>(16 * 4, 0));
  IRect clipped = write_pixels(r, 590, 290, src.data(), 20, 20, 400 * 4, pool());
  CHECK(clipped == (IRect{590, 290, 10, 10}));
}

TEST(fill_over_and_clear) {
  Raster r(300, 300);
  fill_raw(r, {{255, 0, 0, 255}});
  CHECK(r.tile(0, 0) == r.tile(0, 0));
  IRect changed = fill_over(r, {10, 10, 5, 5}, {{0, 0, 255, 128}}, pool());
  CHECK(changed == (IRect{10, 10, 5, 5}));
  CHECK(px(r, 12, 12) == (std::array<int, 4>{127, 0, 128, 255}));
  CHECK(px(r, 9, 9) == (std::array<int, 4>{255, 0, 0, 255}));
  Raster t(600, 300);
  fill_over(t, t.canvas(), {{10, 200, 30, 255}}, pool());
  CHECK(px(t, 599, 299) == (std::array<int, 4>{10, 200, 30, 255}));
  CHECK(px(t, 0, 0) == (std::array<int, 4>{10, 200, 30, 255}));
  CHECK(t.bounds() == t.canvas());
  CHECK(fill_over(t, t.canvas(), {{1, 2, 3, 0}}, pool()).empty());
  IRect cleared = clear_pixels(t, {0, 0, 256, 256}, pool());
  CHECK(cleared == (IRect{0, 0, 256, 256}));
  CHECK(t.tile(0, 0) == nullptr);
  clear_pixels(t, {300, 0, 10, 10}, pool());
  CHECK(px(t, 305, 5) == (std::array<int, 4>{0, 0, 0, 0}));
  CHECK(px(t, 311, 5) == (std::array<int, 4>{10, 200, 30, 255}));
  CHECK(t.bounds() == (IRect{0, 0, 600, 300}));
  Raster e(64, 64);
  CHECK(clear_pixels(e, e.canvas(), pool()).empty());
}

TEST(translate_moves_and_drops_pixels) {
  Raster r(300, 300);
  put(r, 10, 10, {{1, 2, 3, 255}});
  put(r, 299, 0, {{9, 9, 9, 255}});
  Raster moved = translate_raster(r, 260, 5, pool());
  CHECK(px(moved, 270, 15) == (std::array<int, 4>{1, 2, 3, 255}));
  CHECK(px(moved, 10, 10) == (std::array<int, 4>{0, 0, 0, 0}));
  CHECK(moved.bounds() == (IRect{270, 15, 1, 1}));
  Raster back = translate_raster(moved, -270, -15, pool());
  CHECK(px(back, 0, 0) == (std::array<int, 4>{1, 2, 3, 255}));
  Raster gone = translate_raster(r, 0, 400, pool());
  CHECK(gone.bounds().empty());
}

TEST(merge_onto_uses_blend_and_opacity) {
  Raster lower(300, 10);
  Raster upper(300, 10);
  fill_raw(lower, {{51, 51, 51, 255}});
  put(upper, 280, 5, {{153, 153, 153, 255}});
  IRect rect = merge_onto(lower, upper, 1.0f, BlendMode::Multiply, pool());
  CHECK(rect == (IRect{280, 5, 1, 1}));
  CHECK(px(lower, 280, 5) == (std::array<int, 4>{31, 31, 31, 255}));
  CHECK(px(lower, 279, 5) == (std::array<int, 4>{51, 51, 51, 255}));
  Raster lower2(300, 10);
  fill_raw(lower2, {{51, 51, 51, 255}});
  merge_onto(lower2, upper, 0.5f, BlendMode::Multiply, pool());
  CHECK(px(lower2, 280, 5) == (std::array<int, 4>{41, 41, 41, 255}));
}

TEST(thumbnail_box_filter_premultiplied) {
  Raster r(2, 2);
  put(r, 0, 0, {{255, 0, 0, 255}});
  put(r, 1, 0, {{0, 0, 255, 0}});
  int w = 0;
  int h = 0;
  std::vector<std::uint8_t> t = thumbnail(r, 1, w, h, pool());
  CHECK_EQ(w, 1);
  CHECK_EQ(h, 1);
  CHECK(t == (std::vector<std::uint8_t>{255, 0, 0, 64}));
  Raster big(512, 256);
  fill_over(big, {0, 0, 256, 256}, {{0, 255, 0, 255}}, pool());
  t = thumbnail(big, 64, w, h, pool());
  CHECK_EQ(w, 64);
  CHECK_EQ(h, 32);
  CHECK_EQ(t[3], 255);
  CHECK_EQ(t[1], 255);
  CHECK_EQ(t[(31 * 64 + 63) * 4 + 3], 0);
  int sw = 0;
  int sh = 0;
  thumbnail_size(100, 1000, 64, sw, sh);
  CHECK_EQ(sw, 6);
  CHECK_EQ(sh, 64);
  thumbnail_size(30, 20, 64, sw, sh);
  CHECK_EQ(sw, 30);
  CHECK_EQ(sh, 20);
}
