#include "harness.hpp"
#include "service_env.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/geometry/resize.hpp"
#include "editor/operators/geometry/seam_carve.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>
#include <tuple>

using namespace editor;
using namespace service_env;

namespace {

RgbaImage squares() {
  RgbaImage a;
  a.w = 60;
  a.h = 20;
  a.px.assign(static_cast<std::size_t>(a.w) * a.h * 4, 0);
  for (int y = 0; y < a.h; ++y) {
    for (int x = 0; x < a.w; ++x) {
      std::uint8_t *p = a.px.data() + (static_cast<std::size_t>(y) * a.w + x) * 4;
      const bool red = y >= 8 && y < 13 && ((x >= 10 && x < 15) || (x >= 45 && x < 50));
      p[0] = red ? 220 : 128;
      p[1] = red ? 20 : 128;
      p[2] = red ? 20 : 128;
      p[3] = 255;
    }
  }
  return a;
}

int reds(const RgbaImage &a) {
  int n = 0;
  for (std::size_t i = 0; i < a.px.size(); i += 4) {
    n += a.px[i] > 200 && a.px[i + 1] < 40;
  }
  return n;
}

namespace reference {

RgbaImage transpose(const RgbaImage &a) {
  RgbaImage t;
  t.w = a.h;
  t.h = a.w;
  t.px.resize(a.px.size());
  for (int y = 0; y < a.h; ++y) {
    for (int x = 0; x < a.w; ++x) {
      const std::uint8_t *s = a.px.data() + (static_cast<std::size_t>(y) * a.w + x) * 4;
      std::uint8_t *d = t.px.data() + (static_cast<std::size_t>(x) * t.w + y) * 4;
      std::copy(s, s + 4, d);
    }
  }
  return t;
}

std::vector<float> luminance(const RgbaImage &a) {
  std::vector<float> l(static_cast<std::size_t>(a.w) * a.h);
  for (std::size_t i = 0; i < l.size(); ++i) {
    const std::uint8_t *p = a.px.data() + i * 4;
    l[i] = (luma601(p[0], p[1], p[2])) * (p[3] / 255.0f) + p[3] * 0.25f;
  }
  return l;
}

std::vector<int> min_seam(const RgbaImage &a, std::vector<float> *costs = nullptr) {
  const int w = a.w;
  const int h = a.h;
  const std::vector<float> l = luminance(a);
  auto at = [&](int x, int y) {
    return l[static_cast<std::size_t>(std::clamp(y, 0, h - 1)) * w + std::clamp(x, 0, w - 1)];
  };
  std::vector<float> m(static_cast<std::size_t>(w) * h);
  std::vector<std::int8_t> from(static_cast<std::size_t>(w) * h, 0);
  auto energy = [&](int x, int y) {
    return std::fabs(at(x + 1, y) - at(x - 1, y)) + std::fabs(at(x, y + 1) - at(x, y - 1));
  };
  for (int x = 0; x < w; ++x) {
    m[static_cast<std::size_t>(x)] = energy(x, 0);
  }
  for (int y = 1; y < h; ++y) {
    const float *prev = m.data() + static_cast<std::size_t>(y - 1) * w;
    float *row = m.data() + static_cast<std::size_t>(y) * w;
    std::int8_t *choice = from.data() + static_cast<std::size_t>(y) * w;
    for (int x = 0; x < w; ++x) {
      const float up = std::fabs(at(x + 1, y) - at(x - 1, y));
      float best = prev[x] + up;
      std::int8_t pick = 0;
      if (x > 0) {
        const float left = prev[x - 1] + up + std::fabs(at(x, y - 1) - at(x - 1, y));
        if (left < best) {
          best = left;
          pick = -1;
        }
      }
      if (x + 1 < w) {
        const float right = prev[x + 1] + up + std::fabs(at(x, y - 1) - at(x + 1, y));
        if (right < best) {
          best = right;
          pick = 1;
        }
      }
      row[x] = best + energy(x, y);
      choice[x] = pick;
    }
  }
  std::vector<int> seam(static_cast<std::size_t>(h));
  const float *last = m.data() + static_cast<std::size_t>(h - 1) * w;
  seam[static_cast<std::size_t>(h - 1)] = static_cast<int>(std::min_element(last, last + w) - last);
  for (int y = h - 1; y > 0; --y) {
    const int x = seam[static_cast<std::size_t>(y)];
    seam[static_cast<std::size_t>(y - 1)] = x + from[static_cast<std::size_t>(y) * w + x];
  }
  if (costs) {
    *costs = std::move(m);
  }
  return seam;
}

void remove_seam(RgbaImage &a, const std::vector<int> &seam, std::vector<int> *index) {
  const int w = a.w;
  for (int y = 0; y < a.h; ++y) {
    const int s = seam[static_cast<std::size_t>(y)];
    std::uint8_t *row = a.px.data() + static_cast<std::size_t>(y) * w * 4;
    std::copy(row + (s + 1) * 4, row + w * 4, row + s * 4);
    if (index) {
      int *irow = index->data() + static_cast<std::size_t>(y) * w;
      std::copy(irow + s + 1, irow + w, irow + s);
    }
  }
  RgbaImage out;
  out.w = w - 1;
  out.h = a.h;
  out.px.resize(static_cast<std::size_t>(out.w) * out.h * 4);
  std::vector<int> packed;
  if (index) {
    packed.resize(static_cast<std::size_t>(out.w) * out.h);
  }
  for (int y = 0; y < a.h; ++y) {
    std::copy(a.px.data() + static_cast<std::size_t>(y) * w * 4,
              a.px.data() + static_cast<std::size_t>(y) * w * 4 + static_cast<std::size_t>(out.w) * 4,
              out.px.data() + static_cast<std::size_t>(y) * out.w * 4);
    if (index) {
      std::copy(index->data() + static_cast<std::size_t>(y) * w,
                index->data() + static_cast<std::size_t>(y) * w + out.w,
                packed.data() + static_cast<std::size_t>(y) * out.w);
    }
  }
  a = std::move(out);
  if (index) {
    *index = std::move(packed);
  }
}

RgbaImage widen(const RgbaImage &a, int extra) {
  RgbaImage work = a;
  std::vector<int> index(static_cast<std::size_t>(a.w) * a.h);
  for (int y = 0; y < a.h; ++y) {
    for (int x = 0; x < a.w; ++x) {
      index[static_cast<std::size_t>(y) * a.w + x] = x;
    }
  }
  std::vector<std::vector<int>> picked(static_cast<std::size_t>(a.h));
  for (int k = 0; k < extra; ++k) {
    const std::vector<int> seam = min_seam(work);
    for (int y = 0; y < a.h; ++y) {
      picked[static_cast<std::size_t>(y)].push_back(
          index[static_cast<std::size_t>(y) * work.w + seam[static_cast<std::size_t>(y)]]);
    }
    remove_seam(work, seam, &index);
  }
  RgbaImage out;
  out.w = a.w + extra;
  out.h = a.h;
  out.px.resize(static_cast<std::size_t>(out.w) * out.h * 4);
  for (int y = 0; y < a.h; ++y) {
    std::vector<int> dup(static_cast<std::size_t>(a.w), 0);
    for (int x : picked[static_cast<std::size_t>(y)]) {
      ++dup[static_cast<std::size_t>(x)];
    }
    const std::uint8_t *src = a.px.data() + static_cast<std::size_t>(y) * a.w * 4;
    std::uint8_t *dst = out.px.data() + static_cast<std::size_t>(y) * out.w * 4;
    int o = 0;
    for (int x = 0; x < a.w; ++x) {
      const std::uint8_t *p = src + x * 4;
      const std::uint8_t *q = src + std::min(x + 1, a.w - 1) * 4;
      for (int n = 0; n < dup[static_cast<std::size_t>(x)]; ++n) {
        for (int c = 0; c < 4; ++c) {
          dst[o * 4 + c] = static_cast<std::uint8_t>((p[c] + q[c] + 1) / 2);
        }
        ++o;
      }
      std::copy(p, p + 4, dst + o * 4);
      ++o;
    }
  }
  return out;
}

RgbaImage carve_width(RgbaImage a, int width) {
  while (a.w > width) {
    remove_seam(a, min_seam(a), nullptr);
  }
  while (a.w < width) {
    a = widen(a, std::min(width - a.w, std::max(1, a.w / 2)));
  }
  return a;
}

RgbaImage seam_carve(const RgbaImage &src, int width, int height) {
  if (src.w <= 0 || src.h <= 0) {
    return src;
  }
  RgbaImage out = carve_width(src, width);
  if (height != out.h) {
    out = transpose(carve_width(transpose(out), height));
  }
  return out;
}

}

RgbaImage random_image(int w, int h, int variant, std::mt19937 &rng) {
  RgbaImage a;
  a.w = w;
  a.h = h;
  a.px.resize(static_cast<std::size_t>(w) * h * 4);
  const int cx = static_cast<int>(rng() % static_cast<unsigned>(w));
  const int cy = static_cast<int>(rng() % static_cast<unsigned>(h));
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = a.px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      if (variant == 0) {
        for (int c = 0; c < 4; ++c) {
          p[c] = static_cast<std::uint8_t>(rng());
        }
      } else if (variant == 1) {
        const int d = (x - cx) * (x - cx) + (y - cy) * (y - cy);
        p[0] = static_cast<std::uint8_t>((x * 7 + y * 3) & 255);
        p[1] = static_cast<std::uint8_t>(d < w * h / 8 ? 200 : 40);
        p[2] = static_cast<std::uint8_t>(128 + (rng() % 5));
        p[3] = 255;
      } else if (variant == 2) {
        const bool block = x / 5 % 3 == 0 && y / 4 % 2 == 1;
        p[0] = p[1] = p[2] = block ? 30 : 128;
        p[3] = 255;
      } else {
        p[0] = static_cast<std::uint8_t>(rng() % 4 * 60);
        p[1] = static_cast<std::uint8_t>(x * 255 / std::max(1, w - 1));
        p[2] = 90;
        p[3] = static_cast<std::uint8_t>(rng() % 3 == 0 ? 0 : 255);
      }
    }
  }
  return a;
}

