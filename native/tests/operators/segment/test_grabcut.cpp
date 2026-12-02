#include "harness.hpp"

#include "editor/operators/segment/grabcut.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <vector>

using namespace editor;

namespace {

ThreadPool &pool() {
  static ThreadPool p(4);
  return p;
}

struct Scene {
  int w = 0;
  int h = 0;
  std::vector<std::uint8_t> px;
  std::vector<std::uint8_t> truth;

  RgbaReader reader() const {
    return [this](const IRect &r, std::uint8_t *dst, std::size_t stride) {
      for (int y = 0; y < r.h; ++y) {
        std::memcpy(dst + static_cast<std::size_t>(y) * stride,
                    px.data() + (static_cast<std::size_t>(r.y + y) * w + r.x) * 4, static_cast<std::size_t>(r.w) * 4);
      }
    };
  }
};

using Inside = std::function<bool(double, double)>;

Scene textured(int w, int h, std::uint32_t seed) {
  Scene s{w, h, std::vector<std::uint8_t>(static_cast<std::size_t>(w) * h * 4), {}};
  s.truth.assign(static_cast<std::size_t>(w) * h, 0);
  std::mt19937 rng(seed);
  std::uniform_int_distribution<int> noise(-22, 22);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const bool stripe = ((x + 2 * y) / 23) % 2 == 0;
      const bool leaf = ((x / 41) * 7 + (y / 37) * 3) % 5 == 0;
      const std::array<int, 3> base = leaf ? std::array<int, 3>{70, 120, 60} : stripe ? std::array<int, 3>{150, 160, 120} : std::array<int, 3>{120, 135, 150};
      std::uint8_t *p = s.px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      for (int c = 0; c < 3; ++c) {
        p[c] = static_cast<std::uint8_t>(std::clamp(base[static_cast<std::size_t>(c)] + noise(rng), 0, 255));
      }
      p[3] = 255;
    }
  }
  return s;
}

void paint(Scene &s, const Inside &inside, std::array<int, 3> a, std::array<int, 3> b, bool truth, std::uint32_t seed) {
  std::mt19937 rng(seed);
  std::uniform_int_distribution<int> noise(-18, 18);
  for (int y = 0; y < s.h; ++y) {
    for (int x = 0; x < s.w; ++x) {
      if (!inside(x + 0.5, y + 0.5)) {
        continue;
      }
      const auto &c = ((x / 9 + y / 13) % 3 == 0) ? b : a;
      std::uint8_t *p = s.px.data() + (static_cast<std::size_t>(y) * s.w + x) * 4;
      for (int k = 0; k < 3; ++k) {
        p[k] = static_cast<std::uint8_t>(std::clamp(c[static_cast<std::size_t>(k)] + noise(rng), 0, 255));
      }
      if (truth) {
        s.truth[static_cast<std::size_t>(y) * s.w + x] = 1;
      }
    }
  }
}

Inside blob(double cx, double cy, double rx, double ry) {
  return [=](double x, double y) {
    const double a = std::atan2(y - cy, x - cx);
    const double r = 1.0 + 0.18 * std::sin(3.0 * a) + 0.08 * std::cos(5.0 * a);
    const double dx = (x - cx) / rx;
    const double dy = (y - cy) / ry;
    return dx * dx + dy * dy <= r * r;
  };
}

std::vector<std::uint8_t> full_cover(const Scene &s, const SegmentResult &seg) {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(s.w) * s.h, 0);
  for (int y = 0; y < seg.rect.h; ++y) {
    std::memcpy(out.data() + static_cast<std::size_t>(seg.rect.y + y) * s.w + seg.rect.x,
                seg.cover.data() + static_cast<std::size_t>(y) * seg.rect.w, static_cast<std::size_t>(seg.rect.w));
  }
  return out;
}

double iou(const std::vector<std::uint8_t> &cover, const std::vector<std::uint8_t> &truth) {
  std::size_t both = 0;
  std::size_t any = 0;
  for (std::size_t i = 0; i < cover.size(); ++i) {
    const bool a = cover[i] >= 128;
    const bool b = truth[i] != 0;
    both += a && b ? 1 : 0;
    any += a || b ? 1 : 0;
  }
  return any ? static_cast<double>(both) / static_cast<double>(any) : 0.0;
}

