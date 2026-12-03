#include "service_env.hpp"

#include "editor/model/mask.hpp"
#include "editor/operators/adjust/match_color.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/paint/content_aware.hpp"
#include "editor/operators/paint/retouch.hpp"
#include "editor/operators/selection/layer_mask.hpp"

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

namespace {

Raster from_pixels(const std::vector<std::uint8_t> &px, int w, int h, ThreadPool &pool) {
  Raster r(w, h);
  write_pixels(r, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  return r;
}

MaskPtr disc_mask(int w, int h, int cx, int cy, int radius, ThreadPool &pool) {
  const int side = 2 * radius + 1;
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(side) * side, 0);
  for (int y = 0; y < side; ++y) {
    for (int x = 0; x < side; ++x) {
      bytes[static_cast<std::size_t>(y) * side + x] = std::hypot(x - radius, y - radius) <= radius ? 255 : 0;
    }
  }
  return mask_from_bytes(w, h, 0, IRect{cx - radius, cy - radius, side, side}, bytes.data(),
                         static_cast<std::size_t>(side), pool);
}

double spread_in_disc(const Raster &r, int cx, int cy, int radius) {
  double sum = 0;
  double sq = 0;
  int n = 0;
  for (int y = cy - radius; y <= cy + radius; ++y) {
    for (int x = cx - radius; x <= cx + radius; ++x) {
      if (std::hypot(x - cx, y - cy) > radius) {
        continue;
      }
      const double v = r.pixel(x, y)[1];
      sum += v;
      sq += v * v;
      ++n;
    }
  }
  const double mean = sum / n;
  return std::sqrt(std::max(0.0, sq / n - mean * mean));
}

}

TEST(content_aware_keeps_noise_texture_instead_of_flat_patches) {
  ThreadPool pool{4};
  const int w = 360;
  const int h = 240;
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  std::uint32_t state = 12345;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      state = state * 1664525u + 1013904223u;
      const int noise = static_cast<int>((state >> 24) % 101) - 50;
      const int v = x < 180 ? 128 + noise : 128;
      p[0] = p[1] = p[2] = static_cast<std::uint8_t>(v);
      p[3] = 255;
    }
  }
  double spread[2] = {0, 0};
  for (bool texture : {false, true}) {
    Raster r = from_pixels(px, w, h, pool);
    MaskPtr hole = disc_mask(w, h, 140, 120, 30, pool);
    ContentAwareParams params;
    params.seed = 3;
    params.texture = texture;
    std::string error;
    content_aware_fill(r, *hole, params, pool, nullptr, error);
    CHECK(error.empty());
    spread[texture ? 1 : 0] = spread_in_disc(r, 140, 120, 24);
  }
  CHECK(spread[1] > 22.0);
  CHECK(spread[0] < spread[1] / 2);
}

