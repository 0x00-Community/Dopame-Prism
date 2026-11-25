#include "service_env.hpp"

#include "editor/operators/content_aware.hpp"
#include "editor/operators/layer_mask.hpp"
#include "editor/operators/match_color.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/operators/retouch.hpp"
#include "editor/operators/selection.hpp"

using namespace service_env;

namespace {

Raster stripes(int w, int h, int period) {
  Raster r(w, h);
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const bool on = (x / (period / 2)) % 2 == 0;
      p[0] = on ? 220 : 30;
      p[1] = on ? 40 : 200;
      p[2] = 90;
      p[3] = 255;
    }
  }
  ThreadPool pool{2};
  write_pixels(r, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  return r;
}

}

TEST(content_aware_continues_stripes_into_the_hole) {
  ThreadPool pool{4};
  const int w = 160;
  const int h = 120;
  Raster r = stripes(w, h, 16);
  const Raster original = r;
  const std::vector<std::uint8_t> ones(40 * 30, 255);
  MaskPtr hole_ptr = mask_from_bytes(w, h, 0, IRect{60, 40, 40, 30}, ones.data(), 40, pool);
  const Mask &hole = *hole_ptr;
  std::string error;
  ContentAwareStats stats;
  const IRect changed = content_aware_fill(r, hole, ContentAwareParams{}, pool, &stats, error);
  CHECK(error.empty());
  CHECK(changed == (IRect{60, 40, 40, 30}));
  int wrong = 0;
  for (int y = 40; y < 70; ++y) {
    for (int x = 60; x < 100; ++x) {
      const std::uint8_t *a = r.pixel(x, y);
      const std::uint8_t *b = original.pixel(x, y);
      wrong += std::abs(a[0] - b[0]) > 40 ? 1 : 0;
    }
  }
  CHECK(wrong < 40 * 30 / 20);
  CHECK(stats.levels >= 1);
}

namespace {

Raster grey_with_square(int w, int h, IRect dark, std::uint8_t r, std::uint8_t g, std::uint8_t b, ThreadPool &pool) {
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const bool in = x >= dark.x && x < dark.right() && y >= dark.y && y < dark.bottom();
      p[0] = in ? r : static_cast<std::uint8_t>(120 + x / 4);
      p[1] = in ? g : 120;
      p[2] = in ? b : 120;
      p[3] = 255;
    }
  }
  Raster out(w, h);
  write_pixels(out, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  return out;
}

int channel(const Raster &r, int x, int y, int c) { return r.pixel(x, y)[c]; }

}

TEST(patch_source_and_destination) {
  ThreadPool pool{4};
  const int w = 120;
  const int h = 80;
  Raster r = grey_with_square(w, h, {20, 20, 16, 16}, 10, 10, 10, pool);
  const std::vector<std::uint8_t> ones(24 * 24, 255);
  MaskPtr sel = mask_from_bytes(w, h, 0, IRect{16, 16, 24, 24}, ones.data(), 24, pool);
  const IRect fixed = apply_patch(r, *sel, 50, 10, false, pool);
  CHECK(fixed == (IRect{16, 16, 24, 24}));
  CHECK(std::abs(channel(r, 28, 28, 1) - 120) <= 2);
  CHECK(std::abs(channel(r, 28, 28, 0) - (120 + 28 / 4)) <= 3);
  Raster d = grey_with_square(w, h, {20, 20, 16, 16}, 10, 10, 10, pool);
  apply_patch(d, *sel, 60, 0, true, pool);
  CHECK(channel(d, 88, 28, 1) < 60);
  CHECK(channel(d, 28, 28, 1) == 10);
}