bool same_bits(const std::vector<float> &a, const std::vector<float> &b) {
  return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
}

}

TEST(seam_carving_matches_the_per_seam_full_recompute) {
  std::mt19937 rng(2024);
  ThreadPool pool(4);
  int cases = 0;
  int mismatched = 0;
  const std::pair<int, int> sizes[] = {{1, 1},   {1, 6},   {6, 1},  {2, 3},    {5, 4},    {23, 17},
                                       {40, 31}, {64, 9},  {9, 64}, {150, 12}, {12, 150}};
  for (const auto &[w, h] : sizes) {
    for (int variant = 0; variant < 4; ++variant) {
      const RgbaImage a = random_image(w, h, variant, rng);
      const std::pair<int, int> targets[] = {{std::max(1, w * 2 / 3), h},
                                             {w, std::max(1, h * 3 / 5)},
                                             {w * 5 / 2 + 1, h},
                                             {w + 3, h * 2 + 1},
                                             {std::max(1, w / 2), h + 5},
                                             {1, 1}};
      for (const auto &[tw, th] : targets) {
        const RgbaImage slow = reference::seam_carve(a, tw, th);
        for (ThreadPool *p : {static_cast<ThreadPool *>(nullptr), &pool}) {
          const RgbaImage fast = seam_carve(a, tw, th, p);
          mismatched += fast.w != slow.w || fast.h != slow.h || fast.px != slow.px;
          ++cases;
        }
      }
    }
  }
  CHECK_EQ(cases, 528);
  CHECK_EQ(mismatched, 0);
}