TEST(content_aware_adapts_colour_across_a_lighting_gradient) {
  ThreadPool pool{4};
  const int w = 480;
  const int h = 320;
  std::vector<std::uint8_t> truth(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = truth.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const double stripe = 30.0 * std::sin((x + 0.6 * y) * 0.3);
      p[0] = static_cast<std::uint8_t>(std::clamp(40.0 + x * 0.35 + stripe, 0.0, 255.0));
      p[1] = static_cast<std::uint8_t>(std::clamp(60.0 + y * 0.4 + stripe, 0.0, 255.0));
      p[2] = 120;
      p[3] = 255;
    }
  }
  double worst_of[2] = {0, 0};
  double band_of[2] = {0, 0};
  for (bool adapt : {false, true}) {
    Raster r = from_pixels(truth, w, h, pool);
    MaskPtr hole = disc_mask(w, h, 240, 160, 70, pool);
    ContentAwareParams params;
    params.seed = 5;
    params.adapt = adapt;
    std::string error;
    content_aware_fill(r, *hole, params, pool, nullptr, error);
    CHECK(error.empty());
    double worst = 0;
    double band = 0;
    int band_n = 0;
    for (int y = 100; y <= 220; y += 6) {
      for (int x = 180; x <= 300; x += 6) {
        const double d = std::hypot(x - 240, y - 160);
        if (d > 58) {
          continue;
        }
        double a[2] = {0, 0};
        double t[2] = {0, 0};
        for (int yy = y - 10; yy <= y + 10; ++yy) {
          for (int xx = x - 10; xx <= x + 10; ++xx) {
            for (int k = 0; k < 2; ++k) {
              a[k] += r.pixel(xx, yy)[k];
              t[k] += truth[(static_cast<std::size_t>(yy) * w + xx) * 4 + k];
            }
          }
        }
        for (int k = 0; k < 2; ++k) {
          worst = std::max(worst, std::abs(a[k] - t[k]) / 441.0);
        }
      }
    }
    for (int y = 85; y <= 235; ++y) {
      for (int x = 165; x <= 315; ++x) {
        const double d = std::hypot(x - 240, y - 160);
        if (d < 66 || d > 70) {
          continue;
        }
        for (int k = 0; k < 2; ++k) {
          band += std::abs(r.pixel(x, y)[k] - truth[(static_cast<std::size_t>(y) * w + x) * 4 + k]);
          ++band_n;
        }
      }
    }
    worst_of[adapt ? 1 : 0] = worst;
    band_of[adapt ? 1 : 0] = band / band_n;
  }
  CHECK(worst_of[1] < 12.0);
  CHECK(worst_of[0] > 1.5 * worst_of[1]);
  CHECK(band_of[1] < 7.0);
}

TEST(content_aware_is_deterministic_across_runs_and_thread_counts) {
  ThreadPool one{1};
  ThreadPool four{4};
  const int w = 200;
  const int h = 160;
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      p[0] = static_cast<std::uint8_t>(100 + 60 * std::sin(x * 0.4) + y / 4);
      p[1] = static_cast<std::uint8_t>(90 + 50 * std::cos((x + y) * 0.21));
      p[2] = static_cast<std::uint8_t>(x / 2 + 20);
      p[3] = 255;
    }
  }
  std::vector<std::vector<std::uint8_t>> outs;
  for (ThreadPool *pool : {&four, &four, &one}) {
    Raster r = from_pixels(px, w, h, *pool);
    MaskPtr hole = disc_mask(w, h, 100, 80, 26, *pool);
    ContentAwareParams params;
    params.seed = 11;
    std::string error;
    content_aware_fill(r, *hole, params, *pool, nullptr, error);
    CHECK(error.empty());
    std::vector<std::uint8_t> got(px.size());
    read_pixels(r, IRect{0, 0, w, h}, got.data(), static_cast<std::size_t>(w) * 4, *pool);
    outs.push_back(std::move(got));
  }
  CHECK(outs[0] == outs[1]);
  CHECK(outs[0] == outs[2]);
  CHECK(outs[0] != px);
}

namespace {

std::uint32_t fnv1a(const std::vector<std::uint8_t> &bytes) {
  std::uint32_t h = 2166136261u;
  for (std::uint8_t v : bytes) {
    h = (h ^ v) * 16777619u;
  }
  return h;
}

std::vector<std::uint8_t> golden_scene(int w, int h) {
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const double stripe = 35.0 * std::sin((x + 0.5 * y) * 0.45);
      const bool object = std::hypot(x + 0.5 - w / 2.0, y + 0.5 - h / 2.0) < 20.0;
      p[0] = object ? 250 : static_cast<std::uint8_t>(std::clamp(70.0 + x * 0.3 + stripe, 0.0, 255.0));
      p[1] = object ? 10 : static_cast<std::uint8_t>(std::clamp(110.0 + stripe, 0.0, 255.0));
      p[2] = object ? 200 : static_cast<std::uint8_t>(std::clamp(60.0 + y * 0.5 + stripe, 0.0, 255.0));
      p[3] = 255;
    }
  }
  return px;
}

struct GoldenDoc {
  std::string doc;
  std::string layer;
};

