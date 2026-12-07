#include "harness.hpp"

#include "editor/model/blend_mode.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/geometry/resample_rows.hpp"
#include "editor/operators/geometry/resize.hpp"
#include "editor/scheduler/thread_pool.hpp"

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

Raster from_pixels(int w, int h, const std::vector<std::uint8_t> &data) {
  Raster r(w, h);
  write_pixels(r, 0, 0, data.data(), w, h, static_cast<std::size_t>(w) * 4, pool());
  return r;
}

std::vector<std::uint8_t> dump(const Raster &r) {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(r.width()) * static_cast<std::size_t>(r.height()) * 4);
  read_pixels(r, r.canvas(), out.data(), static_cast<std::size_t>(r.width()) * 4, pool());
  return out;
}

Raster resample_one(const Raster &src, int w, int h, Resample mode) {
  std::vector<Raster> out = resample_layers({&src}, w, h, mode, pool());
  return out[0];
}

std::vector<std::uint8_t> random_pixels(int w, int h, unsigned seed, bool alpha) {
  std::mt19937 rng(seed);
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  for (std::size_t i = 0; i < px.size(); i += 4) {
    for (int c = 0; c < 3; ++c) {
      px[i + static_cast<std::size_t>(c)] = static_cast<std::uint8_t>(rng() % 256);
    }
    px[i + 3] = alpha ? static_cast<std::uint8_t>((rng() % 3 == 0) ? 0 : rng() % 256) : 255;
  }
  return px;
}

