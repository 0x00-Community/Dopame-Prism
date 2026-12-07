#include <cmath>
#include "harness.hpp"
#include "service_env.hpp"

#include "editor/model/blend_mode.hpp"
#include "editor/operators/adjust/adjust.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <array>
#include <cstring>
#include <random>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

ThreadPool &pool() {
  static ThreadPool p(4);
  return p;
}

using Bytes = std::vector<std::uint8_t>;
using Px = std::array<int, 4>;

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

std::vector<Px> run(const AdjustParams &p, const std::vector<Px> &in, std::uint8_t k = 255) {
  int w = static_cast<int>(in.size());
  Bytes data(static_cast<std::size_t>(w) * 4);
  for (int i = 0; i < w; ++i) {
    for (int c = 0; c < 4; ++c) {
      data[static_cast<std::size_t>(i) * 4 + c] = static_cast<std::uint8_t>(in[static_cast<std::size_t>(i)][c]);
    }
  }
  Raster r = from_pixels(w, 1, data);
  SelectionPtr mask;
  if (k != 255) {
    mask = make_mask(w, 1, Bytes(static_cast<std::size_t>(w), k));
  }
  apply_adjustment(r, p, pool(), mask.get());
  Bytes out = dump(r);
  std::vector<Px> px(in.size());
  for (int i = 0; i < w; ++i) {
    for (int c = 0; c < 4; ++c) {
      px[static_cast<std::size_t>(i)][c] = out[static_cast<std::size_t>(i) * 4 + c];
    }
  }
  return px;
}

Px one(const AdjustParams &p, Px in, std::uint8_t k = 255) { return run(p, {in}, k)[0]; }

AdjustParams kind(AdjustKind k) {
  AdjustParams p;
  p.kind = k;
  return p;
}

AdjustParams levels(int ib, int iw, float gamma, int ob, int ow) {
  AdjustParams p = kind(AdjustKind::Levels);
  p.in_black = ib;
  p.in_white = iw;
  p.gamma = gamma;
  p.out_black = ob;
  p.out_white = ow;
  return p;
}

AdjustParams hue_sat(int hue, int sat, int light) {
  AdjustParams p = kind(AdjustKind::HueSaturation);
  p.hue = hue;
  p.saturation = sat;
  p.lightness = light;
  return p;
}

AdjustParams threshold(int level) {
  AdjustParams p = kind(AdjustKind::Threshold);
  p.level = level;
  return p;
}

int levels_grey(const AdjustParams &p, int c) { return one(p, {c, c, c, 255})[0]; }

Bytes photo(int w, int h, std::uint32_t seed) {
  std::mt19937 rng(seed);
  Bytes out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = out.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      for (int c = 0; c < 3; ++c) {
        p[c] = static_cast<std::uint8_t>(rng() % 256);
      }
      std::uint32_t a = rng() % 8;
      p[3] = static_cast<std::uint8_t>(a == 0 ? 0 : (a == 1 ? rng() % 256 : 255));
      if (x % 97 == 5) {
        p[1] = p[0];
        p[2] = p[0];
      }
    }
  }
  return out;
}

std::array<std::uint8_t, 3> expected(const AdjustParams &p, const std::uint8_t *px, std::uint8_t k) {
  float t[3];
  adjust_target(p, px, t);
  return {adjust_store(px[0], t[0], k), adjust_store(px[1], t[1], k), adjust_store(px[2], t[2], k)};
}

std::vector<AdjustParams> all_kinds() {
  return {kind(AdjustKind::Invert),       kind(AdjustKind::Desaturate),  threshold(128),
          levels(30, 220, 1.7f, 10, 240), levels(0, 255, 0.45f, 255, 0), hue_sat(73, 40, -20),
          hue_sat(-150, -60, 35),         hue_sat(180, 100, 0)};
}

}