GoldenDoc golden_doc(Env &env, int w, int h) {
  Json snap = env.create(w, h);
  GoldenDoc g;
  g.doc = snap["document_id"];
  const Json rect{{"x", 0}, {"y", 0}, {"w", w}, {"h", h}};
  const Json paste{{"op", "pixels.paste"}, {"target_id", ""}, {"args", {{"rect", rect}, {"name", "P"}}}};
  CHECK(env.commit(g.doc, 0, Json::array({paste}), Json::object(), golden_scene(w, h)).ok());
  const Json now = env.snapshot(g.doc);
  for (const Json &n : now["nodes"]) {
    if (n["name"] == "P") {
      g.layer = n["id"];
    }
  }
  return g;
}

}

TEST(content_aware_outputs_match_the_goldens_recorded_before_adaptation) {
  ThreadPool pool{4};
  const int w = 240;
  const int h = 160;
  std::vector<std::uint32_t> got;
  for (int variant = 0; variant < 2; ++variant) {
    Raster r = from_pixels(golden_scene(w, h), w, h, pool);
    MaskPtr hole = disc_mask(w, h, w / 2, h / 2, 26, pool);
    ContentAwareParams params;
    params.seed = 11;
    params.texture = variant == 0;
    params.adapt = variant == 0;
    std::string error;
    content_aware_fill(r, *hole, params, pool, nullptr, error);
    CHECK(error.empty());
    std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * h * 4);
    read_pixels(r, IRect{0, 0, w, h}, out.data(), static_cast<std::size_t>(w) * 4, pool);
    got.push_back(fnv1a(out));
  }
  Env env;
  {
    GoldenDoc g = golden_doc(env, w, h);
    const Json hole{{"op", "selection.set"},
                    {"target_id", ""},
                    {"args",
                     {{"mode", "replace"},
                      {"shape", {{"kind", "ellipse"}, {"x", 94}, {"y", 54}, {"w", 52}, {"h", 52}}},
                      {"antialias", true},
                      {"feather", 0}}}};
    REQUIRE(env.commit(g.doc, 1, Json::array({hole})).ok());
    const Json fill{{"op", "fill.content_aware"}, {"target_id", g.layer}, {"args", {{"seed", 5}}}};
    REQUIRE(env.commit(g.doc, 2, Json::array({fill})).ok());
    got.push_back(fnv1a(env.read_layer(g.doc, g.layer)));
  }
  {
    GoldenDoc g = golden_doc(env, w, h);
    Json dabs = Json::array();
    for (int k = 0; k <= 40; ++k) {
      const double a = k * 2.0 * 3.14159265358979323846 / 40.0 * 0.97;
      dabs.push_back(w / 2.0 + 24.0 * std::cos(a));
      dabs.push_back(h / 2.0 + 24.0 * std::sin(a));
    }
    const Json remove{{"op", "stroke.remove"},
                      {"target_id", g.layer},
                      {"args", {{"strokes", Json::array({Json{{"size", 8}, {"dabs", dabs}}})}, {"seed", 5}}}};
    REQUIRE(env.commit(g.doc, 1, Json::array({remove})).ok());
    got.push_back(fnv1a(env.read_layer(g.doc, g.layer)));
  }
  {
    GoldenDoc g = golden_doc(env, w, h);
    Json dabs = Json::array();
    for (int k = -3; k <= 3; ++k) {
      dabs.push_back(w / 2 + k * 6);
      dabs.push_back(h / 2);
    }
    const Json spot{
        {"op", "stroke.apply"},
        {"target_id", g.layer},
        {"args", {{"tool", "spot_heal"}, {"type", "content_aware"}, {"size", 54}, {"hardness", 1.0}, {"dabs", dabs}}}};
    REQUIRE(env.commit(g.doc, 1, Json::array({spot})).ok());
    got.push_back(fnv1a(env.read_layer(g.doc, g.layer)));
  }
  const std::vector<std::uint32_t> want{143306867u, 714171592u, 2311191204u, 3003275031u, 2151080370u};
  CHECK(got == want);
  if (got != want) {
    for (std::uint32_t v : got) {
      std::printf("  golden %u\n", v);
    }
  }
}