void note(const char *what, double v) { std::printf("  [grabcut] %s IoU %.4f\n", what, v); }

std::vector<double> octagon(double cx, double cy, double rx, double ry) {
  std::vector<double> pts;
  for (int k = 0; k < 8; ++k) {
    const double a = (k + 0.5) * 3.14159265358979 / 4.0;
    pts.push_back(cx + rx * std::cos(a));
    pts.push_back(cy + ry * std::sin(a));
  }
  return pts;
}

}

TEST(grabcut_box_selects_the_object_on_a_textured_background) {
  Scene s = textured(640, 480, 7);
  paint(s, blob(320, 240, 120, 90), {205, 80, 60}, {170, 55, 95}, true, 11);
  paint(s, blob(185, 135, 6, 6), {205, 80, 60}, {205, 80, 60}, false, 12);
  ObjectSeed seed;
  seed.box = {170, 120, 300, 240};
  SegmentResult seg;
  SegmentStats stats;
  REQUIRE(object_select(s.reader(), s.w, s.h, seed, false, pool(), seg, &stats));
  const double v = iou(full_cover(s, seg), s.truth);
  note("box 640x480", v);
  CHECK(v >= 0.95);
  CHECK(stats.iterations >= 2);
  CHECK(full_cover(s, seg)[static_cast<std::size_t>(135) * s.w + 185] < 128);
}

TEST(grabcut_lasso_keeps_a_neighbour_outside_the_loop) {
  Scene s = textured(640, 480, 8);
  paint(s, blob(260, 240, 100, 90), {205, 80, 60}, {170, 55, 95}, true, 12);
  paint(s, blob(470, 240, 60, 60), {200, 85, 65}, {175, 60, 90}, false, 13);
  ObjectSeed seed;
  seed.polygon = octagon(260, 240, 150, 135);
  seed.box = {110, 105, 300, 270};
  SegmentResult seg;
  REQUIRE(object_select(s.reader(), s.w, s.h, seed, false, pool(), seg));
  const std::vector<std::uint8_t> cover = full_cover(s, seg);
  const double v = iou(cover, s.truth);
  note("lasso 640x480", v);
  CHECK(v >= 0.93);
  CHECK(cover[static_cast<std::size_t>(240) * s.w + 470] < 128);
}

TEST(grabcut_box_around_two_objects_then_one_for_subtract) {
  Scene s = textured(800, 500, 9);
  Scene b = s;
  paint(s, blob(250, 250, 100, 110), {205, 80, 60}, {170, 55, 95}, true, 14);
  paint(s, blob(560, 250, 90, 100), {60, 70, 200}, {90, 60, 170}, false, 15);
  paint(b, blob(250, 250, 100, 110), {205, 80, 60}, {170, 55, 95}, true, 14);
  paint(b, blob(560, 250, 90, 100), {60, 70, 200}, {90, 60, 170}, true, 15);
  ObjectSeed both;
  both.box = {120, 110, 570, 290};
  SegmentResult all;
  REQUIRE(object_select(s.reader(), s.w, s.h, both, false, pool(), all));
  const std::vector<std::uint8_t> union_cover = full_cover(s, all);
  const double vb = iou(union_cover, b.truth);
  note("box around two objects", vb);
  CHECK(vb >= 0.9);
  ObjectSeed right;
  right.box = {440, 120, 240, 260};
  SegmentResult sub;
  REQUIRE(object_select(s.reader(), s.w, s.h, right, false, pool(), sub));
  const std::vector<std::uint8_t> sub_cover = full_cover(s, sub);
  std::vector<std::uint8_t> left(union_cover.size());
  for (std::size_t i = 0; i < left.size(); ++i) {
    left[i] = static_cast<std::uint8_t>(std::max(0, union_cover[i] - sub_cover[i]));
  }
  const double vs = iou(left, s.truth);
  note("subtract the right object", vs);
  CHECK(vs >= 0.9);
}