TEST(adjust_invert_desaturate_threshold_golden) {
  AdjustParams inv = kind(AdjustKind::Invert);
  CHECK((one(inv, {10, 200, 255, 255}) == Px{245, 55, 0, 255}));
  CHECK((one(inv, {0, 128, 1, 77}) == Px{255, 127, 254, 77}));
  CHECK((one(inv, {12, 34, 56, 0}) == Px{12, 34, 56, 0}));

  AdjustParams de = kind(AdjustKind::Desaturate);
  CHECK((one(de, {200, 100, 50, 255}) == Px{125, 125, 125, 255}));
  CHECK((one(de, {10, 20, 30, 128}) == Px{20, 20, 20, 128}));
  CHECK((one(de, {201, 0, 0, 255}) == Px{101, 101, 101, 255}));
  CHECK((one(de, {0, 0, 0, 255}) == Px{0, 0, 0, 255}));

  CHECK((one(threshold(128), {128, 128, 128, 255}) == Px{255, 255, 255, 255}));
  CHECK((one(threshold(128), {127, 127, 127, 255}) == Px{0, 0, 0, 255}));
  CHECK((one(threshold(128), {1, 189, 147, 255}) == Px{255, 255, 255, 255}));
  CHECK((one(threshold(129), {1, 189, 147, 255}) == Px{0, 0, 0, 255}));
  CHECK((one(threshold(128), {0, 173, 232, 255}) == Px{255, 255, 255, 255}));
  CHECK((one(threshold(128), {0, 172, 232, 255}) == Px{0, 0, 0, 255}));
  CHECK((one(threshold(128), {6, 215, 0, 200}) == Px{255, 255, 255, 200}));
  CHECK((one(threshold(115), {131, 109, 99, 255}) == Px{0, 0, 0, 255}));
  CHECK((one(threshold(115), {131, 109, 100, 255}) == Px{255, 255, 255, 255}));
  CHECK((one(threshold(1), {2, 0, 0, 255}) == Px{255, 255, 255, 255}));
  CHECK((one(threshold(1), {1, 0, 0, 255}) == Px{0, 0, 0, 255}));
  CHECK((one(threshold(1), {0, 0, 0, 255}) == Px{0, 0, 0, 255}));
  CHECK((one(threshold(255), {255, 255, 255, 255}) == Px{255, 255, 255, 255}));
  CHECK((one(threshold(255), {255, 255, 254, 255}) == Px{255, 255, 255, 255}));
  CHECK((one(threshold(255), {255, 255, 250, 255}) == Px{0, 0, 0, 255}));
}

TEST(adjust_levels_follow_photoshop_in_the_gamma_toe) {
  // Gamma-stage samples read from levels_grayscale.psd's merged image (gray "Levels 3", gamma 1.78), and the plain
  // power law for gamma 1.38 from levels_rgb.psd (native.md §6.116).
  const AdjustParams g178 = levels(0, 255, 1.78f, 0, 255);
  const int toe[][2] = {{2, 7}, {3, 10}, {5, 17}, {8, 26}, {11, 35}, {14, 43}, {17, 51}, {20, 58}, {23, 64}, {27, 72}, {30, 77}, {33, 81}};
  for (const auto &t : toe) { CHECK_EQ(levels_grey(g178, t[0]), t[1]); }
  const AdjustParams g138 = levels(0, 255, 1.38f, 0, 255);
  CHECK_EQ(levels_grey(g138, 1), static_cast<int>(std::floor(255.0 * std::pow(1.0 / 255.0, 1.0 / 1.38) + 0.5)));
  CHECK_EQ(levels_grey(g138, 10), static_cast<int>(std::floor(255.0 * std::pow(10.0 / 255.0, 1.0 / 1.38) + 0.5)));
  // The toe starts above 1.45 in hundredths, the page's test too: float(1.45) is a hair above 1.45 but stays plain.
  const AdjustParams g145 = levels(0, 255, 1.45f, 0, 255);
  const AdjustParams g146 = levels(0, 255, 1.46f, 0, 255);
  const int at[] = {1, 3, 10};
  const int plain145[] = {6, 12, 27};
  const int toe146[] = {3, 7, 23};
  for (int i = 0; i < 3; ++i) {
    CHECK_EQ(levels_grey(g145, at[i]), plain145[i]);
    CHECK_EQ(levels_grey(g146, at[i]), toe146[i]);
  }
}

TEST(adjust_levels_golden) {
  AdjustParams g2 = levels(0, 255, 2.0f, 0, 255);
  CHECK_EQ(levels_grey(g2, 0), 0);
  CHECK_EQ(levels_grey(g2, 50), 113);
  CHECK_EQ(levels_grey(g2, 64), 128);
  CHECK_EQ(levels_grey(g2, 128), 181);
  CHECK_EQ(levels_grey(g2, 200), 226);
  CHECK_EQ(levels_grey(g2, 255), 255);
  AdjustParams g05 = levels(0, 255, 0.5f, 0, 255);
  CHECK_EQ(levels_grey(g05, 50), 10);
  CHECK_EQ(levels_grey(g05, 64), 16);
  CHECK_EQ(levels_grey(g05, 128), 64);
  CHECK_EQ(levels_grey(g05, 200), 157);
  AdjustParams out = levels(0, 255, 1.0f, 20, 200);
  CHECK_EQ(levels_grey(out, 0), 20);
  CHECK_EQ(levels_grey(out, 30), 41);
  CHECK_EQ(levels_grey(out, 128), 110);
  CHECK_EQ(levels_grey(out, 255), 200);
  AdjustParams both = levels(50, 200, 1.7f, 20, 200);
  CHECK_EQ(levels_grey(both, 30), 20);
  CHECK_EQ(levels_grey(both, 50), 20);
  CHECK_EQ(levels_grey(both, 64), 64);  // stage input 24 lies in the gamma toe (native.md §6.116)
  CHECK_EQ(levels_grey(both, 192), 194);
  CHECK_EQ(levels_grey(both, 200), 200);
  CHECK_EQ(levels_grey(both, 220), 200);
  AdjustParams inverted = levels(0, 255, 1.0f, 255, 0);
  CHECK_EQ(levels_grey(inverted, 0), 255);
  CHECK_EQ(levels_grey(inverted, 64), 191);
  CHECK_EQ(levels_grey(inverted, 128), 127);
  AdjustParams low = levels(0, 255, 0.1f, 0, 255);
  CHECK_EQ(levels_grey(low, 64), 0);
  CHECK_EQ(levels_grey(low, 192), 15);
  CHECK_EQ(levels_grey(low, 220), 58);
  AdjustParams high = levels(0, 255, 9.99f, 0, 255);
  CHECK_EQ(levels_grey(high, 30), 205);  // toe
  CHECK_EQ(levels_grey(high, 64), 222);
  CHECK_EQ(levels_grey(high, 192), 248);
  AdjustParams identity = levels(0, 255, 1.0f, 0, 255);
  for (int c = 0; c < 256; ++c) {
    CHECK_EQ(levels_grey(identity, c), c);
  }
  CHECK((one(g2, {64, 128, 200, 90}) == Px{128, 181, 226, 90}));
}