TEST(seam_carver_keeps_its_cost_map_equal_to_a_full_dp_after_every_seam) {
  std::mt19937 rng(7);
  int steps = 0;
  int bad_costs = 0;
  int bad_seams = 0;
  int bad_pixels = 0;
  for (int variant = 0; variant < 4; ++variant) {
    const RgbaImage a = random_image(37, 29, variant, rng);
    SeamCarver carver(a);
    RgbaImage work = a;
    while (carver.width() > 1) {
      std::vector<float> full;
      const std::vector<int> expected = reference::min_seam(work, &full);
      bad_costs += !same_bits(carver.costs(), full);
      const std::vector<int> seam = carver.seam();
      bad_seams += seam != expected;
      carver.remove(seam);
      reference::remove_seam(work, expected, nullptr);
      const RgbaImage now = carver.gather(a);
      bad_pixels += now.w != work.w || now.px != work.px;
      ++steps;
    }
  }
  CHECK_EQ(steps, 4 * 36);
  CHECK_EQ(bad_costs, 0);
  CHECK_EQ(bad_seams, 0);
  CHECK_EQ(bad_pixels, 0);
}

TEST(seam_carving_keeps_objects_when_shrinking_and_growing) {
  const RgbaImage a = squares();
  CHECK_EQ(reds(a), 50);
  const RgbaImage narrow = seam_carve(a, 40, 20);
  CHECK_EQ(narrow.w, 40);
  CHECK_EQ(narrow.h, 20);
  CHECK_EQ(reds(narrow), 50);
  const RgbaImage wide = seam_carve(a, 90, 20);
  CHECK_EQ(wide.w, 90);
  CHECK_EQ(reds(wide), 50);
  const RgbaImage both = seam_carve(a, 50, 14);
  CHECK_EQ(both.w, 50);
  CHECK_EQ(both.h, 14);
  CHECK_EQ(reds(both), 50);
}