TEST(grabcut_large_box_cuts_coarse_then_refines_a_full_resolution_band) {
  Scene s = textured(3000, 2000, 10);
  paint(s, blob(1500, 1000, 600, 450), {205, 80, 60}, {170, 55, 95}, true, 16);
  ObjectSeed seed;
  seed.box = {780, 430, 1440, 1140};
  SegmentResult soft;
  SegmentStats stats;
  REQUIRE(object_select(s.reader(), s.w, s.h, seed, false, pool(), soft, &stats));
  CHECK(stats.step > 1);
  CHECK(stats.band_nodes > 0);
  CHECK(stats.band_tiles < 40);
  const std::vector<std::uint8_t> cover = full_cover(s, soft);
  const double v = iou(cover, s.truth);
  note("box 3000x2000 (pyramid + band)", v);
  CHECK(v >= 0.97);
  std::size_t partial = 0;
  for (std::uint8_t c : soft.cover) {
    partial += c > 0 && c < 255 ? 1 : 0;
  }
  CHECK(partial > 1000);
  SegmentResult hard;
  REQUIRE(object_select(s.reader(), s.w, s.h, seed, true, pool(), hard));
  std::size_t hard_partial = 0;
  for (std::uint8_t c : hard.cover) {
    hard_partial += c > 0 && c < 255 ? 1 : 0;
  }
  CHECK_EQ(hard_partial, static_cast<std::size_t>(0));
  CHECK(iou(full_cover(s, hard), s.truth) >= 0.97);
}

TEST(grabcut_band_cut_in_overlapping_pieces_matches_one_whole_band_cut) {
  Scene s = textured(3000, 2000, 41);
  paint(s, blob(1500, 1000, 900, 700), {205, 80, 60}, {170, 55, 95}, true, 42);
  ObjectSeed seed;
  seed.box = {420, 180, 2160, 1640};
  GrabCutTuning whole;
  whole.cut_block = 0;
  SegmentResult one;
  SegmentStats one_stats;
  REQUIRE(object_select(s.reader(), s.w, s.h, seed, true, pool(), one, &one_stats, whole));
  SegmentResult pieces;
  SegmentStats piece_stats;
  REQUIRE(object_select(s.reader(), s.w, s.h, seed, true, pool(), pieces, &piece_stats));
  CHECK(piece_stats.band_pieces > 8);
  CHECK(one_stats.band_pieces <= 2);
  const std::vector<std::uint8_t> a = full_cover(s, one);
  const std::vector<std::uint8_t> b = full_cover(s, pieces);
  std::size_t differ = 0;
  std::size_t on = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    differ += (a[i] >= 128) != (b[i] >= 128) ? 1 : 0;
    on += a[i] >= 128 ? 1 : 0;
  }
  const double vo = iou(a, s.truth);
  const double vp = iou(b, s.truth);
  std::printf("  [grabcut] band in pieces: %zu pieces, %zu of %zu px differ from one cut\n", piece_stats.band_pieces,
              differ, on);
  note("band cut as one graph", vo);
  note("band cut in pieces", vp);
  CHECK(differ * 200000 <= on);
  CHECK(vp >= vo - 0.0005);
}

TEST(grabcut_band_refinement_beats_the_upsampled_coarse_cut) {
  Scene s = textured(3000, 2000, 17);
  paint(s, blob(1500, 1000, 600, 450), {205, 80, 60}, {170, 55, 95}, true, 18);
  ObjectSeed seed;
  seed.box = {780, 430, 1440, 1140};
  SegmentResult refined;
  REQUIRE(object_select(s.reader(), s.w, s.h, seed, true, pool(), refined));
  GrabCutTuning coarse;
  coarse.refine = false;
  SegmentResult rough;
  REQUIRE(object_select(s.reader(), s.w, s.h, seed, true, pool(), rough, nullptr, coarse));
  const double a = iou(full_cover(s, refined), s.truth);
  const double b = iou(full_cover(s, rough), s.truth);
  note("refined band", a);
  note("coarse only", b);
  CHECK(a > b + 0.002);
}

