#include "service_env.hpp"

#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/geometry/liquify.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace editor;
using namespace service_env;

namespace {

std::vector<std::uint8_t> field_bytes(int gw, int gh, float dx, float dy) {
  std::vector<float> f(static_cast<std::size_t>(gw) * gh * 2);
  for (std::size_t i = 0; i < f.size(); i += 2) {
    f[i] = dx;
    f[i + 1] = dy;
  }
  std::vector<std::uint8_t> out(f.size() * sizeof(float));
  std::memcpy(out.data(), f.data(), out.size());
  return out;
}

}

TEST(liquify_applies_the_backward_displacement_field) {
  Env env;
  Json snap = env.create(64, 32, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  REQUIRE(
      env.commit(doc, rev++,
                 Json::array(
                     {{{"op", "fill.apply"},
                       {"target_id", layer},
                       {"args", {{"color", {255, 0, 0, 255}}, {"rect", {{"x", 10}, {"y", 8}, {"w", 8}, {"h", 8}}}}}}}))
          .ok());
  const auto before = env.read_layer(doc, layer);
  Call zero = env.commit(
      doc, rev++, Json::array({{{"op", "filter.liquify"}, {"target_id", layer}, {"args", {{"gw", 9}, {"gh", 5}}}}}),
      Json::object(), field_bytes(9, 5, 0, 0));
  REQUIRE(zero.ok());
  CHECK(env.read_layer(doc, layer) == before);
  Call shift = env.commit(
      doc, rev++, Json::array({{{"op", "filter.liquify"}, {"target_id", layer}, {"args", {{"gw", 9}, {"gh", 5}}}}}),
      Json::object(), field_bytes(9, 5, -10, 0));
  REQUIRE(shift.ok());
  const auto after = env.read_layer(doc, layer);
  auto alpha = [&](const std::vector<std::uint8_t> &px, int x, int y) {
    return px[(static_cast<std::size_t>(y) * 64 + x) * 4 + 3];
  };
  CHECK_EQ(+alpha(after, 21, 12), 255);
  CHECK_EQ(+alpha(after, 27, 12), 255);
  CHECK_EQ(+alpha(after, 12, 12), 0);
  CHECK_EQ(+alpha(after, 29, 12), 0);
  Call bad = env.commit(
      doc, rev, Json::array({{{"op", "filter.liquify"}, {"target_id", layer}, {"args", {{"gw", 9}, {"gh", 5}}}}}),
      Json::object(), field_bytes(9, 4, 0, 0));
  CHECK_EQ(bad.code(), std::string("INVALID_ARGUMENT"));
}

namespace {

Json patch_points(double x, double y, double w, double h, double dx, double dy, double bulge) {
  Json out = Json::array();
  for (int j = 0; j < 4; ++j) {
    for (int i = 0; i < 4; ++i) {
      const bool mid_i = i == 1 || i == 2;
      const bool mid_j = j == 1 || j == 2;
      const double ox = mid_j && i == 0 ? -bulge : mid_j && i == 3 ? bulge : 0.0;
      const double oy = mid_i && j == 0 ? -bulge : mid_i && j == 3 ? bulge : 0.0;
      out.push_back(x + w * i / 3.0 + dx + ox);
      out.push_back(y + h * j / 3.0 + dy + oy);
    }
  }
  return out;
}

}

TEST(warp_identity_keeps_pixels_and_translation_moves_them) {
  Env env;
  Json snap = env.create(64, 48, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  REQUIRE(env.commit(doc, rev++,
                     Json::array(
                         {{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args",
                            {{"color", {0, 0, 255, 255}}, {"rect", {{"x", 16}, {"y", 12}, {"w", 24}, {"h", 18}}}}}}}))
              .ok());
  const auto before = env.read_layer(doc, layer);
  const Json box = {{"x", 16}, {"y", 12}, {"w", 24}, {"h", 18}};
  auto warp = [&](Json points) {
    return env.commit(
        doc, rev++,
        Json::array({{{"op", "layer.warp"}, {"target_id", layer}, {"args", {{"points", points}, {"box", box}}}}}));
  };
  REQUIRE(warp(patch_points(16, 12, 24, 18, 0, 0, 0)).ok());
  CHECK(env.read_layer(doc, layer) == before);
  REQUIRE(warp(patch_points(16, 12, 24, 18, 7, 0, 0)).ok());
  const auto moved = env.read_layer(doc, layer);
  auto alpha = [](const std::vector<std::uint8_t> &px, int x, int y) {
    return px[(static_cast<std::size_t>(y) * 64 + x) * 4 + 3];
  };
  CHECK_EQ(+alpha(moved, 22, 20), 0);
  CHECK_EQ(+alpha(moved, 23, 20), 255);
  CHECK_EQ(+alpha(moved, 46, 20), 255);
  CHECK_EQ(+alpha(moved, 47, 20), 0);
  REQUIRE(warp(patch_points(23, 12, 24, 18, 0, 0, 6)).ok());
  const auto bulged = env.read_layer(doc, layer);
  int before_count = 0;
  int after_count = 0;
  for (std::size_t k = 3; k < moved.size(); k += 4) {
    before_count += moved[k] > 0;
    after_count += bulged[k] > 0;
  }
  CHECK_EQ(before_count, 24 * 18);
  CHECK(after_count > before_count);
  Json short_points = patch_points(16, 12, 24, 18, 0, 0, 0);
  short_points.erase(short_points.end() - 2, short_points.end());
  CHECK_EQ(warp(short_points).code(), std::string("INVALID_ARGUMENT"));
}

TEST(warp_carries_the_mask_and_keeps_pixels_past_the_canvas) {
  Env env;
  Json snap = env.create(64, 48, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  };
  REQUIRE(commit(Json::array({{{"op", "layer.create"}, {"args", {{"name", "Block"}}}}})).ok());
  const std::string layer = env.snapshot(doc)["nodes"][1]["id"];
  const Json box = {{"x", 16}, {"y", 12}, {"w", 24}, {"h", 18}};
  REQUIRE(
      commit(Json::array(
                 {{{"op", "fill.apply"}, {"target_id", layer}, {"args", {{"color", {0, 0, 255, 255}}, {"rect", box}}}},
                  {{"op", "mask.add"}, {"target_id", layer}, {"args", {{"from", "hide_all"}}}},
                  {{"op", "fill.apply"},
                   {"target_id", layer},
                   {"args",
                    {{"color", {255, 255, 255, 255}},
                     {"rect", {{"x", 16}, {"y", 12}, {"w", 12}, {"h", 18}}},
                     {"channel", "mask"}}}}}))
          .ok());
  auto warp = [&](Json points, Json area) {
    return commit(
        Json::array({{{"op", "layer.warp"}, {"target_id", layer}, {"args", {{"points", points}, {"box", area}}}}}));
  };
  auto mask = [&]() {
    Call c = env.call("mask.read", {{"document_id", doc}, {"layer_id", layer}});
    return std::vector<std::uint8_t>(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  };
  REQUIRE(warp(patch_points(16, 12, 24, 18, 7, 0, 0), box).ok());
  const auto moved = mask();
  CHECK_EQ(+moved[20 * 64 + 22], 0);
  CHECK_EQ(+moved[20 * 64 + 23], 255);
  CHECK_EQ(+moved[20 * 64 + 34], 255);
  CHECK_EQ(+moved[20 * 64 + 35], 0);
  REQUIRE(warp(patch_points(23, 12, 24, 18, 30, 0, 0), {{"x", 23}, {"y", 12}, {"w", 24}, {"h", 18}}).ok());
  const Json node = env.snapshot(doc)["nodes"][1];
  CHECK(node.contains("outside"));
  CHECK(node["mask"].contains("outside"));
  CHECK_EQ(node["content_bounds"]["x"].get<int>(), 53);
  CHECK_EQ(node["content_bounds"]["w"].get<int>(), 24);
}

namespace {

const double kWaveLattice[] = {
    0.0000, -7.9407, 6.4000, -9.8158, 12.8000, -4.3897, 19.2000, 0.6581, 23.4667, 4.0233, 27.7333, 7.2203,
    32.0000, 7.9737, 42.6667, 10.9932, 53.3333, -6.0041, 64.0000, -8.0275, 0.0000, 5.3874, 6.4000, 3.6224,
    12.8000, 7.0434, 19.2000, 10.5104, 23.4667, 12.8216, 27.7333, 15.1534, 32.0000, 15.9825, 42.6667, 18.8126,
    53.3333, 7.5075, 64.0000, 5.3006, 0.0000, 18.7154, 6.4000, 17.0606, 12.8000, 18.4765, 19.2000, 20.3626,
    23.4667, 21.6200, 27.7333, 23.0864, 32.0000, 23.9912, 42.6667, 26.6320, 53.3333, 21.0192, 64.0000,
    18.6286, 0.0000, 32.0434, 6.4000, 30.4988, 12.8000, 29.9096, 19.2000, 30.2148, 23.4667, 30.4184, 27.7333,
    31.0194, 32.0000, 32.0000, 42.6667, 34.4515, 53.3333, 34.5309, 64.0000, 31.9566, 0.0000, 34.7090, 6.4000,
    33.1865, 12.8000, 32.1962, 19.2000, 32.1853, 23.4667, 32.1780, 27.7333, 32.6060, 32.0000, 33.6018,
    42.6667, 36.0153, 53.3333, 37.2332, 64.0000, 34.6222, 0.0000, 37.3746, 6.4000, 35.8741, 12.8000, 34.4828,
    19.2000, 34.1557, 23.4667, 33.9377, 27.7333, 34.1926, 32.0000, 35.2035, 42.6667, 37.5792, 53.3333,
    39.9356, 64.0000, 37.2878, 0.0000, 40.0402, 6.4000, 38.5617, 12.8000, 36.7694, 19.2000, 36.1262, 23.4667,
    35.6974, 27.7333, 35.7792, 32.0000, 36.8053, 42.6667, 39.1431, 53.3333, 42.6379, 64.0000, 39.9534, 0.0000,
    50.7026, 6.4000, 49.3123, 12.8000, 45.9159, 19.2000, 44.0080, 23.4667, 42.7361, 27.7333, 42.1257, 32.0000,
    43.2123, 42.6667, 45.3987, 53.3333, 53.4473, 64.0000, 50.6158, 0.0000, 61.3650, 6.4000, 60.0629, 12.8000,
    55.0624, 19.2000, 51.8898, 23.4667, 49.7747, 27.7333, 48.4721, 32.0000, 49.6193, 42.6667, 51.6542,
    53.3333, 64.2566, 64.0000, 61.2783, 0.0000, 72.0275, 6.4000, 70.8135, 12.8000, 64.2088, 19.2000, 59.7716,
    23.4667, 56.8134, 27.7333, 54.8185, 32.0000, 56.0263, 42.6667, 57.9098, 53.3333, 75.0660, 64.0000, 71.9407
};

Json split_patch_points(const Json &patch) {
  double p[4][4][2];
  for (int j = 0; j < 4; ++j) {
    for (int i = 0; i < 4; ++i) {
      p[j][i][0] = patch[(j * 4 + i) * 2].get<double>();
      p[j][i][1] = patch[(j * 4 + i) * 2 + 1].get<double>();
    }
  }
  auto split = [](const double (*in)[2], double t, double (*out)[2]) {
    for (int c = 0; c < 2; ++c) {
      const double a = in[0][c], b = in[1][c], d = in[2][c], e = in[3][c];
      const double ab = a + (b - a) * t, bd = b + (d - b) * t, de = d + (e - d) * t;
      const double abd = ab + (bd - ab) * t, bde = bd + (de - bd) * t;
      const double mid = abd + (bde - abd) * t;
      const double v[7] = {a, ab, abd, mid, bde, de, e};
      for (int k = 0; k < 7; ++k) {
        out[k][c] = v[k];
      }
    }
  };
  auto thirds = [&](const double (*in)[2], double (*out)[2]) {
    double first[7][2];
    split(in, 1.0 / 3.0, first);
    double rest[7][2];
    split(first + 3, 0.5, rest);
    for (int k = 0; k < 4; ++k) {
      out[k][0] = first[k][0];
      out[k][1] = first[k][1];
    }
    for (int k = 1; k < 7; ++k) {
      out[3 + k][0] = rest[k][0];
      out[3 + k][1] = rest[k][1];
    }
  };
  double rows[4][10][2];
  for (int j = 0; j < 4; ++j) {
    thirds(p[j], rows[j]);
  }
  double grid[10][10][2];
  for (int i = 0; i < 10; ++i) {
    double column[4][2];
    for (int j = 0; j < 4; ++j) {
      column[j][0] = rows[j][i][0];
      column[j][1] = rows[j][i][1];
    }
    double out[10][2];
    thirds(column, out);
    for (int j = 0; j < 10; ++j) {
      grid[j][i][0] = out[j][0];
      grid[j][i][1] = out[j][1];
    }
  }
  Json pts = Json::array();
  for (int j = 0; j < 10; ++j) {
    for (int i = 0; i < 10; ++i) {
      pts.push_back(grid[j][i][0]);
      pts.push_back(grid[j][i][1]);
    }
  }
  return pts;
}

void lattice_point(const WarpGrid &grid, double s, double t, double &x, double &y) {
  int i = 0;
  while (i < grid.cols - 1 && s > grid.us[static_cast<std::size_t>(i) + 1]) {
    ++i;
  }
  int j = 0;
  while (j < grid.rows - 1 && t > grid.vs[static_cast<std::size_t>(j) + 1]) {
    ++j;
  }
  const double u = (s - grid.us[static_cast<std::size_t>(i)]) /
                   (grid.us[static_cast<std::size_t>(i) + 1] - grid.us[static_cast<std::size_t>(i)]);
  const double v = (t - grid.vs[static_cast<std::size_t>(j)]) /
                   (grid.vs[static_cast<std::size_t>(j) + 1] - grid.vs[static_cast<std::size_t>(j)]);
  const WarpPatch patch = warp_grid_patch(grid, i, j);
  const double bu[4] = {(1 - u) * (1 - u) * (1 - u), 3 * u * (1 - u) * (1 - u), 3 * u * u * (1 - u), u * u * u};
  const double bv[4] = {(1 - v) * (1 - v) * (1 - v), 3 * v * (1 - v) * (1 - v), 3 * v * v * (1 - v), v * v * v};
  x = 0;
  y = 0;
  for (int b = 0; b < 4; ++b) {
    for (int a = 0; a < 4; ++a) {
      x += bu[a] * bv[b] * patch.points[(b * 4 + a) * 2];
      y += bu[a] * bv[b] * patch.points[(b * 4 + a) * 2 + 1];
    }
  }
}

}

TEST(warp_grid_of_identity_or_split_patches_matches_a_single_patch) {
  Env env;
  const Json box = {{"x", 16}, {"y", 12}, {"w", 24}, {"h", 18}};
  auto prepare = [&](std::string &doc, std::string &layer) {
    Json snap = env.create(64, 48, Json::array({0, 0, 0, 0}));
    doc = snap["document_id"];
    layer = snap["nodes"][0]["id"];
    Json ops = Json::array();
    for (int k = 0; k < 6; ++k) {
      ops.push_back({{"op", "fill.apply"},
                     {"target_id", layer},
                     {"args",
                      {{"color", {40 * k, 255 - 30 * k, (k * 70) % 255, 255}},
                       {"rect", {{"x", 16 + 4 * k}, {"y", 12}, {"w", 4}, {"h", 18}}}}}});
    }
    REQUIRE(env.commit(doc, 0, ops).ok());
  };
  std::string doc_a, layer_a, doc_b, layer_b;
  prepare(doc_a, layer_a);
  prepare(doc_b, layer_b);
  const auto before = env.read_layer(doc_a, layer_a);
  auto warp = [&](const std::string &doc, const std::string &layer, std::uint64_t rev, Json args) {
    args["box"] = box;
    return env.commit(doc, rev, Json::array({{{"op", "layer.warp"}, {"target_id", layer}, {"args", args}}}));
  };
  const Json identity = split_patch_points(patch_points(16, 12, 24, 18, 0, 0, 0));
  REQUIRE(warp(doc_a, layer_a, 1, {{"points", identity}, {"cols", 3}, {"rows", 3}}).ok());
  CHECK(env.read_layer(doc_a, layer_a) == before);
  const Json bent = patch_points(16, 12, 24, 18, 3, 2, 6);
  REQUIRE(warp(doc_a, layer_a, 2, {{"points", bent}}).ok());
  REQUIRE(warp(doc_b, layer_b, 1, {{"points", split_patch_points(bent)}, {"cols", 3}, {"rows", 3}}).ok());
  const auto single = env.read_layer(doc_a, layer_a);
  const auto grid = env.read_layer(doc_b, layer_b);
  REQUIRE(single.size() == grid.size());
  int worst = 0;
  int differ = 0;
  int painted = 0;
  for (std::size_t k = 0; k < single.size(); ++k) {
    const int d = std::abs(static_cast<int>(single[k]) - static_cast<int>(grid[k]));
    worst = std::max(worst, d);
    differ += d > 0;
    painted += k % 4 == 3 && single[k] > 0;
  }
  std::printf("  3x3 split of a bent patch: max diff %d, %d of %zu bytes differ, %d painted pixels\n", worst, differ,
              single.size(), painted);
  CHECK(painted > 24 * 18);
  CHECK(worst <= 1);
  CHECK(differ * 200 < static_cast<int>(single.size()));
}

TEST(warp_grid_inverts_a_fitted_style_within_half_a_pixel) {
  ThreadPool pool(4);
  Raster src(64, 64);
  std::vector<std::uint8_t> px(64 * 64 * 4);
  for (int y = 0; y < 64; ++y) {
    for (int x = 0; x < 64; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * 64 + x) * 4;
      p[0] = static_cast<std::uint8_t>(std::lround(4 * (x + 0.5)));
      p[1] = static_cast<std::uint8_t>(std::lround(4 * (y + 0.5)));
      p[2] = 0;
      p[3] = 255;
    }
  }
  write_pixels(src, 0, 0, px.data(), 64, 64, 64 * 4, pool);
  WarpGrid grid;
  grid.cols = 3;
  grid.rows = 3;
  grid.us = {0, 0.3, 0.5, 1};
  grid.vs = {0, 0.5, 0.6, 1};
  grid.points.assign(std::begin(kWaveLattice), std::end(kWaveLattice));
  REQUIRE(grid.points.size() == 10 * 10 * 2);
  const Raster out = warp_grid_raster(src, grid, {0, 0, 64, 64}, pool);
  int checked = 0;
  double worst = 0;
  for (int y = 2; y < 62; ++y) {
    for (int x = 2; x < 62; ++x) {
      const std::uint8_t *p = out.pixel(x, y);
      if (!p || p[3] < 255) {
        continue;
      }
      const double s = p[0] / 4.0 / 64.0;
      const double t = p[1] / 4.0 / 64.0;
      if (s < 0.02 || s > 0.98 || t < 0.02 || t > 0.98) {
        continue;
      }
      double fx = 0;
      double fy = 0;
      lattice_point(grid, s, t, fx, fy);
      worst = std::max(worst, std::hypot(fx - (x + 0.5), fy - (y + 0.5)));
      ++checked;
    }
  }
  std::printf("  fitted wave on a 3x3 split grid: %d pixels, worst round trip %.3f px\n", checked, worst);
  CHECK(checked > 2000);
  CHECK(worst <= 0.5);
}

TEST(warp_grid_args_are_validated) {
  Env env;
  Json snap = env.create(32, 32, Json::array({0, 0, 0, 255}));
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  const Json box = {{"x", 0}, {"y", 0}, {"w", 32}, {"h", 32}};
  auto warp = [&](Json args) {
    args["box"] = box;
    return env.commit(doc, 0, Json::array({{{"op", "layer.warp"}, {"target_id", layer}, {"args", args}}}));
  };
  const Json nine = split_patch_points(patch_points(0, 0, 32, 32, 0, 0, 0));
  CHECK_EQ(warp({{"points", nine}, {"cols", 3}, {"rows", 2}}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(warp({{"points", nine}, {"cols", 3}, {"rows", 3}, {"us", {0, 0.5, 0.4, 1}}}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(warp({{"points", nine}, {"cols", 3}, {"rows", 3}, {"vs", {0, 0.5, 1}}}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(warp({{"points", nine}, {"cols", 0}, {"rows", 3}}).code(), std::string("INVALID_ARGUMENT"));
  CHECK(warp({{"points", nine}, {"cols", 3}, {"rows", 3}, {"us", {0, 0.2, 0.7, 1}}}).ok());
}