std::vector<std::uint8_t> naive_resample(const std::vector<std::uint8_t> &src, int sw, int sh, int dw, int dh,
                                         Resample mode) {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(dw) * static_cast<std::size_t>(dh) * 4, 0);
  auto weights = [&](int s, int d, int x, std::vector<double> &w) {
    double scale = static_cast<double>(s) / d;
    double widen = scale > 2.0 ? scale : 1.0;
    double u = (x + 0.5) * s / d - 0.5;
    w.assign(static_cast<std::size_t>(s), 0.0);
    double sum = 0.0;
    for (int i = -4 * s; i < 5 * s; ++i) {
      double k = resample_kernel(mode, (i - u) / widen);
      w[static_cast<std::size_t>(std::clamp(i, 0, s - 1))] += k;
      sum += k;
    }
    for (double &v : w) {
      v /= sum;
    }
  };
  std::vector<double> wx;
  std::vector<double> wy;
  for (int y = 0; y < dh; ++y) {
    weights(sh, dh, y, wy);
    for (int x = 0; x < dw; ++x) {
      weights(sw, dw, x, wx);
      double acc[4] = {0, 0, 0, 0};
      for (int sy = 0; sy < sh; ++sy) {
        if (wy[static_cast<std::size_t>(sy)] == 0.0) {
          continue;
        }
        for (int sx = 0; sx < sw; ++sx) {
          double w = wy[static_cast<std::size_t>(sy)] * wx[static_cast<std::size_t>(sx)];
          if (w == 0.0) {
            continue;
          }
          const std::uint8_t *p = src.data() + (static_cast<std::size_t>(sy) * sw + sx) * 4;
          double a = p[3] / 255.0;
          acc[0] += w * p[0] / 255.0 * a;
          acc[1] += w * p[1] / 255.0 * a;
          acc[2] += w * p[2] / 255.0 * a;
          acc[3] += w * a;
        }
      }
      std::uint8_t *o = out.data() + (static_cast<std::size_t>(y) * dw + x) * 4;
      double a = acc[3];
      auto q = [](double v) { return static_cast<int>(std::floor(std::clamp(v, 0.0, 1.0) * 255.0 + 0.5)); };
      if (a > 0.0 && q(a) > 0) {
        o[0] = static_cast<std::uint8_t>(q(acc[0] / a));
        o[1] = static_cast<std::uint8_t>(q(acc[1] / a));
        o[2] = static_cast<std::uint8_t>(q(acc[2] / a));
        o[3] = static_cast<std::uint8_t>(q(a));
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

TEST(resample_kernel_values) {
  CHECK_EQ(resample_kernel(Resample::Bicubic, 0.0), 1.0);
  CHECK_EQ(resample_kernel(Resample::Bicubic, 1.0), 0.0);
  CHECK_EQ(resample_kernel(Resample::Bicubic, 2.0), 0.0);
  CHECK_EQ(resample_kernel(Resample::Bicubic, 0.5), 0.5625);
  CHECK_EQ(resample_kernel(Resample::Bicubic, -1.5), -0.0625);
  CHECK_EQ(resample_kernel(Resample::Bilinear, 0.25), 0.75);
  CHECK_EQ(resample_kernel(Resample::Bilinear, 1.0), 0.0);
  ResampleAxis two = resample_axis(4, 2, Resample::Bilinear);
  CHECK_EQ(two.count[0], 2);
  CHECK_EQ(two.first[1], 2);
  CHECK_EQ(two.weight[0], 0.5f);
  ResampleAxis cubic2 = resample_axis(4096, 2048, Resample::Bicubic);
  CHECK_EQ(cubic2.count[100], 4);
  ResampleAxis wide = resample_axis(64, 8, Resample::Bilinear);
  CHECK_EQ(wide.count[4], 16);
  ResampleAxis just_over = resample_axis(201, 100, Resample::Bilinear);
  CHECK(just_over.count[50] > 2);
  CHECK_EQ(nearest_index(0, 4, 2), 1);
  CHECK_EQ(nearest_index(1, 4, 2), 3);
  CHECK_EQ(nearest_index(2, 2, 3), 1);
  CHECK_EQ(nearest_index(0, 2, 3), 0);
  CHECK_EQ(anchor_offset(13, 10, 0.5), 2);
  CHECK_EQ(anchor_offset(10, 13, 0.5), -1);
  CHECK_EQ(anchor_offset(13, 10, 1.0), 3);
  CHECK_EQ(anchor_offset(10, 13, 0.0), 0);
}

TEST(resample_bilinear_2x2_to_4x4_golden) {
  std::vector<std::uint8_t> src = {0, 0, 100, 255, 255, 0, 100, 255, 0, 255, 100, 255, 255, 255, 100, 255};
  Raster out = resample_one(from_pixels(2, 2, src), 4, 4, Resample::Bilinear);
  const int ramp[4] = {0, 64, 191, 255};
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      Px p = px(out, x, y);
      CHECK_EQ(p[0], ramp[x]);
      CHECK_EQ(p[1], ramp[y]);
      CHECK_EQ(p[2], 100);
      CHECK_EQ(p[3], 255);
    }
  }
}

TEST(resample_nearest_mapping) {
  std::vector<std::uint8_t> src;
  for (int i = 0; i < 4; ++i) {
    src.insert(src.end(), {static_cast<std::uint8_t>(10 * i + 10), 0, 0, 255});
  }
  Raster down = resample_one(from_pixels(4, 1, src), 2, 1, Resample::Nearest);
  CHECK_EQ(px(down, 0, 0)[0], 20);
  CHECK_EQ(px(down, 1, 0)[0], 40);
  Raster up = resample_one(from_pixels(4, 1, src), 6, 1, Resample::Nearest);
  const int expect[6] = {10, 20, 20, 30, 40, 40};
  for (int x = 0; x < 6; ++x) {
    CHECK_EQ(px(up, x, 0)[0], expect[x]);
  }
  std::vector<std::uint8_t> ghost = {9, 9, 9, 0, 50, 60, 70, 128};
  Raster g = resample_one(from_pixels(2, 1, ghost), 4, 1, Resample::Nearest);
  CHECK(px(g, 0, 0) == (Px{0, 0, 0, 0}));
  CHECK(px(g, 3, 0) == (Px{50, 60, 70, 128}));
}

TEST(resample_bicubic_step_edge_clamps) {
  std::vector<std::uint8_t> src;
  for (int v : {0, 0, 255, 255}) {
    src.insert(src.end(), {static_cast<std::uint8_t>(v), static_cast<std::uint8_t>(v), 40, 255});
  }
  ResampleAxis axis = resample_axis(4, 8, Resample::Bicubic);
  double raw5 = 0.0;
  double raw2 = 0.0;
  for (int k = 0; k < axis.count[5]; ++k) {
    raw5 += axis.first[5] + k >= 2 ? axis.weight[axis.offset[5] + static_cast<std::size_t>(k)] : 0.0f;
  }
  for (int k = 0; k < axis.count[2]; ++k) {
    raw2 += axis.first[2] + k >= 2 ? axis.weight[axis.offset[2] + static_cast<std::size_t>(k)] : 0.0f;
  }
  CHECK(raw5 > 1.05);
  CHECK(raw2 < -0.05);
  Raster out = resample_one(from_pixels(4, 1, src), 8, 1, Resample::Bicubic);
  const int expect[8] = {0, 0, 0, 52, 203, 255, 255, 255};
  for (int x = 0; x < 8; ++x) {
    Px p = px(out, x, 0);
    CHECK_EQ(p[0], expect[x]);
    CHECK_EQ(p[1], expect[x]);
    CHECK_EQ(p[2], 40);
    CHECK_EQ(p[3], 255);
  }
}

TEST(resample_premultiplied_no_fringe) {
  std::vector<std::uint8_t> src = {255, 255, 255, 255, 255, 0, 0, 0};
  Raster out = resample_one(from_pixels(2, 1, src), 4, 1, Resample::Bilinear);
  CHECK(px(out, 0, 0) == (Px{255, 255, 255, 255}));
  CHECK(px(out, 1, 0) == (Px{255, 255, 255, 191}));
  CHECK(px(out, 2, 0) == (Px{255, 255, 255, 64}));
  CHECK(px(out, 3, 0) == (Px{0, 0, 0, 0}));
  std::vector<std::uint8_t> half(8 * 8 * 4);
  for (int y = 0; y < 8; ++y) {
    for (int x = 0; x < 8; ++x) {
      std::uint8_t *p = half.data() + (static_cast<std::size_t>(y) * 8 + x) * 4;
      if (x < 4) {
        p[0] = p[1] = p[2] = p[3] = 255;
      } else {
        p[0] = 255;
      }
    }
  }
  for (Resample mode : {Resample::Bilinear, Resample::Bicubic}) {
    for (int size : {3, 20}) {
      Raster r = resample_one(from_pixels(8, 8, half), size, size, mode);
      int partial = 0;
      for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
          Px p = px(r, x, y);
          if (p[3] == 0) {
            CHECK(p == (Px{0, 0, 0, 0}));
            continue;
          }
          partial += p[3] < 255 ? 1 : 0;
          CHECK_EQ(p[0], 255);
          CHECK_EQ(p[1], 255);
          CHECK_EQ(p[2], 255);
        }
      }
      CHECK(partial > 0);
    }
  }
}