TEST(content_aware_scale_op_moves_the_carved_box) {
  Env env;
  Json snap = env.create(64, 32, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  REQUIRE(env.commit(doc, rev++,
                     Json::array(
                         {{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args",
                            {{"color", {90, 90, 90, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 40}, {"h", 20}}}}}}}))
              .ok());
  Call scaled = env.commit(doc, rev++,
                           Json::array({{{"op", "layer.content_aware_scale"},
                                         {"target_id", layer},
                                         {"args",
                                          {{"box", {{"x", 0}, {"y", 0}, {"w", 40}, {"h", 20}}},
                                           {"target", {{"x", 4}, {"y", 2}, {"w", 30}, {"h", 25}}}}}}}));
  REQUIRE(scaled.ok());
  const auto px = env.read_layer(doc, layer);
  auto alpha = [&](int x, int y) { return +px[(static_cast<std::size_t>(y) * 64 + x) * 4 + 3]; };
  CHECK_EQ(alpha(0, 0), 0);
  CHECK_EQ(alpha(4, 2), 255);
  CHECK_EQ(alpha(33, 26), 255);
  CHECK_EQ(alpha(34, 26), 0);
  CHECK_EQ(alpha(33, 27), 0);
}

TEST(image_rotate_arbitrary_grows_the_canvas_and_fills_the_corners) {
  auto run = [](bool fill, double angle) {
    Env env;
    Json snap = env.create(100, 50, Json::array({0, 0, 255, 255}));
    const std::string doc = snap["document_id"];
    const std::string layer = snap["nodes"][0]["id"];
    Json args = {{"rotation", "arbitrary"}, {"angle", angle}};
    if (fill) {
      args["fill"] = {255, 255, 255, 255};
    }
    Call c = env.commit(doc, 0, Json::array({{{"op", "image.rotate"}, {"target_id", ""}, {"args", args}}}));
    CHECK(c.ok());
    Json s = env.snapshot(doc);
    return std::make_tuple(s["width"].get<int>(), s["height"].get<int>(), env.read_layer(doc, layer));
  };
  const auto first = run(true, 30.0);
  const int w = std::get<0>(first);
  const int h = std::get<1>(first);
  const std::vector<std::uint8_t> &filled = std::get<2>(first);
  CHECK_EQ(w, 112);
  CHECK_EQ(h, 94);
  auto at = [&](const std::vector<std::uint8_t> &px, int x, int y, int c) {
    return +px[(static_cast<std::size_t>(y) * w + x) * 4 + c];
  };
  CHECK_EQ(at(filled, 1, 1, 0), 255);
  CHECK_EQ(at(filled, 1, 1, 3), 255);
  CHECK_EQ(at(filled, 56, 47, 2), 255);
  CHECK_EQ(at(filled, 56, 47, 0), 0);
  auto [w2, h2, bare] = run(false, 30.0);
  CHECK_EQ(w2, 112);
  CHECK_EQ(at(bare, 1, 1, 3), 0);
  CHECK_EQ(at(bare, 56, 47, 3), 255);
  auto [w3, h3, quarter] = run(false, 90.0);
  CHECK_EQ(w3, 50);
  CHECK_EQ(h3, 100);
  CHECK_EQ(quarter.size(), static_cast<std::size_t>(50 * 100 * 4));
  (void)h2;
}