TEST(adjust_hue_saturation_golden) {
  CHECK((one(hue_sat(-60, 0, 0), {255, 0, 0, 255}) == Px{255, 0, 255, 255}));
  CHECK((one(hue_sat(120, 0, 0), {255, 0, 0, 255}) == Px{0, 255, 0, 255}));
  CHECK((one(hue_sat(180, 0, 0), {255, 0, 0, 255}) == Px{0, 255, 255, 255}));
  CHECK((one(hue_sat(-180, 0, 0), {255, 0, 0, 255}) == Px{0, 255, 255, 255}));
  CHECK((one(hue_sat(180, 0, 0), {255, 255, 0, 255}) == Px{0, 0, 255, 255}));
  CHECK((one(hue_sat(120, 0, 0), {255, 0, 255, 255}) == Px{255, 255, 0, 255}));
  CHECK((one(hue_sat(30, 0, 0), {200, 60, 40, 255}) == Px{200, 140, 40, 255}));
  CHECK((one(hue_sat(-170, 0, 0), {200, 60, 40, 255}) == Px{40, 153, 200, 255}));
  CHECK((one(hue_sat(170, 0, 0), {40, 60, 200, 255}) == Px{200, 153, 40, 255}));
  CHECK((one(hue_sat(0, 0, 0), {200, 100, 50, 255}) == Px{200, 100, 50, 255}));

  CHECK((one(hue_sat(0, -100, 0), {200, 100, 50, 255}) == Px{125, 125, 125, 255}));
  CHECK((one(hue_sat(0, 100, 0), {150, 100, 100, 255}) == Px{175, 75, 75, 255}));
  CHECK((one(hue_sat(0, 100, 0), {200, 100, 50, 255}) == Px{250, 83, 0, 255}));
  CHECK((one(hue_sat(0, 50, 0), {200, 100, 50, 255}) == Px{238, 88, 12, 255}));
  CHECK((one(hue_sat(0, -50, 0), {200, 100, 50, 255}) == Px{163, 113, 88, 255}));
  CHECK((one(hue_sat(0, 100, 0), {100, 100, 100, 255}) == Px{100, 100, 100, 255}));
  CHECK((one(hue_sat(90, 100, 0), {100, 100, 100, 255}) == Px{100, 100, 100, 255}));

  CHECK((one(hue_sat(0, 0, 100), {255, 0, 0, 255}) == Px{255, 255, 255, 255}));
  CHECK((one(hue_sat(0, 0, -100), {255, 0, 0, 255}) == Px{0, 0, 0, 255}));
  CHECK((one(hue_sat(0, 0, 50), {255, 0, 0, 255}) == Px{255, 128, 128, 255}));
  CHECK((one(hue_sat(0, 0, -50), {255, 0, 0, 255}) == Px{128, 0, 0, 255}));
  CHECK((one(hue_sat(0, 0, 30), {10, 120, 240, 255}) == Px{84, 161, 245, 255}));
  CHECK((one(hue_sat(0, 0, -30), {10, 120, 240, 255}) == Px{7, 84, 168, 255}));
  CHECK((one(hue_sat(45, -20, 10), {200, 100, 50, 60}) == Px{183, 192, 84, 60}));
}