TEST(resample_downscale_antialias) {
  std::vector<std::uint8_t> checker(64 * 64 * 4);
  for (int y = 0; y < 64; ++y) {
    for (int x = 0; x < 64; ++x) {
      std::uint8_t v = (x + y) % 2 ? 255 : 0;
      std::uint8_t *p = checker.data() + (static_cast<std::size_t>(y) * 64 + x) * 4;
      p[0] = p[1] = p[2] = v;
      p[3] = 255;
    }
  }
  Raster src = from_pixels(64, 64, checker);
  for (Resample mode : {Resample::Bilinear, Resample::Bicubic}) {
    Raster r = resample_one(src, 8, 8, mode);
    for (int y = 0; y < 8; ++y) {
      for (int x = 0; x < 8; ++x) {
        Px p = px(r, x, y);
        CHECK(p[0] >= 124 && p[0] <= 132);
        CHECK_EQ(p[0], p[1]);
        CHECK_EQ(p[3], 255);
        if (x >= 2 && x <= 5 && y >= 2 && y <= 5) {
          CHECK_EQ(p[0], 128);
        }
      }
    }
  }
  Raster n = resample_one(src, 8, 8, Resample::Nearest);
  int first = px(n, 0, 0)[0];
  CHECK(first == 0 || first == 255);
  for (int y = 0; y < 8; ++y) {
    for (int x = 0; x < 8; ++x) {
      CHECK_EQ(px(n, x, y)[0], first);
    }
  }
}