TEST(red_eye_darkens_a_red_pupil) {
  ThreadPool pool{4};
  const int w = 96;
  const int h = 96;
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const double d = std::hypot(x - 48.0, y - 48.0);
      const bool pupil = d < 10.0;
      const bool iris = d < 20.0;
      p[0] = pupil ? 200 : iris ? 90 : 210;
      p[1] = pupil ? 40 : iris ? 110 : 190;
      p[2] = pupil ? 35 : iris ? 70 : 180;
      p[3] = 255;
    }
  }
  Raster r(w, h);
  write_pixels(r, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  const IRect fixed = apply_red_eye(r, 50, 47, 0.5, 0.5, pool);
  CHECK(!fixed.empty());
  CHECK(channel(r, 48, 48, 0) < 60);
  CHECK(std::abs(channel(r, 48, 48, 0) - channel(r, 48, 48, 1)) <= 2);
  CHECK(channel(r, 48, 33, 1) == 110);
  CHECK(channel(r, 5, 5, 0) == 210);
  Raster none(w, h);
  std::vector<std::uint8_t> grey(static_cast<std::size_t>(w) * h * 4, 128);
  write_pixels(none, 0, 0, grey.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  CHECK(apply_red_eye(none, 48, 48, 0.5, 0.5, pool).empty());
}

TEST(patch_reproduces_a_linear_ramp_from_flat_source) {
  ThreadPool pool{4};
  const int w = 640;
  const int h = 320;
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const bool flat = x >= 360;
      const auto v = static_cast<std::uint8_t>(flat ? 128 : 40 + (x * 160) / 320);
      p[0] = p[1] = p[2] = v;
      p[3] = 255;
    }
  }
  Raster r(w, h);
  write_pixels(r, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  const int side = 256;
  const std::vector<std::uint8_t> ones(static_cast<std::size_t>(side) * side, 255);
  MaskPtr sel = mask_from_bytes(w, h, 0, IRect{32, 32, side, side}, ones.data(), side, pool);
  apply_patch(r, *sel, 340, 0, false, pool);
  int worst = 0;
  for (int y = 40; y < 32 + side - 8; y += 7) {
    for (int x = 40; x < 32 + side - 8; x += 7) {
      worst = std::max(worst, std::abs(channel(r, x, y, 0) - (40 + (x * 160) / 320)));
    }
  }
  CHECK(worst <= 3);
}

TEST(content_aware_ignores_what_was_inside_the_hole) {
  ThreadPool pool{4};
  const int w = 600;
  const int h = 500;
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const bool disc = std::hypot(x - 300.0, y - 250.0) < 60.0;
      const double v = 150.0 + 40.0 * std::sin(x / 37.0) * std::cos(y / 29.0) + 20.0 * std::sin((x + y) / 71.0);
      const auto g = static_cast<std::uint8_t>(std::clamp(v, 0.0, 255.0));
      p[0] = disc ? 245 : g;
      p[1] = disc ? 10 : g;
      p[2] = disc ? 10 : g;
      p[3] = 255;
    }
  }
  Raster r(w, h);
  write_pixels(r, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  const int side = 260;
  std::vector<std::uint8_t> hole(static_cast<std::size_t>(side) * side, 0);
  for (int y = 0; y < side; ++y) {
    for (int x = 0; x < side; ++x) {
      hole[static_cast<std::size_t>(y) * side + x] = std::hypot(x - 129.5, y - 129.5) < 130.0 ? 255 : 0;
    }
  }
  MaskPtr sel = mask_from_bytes(w, h, 0, IRect{170, 120, side, side}, hole.data(), side, pool);
  std::string error;
  ContentAwareParams params;
  params.seed = 7;
  content_aware_fill(r, *sel, params, pool, nullptr, error);
  CHECK(error.empty());
  int worst = 0;
  for (int y = 200; y < 300; y += 3) {
    for (int x = 250; x < 350; x += 3) {
      worst = std::max(worst, std::abs(channel(r, x, y, 0) - channel(r, x, y, 1)));
    }
  }
  CHECK(worst < 20);
  CHECK(channel(r, 300, 250, 1) > 90);
}

TEST(match_color_moves_target_statistics_to_source) {
  ThreadPool pool{4};
  const int w = 64;
  const int h = 64;
  const auto make = [&](int r, int g, int b) {
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
        const int d = (x - 32) / 2;
        p[0] = static_cast<std::uint8_t>(r + d);
        p[1] = static_cast<std::uint8_t>(g + d);
        p[2] = static_cast<std::uint8_t>(b + d);
        p[3] = 255;
      }
    }
    Raster out(w, h);
    write_pixels(out, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
    return out;
  };
  Raster target = make(90, 110, 170);
  const Raster source = make(200, 150, 100);
  const auto mean = [&](const Raster &r, int c) {
    double sum = 0;
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        sum += r.pixel(x, y)[c];
      }
    }
    return sum / (w * h);
  };
  match_color(target, source, MatchColorParams{}, pool);
  for (int c = 0; c < 3; ++c) {
    CHECK(std::abs(mean(target, c) - mean(source, c)) <= 3.0);
  }
  Raster faded = make(90, 110, 170);
  MatchColorParams none;
  none.fade = 1.0;
  match_color(faded, source, none, pool);
  CHECK_EQ(+faded.pixel(10, 10)[2], 170 + (10 - 32) / 2);
}