TEST(adjust_masked_by_half_coverage_golden) {
  CHECK((one(kind(AdjustKind::Invert), {0, 255, 10, 255}, 128) == Px{128, 127, 128, 255}));
  CHECK((one(hue_sat(180, 0, 0), {200, 100, 50, 255}, 128) == Px{125, 125, 125, 255}));
  CHECK((one(hue_sat(180, 0, 100), {0, 0, 0, 255}, 128) == Px{128, 128, 128, 255}));
  CHECK((one(threshold(128), {255, 0, 0, 255}, 128) == Px{127, 0, 0, 255}));

  const int w = 600;
  const int h = 560;
  Bytes mbytes(static_cast<std::size_t>(w) * h, 0);
  for (int y = 20; y < 540; ++y) {
    for (int x = 0; x < w; ++x) {
      mbytes[static_cast<std::size_t>(y) * w + x] = x < 100 ? 0 : (x < 200 ? 128 : 255);
    }
  }
  SelectionPtr mask = make_mask(w, h, mbytes);
  Bytes src = photo(w, h, 7);
  Raster before = from_pixels(w, h, src);
  for (const AdjustParams &p : all_kinds()) {
    Raster masked = before;
    Raster plain = before;
    IRect mr = apply_adjustment(masked, p, pool(), mask.get());
    IRect pr = apply_adjustment(plain, p, pool());
    CHECK(mr == intersect(before.bounds(), mask->bounds()));
    CHECK(pr == before.bounds());
    Bytes mb = dump(masked);
    Bytes pb = dump(plain);
    int bad = 0;
    int half = 0;
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        std::size_t i = (static_cast<std::size_t>(y) * w + x) * 4;
        std::uint8_t k = mbytes[static_cast<std::size_t>(y) * w + x];
        if (k == 0 || src[i + 3] == 0) {
          bad += std::memcmp(mb.data() + i, src.data() + i, 4) != 0 ? 1 : 0;
        } else if (k == 255) {
          bad += std::memcmp(mb.data() + i, pb.data() + i, 4) != 0 ? 1 : 0;
        } else {
          std::array<std::uint8_t, 3> e = expected(p, src.data() + i, k);
          bad += mb[i] != e[0] || mb[i + 1] != e[1] || mb[i + 2] != e[2] || mb[i + 3] != src[i + 3] ? 1 : 0;
          ++half;
        }
        if (src[i + 3] == 0) {
          bad += std::memcmp(pb.data() + i, src.data() + i, 4) != 0 ? 1 : 0;
        }
      }
    }
    CHECK_EQ(bad, 0);
    CHECK(half > 1000);
    CHECK(masked.shares_tile(before, 0, 0) == false);
  }
}

TEST(adjust_matches_per_pixel_formula) {
  const int w = 700;
  const int h = 530;
  Bytes src = photo(w, h, 11);
  std::mt19937 rng(5);
  Bytes mbytes(static_cast<std::size_t>(w) * h);
  for (std::size_t i = 0; i < mbytes.size(); ++i) {
    std::uint32_t r = rng() % 4;
    mbytes[i] = static_cast<std::uint8_t>(r == 0 ? 0 : (r == 1 ? 255 : rng() % 256));
  }
  for (int y = 0; y < 256; ++y) {
    for (int x = 256; x < 512; ++x) {
      mbytes[static_cast<std::size_t>(y) * w + x] = 255;
    }
  }
  SelectionPtr mask = make_mask(w, h, mbytes);
  Raster before = from_pixels(w, h, src);
  for (const AdjustParams &p : all_kinds()) {
    for (int masked = 0; masked < 2; ++masked) {
      Raster r = before;
      apply_adjustment(r, p, pool(), masked ? mask.get() : nullptr);
      Bytes got = dump(r);
      int bad = 0;
      for (std::size_t i = 0; i < src.size(); i += 4) {
        std::uint8_t k = masked ? mbytes[i / 4] : 255;
        if (src[i + 3] == 0 || k == 0) {
          bad += std::memcmp(got.data() + i, src.data() + i, 4) != 0 ? 1 : 0;
          continue;
        }
        std::array<std::uint8_t, 3> e = expected(p, src.data() + i, k);
        bad += got[i] != e[0] || got[i + 1] != e[1] || got[i + 2] != e[2] || got[i + 3] != src[i + 3] ? 1 : 0;
      }
      if (bad != 0) {
        std::fprintf(stderr, "  kind %d masked %d: %d pixels differ\n", static_cast<int>(p.kind), masked, bad);
      }
      CHECK_EQ(bad, 0);
    }
  }
}