TEST(resample_matches_naive_reference) {
  struct Case {
    int sw, sh, dw, dh;
    Resample mode;
    bool alpha;
  };
  const Case cases[] = {{300, 270, 517, 133, Resample::Bilinear, true}, {300, 270, 70, 61, Resample::Bicubic, true},
                        {300, 270, 611, 541, Resample::Bicubic, false}, {520, 40, 97, 300, Resample::Bilinear, false},
                        {300, 270, 299, 600, Resample::Nearest, true},  {261, 300, 37, 300, Resample::Bicubic, true}};
  unsigned seed = 1;
  for (const Case &k : cases) {
    std::vector<std::uint8_t> src = random_pixels(k.sw, k.sh, seed++, k.alpha);
    Raster r = resample_one(from_pixels(k.sw, k.sh, src), k.dw, k.dh, k.mode);
    std::vector<std::uint8_t> got = dump(r);
    if (k.mode == Resample::Nearest) {
      std::vector<std::uint8_t> want(got.size(), 0);
      for (int y = 0; y < k.dh; ++y) {
        for (int x = 0; x < k.dw; ++x) {
          const std::uint8_t *p =
              src.data() +
              (static_cast<std::size_t>(nearest_index(y, k.sh, k.dh)) * k.sw + nearest_index(x, k.sw, k.dw)) * 4;
          if (p[3] != 0) {
            std::copy(p, p + 4,
                      want.begin() + static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y) * k.dw + x) * 4));
          }
        }
      }
      CHECK(got == want);
    } else {
      CHECK(max_diff(got, naive_resample(src, k.sw, k.sh, k.dw, k.dh, k.mode)) <= 1);
    }
  }
}

TEST(resample_uniform_shared_tiles_stay_shared) {
  Raster white(1024, 768);
  fill_raw(white, {{255, 255, 255, 255}});
  Raster paint(1024, 768);
  fill_raw(paint, {{30, 60, 90, 128}});
  for (Resample mode : {Resample::Nearest, Resample::Bilinear, Resample::Bicubic}) {
    std::vector<Raster> out = resample_layers({&white, &paint}, 2000, 1300, mode, pool());
    CHECK(out[0].tile(2, 2) == white.tile(1, 1));
    CHECK(out[1].tile(2, 2) == paint.tile(1, 1));
    CHECK(px(out[0], 1999, 1299) == (Px{255, 255, 255, 255}));
    CHECK(px(out[1], 0, 0) == (Px{30, 60, 90, 128}));
    Raster copy(1024, 768);
    std::vector<std::uint8_t> bytes = dump(paint);
    write_pixels(copy, 0, 0, bytes.data(), 1024, 768, 1024 * 4, pool());
    std::vector<Raster> plain = resample_layers({&copy}, 2000, 1300, mode, pool());
    CHECK(dump(plain[0]) == dump(out[1]));
  }
}