TEST(history_snapshots_restore_an_earlier_state_as_a_step) {
  Env env;
  Json snap = env.create(16, 16, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  auto fill = [&](int r) {
    return env.commit(
        doc, rev++, Json::array({{{"op", "fill.apply"}, {"target_id", layer}, {"args", {{"color", {r, 0, 0, 255}}}}}}));
  };
  REQUIRE(fill(100).ok());
  const auto first = env.read_layer(doc, layer);
  Call taken = env.call("history.snapshot", {{"document_id", doc}});
  REQUIRE(taken.ok());
  CHECK_EQ(taken.result()["snapshots"][0]["name"].get<std::string>(), std::string("Snapshot 1"));
  REQUIRE(fill(200).ok());
  REQUIRE(
      env.commit(doc, rev++, Json::array({{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Extra"}}}}}))
          .ok());
  CHECK_EQ(env.snapshot(doc)["nodes"].size(), 2u);
  Call back = env.commit(
      doc, rev++, Json::array({{{"op", "history.snapshot.restore"}, {"target_id", ""}, {"args", {{"index", 0}}}}}));
  REQUIRE(back.ok());
  CHECK_EQ(env.snapshot(doc)["nodes"].size(), 1u);
  CHECK(env.read_layer(doc, layer) == first);
  CHECK(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}}).ok());
  CHECK_EQ(env.snapshot(doc)["nodes"].size(), 2u);
  CHECK_EQ(env.commit(doc, env.snapshot(doc)["revision"].get<std::uint64_t>(),
                      Json::array({{{"op", "history.snapshot.restore"}, {"target_id", ""}, {"args", {{"index", 3}}}}}))
               .code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(content_aware_scale_keeps_pixels_past_the_canvas_and_refuses_masks) {
  Env env;
  Json snap = env.create(64, 32, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "layer.create"}, {"args", {{"name", "Block"}}}}})).ok());
  const std::string layer = env.snapshot(doc)["nodes"][1]["id"];
  REQUIRE(env.commit(doc, rev++,
                     Json::array(
                         {{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args",
                            {{"color", {90, 90, 90, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 40}, {"h", 20}}}}}}}))
              .ok());
  auto scale = [&](int x) {
    return env.commit(doc, rev,
                      Json::array({{{"op", "layer.content_aware_scale"},
                                    {"target_id", layer},
                                    {"args",
                                     {{"box", {{"x", 0}, {"y", 0}, {"w", 40}, {"h", 20}}},
                                      {"target", {{"x", x}, {"y", 2}, {"w", 30}, {"h", 20}}}}}}}));
  };
  REQUIRE(scale(50).ok());
  ++rev;
  const Json node = env.snapshot(doc)["nodes"][1];
  CHECK_EQ(node["content_bounds"]["x"].get<int>(), 50);
  CHECK_EQ(node["content_bounds"]["w"].get<int>(), 30);
  REQUIRE(env.commit(doc, rev++,
                     Json::array({{{"op", "mask.add"}, {"target_id", layer}, {"args", {{"from", "reveal_all"}}}}}))
              .ok());
  CHECK_EQ(scale(0).code(), std::string("INVALID_ARGUMENT"));
}