TEST(adjust_skips_empty_and_shares_uniform_tiles) {
  Raster empty(300, 300);
  CHECK(apply_adjustment(empty, kind(AdjustKind::Invert), pool()).empty());
  Raster white(600, 600);
  fill_raw(white, {{255, 255, 255, 255}});
  Raster inverted = white;
  IRect r = apply_adjustment(inverted, kind(AdjustKind::Invert), pool());
  CHECK(r == (IRect{0, 0, 600, 600}));
  CHECK(inverted.tile(0, 0) == inverted.tile(1, 0));
  CHECK(inverted.tile(0, 0) == inverted.tile(1, 1));
  CHECK(!inverted.shares_tile(white, 0, 0));
  const std::uint8_t *p = inverted.pixel(10, 10);
  CHECK((Px{p[0], p[1], p[2], p[3]} == Px{0, 0, 0, 255}));
  const std::uint8_t *e = inverted.pixel(599, 599);
  CHECK((Px{e[0], e[1], e[2], e[3]} == Px{0, 0, 0, 255}));
  const std::uint8_t *o = white.pixel(10, 10);
  CHECK((Px{o[0], o[1], o[2], o[3]} == Px{255, 255, 255, 255}));

  Bytes far(static_cast<std::size_t>(600) * 600, 0);
  for (int y = 400; y < 450; ++y) {
    for (int x = 400; x < 450; ++x) {
      far[static_cast<std::size_t>(y) * 600 + x] = 200;
    }
  }
  SelectionPtr sel = make_mask(600, 600, far);
  Raster part = white;
  IRect pr = apply_adjustment(part, kind(AdjustKind::Invert), pool(), sel.get());
  CHECK(pr == (IRect{400, 400, 50, 50}));
  CHECK(part.shares_tile(white, 0, 0));
  CHECK(part.shares_tile(white, 2, 2));
  CHECK(part.shares_tile(white, 1, 1) == false);
  const std::uint8_t *in = part.pixel(420, 420);
  CHECK((Px{in[0], in[1], in[2], in[3]} == Px{55, 55, 55, 255}));

  Raster corner(600, 600);
  Bytes dot = {9, 9, 9, 255};
  write_pixels(corner, 5, 5, dot.data(), 1, 1, 4, pool());
  Raster untouched = corner;
  CHECK(apply_adjustment(untouched, kind(AdjustKind::Invert), pool(), sel.get()).empty());
  CHECK(untouched.shares_tile(corner, 0, 0));
}

TEST(adjust_service_commit_undo_redo_and_errors) {
  Env env;
  Json doc_json = env.create(320, 300);
  std::string doc = doc_json["document_id"];
  std::string bg = doc_json["nodes"][0]["id"];
  std::uint64_t rev = 0;
  Call grad = env.commit(doc, rev++,
                         {{{"op", "gradient.apply"},
                           {"target_id", bg},
                           {"args",
                            {{"kind", "linear"},
                             {"x0", 0},
                             {"y0", 0},
                             {"x1", 320},
                             {"y1", 0},
                             {"from", {255, 40, 0, 255}},
                             {"to", {0, 90, 255, 255}}}}}});
  REQUIRE(grad.ok());
  Bytes before = env.read_layer(doc, bg);
  Bytes composite_before = env.read_composite(doc);

  Json hs{{"op", "adjust.apply"},
          {"target_id", bg},
          {"args", {{"kind", "hue_saturation"}, {"hue", 120}, {"saturation", -30}, {"lightness", 10}}}};
  Call c = env.commit(doc, rev++, {hs});
  REQUIRE(c.ok());
  const Json &rects = c.result()["affected"]["rects"];
  REQUIRE(rects.size() == 1);
  CHECK(rects[0]["layer_id"] == bg);
  CHECK(rects[0]["x"] == 0 && rects[0]["y"] == 0 && rects[0]["w"] == 320 && rects[0]["h"] == 300);
  CHECK(c.result()["affected"]["structure"] == false);
  Bytes after = env.read_layer(doc, bg);
  REQUIRE(after.size() == before.size());
  AdjustParams p = hue_sat(120, -30, 10);
  int bad = 0;
  for (std::size_t i = 0; i < before.size(); i += 4) {
    std::array<std::uint8_t, 3> e = expected(p, before.data() + i, 255);
    bad += after[i] != e[0] || after[i + 1] != e[1] || after[i + 2] != e[2] || after[i + 3] != before[i + 3] ? 1 : 0;
  }
  CHECK_EQ(bad, 0);

  Call u = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev++}});
  REQUIRE(u.ok());
  CHECK(env.read_layer(doc, bg) == before);
  CHECK(env.read_composite(doc) == composite_before);
  Call r = env.call("edit.redo", {{"document_id", doc}, {"expected_revision", rev++}});
  REQUIRE(r.ok());
  CHECK(env.read_layer(doc, bg) == after);

  Json sel{{"op", "selection.set"},
           {"target_id", ""},
           {"args", {{"mode", "replace"}, {"shape", {{"kind", "rect"}, {"x", 100}, {"y", 50}, {"w", 40}, {"h", 30}}}}}};
  Json inv{{"op", "adjust.apply"}, {"target_id", bg}, {"args", {{"kind", "invert"}}}};
  Call masked = env.commit(doc, rev++, {sel, inv});
  REQUIRE(masked.ok());
  const Json &mr = masked.result()["affected"]["rects"];
  REQUIRE(mr.size() == 1);
  CHECK(mr[0]["x"] == 100 && mr[0]["y"] == 50 && mr[0]["w"] == 40 && mr[0]["h"] == 30);
  Bytes inverted = env.read_layer(doc, bg);
  for (int y : {49, 50, 79, 80}) {
    for (int x : {99, 100, 139, 140}) {
      std::size_t i = (static_cast<std::size_t>(y) * 320 + x) * 4;
      bool inside = x >= 100 && x < 140 && y >= 50 && y < 80;
      CHECK_EQ(static_cast<int>(inverted[i]), inside ? 255 - after[i] : after[i]);
    }
  }

  std::size_t lines = env.journal_lines(doc);
  std::uint64_t revision = env.snapshot(doc)["revision"];
  const std::vector<Json> bad_args = {
      {{"kind", "posterize"}},
      Json::object(),
      {{"kind", "threshold"}},
      {{"kind", "threshold"}, {"level", 0}},
      {{"kind", "threshold"}, {"level", 256}},
      {{"kind", "threshold"}, {"level", 12.5}},
      {{"kind", "levels"}, {"in_black", 254}},
      {{"kind", "levels"}, {"in_white", 1}},
      {{"kind", "levels"}, {"in_black", 100}, {"in_white", 101}},
      {{"kind", "levels"}, {"gamma", 0.09}},
      {{"kind", "levels"}, {"gamma", 10}},
      {{"kind", "levels"}, {"gamma", "1"}},
      {{"kind", "levels"}, {"out_black", -1}},
      {{"kind", "levels"}, {"out_white", 256}},
      {{"kind", "hue_saturation"}, {"hue", 181}},
      {{"kind", "hue_saturation"}, {"hue", -181}},
      {{"kind", "hue_saturation"}, {"saturation", 101}},
      {{"kind", "hue_saturation"}, {"lightness", -101}},
  };
  for (const Json &args : bad_args) {
    Call e = env.commit(doc, revision, {{{"op", "adjust.apply"}, {"target_id", bg}, {"args", args}}});
    CHECK_EQ(e.code(), std::string("INVALID_ARGUMENT"));
  }
  Call nf = env.commit(doc, revision, {{{"op", "adjust.apply"}, {"target_id", "L99"}, {"args", {{"kind", "invert"}}}}});
  CHECK_EQ(nf.code(), std::string("NOT_FOUND"));
  CHECK(env.read_layer(doc, bg) == inverted);
  CHECK_EQ(env.snapshot(doc)["revision"].get<std::uint64_t>(), revision);
  CHECK_EQ(env.journal_lines(doc), lines);

  Call ok = env.commit(doc, revision,
                       {{{"op", "adjust.apply"},
                         {"target_id", bg},
                         {"args",
                          {{"kind", "levels"},
                           {"in_black", 0},
                           {"in_white", 2},
                           {"gamma", 9.99},
                           {"out_black", 255},
                           {"out_white", 0}}}}});
  CHECK(ok.ok());

  Json fresh = env.create(64, 64, "transparent");
  std::string fdoc = fresh["document_id"];
  Json tx{{"transaction_id", "v1"},
          {"expected_revision", 0},
          {"origin", "human"},
          {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
          {"operations",
           {{{"op", "adjust.apply"}, {"target_id", fresh["nodes"][0]["id"]}, {"args", {{"kind", "desaturate"}}}}}}};
  Call v = env.call("edit.validate", {{"document_id", fdoc}, {"transaction", tx}});
  REQUIRE(v.ok());
  CHECK_EQ(v.result()["warnings"].size(), static_cast<std::size_t>(1));

  Call caps = env.call("capabilities.list", Json::object());
  bool listed = false;
  for (const Json &op : caps.result()["ops"]) {
    listed = listed || op == "adjust.apply";
  }
  CHECK(listed);
}