TEST(canvas_resize_moves_and_fills) {
  std::vector<std::uint8_t> src = random_pixels(300, 280, 9, true);
  Raster a = from_pixels(300, 280, src);
  Raster bottom(300, 280);
  fill_raw(bottom, {{255, 255, 255, 255}});
  const Rgba8 fill{{10, 20, 30, 255}};
  struct Case {
    int w, h, dx, dy;
  };
  const Case cases[] = {
      {700, 600, 256, 0}, {700, 600, 133, 77}, {120, 90, -50, -100}, {812, 812, 512, 256}, {300, 280, -256, -256}};
  for (const Case &k : cases) {
    std::vector<Raster> out = resize_canvas({&bottom, &a}, k.w, k.h, k.dx, k.dy, &fill, pool());
    REQUIRE(out[1].width() == k.w && out[1].height() == k.h);
    std::vector<std::uint8_t> got = dump(out[1]);
    std::vector<std::uint8_t> base = dump(out[0]);
    bool same = true;
    bool base_ok = true;
    for (int y = 0; y < k.h; ++y) {
      for (int x = 0; x < k.w; ++x) {
        int sx = x - k.dx;
        int sy = y - k.dy;
        bool inside = sx >= 0 && sy >= 0 && sx < 300 && sy < 280;
        const std::uint8_t *g = got.data() + (static_cast<std::size_t>(y) * k.w + x) * 4;
        const std::uint8_t *b = base.data() + (static_cast<std::size_t>(y) * k.w + x) * 4;
        Px want = {0, 0, 0, 0};
        if (inside) {
          const std::uint8_t *s = src.data() + (static_cast<std::size_t>(sy) * 300 + sx) * 4;
          want = {s[0], s[1], s[2], s[3]};
        }
        same = same && Px{g[0], g[1], g[2], g[3]} == want;
        Px want_b = inside ? Px{255, 255, 255, 255} : Px{10, 20, 30, 255};
        base_ok = base_ok && Px{b[0], b[1], b[2], b[3]} == want_b;
      }
    }
    CHECK(same);
    CHECK(base_ok);
    if (k.dx % 256 == 0 && k.dy % 256 == 0 && k.dx >= 0 && k.dy >= 0) {
      CHECK(out[1].tile(k.dx / 256, k.dy / 256) == a.tile(0, 0));
    }
  }
  std::vector<Raster> plain = resize_canvas({&bottom}, 900, 900, 300, 300, nullptr, pool());
  CHECK(px(plain[0], 10, 10) == (Px{0, 0, 0, 0}));
  CHECK(px(plain[0], 310, 310) == (Px{255, 255, 255, 255}));
  Raster big(1024, 1024);
  fill_raw(big, {{1, 2, 3, 4}});
  std::vector<Raster> moved = resize_canvas({&big}, 1100, 1100, 37, 41, nullptr, pool());
  CHECK(moved[0].tile(2, 2) == big.tile(1, 1));
  CHECK(px(moved[0], 36, 50) == (Px{0, 0, 0, 0}));
  CHECK(px(moved[0], 37, 41) == (Px{1, 2, 3, 4}));
  CHECK(px(moved[0], 1060, 1064) == (Px{1, 2, 3, 4}));
  CHECK(px(moved[0], 1061, 1064) == (Px{0, 0, 0, 0}));
}

TEST(resample_float32_rows_match_the_tile_resampler_and_read_in_order) {
  constexpr int kSw = 300;
  constexpr int kSh = 200;
  constexpr int kDw = 131;
  constexpr int kDh = 77;
  std::mt19937 rng(5);
  std::vector<std::uint8_t> px(static_cast<std::size_t>(kSw) * kSh * 4);
  for (std::size_t i = 0; i < px.size(); ++i) {
    px[i] = static_cast<std::uint8_t>(i % 4 == 3 ? 64 + rng() % 192 : rng() % 256);
  }
  Raster src(kSw, kSh);
  write_pixels(src, 0, 0, px.data(), kSw, kSh, static_cast<std::size_t>(kSw) * 4, pool());
  const Raster eight = std::move(resample_layers({&src}, kDw, kDh, Resample::Bicubic, pool()).front());
  std::vector<std::uint8_t> want(static_cast<std::size_t>(kDw) * kDh * 4);
  read_pixels(eight, IRect{0, 0, kDw, kDh}, want.data(), static_cast<std::size_t>(kDw) * 4, pool());
  int calls = 0;
  RowResamplerF32 rows(kSw, kSh, kDw, kDh, Resample::Bicubic,
                       [&](int y, int n, std::uint16_t *out) {
                         ++calls;
                         for (std::size_t i = 0; i < static_cast<std::size_t>(n) * kSw * 4; ++i) {
                           out[i] = static_cast<std::uint16_t>(px[static_cast<std::size_t>(y) * kSw * 4 + i] * 257);
                         }
                       },
                       pool());
  std::vector<float> got(static_cast<std::size_t>(kDw) * kDh * 4);
  for (int y = 0; y < kDh; y += 10) {
    rows.read(y, std::min(10, kDh - y), got.data() + static_cast<std::size_t>(y) * kDw * 4);
  }
  int worst = 0;
  for (std::size_t i = 0; i < got.size(); ++i) {
    worst = std::max(worst, std::abs(static_cast<int>(std::lround(got[i] * 255.0f)) - want[i]));
  }
  CHECK(worst <= 1);
  CHECK(calls >= 4);
  CHECK(rows.peak_bytes() < static_cast<std::size_t>(kSw) * kSh * 8);
  bool refused = false;
  try {
    rows.read(0, 1, got.data());
  } catch (const std::exception &) {
    refused = true;
  }
  CHECK(refused);
  int skipped_calls = 0;
  RowResamplerF32 skipping(kSw, kSh, kDw, kDh, Resample::Bicubic,
                           [&](int, int, std::uint16_t *) { ++skipped_calls; }, pool());
  bool skip_refused = false;
  try {
    skipping.read(kDh - 1, 1, got.data());
  } catch (const std::exception &) {
    skip_refused = true;
  }
  CHECK(skip_refused);
  CHECK_EQ(skipped_calls, 0);
}