TEST(grabcut_select_subject_finds_the_central_object) {
  Scene s = textured(900, 600, 19);
  paint(s, blob(450, 300, 170, 150), {205, 80, 60}, {170, 55, 95}, true, 20);
  SegmentResult seg;
  REQUIRE(subject_select(s.reader(), s.w, s.h, SubjectBackend::Classic, nullptr, false, pool(), seg));
  const double v = iou(full_cover(s, seg), s.truth);
  note("subject centred", v);
  CHECK(v >= 0.9);
}

TEST(grabcut_select_subject_keeps_a_subject_cut_by_the_bottom_edge) {
  Scene s = textured(900, 600, 21);
  paint(s, blob(450, 520, 190, 260), {205, 80, 60}, {170, 55, 95}, true, 22);
  SegmentResult seg;
  REQUIRE(subject_select(s.reader(), s.w, s.h, SubjectBackend::Classic, nullptr, false, pool(), seg));
  const double v = iou(full_cover(s, seg), s.truth);
  note("subject on the bottom edge", v);
  CHECK(v >= 0.85);
}

TEST(grabcut_subject_model_backend_needs_a_prior) {
  Scene s = textured(400, 300, 23);
  paint(s, blob(200, 150, 80, 70), {205, 80, 60}, {170, 55, 95}, true, 24);
  SegmentResult seg;
  CHECK(!subject_select(s.reader(), s.w, s.h, SubjectBackend::Model, nullptr, false, pool(), seg));
  SubjectPrior prior;
  prior.w = 100;
  prior.h = 75;
  prior.fg.assign(static_cast<std::size_t>(prior.w) * prior.h, 0.0f);
  for (int y = 0; y < prior.h; ++y) {
    for (int x = 0; x < prior.w; ++x) {
      prior.fg[static_cast<std::size_t>(y) * prior.w + x] = s.truth[static_cast<std::size_t>(y * 4 + 2) * s.w + x * 4 + 2];
    }
  }
  REQUIRE(subject_select(s.reader(), s.w, s.h, SubjectBackend::Model, &prior, false, pool(), seg));
  const double v = iou(full_cover(s, seg), s.truth);
  note("subject from a model prior", v);
  CHECK(v >= 0.93);
}

TEST(grabcut_is_deterministic_and_misses_off_canvas_boxes) {
  Scene s = textured(400, 300, 25);
  paint(s, blob(200, 150, 80, 70), {205, 80, 60}, {170, 55, 95}, true, 26);
  ObjectSeed seed;
  seed.box = {100, 60, 200, 180};
  SegmentResult a;
  SegmentResult b;
  REQUIRE(object_select(s.reader(), s.w, s.h, seed, false, pool(), a));
  REQUIRE(object_select(s.reader(), s.w, s.h, seed, false, pool(), b));
  CHECK(a.cover == b.cover);
  ObjectSeed off;
  off.box = {500, 400, 50, 50};
  SegmentResult none;
  CHECK(!object_select(s.reader(), s.w, s.h, off, false, pool(), none));
}

TEST(grabcut_box_holds_a_low_contrast_object) {
  Scene s = textured(800, 600, 27);
  paint(s, blob(250, 450, 120, 90), {175, 120, 95}, {130, 120, 140}, false, 28);
  paint(s, blob(420, 290, 150, 120), {170, 140, 100}, {105, 125, 95}, true, 29);
  ObjectSeed seed;
  seed.box = {240, 140, 360, 300};
  SegmentResult seg;
  REQUIRE(object_select(s.reader(), s.w, s.h, seed, false, pool(), seg));
  const double v = iou(full_cover(s, seg), s.truth);
  note("box, low contrast", v);
  CHECK(v >= 0.85);
}

TEST(grabcut_select_subject_on_a_low_contrast_scene) {
  Scene s = textured(900, 600, 31);
  paint(s, blob(470, 320, 160, 170), {170, 140, 100}, {105, 125, 95}, true, 32);
  SegmentResult seg;
  REQUIRE(subject_select(s.reader(), s.w, s.h, SubjectBackend::Classic, nullptr, false, pool(), seg));
  const double v = iou(full_cover(s, seg), s.truth);
  note("subject, low contrast", v);
  CHECK(v >= 0.8);
}