TEST(adjust_identity_parameters_keep_every_colour) {
  AdjustParams hs = hue_sat(0, 0, 0);
  AdjustParams lv = levels(0, 255, 1.0f, 0, 255);
  AdjustParams twice = kind(AdjustKind::Invert);
  long bad = 0;
  for (int r = 0; r < 256; ++r) {
    for (int g = 0; g < 256; ++g) {
      for (int b = 0; b < 256; ++b) {
        std::uint8_t px[3] = {static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g), static_cast<std::uint8_t>(b)};
        float t[3];
        adjust_target(hs, px, t);
        for (int c = 0; c < 3; ++c) {
          bad += adjust_store(px[c], t[c], 255) != px[c] ? 1 : 0;
        }
        adjust_target(lv, px, t);
        for (int c = 0; c < 3; ++c) {
          bad += adjust_store(px[c], t[c], 255) != px[c] ? 1 : 0;
        }
      }
    }
    std::uint8_t c8 = static_cast<std::uint8_t>(r);
    std::uint8_t px[3] = {c8, c8, c8};
    float t[3];
    adjust_target(twice, px, t);
    std::uint8_t once = adjust_store(c8, t[0], 255);
    std::uint8_t back[3] = {once, once, once};
    adjust_target(twice, back, t);
    bad += adjust_store(once, t[0], 255) != c8 ? 1 : 0;
  }
  CHECK_EQ(bad, 0L);
}