namespace {

struct Wide {
  int w = 0;
  int h = 0;
  std::vector<std::uint16_t> px;
};

Wide wide_noise(int w, int h, std::uint32_t seed, int min_alpha) {
  Wide out{w, h, std::vector<std::uint16_t>(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4)};
  std::mt19937 rng(seed);
  for (std::size_t i = 0; i < out.px.size(); ++i) {
    out.px[i] = static_cast<std::uint16_t>(i % 4 == 3 ? min_alpha + static_cast<int>(rng() % static_cast<unsigned>(65536 - min_alpha))
                                                     : rng() % 65536);
  }
  return out;
}

RowResamplerF32 rows_of(const Wide &src, int dw, int dh, int *calls, int *read_rows) {
  return RowResamplerF32(src.w, src.h, dw, dh, Resample::Bicubic,
                         [&src, calls, read_rows](int y, int n, std::uint16_t *out) {
                           ++*calls;
                           CHECK_EQ(y, *read_rows);
                           *read_rows += n;
                           std::copy(src.px.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(y) * src.w * 4),
                                     src.px.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(y + n) * src.w * 4), out);
                         },
                         pool());
}

std::vector<double> reference_rows(const Wide &src, int dw, int dh, bool premultiplied) {
  const ResampleTaps ax = resample_taps(src.w, dw, Resample::Bicubic);
  const ResampleTaps ay = resample_taps(src.h, dh, Resample::Bicubic);
  std::vector<double> out(static_cast<std::size_t>(dw) * static_cast<std::size_t>(dh) * 4);
  for (int y = 0; y < dh; ++y) {
    for (int x = 0; x < dw; ++x) {
      std::array<double, 4> acc{};
      for (int j = 0; j < ay.count[static_cast<std::size_t>(y)]; ++j) {
        const int sy = ay.first[static_cast<std::size_t>(y)] + j;
        const double wy = ay.weight[ay.offset[static_cast<std::size_t>(y)] + static_cast<std::size_t>(j)];
        for (int i = 0; i < ax.count[static_cast<std::size_t>(x)]; ++i) {
          const int sx = ax.first[static_cast<std::size_t>(x)] + i;
          const double w = wy * ax.weight[ax.offset[static_cast<std::size_t>(x)] + static_cast<std::size_t>(i)];
          const std::uint16_t *p = &src.px[(static_cast<std::size_t>(sy) * static_cast<std::size_t>(src.w) + static_cast<std::size_t>(sx)) * 4];
          const double a = p[3] / 65535.0;
          for (int c = 0; c < 3; ++c) {
            acc[static_cast<std::size_t>(c)] += w * p[c] / 65535.0 * a;
          }
          acc[3] += w * a;
        }
      }
      double *o = &out[(static_cast<std::size_t>(y) * static_cast<std::size_t>(dw) + static_cast<std::size_t>(x)) * 4];
      const double a = std::clamp(acc[3], 0.0, 1.0);
      const bool clear = !(acc[3] > 0.0) || (!premultiplied && acc[3] * 65535.0 < 0.5);
      for (int c = 0; c < 3; ++c) {
        o[c] = clear ? 0.0 : std::clamp(acc[static_cast<std::size_t>(c)] / acc[3], 0.0, 1.0) * (premultiplied ? a : 1.0);
      }
      o[3] = clear ? 0.0 : a;
    }
  }
  return out;
}

}