namespace {

RgbaImage opaque_noise(int w, int h, std::mt19937 &rng) {
  RgbaImage a;
  a.w = w;
  a.h = h;
  a.px.resize(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < a.px.size(); ++i) {
    a.px[i] = i % 4 == 3 ? 255 : static_cast<std::uint8_t>(rng());
  }
  return a;
}

bool row_holds(const RgbaImage &a, int y, const std::uint8_t *segment, int n) {
  const std::uint8_t *row = a.px.data() + static_cast<std::size_t>(y) * a.w * 4;
  for (int x = 0; x + n <= a.w; ++x) {
    if (std::memcmp(row + static_cast<std::size_t>(x) * 4, segment, static_cast<std::size_t>(n) * 4) == 0) {
      return true;
    }
  }
  return false;
}

std::vector<std::uint8_t> column(const RgbaImage &a, int x, int y0, int y1) {
  std::vector<std::uint8_t> out;
  for (int y = y0; y < y1; ++y) {
    const std::uint8_t *p = a.px.data() + (static_cast<std::size_t>(y) * a.w + x) * 4;
    out.insert(out.end(), p, p + 4);
  }
  return out;
}

bool column_holds(const RgbaImage &a, int x, const std::vector<std::uint8_t> &segment) {
  const int n = static_cast<int>(segment.size() / 4);
  for (int y = 0; y + n <= a.h; ++y) {
    if (column(a, x, y, y + n) == segment) {
      return true;
    }
  }
  return false;
}

RgbaImage bicubic(const RgbaImage &a, int w, int h, ThreadPool &pool) {
  Raster raster(a.w, a.h);
  write_pixels(raster, 0, 0, a.px.data(), a.w, a.h, static_cast<std::size_t>(a.w) * 4, pool);
  const std::vector<Raster> scaled = resample_layers({&raster}, w, h, Resample::Bicubic, pool);
  RgbaImage out;
  out.w = w;
  out.h = h;
  out.px.resize(static_cast<std::size_t>(w) * h * 4);
  read_pixels(scaled[0], {0, 0, w, h}, out.px.data(), static_cast<std::size_t>(w) * 4, pool);
  return out;
}

}

TEST(content_aware_scale_keeps_protected_pixels_through_a_30_percent_shrink) {
  std::mt19937 rng(11);
  ThreadPool pool(4);
  const RgbaImage a = opaque_noise(80, 40, rng);
  CarveOptions options;
  options.protect.assign(static_cast<std::size_t>(80) * 40, 0);
  for (int y = 10; y < 30; ++y) {
    for (int x = 30; x < 54; ++x) {
      options.protect[static_cast<std::size_t>(y) * 80 + x] = 255;
    }
  }
  const RgbaImage narrow = content_aware_scale(a, 56, 40, options, pool);
  REQUIRE(narrow.w == 56 && narrow.h == 40);
  int kept = 0;
  int carved = 0;
  const RgbaImage free = seam_carve(a, 56, 40, &pool);
  for (int y = 10; y < 30; ++y) {
    const std::uint8_t *segment = a.px.data() + (static_cast<std::size_t>(y) * 80 + 30) * 4;
    kept += row_holds(narrow, y, segment, 24);
    carved += row_holds(free, y, segment, 24);
  }
  CHECK_EQ(kept, 20);
  CHECK(carved < 20);
  const RgbaImage short_image = content_aware_scale(a, 80, 28, options, pool);
  REQUIRE(short_image.w == 80 && short_image.h == 28);
  int columns = 0;
  for (int x = 30; x < 54; ++x) {
    columns += column_holds(short_image, x, column(a, x, 10, 30));
  }
  CHECK_EQ(columns, 24);
  CHECK_EQ(options.protect.size(), skin_tones(a).size());
}

TEST(content_aware_scale_amount_blends_carving_with_a_plain_resize) {
  std::mt19937 rng(5);
  ThreadPool pool(4);
  const RgbaImage a = random_image(70, 30, 1, rng);
  CarveOptions plain;
  plain.amount = 0.0;
  const RgbaImage zero = content_aware_scale(a, 49, 21, plain, pool);
  const RgbaImage resized = bicubic(a, 49, 21, pool);
  CHECK(zero.w == resized.w && zero.h == resized.h && zero.px == resized.px);
  const CarveOptions full;
  const RgbaImage hundred = content_aware_scale(a, 49, 21, full, pool);
  const RgbaImage carved = seam_carve(a, 49, 21, &pool);
  CHECK(hundred.px == carved.px);
  CarveOptions half;
  half.amount = 0.5;
  const RgbaImage mixed = content_aware_scale(a, 49, 21, half, pool);
  CHECK_EQ(mixed.w, 49);
  CHECK_EQ(mixed.h, 21);
  CHECK(mixed.px != zero.px);
  CHECK(mixed.px != hundred.px);
}