namespace {

AdjustParams curves(bool inverted) {
  AdjustParams p = kind(AdjustKind::Curves);
  for (int i = 0; i < 256; ++i) {
    p.lut[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(inverted ? 255 - i : i);
  }
  return p;
}

AdjustParams bc(int brightness, int contrast) {
  AdjustParams p = kind(AdjustKind::BrightnessContrast);
  p.brightness = brightness;
  p.contrast = contrast;
  return p;
}

AdjustParams posterize(int levels) {
  AdjustParams p = kind(AdjustKind::Posterize);
  p.posterize = levels;
  return p;
}

}

TEST(adjust_curves_golden) {
  AdjustParams id = curves(false);
  AdjustParams inv = curves(true);
  CHECK((one(id, {10, 200, 255, 255}) == Px{10, 200, 255, 255}));
  CHECK((one(inv, {10, 200, 255, 255}) == Px{245, 55, 0, 255}));
  CHECK((one(inv, {12, 34, 56, 0}) == Px{12, 34, 56, 0}));
  CHECK((one(inv, {0, 128, 255, 255}, 128) == Px{128, 127, 127, 255}));
  AdjustParams step = kind(AdjustKind::Curves);
  for (int i = 0; i < 256; ++i) {
    step.lut[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i < 100 ? 7 : 250);
  }
  CHECK((one(step, {99, 100, 0, 200}) == Px{7, 250, 7, 200}));
  long bad = 0;
  for (int v = 0; v < 256; ++v) {
    bad += levels_grey(id, v) != v ? 1 : 0;
    bad += levels_grey(inv, v) != 255 - v ? 1 : 0;
  }
  CHECK_EQ(bad, 0L);
}

TEST(adjust_brightness_contrast_golden) {
  CHECK_EQ(levels_grey(bc(0, 0), 0), 0);
  CHECK_EQ(levels_grey(bc(0, 0), 77), 77);
  CHECK_EQ(levels_grey(bc(0, 0), 255), 255);
  CHECK_EQ(levels_grey(bc(150, 0), 100), 250);
  CHECK_EQ(levels_grey(bc(150, 0), 200), 255);
  CHECK_EQ(levels_grey(bc(-150, 0), 100), 0);
  CHECK_EQ(levels_grey(bc(-150, 0), 200), 50);
  CHECK_EQ(levels_grey(bc(0, 100), 127), 77);
  CHECK_EQ(levels_grey(bc(0, 100), 128), 178);
  CHECK_EQ(levels_grey(bc(0, 100), 100), 0);
  CHECK_EQ(levels_grey(bc(0, 100), 200), 255);
  CHECK_EQ(levels_grey(bc(0, -50), 0), 64);
  CHECK_EQ(levels_grey(bc(0, -50), 100), 114);
  CHECK_EQ(levels_grey(bc(0, -50), 255), 191);
  CHECK((one(bc(150, 0), {100, 100, 100, 255}, 128) == Px{175, 175, 175, 255}));
  CHECK((one(bc(150, 0), {200, 200, 200, 255}, 128) == Px{228, 228, 228, 255}));
  CHECK((one(bc(150, 0), {9, 9, 9, 0}) == Px{9, 9, 9, 0}));
}

TEST(adjust_posterize_golden) {
  CHECK_EQ(levels_grey(posterize(2), 0), 0);
  CHECK_EQ(levels_grey(posterize(2), 127), 0);
  CHECK_EQ(levels_grey(posterize(2), 128), 255);
  CHECK_EQ(levels_grey(posterize(2), 255), 255);
  CHECK_EQ(levels_grey(posterize(4), 63), 0);
  CHECK_EQ(levels_grey(posterize(4), 64), 85);
  CHECK_EQ(levels_grey(posterize(4), 191), 170);
  CHECK_EQ(levels_grey(posterize(4), 192), 255);
  CHECK_EQ(levels_grey(posterize(3), 85), 0);
  CHECK_EQ(levels_grey(posterize(3), 86), 127);
  CHECK_EQ(levels_grey(posterize(7), 36), 0);
  CHECK_EQ(levels_grey(posterize(7), 37), 42);
  CHECK_EQ(levels_grey(posterize(7), 110), 127);
  CHECK_EQ(levels_grey(posterize(21), 12), 0);
  CHECK_EQ(levels_grey(posterize(21), 13), 12);
  CHECK_EQ(levels_grey(posterize(21), 63), 63);
  CHECK((one(posterize(2), {127, 128, 255, 255}, 128) == Px{63, 192, 255, 255}));
}

TEST(adjust_new_kinds_match_reference_under_selection) {
  const int w = 300;
  const int h = 130;
  Bytes src = photo(w, h, 99);
  Bytes km(static_cast<std::size_t>(w) * h);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      km[static_cast<std::size_t>(y) * w + x] = static_cast<std::uint8_t>((x * 7 + y * 3) % 256);
    }
  }
  SelectionPtr sel = make_mask(w, h, km);
  AdjustParams mono = curves(false);
  for (int i = 0; i < 256; ++i) {
    mono.lut[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((i * i) / 255);
  }
  for (const AdjustParams &p :
       {mono, curves(true), bc(-37, 61), bc(150, -50), bc(-150, 100), posterize(5), posterize(2), posterize(255)}) {
    for (bool masked : {false, true}) {
      Raster r = from_pixels(w, h, src);
      apply_adjustment(r, p, pool(), masked ? sel.get() : nullptr);
      Bytes out = dump(r);
      long bad = 0;
      for (std::size_t i = 0; i < out.size(); i += 4) {
        std::uint8_t k = masked ? km[i / 4] : 255;
        if (src[i + 3] == 0 || k == 0) {
          bad += std::memcmp(out.data() + i, src.data() + i, 4) != 0 ? 1 : 0;
          continue;
        }
        std::array<std::uint8_t, 3> e = expected(p, src.data() + i, k);
        bad += out[i] != e[0] || out[i + 1] != e[1] || out[i + 2] != e[2] || out[i + 3] != src[i + 3] ? 1 : 0;
      }
      CHECK_EQ(bad, 0L);
    }
  }
}