TEST(resample_float32_rows_survive_trimmed_taps_when_upscaling) {
  const Wide src = wide_noise(5, 3, 17u, 1);
  const ResampleTaps ay = resample_taps(3, 257, Resample::Bicubic);
  bool backwards = false;
  for (std::size_t y = 1; y < ay.first.size(); ++y) {
    backwards = backwards || ay.first[y] < ay.first[y - 1];
  }
  CHECK(backwards);
  int calls = 0;
  int read = 0;
  RowResamplerF32 rows = rows_of(src, 5, 257, &calls, &read);
  std::vector<float> got(static_cast<std::size_t>(5) * 257 * 4);
  for (int y = 0; y < 257;) {
    const int n = std::min(y % 129 < 64 ? 64 : 1, 257 - y);
    const int band_end = (y / 129 + 1) * 129;
    const int take = std::min(n, band_end - y);
    rows.read(y, take, got.data() + static_cast<std::size_t>(y) * 5 * 4);
    y += take;
  }
  CHECK_EQ(read, 3);
  const std::vector<double> want = reference_rows(src, 5, 257, false);
  double worst = 0.0;
  for (std::size_t i = 0; i < got.size(); ++i) {
    worst = std::max(worst, std::fabs(got[i] - want[i]) * 65535.0);
  }
  CHECK(worst < 0.01);
}

TEST(resample_float32_rows_match_float64_and_the_tile_windows_across_sizes) {
  std::mt19937 rng(23);
  int scatter = 0;
  int gather = 0;
  double worst = 0.0;
  for (int round = 0; round < 60; ++round) {
    const int sw = 1 + static_cast<int>(rng() % 90);
    const int sh = 1 + static_cast<int>(rng() % 90);
    const int dw = 1 + static_cast<int>(rng() % (round % 3 == 0 ? 400 : 90));
    const int dh = 1 + static_cast<int>(rng() % (round % 3 == 1 ? 400 : 90));
    Wide src = wide_noise(sw, sh, static_cast<std::uint32_t>(round) + 100u, round % 2 == 0 ? 1 : 0x4000);
    if (round % 2 != 0) {
      for (std::uint16_t &v : src.px) {
        v = static_cast<std::uint16_t>((v >> 8) * 257);
      }
    }
    const bool premultiplied = round % 4 == 3;
    int calls = 0;
    int read = 0;
    RowResamplerF32 rows = rows_of(src, dw, dh, &calls, &read);
    (rows.gathers() ? gather : scatter) += 1;
    std::vector<float> got(static_cast<std::size_t>(dw) * static_cast<std::size_t>(dh) * 4);
    for (int y = 0; y < dh;) {
      const int n = std::min(dh - y, 1 + static_cast<int>(rng() % 70));
      rows.read(y, n, got.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(dw) * 4,
                premultiplied ? RowResamplerF32::Output::Premultiplied : RowResamplerF32::Output::Straight);
      y += n;
    }
    CHECK(read <= sh);
    const std::vector<double> want = reference_rows(src, dw, dh, premultiplied);
    for (std::size_t i = 0; i < got.size(); ++i) {
      worst = std::max(worst, std::fabs(got[i] - want[i]) * 65535.0);
    }
    if (round % 2 != 0 && !premultiplied) {
      std::vector<std::uint8_t> eight_px(src.px.size());
      for (std::size_t i = 0; i < src.px.size(); ++i) {
        eight_px[i] = static_cast<std::uint8_t>(src.px[i] >> 8);
      }
      Raster eight_src(sw, sh);
      write_pixels(eight_src, 0, 0, eight_px.data(), sw, sh, static_cast<std::size_t>(sw) * 4, pool());
      const Raster eight = std::move(resample_layers({&eight_src}, dw, dh, Resample::Bicubic, pool()).front());
      std::vector<std::uint8_t> tile(got.size());
      read_pixels(eight, IRect{0, 0, dw, dh}, tile.data(), static_cast<std::size_t>(dw) * 4, pool());
      int off = 0;
      for (std::size_t i = 0; i < got.size(); ++i) {
        off = std::max(off, std::abs(static_cast<int>(std::lround(got[i] * 255.0f)) - tile[i]));
      }
      CHECK(off <= 1);
    }
  }
  std::printf("    Float32 row resampler, 60 random sizes (%d gather, %d scatter), random read bands: max %.4f LSB16 against float64\n", gather,
              scatter, worst);
  CHECK(gather > 0 && scatter > 0);
  CHECK(worst < 0.01);
}