TEST(grabcut_lasso_through_an_object_stays_inside_the_loop_after_refinement) {
  Scene s = textured(1400, 1000, 33);
  paint(s, blob(700, 500, 330, 280), {205, 80, 60}, {170, 55, 95}, false, 34);
  const std::vector<double> loop = {300, 150, 960, 150, 960, 850, 300, 850};
  ObjectSeed seed;
  seed.polygon = loop;
  seed.box = {300, 150, 661, 701};
  SegmentResult seg;
  SegmentStats stats;
  REQUIRE(object_select(s.reader(), s.w, s.h, seed, false, pool(), seg, &stats));
  CHECK(stats.step > 1);
  const std::vector<std::uint8_t> cover = full_cover(s, seg);
  int outside = 0;
  int inside = 0;
  for (int y = 0; y < s.h; ++y) {
    for (int x = 0; x < s.w; ++x) {
      if (cover[static_cast<std::size_t>(y) * s.w + x] >= 128) {
        (x >= 300 && x < 960 && y >= 150 && y < 850 ? inside : outside) += 1;
      }
    }
  }
  CHECK_EQ(outside, 0);
  CHECK(inside > 100000);
}

TEST(grabcut_select_subject_prefers_the_central_object_to_one_in_a_corner) {
  Scene s = textured(900, 600, 35);
  paint(s, blob(450, 300, 150, 130), {205, 80, 60}, {170, 55, 95}, true, 36);
  paint(s, blob(150, 140, 100, 90), {230, 210, 60}, {210, 190, 40}, false, 37);
  SegmentResult seg;
  REQUIRE(subject_select(s.reader(), s.w, s.h, SubjectBackend::Classic, nullptr, false, pool(), seg));
  const std::vector<std::uint8_t> cover = full_cover(s, seg);
  const double v = iou(cover, s.truth);
  note("subject with a corner distractor", v);
  CHECK(v >= 0.9);
  CHECK(cover[static_cast<std::size_t>(140) * s.w + 150] < 128);
}

TEST(grabcut_fills_a_small_background_coloured_hole_in_the_object) {
  Scene s = textured(640, 480, 39);
  paint(s, blob(320, 240, 130, 100), {205, 80, 60}, {170, 55, 95}, true, 40);
  paint(s, blob(330, 230, 7, 7), {120, 135, 150}, {150, 160, 120}, false, 41);
  ObjectSeed seed;
  seed.box = {160, 110, 320, 260};
  SegmentResult seg;
  REQUIRE(object_select(s.reader(), s.w, s.h, seed, true, pool(), seg));
  const std::vector<std::uint8_t> cover = full_cover(s, seg);
  CHECK_EQ(static_cast<int>(cover[static_cast<std::size_t>(230) * s.w + 330]), 255);
  CHECK(iou(cover, s.truth) >= 0.97);
}

TEST(grabcut_box_through_an_object_selects_the_part_inside) {
  Scene s = textured(900, 600, 43);
  paint(s, blob(500, 300, 260, 200), {235, 235, 230}, {215, 215, 220}, false, 44);
  const IRect box{560, 120, 260, 300};
  for (int y = 0; y < s.h; ++y) {
    for (int x = 0; x < s.w; ++x) {
      const std::uint8_t *p = s.px.data() + (static_cast<std::size_t>(y) * s.w + x) * 4;
      const bool white = p[0] > 190 && p[1] > 190;
      s.truth[static_cast<std::size_t>(y) * s.w + x] = white && x >= box.x && x < box.right() && y >= box.y && y < box.bottom();
    }
  }
  ObjectSeed seed;
  seed.box = box;
  SegmentResult seg;
  REQUIRE(object_select(s.reader(), s.w, s.h, seed, true, pool(), seg));
  const double v = iou(full_cover(s, seg), s.truth);
  note("box through a larger object", v);
  CHECK(v >= 0.9);
}