TEST(adjust_new_kinds_service_and_errors) {
  Env env;
  Json doc_json = env.create(64, 32);
  std::string doc = doc_json["document_id"];
  std::string bg = doc_json["nodes"][0]["id"];
  Json fill{{"op", "fill.apply"},
            {"target_id", bg},
            {"args", {{"color", {100, 100, 100, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 64}, {"h", 32}}}}}};
  REQUIRE(env.commit(doc, 0, {fill}).ok());
  Json lut = Json::array();
  for (int i = 0; i < 256; ++i) {
    lut.push_back(255 - i);
  }
  Call c = env.commit(doc, 1,
                      {{{"op", "adjust.apply"}, {"target_id", bg}, {"args", {{"kind", "curves"}, {"lut", lut}}}},
                       {{"op", "adjust.apply"},
                        {"target_id", bg},
                        {"args", {{"kind", "brightness_contrast"}, {"brightness", 50}, {"contrast", 0}}}},
                       {{"op", "adjust.apply"}, {"target_id", bg}, {"args", {{"kind", "posterize"}, {"levels", 2}}}}});
  REQUIRE(c.ok());
  Bytes px = env.read_layer(doc, bg);
  CHECK_EQ(static_cast<int>(px[0]), 255);
  CHECK_EQ(static_cast<int>(px[3]), 255);

  REQUIRE(env.commit(doc, 2, {{{"op", "mask.add"}, {"target_id", bg}, {"args", {{"from", "reveal_all"}}}}}).ok());
  Json half = Json::array();
  for (int i = 0; i < 256; ++i) {
    half.push_back(i / 2);
  }
  Call m = env.commit(
      doc, 3,
      {{{"op", "adjust.apply"}, {"target_id", bg}, {"args", {{"kind", "curves"}, {"lut", half}, {"channel", "mask"}}}},
       {{"op", "adjust.apply"},
        {"target_id", bg},
        {"args", {{"kind", "posterize"}, {"levels", 3}, {"channel", "mask"}}}}});
  REQUIRE(m.ok());
  Call mr = env.call("mask.read", {{"document_id", doc}, {"layer_id", bg}});
  REQUIRE(mr.binary.size == static_cast<std::size_t>(64 * 32));
  CHECK_EQ(static_cast<int>(mr.binary.bytes()[0]), 127);
  CHECK(env.read_layer(doc, bg) == px);

  Json short_lut = lut;
  short_lut.erase(255);
  Json big_lut = lut;
  big_lut[7] = 256;
  Json neg_lut = lut;
  neg_lut[0] = -1;
  Json str_lut = lut;
  str_lut[3] = "x";
  Json frac_lut = lut;
  frac_lut[3] = 1.5;
  std::uint64_t revision = env.snapshot(doc)["revision"];
  const std::vector<Json> bad_args = {
      {{"kind", "curves"}},
      {{"kind", "curves"}, {"lut", short_lut}},
      {{"kind", "curves"}, {"lut", big_lut}},
      {{"kind", "curves"}, {"lut", neg_lut}},
      {{"kind", "curves"}, {"lut", str_lut}},
      {{"kind", "curves"}, {"lut", frac_lut}},
      {{"kind", "curves"}, {"lut", 5}},
      {{"kind", "brightness_contrast"}, {"brightness", 151}},
      {{"kind", "brightness_contrast"}, {"brightness", -151}},
      {{"kind", "brightness_contrast"}, {"contrast", 101}},
      {{"kind", "brightness_contrast"}, {"contrast", -51}},
      {{"kind", "brightness_contrast"}, {"contrast", 2.5}},
      {{"kind", "posterize"}},
      {{"kind", "posterize"}, {"levels", 1}},
      {{"kind", "posterize"}, {"levels", 256}},
  };
  for (const Json &args : bad_args) {
    Call e = env.commit(doc, revision, {{{"op", "adjust.apply"}, {"target_id", bg}, {"args", args}}});
    CHECK_EQ(e.code(), std::string("INVALID_ARGUMENT"));
  }
  CHECK_EQ(env.snapshot(doc)["revision"].get<std::uint64_t>(), revision);
}