TEST(resample_float32_rows_bound_memory_for_large_vertical_reductions) {
  constexpr int kTall = 16384;
  const Wide src = wide_noise(1, kTall, 29u, 0x8000);
  int calls = 0;
  int read = 0;
  RowResamplerF32 rows = rows_of(src, kTall, 1, &calls, &read);
  CHECK(!rows.gathers());
  std::vector<float> got(static_cast<std::size_t>(kTall) * 4);
  rows.read(0, 1, got.data());
  CHECK_EQ(read, kTall);
  const std::vector<double> want = reference_rows(src, kTall, 1, false);
  double worst = 0.0;
  for (std::size_t i = 0; i < got.size(); ++i) {
    worst = std::max(worst, std::fabs(got[i] - want[i]) * 65535.0);
  }
  std::printf("    1x16384 to 16384x1: peak %.1f MiB held (a float row cache would hold %.1f GiB), max %.4f LSB16 against float64\n",
              static_cast<double>(rows.peak_bytes()) / (1 << 20), 16384.0 * 16384.0 * 16.0 / (1 << 30), worst);
  CHECK(rows.peak_bytes() < (std::size_t{48} << 20));
  CHECK(worst < 0.01);
  const Wide wide = wide_noise(3000, 2000, 31u, 0x8000);
  calls = 0;
  read = 0;
  RowResamplerF32 down = rows_of(wide, 30, 20, &calls, &read);
  std::vector<float> small(static_cast<std::size_t>(30) * 20 * 4);
  for (int y = 0; y < 20; y += 7) {
    down.read(y, std::min(7, 20 - y), small.data() + static_cast<std::size_t>(y) * 30 * 4);
  }
  CHECK(down.peak_bytes() < static_cast<std::size_t>(3000) * 8 * 64 + (std::size_t{4} << 20));
}

TEST(resample_float32_rows_keep_sub_lsb_alpha_when_premultiplied) {
  Wide src{650, 1, std::vector<std::uint16_t>(650 * 4, 0)};
  src.px[325 * 4] = 65535;
  src.px[325 * 4 + 3] = 300;
  for (const auto output : {RowResamplerF32::Output::Straight, RowResamplerF32::Output::Premultiplied}) {
    int calls = 0;
    int read = 0;
    RowResamplerF32 rows = rows_of(src, 1, 1, &calls, &read);
    float px[4] = {};
    rows.read(0, 1, px, output);
    if (output == RowResamplerF32::Output::Straight) {
      CHECK(px[0] == 0.0f && px[3] == 0.0f);
    } else {
      CHECK(px[3] > 0.0f && px[3] * 65535.0f < 0.5f);
      CHECK(std::fabs(px[0] - px[3]) < 1e-9f);
    }
  }
}