TEST(content_aware_scale_protects_skin_tones) {
  std::mt19937 rng(3);
  ThreadPool pool(4);
  RgbaImage a = opaque_noise(60, 24, rng);
  for (int y = 6; y < 18; ++y) {
    for (int x = 24; x < 40; ++x) {
      std::uint8_t *p = a.px.data() + (static_cast<std::size_t>(y) * 60 + x) * 4;
      p[0] = static_cast<std::uint8_t>(205 + (x + y) % 20);
      p[1] = static_cast<std::uint8_t>(150 + (x * 3) % 15);
      p[2] = static_cast<std::uint8_t>(120 + (y * 5) % 15);
    }
  }
  const std::vector<std::uint8_t> skin = skin_tones(a);
  int found = 0;
  for (int y = 6; y < 18; ++y) {
    for (int x = 24; x < 40; ++x) {
      found += skin[static_cast<std::size_t>(y) * 60 + x] == 255;
    }
  }
  CHECK_EQ(found, 12 * 16);
  CarveOptions options;
  options.skin = true;
  const RgbaImage narrow = content_aware_scale(a, 42, 24, options, pool);
  int kept = 0;
  for (int y = 6; y < 18; ++y) {
    kept += row_holds(narrow, y, a.px.data() + (static_cast<std::size_t>(y) * 60 + 24) * 4, 16);
  }
  CHECK_EQ(kept, 12);
}

TEST(content_aware_scale_op_reads_the_protect_channel_and_checks_its_args) {
  Env env;
  Json snap = env.create(64, 32, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  };
  Json fills = Json::array();
  for (int x = 0; x < 40; x += 4) {
    const int v = (x * 37) % 255;
    fills.push_back({{"op", "fill.apply"},
                     {"target_id", layer},
                     {"args", {{"color", {v, 255 - v, (v * 3) % 255, 255}}, {"rect", {{"x", x}, {"y", 0}, {"w", 4}, {"h", 20}}}}}});
  }
  REQUIRE(commit(fills).ok());
  REQUIRE(commit(Json::array({{{"op", "channel.create"}, {"args", {{"name", "Keep"}}}}})).ok());
  const std::string channel = env.snapshot(doc)["channels"][0]["id"];
  REQUIRE(commit(Json::array({{{"op", "fill.apply"},
                               {"target_id", layer},
                               {"args",
                                {{"channel", "alpha"},
                                 {"channel_id", channel},
                                 {"color", {255, 255, 255, 255}},
                                 {"rect", {{"x", 12}, {"y", 0}, {"w", 12}, {"h", 20}}}}}}}))
              .ok());
  const auto before = env.read_layer(doc, layer);
  auto scale = [&](Json extra) {
    Json args = {{"box", {{"x", 0}, {"y", 0}, {"w", 40}, {"h", 20}}}, {"target", {{"x", 0}, {"y", 0}, {"w", 28}, {"h", 20}}}};
    args.update(extra);
    return commit(Json::array({{{"op", "layer.content_aware_scale"}, {"target_id", layer}, {"args", args}}}));
  };
  CHECK_EQ(scale({{"protect", {{"channel_id", "missing"}}}}).code(), std::string("NOT_FOUND"));
  CHECK_EQ(scale({{"amount", 120}}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(scale({{"protect", "Keep"}}).code(), std::string("INVALID_ARGUMENT"));
  REQUIRE(scale({{"protect", {{"channel_id", channel}}}, {"amount", 100}, {"skin", false}}).ok());
  const auto after = env.read_layer(doc, layer);
  for (int y = 0; y < 20; ++y) {
    std::vector<std::uint8_t> segment(before.begin() + (y * 64 + 12) * 4, before.begin() + (y * 64 + 24) * 4);
    bool found = false;
    for (int x = 0; x + 12 <= 28 && !found; ++x) {
      found = std::equal(segment.begin(), segment.end(), after.begin() + (y * 64 + x) * 4);
    }
    CHECK(found);
  }
}