namespace {

Scene meadow(int w, int h, std::uint32_t seed) {
  Scene s{w, h, std::vector<std::uint8_t>(static_cast<std::size_t>(w) * h * 4), {}};
  s.truth.assign(static_cast<std::size_t>(w) * h, 0);
  std::mt19937 rng(seed);
  std::uniform_int_distribution<int> noise(-14, 14);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const bool straw = y >= h - h / 8 && ((x / 17 + y / 5) % 4 != 0);
      const bool leaf = ((x / 23) * 5 + (y / 19) * 3) % 4 == 0;
      const std::array<int, 3> base = straw  ? std::array<int, 3>{225, 190, 150}
                                      : leaf ? std::array<int, 3>{35, 80, 45}
                                             : std::array<int, 3>{20, 45, 35};
      std::uint8_t *p = s.px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      for (int c = 0; c < 3; ++c) {
        p[c] = static_cast<std::uint8_t>(std::clamp(base[static_cast<std::size_t>(c)] + noise(rng), 0, 255));
      }
      p[3] = 255;
    }
  }
  return s;
}

}

TEST(grabcut_select_subject_keeps_a_part_coloured_like_one_border_strip) {
  Scene s = meadow(900, 600, 51);
  paint(s, blob(500, 290, 190, 120), {235, 235, 232}, {215, 218, 220}, true, 52);
  paint(s, blob(250, 300, 110, 55), {228, 192, 152}, {222, 186, 146}, true, 53);
  SegmentResult seg;
  REQUIRE(subject_select(s.reader(), s.w, s.h, SubjectBackend::Classic, nullptr, false, pool(), seg));
  const std::vector<std::uint8_t> cover = full_cover(s, seg);
  const double v = iou(cover, s.truth);
  note("subject with a part coloured like the bottom strip", v);
  CHECK(v >= 0.9);
  CHECK(cover[static_cast<std::size_t>(300) * s.w + 200] >= 128);
  CHECK(cover[static_cast<std::size_t>(580) * s.w + 450] < 128);
}

TEST(grabcut_subject_seed_score_favours_the_centre) {
  Scene s = textured(900, 600, 55);
  paint(s, blob(450, 300, 70, 60), {205, 80, 60}, {170, 55, 95}, true, 56);
  paint(s, blob(170, 140, 70, 60), {205, 80, 60}, {170, 55, 95}, false, 56);
  auto ratio = [&](float sigma) {
    GrabCutTuning t;
    t.centre_sigma = sigma;
    int lw = 0;
    int lh = 0;
    const std::vector<float> score = subject_seed_score(s.reader(), s.w, s.h, pool(), lw, lh, t);
    const float centre = score[static_cast<std::size_t>(300 * lh / 600) * lw + 450 * lw / 900];
    const float off = score[static_cast<std::size_t>(140 * lh / 600) * lw + 170 * lw / 900];
    std::printf("  [grabcut] seed score sigma %.2f: centre %.3f, off-centre %.3f\n", sigma, centre, off);
    return off > 0.0f ? centre / off : 0.0f;
  };
  CHECK(ratio(0.35f) >= 1.5f);
  const float flat = ratio(1000.0f);
  CHECK(flat > 0.8f && flat < 1.25f);
}

TEST(grabcut_select_subject_grows_its_seed_into_a_faint_part_joined_to_it) {
  Scene s = meadow(900, 600, 51);
  paint(s, blob(500, 290, 190, 120), {235, 235, 232}, {215, 218, 220}, true, 52);
  paint(s, blob(250, 300, 140, 55), {160, 133, 106}, {154, 127, 100}, true, 53);
  SegmentResult seg;
  REQUIRE(subject_select(s.reader(), s.w, s.h, SubjectBackend::Classic, nullptr, false, pool(), seg));
  const std::vector<std::uint8_t> cover = full_cover(s, seg);
  const double v = iou(cover, s.truth);
  note("subject with a faint part joined to it", v);
  CHECK(v >= 0.95);
  CHECK(cover[static_cast<std::size_t>(300) * s.w + 160] >= 128);
}
