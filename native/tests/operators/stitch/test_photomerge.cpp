#include "harness.hpp"
#include "panorama_scene.hpp"
#include "service_env.hpp"

#include "editor/base/sha256.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/stitch/features.hpp"
#include "editor/operators/stitch/photomerge.hpp"
#include "editor/operators/stitch/registration.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <cmath>
#include <cstdio>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;
namespace ps = panorama_scene;

namespace {

constexpr double kPi = 3.141592653589793;

struct Shot {
  std::vector<ps::View> views;
  std::vector<ps::Image> images;
  std::vector<Raster> rasters;
};

Shot shoot(const ps::Image &scene, double radius, const std::vector<ps::View> &views, int w, int h, ThreadPool &pool) {
  Shot s;
  s.views = views;
  for (const ps::View &v : views) {
    s.images.push_back(ps::render_view(scene, radius, v, w, h));
    Raster r(w, h);
    write_pixels(r, 0, 0, s.images.back().rgba.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
    s.rasters.push_back(std::move(r));
  }
  return s;
}

std::vector<PanoSource> sources(const Shot &s) {
  std::vector<PanoSource> out;
  for (const Raster &r : s.rasters) {
    out.push_back({&r, IRect{0, 0, r.width(), r.height()}});
  }
  return out;
}

struct Accuracy {
  double mean = 0.0;
  double max = 0.0;
  int samples = 0;
};

Accuracy pair_error(const Shot &s, const PhotomergeResult &res) {
  Accuracy a;
  double sum = 0.0;
  const int n = static_cast<int>(s.views.size());
  for (int i = 0; i < n; ++i) {
    for (int j = 0; j < n; ++j) {
      if (i == j || !res.placed[static_cast<std::size_t>(i)] || !res.placed[static_cast<std::size_t>(j)]) {
        continue;
      }
      const int w = s.images[static_cast<std::size_t>(i)].width;
      const int h = s.images[static_cast<std::size_t>(i)].height;
      for (int y = 0; y < h; y += 8) {
        for (int x = 0; x < w; x += 8) {
          double tx = 0.0;
          double ty = 0.0;
          if (!ps::true_map(s.views[static_cast<std::size_t>(i)], s.views[static_cast<std::size_t>(j)], w, h, w, h, x, y, tx, ty)) {
            continue;
          }
          double cx = 0.0;
          double cy = 0.0;
          double ex = 0.0;
          double ey = 0.0;
          if (!res.map.to_canvas(i, x, y, cx, cy) || !res.map.to_source(j, cx, cy, ex, ey)) {
            a.max = 1e9;
            continue;
          }
          const double e = std::hypot(ex - tx, ey - ty);
          sum += e;
          a.max = std::max(a.max, e);
          ++a.samples;
        }
      }
    }
  }
  a.mean = a.samples ? sum / a.samples : 1e9;
  return a;
}

std::vector<std::uint8_t> composite(const PhotomergeResult &res) {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(res.width) * static_cast<std::size_t>(res.height) * 4, 0);
  for (int y = 0; y < res.height; ++y) {
    for (int x = 0; x < res.width; ++x) {
      std::uint8_t *d = out.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(res.width) + static_cast<std::size_t>(x)) * 4;
      for (std::size_t k = 0; k < res.layers.size(); ++k) {
        if (res.masks[k] && res.masks[k]->at(x, y) == 0) {
          continue;
        }
        const std::uint8_t *p = res.layers[k].pixel(x, y);
        if (p && p[3] > 0) {
          d[0] = p[0];
          d[1] = p[1];
          d[2] = p[2];
          d[3] = p[3];
        }
      }
    }
  }
  return out;
}

double seam_excess(const PhotomergeResult &res, const std::vector<std::uint8_t> &img, const std::vector<std::uint8_t> &ref, bool at_seam = true) {
  auto label = [&](int x, int y) {
    for (std::size_t k = 0; k < res.masks.size(); ++k) {
      if (res.masks[k] && res.masks[k]->at(x, y) == 255) {
        return static_cast<int>(k);
      }
    }
    return -1;
  };
  auto luma = [&](const std::vector<std::uint8_t> &px, int x, int y) {
    const std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(res.width) + static_cast<std::size_t>(x)) * 4;
    return 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2];
  };
  double seam = 0.0;
  int ns = 0;
  double all = 0.0;
  int na = 0;
  for (int y = 0; y < res.height; ++y) {
    for (int x = 0; x < res.width - 1; ++x) {
      const int a = label(x, y);
      const int b = label(x + 1, y);
      if (a < 0 || b < 0) {
        continue;
      }
      const double gr = luma(ref, x + 1, y) - luma(ref, x, y);
      if ((a != b) == at_seam) {
        seam += std::fabs((luma(img, x + 1, y) - luma(img, x, y)) - gr);
        ++ns;
      }
      all += std::fabs(gr);
      ++na;
    }
  }
  return ns && na ? (seam / ns) / (all / na) : 0.0;
}

std::vector<ps::View> fan(int count, double step_deg, double focal, const std::vector<double> &gains) {
  std::vector<ps::View> out;
  for (int k = 0; k < count; ++k) {
    ps::View v;
    const double yaw = (k - (count - 1) / 2.0) * step_deg * kPi / 180.0;
    v.rotation = ps::rotation_ypr(yaw, 0.02 * ((k % 2) ? 1 : -1), 0.01 * k);
    v.focal = focal;
    v.gain = gains.empty() ? 1.0 : gains[static_cast<std::size_t>(k) % gains.size()];
    out.push_back(v);
  }
  return out;
}

void print_stats(const char *what, const PhotomergeResult &r, const Accuracy &a) {
  std::printf("  %s: %s/%s %dx%d placed %d pairs %d rms %.3f max %.3f err mean %.3f max %.3f f %.1f bands %d (%d/%d tiles) "
              "ms prep %.0f feat %.0f match %.0f align %.0f low %.0f seams %.0f warp %.0f blend %.0f\n",
              what, pano_layout_name(r.stats.layout), pano_projection_name(r.stats.projection), r.width, r.height, r.stats.placed,
              r.stats.pairs, r.stats.rms, r.stats.max_error, a.mean, a.max, r.stats.focal, r.stats.bands, r.stats.blended_tiles,
              r.stats.corrected_tiles, r.stats.ms_prepare, r.stats.ms_features, r.stats.ms_match, r.stats.ms_align, r.stats.ms_low,
              r.stats.ms_seams, r.stats.ms_warp, r.stats.ms_blend);
}

}

TEST(stitch_features_match_a_shifted_crop) {
  const ps::Image scene = ps::make_scene(700, 400, 3);
  GrayImage a;
  GrayImage b;
  a.width = b.width = 400;
  a.height = b.height = 300;
  for (int y = 0; y < 300; ++y) {
    for (int x = 0; x < 400; ++x) {
      const std::uint8_t *p = scene.at(x + 20, y + 40);
      const std::uint8_t *q = scene.at(x + 157, y + 63);
      a.px.push_back(static_cast<std::uint8_t>((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8));
      b.px.push_back(static_cast<std::uint8_t>((q[0] * 77 + q[1] * 150 + q[2] * 29) >> 8));
    }
  }
  const FeatureSet fa = detect_features(a, FeatureParams{});
  const FeatureSet fb = detect_features(b, FeatureParams{});
  CHECK(fa.points.size() > 500);
  const std::vector<FeatureMatch> m = match_features(fa, fb, 0.8f, 80);
  int good = 0;
  int near = 0;
  for (const FeatureMatch &x : m) {
    const Keypoint &p = fa.points[static_cast<std::size_t>(x.a)];
    const Keypoint &q = fb.points[static_cast<std::size_t>(x.b)];
    const double e = std::hypot(p.x - 137.0 - q.x, p.y - 23.0 - q.y);
    good += e < 1.0;
    near += e < 3.0;
  }
  std::printf("  features %zu / %zu, matches %zu, within 1 px %d, within 3 px %d\n", fa.points.size(), fb.points.size(), m.size(), good, near);
  CHECK(m.size() > 100);
  CHECK(near > static_cast<int>(m.size() * 95 / 100));
  CHECK(good > static_cast<int>(m.size() * 8 / 10));
}

TEST(stitch_ransac_recovers_a_homography_among_outliers) {
  const Homography truth{1.05, 0.04, 31.0, -0.03, 0.97, -12.0, 2e-4, -1e-4, 1.0};
  std::vector<PointPair> pts;
  ps::Lcg rng(7);
  for (int k = 0; k < 300; ++k) {
    const double x = rng.uniform() * 800 - 400;
    const double y = rng.uniform() * 600 - 300;
    const double w = truth[6] * x + truth[7] * y + truth[8];
    double u = (truth[0] * x + truth[1] * y + truth[2]) / w;
    double v = (truth[3] * x + truth[4] * y + truth[5]) / w;
    if (k % 5 < 2) {
      u = rng.uniform() * 800 - 400;
      v = rng.uniform() * 600 - 300;
    } else {
      u += (rng.uniform() - 0.5) * 0.5;
      v += (rng.uniform() - 0.5) * 0.5;
    }
    pts.push_back({x, y, u, v});
  }
  const PairEstimate e = estimate_pair(pts, MotionModel::Homography, 2.0, 42);
  const PairEstimate again = estimate_pair(pts, MotionModel::Homography, 2.0, 42);
  REQUIRE(e.ok);
  CHECK(e.h == again.h);
  CHECK(e.inliers.size() >= 175);
  double worst = 0.0;
  for (int y = -300; y <= 300; y += 100) {
    for (int x = -400; x <= 400; x += 100) {
      const double w0 = truth[6] * x + truth[7] * y + truth[8];
      const double w1 = e.h[6] * x + e.h[7] * y + e.h[8];
      worst = std::max(worst, std::hypot((truth[0] * x + truth[1] * y + truth[2]) / w0 - (e.h[0] * x + e.h[1] * y + e.h[2]) / w1,
                                         (truth[3] * x + truth[4] * y + truth[5]) / w0 - (e.h[3] * x + e.h[4] * y + e.h[5]) / w1));
    }
  }
  std::printf("  inliers %zu, iterations %d, worst corner error %.3f px\n", e.inliers.size(), e.iterations, worst);
  CHECK(worst < 0.3);
}

TEST(photomerge_three_rotated_views_align_below_a_pixel) {
  ThreadPool pool(4);
  const ps::Image scene = ps::make_scene(2400, 900, 11);
  const Shot s = shoot(scene, 2400 / (2 * kPi), fan(3, 28.0, 520.0, {0.85, 1.0, 1.2}), 480, 360, pool);
  PhotomergeParams p;
  const PhotomergeResult r = photomerge(sources(s), p, pool);
  const Accuracy a = pair_error(s, r);
  print_stats("auto", r, a);
  CHECK_EQ(r.stats.placed, 3);
  CHECK(a.mean < 0.5);
  CHECK(a.max < 1.5);
  const double g0 = r.stats.gains[0][1] * 0.85;
  const double g2 = r.stats.gains[2][1] * 1.2;
  std::printf("  gain-corrected exposure ratio %.3f\n", g2 / g0);
  CHECK(std::fabs(g2 / g0 - 1.0) < 0.05);
}

TEST(photomerge_layouts_choose_their_projection) {
  ThreadPool pool(4);
  const ps::Image scene = ps::make_scene(2400, 900, 12);
  const Shot s = shoot(scene, 2400 / (2 * kPi), fan(3, 28.0, 520.0, {}), 480, 360, pool);
  const PanoLayout layouts[] = {PanoLayout::Perspective, PanoLayout::Cylindrical, PanoLayout::Spherical, PanoLayout::Collage,
                                PanoLayout::Reposition};
  const PanoProjection want[] = {PanoProjection::Perspective, PanoProjection::Cylindrical, PanoProjection::Spherical,
                                 PanoProjection::Planar, PanoProjection::Planar};
  for (int k = 0; k < 5; ++k) {
    PhotomergeParams p;
    p.layout = layouts[k];
    p.blend = false;
    const PhotomergeResult r = photomerge(sources(s), p, pool);
    const Accuracy a = pair_error(s, r);
    print_stats(pano_layout_name(p.layout), r, a);
    CHECK(r.stats.projection == want[k]);
    CHECK_EQ(r.stats.placed, 3);
    if (k < 3) {
      CHECK(a.mean < 0.5);
    }
    CHECK(r.masks[0] == nullptr);
  }
}

TEST(photomerge_full_circle_closes_without_drift) {
  ThreadPool pool(4);
  const ps::Image scene = ps::make_scene(3000, 800, 13);
  const double focal = 240.0 / std::tan(40.0 * kPi / 180.0);
  std::vector<ps::View> views;
  for (int k = 0; k < 6; ++k) {
    ps::View v;
    v.rotation = ps::rotation_ypr(k * 60.0 * kPi / 180.0, 0.01 * k, -0.005 * k);
    v.focal = focal;
    views.push_back(v);
  }
  const Shot s = shoot(scene, 3000 / (2 * kPi), views, 480, 360, pool);
  PhotomergeParams p;
  p.layout = PanoLayout::Cylindrical;
  const PhotomergeResult r = photomerge(sources(s), p, pool);
  const Accuracy a = pair_error(s, r);
  print_stats("circle", r, a);
  CHECK_EQ(r.stats.placed, 6);
  CHECK(a.mean < 0.6);
  CHECK(a.max < 2.0);
  CHECK(std::fabs(r.stats.focal - focal) / focal < 0.01);
}

TEST(photomerge_reposition_and_collage_recover_planar_moves) {
  ThreadPool pool(4);
  const ps::Image scene = ps::make_scene(900, 500, 14);
  std::vector<Raster> rasters;
  const int offs[3][2] = {{0, 0}, {230, 17}, {455, 40}};
  for (const auto &o : offs) {
    Raster r(400, 400);
    std::vector<std::uint8_t> px;
    for (int y = 0; y < 400; ++y) {
      for (int x = 0; x < 400; ++x) {
        const std::uint8_t *q = scene.at(x + o[0], std::min(499, y + o[1]));
        px.insert(px.end(), q, q + 4);
      }
    }
    write_pixels(r, 0, 0, px.data(), 400, 400, 1600, pool);
    rasters.push_back(std::move(r));
  }
  std::vector<PanoSource> src;
  for (const Raster &r : rasters) {
    src.push_back({&r, IRect{0, 0, 400, 400}});
  }
  PhotomergeParams p;
  p.layout = PanoLayout::Reposition;
  const PhotomergeResult r = photomerge(src, p, pool);
  std::printf("  reposition %dx%d\n", r.width, r.height);
  CHECK_EQ(r.width, 855);
  CHECK_EQ(r.height, 440);
  for (int k = 0; k < 3; ++k) {
    double cx = 0.0;
    double cy = 0.0;
    REQUIRE(r.map.to_canvas(k, 0, 0, cx, cy));
    CHECK_NEAR(cx, offs[k][0], 0.3);
    CHECK_NEAR(cy, offs[k][1], 0.3);
  }
  const double sim[3][4] = {{1.0, 0.0, 250, 300}, {0.92, 4.0, 470, 310}, {1.06, -3.0, 690, 290}};
  auto to_scene = [&](int k, double x, double y, double &sx, double &sy) {
    const double a = sim[k][1] * kPi / 180.0;
    const double s = sim[k][0];
    sx = s * (std::cos(a) * (x - 199.5) - std::sin(a) * (y - 199.5)) + sim[k][2];
    sy = s * (std::sin(a) * (x - 199.5) + std::cos(a) * (y - 199.5)) + sim[k][3];
  };
  auto from_scene = [&](int k, double sx, double sy, double &x, double &y) {
    const double a = sim[k][1] * kPi / 180.0;
    const double s = sim[k][0];
    const double dx = (sx - sim[k][2]) / s;
    const double dy = (sy - sim[k][3]) / s;
    x = std::cos(a) * dx + std::sin(a) * dy + 199.5;
    y = -std::sin(a) * dx + std::cos(a) * dy + 199.5;
  };
  std::vector<Raster> turned;
  for (int k = 0; k < 3; ++k) {
    Raster r(400, 400);
    std::vector<std::uint8_t> px;
    for (int y = 0; y < 400; ++y) {
      for (int x = 0; x < 400; ++x) {
        double sx = 0.0;
        double sy = 0.0;
        to_scene(k, x, y, sx, sy);
        double c[3];
        ps::sample_scene(scene, sx, sy, c);
        px.push_back(static_cast<std::uint8_t>(std::lround(c[0])));
        px.push_back(static_cast<std::uint8_t>(std::lround(c[1])));
        px.push_back(static_cast<std::uint8_t>(std::lround(c[2])));
        px.push_back(255);
      }
    }
    write_pixels(r, 0, 0, px.data(), 400, 400, 1600, pool);
    turned.push_back(std::move(r));
  }
  src.clear();
  for (const Raster &t : turned) {
    src.push_back({&t, IRect{0, 0, 400, 400}});
  }
  p.layout = PanoLayout::Collage;
  const PhotomergeResult c = photomerge(src, p, pool);
  double worst = 0.0;
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) {
      if (i == j) {
        continue;
      }
      for (int y = 20; y < 400; y += 40) {
        for (int x = 20; x < 400; x += 40) {
          double sx = 0.0;
          double sy = 0.0;
          double tx = 0.0;
          double ty = 0.0;
          to_scene(i, x, y, sx, sy);
          from_scene(j, sx, sy, tx, ty);
          if (tx < 0 || ty < 0 || tx > 399 || ty > 399) {
            continue;
          }
          double cx = 0.0;
          double cy = 0.0;
          double ex = 0.0;
          double ey = 0.0;
          REQUIRE(c.map.to_canvas(i, x, y, cx, cy) && c.map.to_source(j, cx, cy, ex, ey));
          worst = std::max(worst, std::hypot(ex - tx, ey - ty));
        }
      }
    }
  }
  std::printf("  collage %dx%d, worst error %.3f px\n", c.width, c.height, worst);
  CHECK(c.stats.motion == MotionModel::Similarity);
  CHECK(worst < 0.6);
}

TEST(photomerge_blending_hides_seams_and_exposure_steps) {
  ThreadPool pool(4);
  const ps::Image scene = ps::make_scene(2400, 900, 15);
  const std::vector<ps::View> views = fan(3, 28.0, 520.0, {0.8, 1.0, 1.25});
  std::vector<ps::View> level = views;
  for (ps::View &v : level) {
    v.gain = 1.0;
  }
  const Shot s = shoot(scene, 2400 / (2 * kPi), views, 480, 360, pool);
  const Shot t = shoot(scene, 2400 / (2 * kPi), level, 480, 360, pool);
  PhotomergeParams on;
  on.layout = PanoLayout::Cylindrical;
  PhotomergeParams off = on;
  off.blend = false;
  const PhotomergeResult a = photomerge(sources(s), on, pool);
  PhotomergeResult hard = photomerge(sources(s), off, pool);
  PhotomergeResult truth = photomerge(sources(t), off, pool);
  REQUIRE(hard.width == a.width && hard.height == a.height && truth.width == a.width && truth.height == a.height);
  hard.masks = a.masks;
  truth.masks = a.masks;
  const std::vector<std::uint8_t> ref = composite(truth);
  const double blended = seam_excess(a, composite(a), ref);
  const double plain = seam_excess(a, composite(hard), ref);
  const double floor = seam_excess(a, composite(a), ref, false);
  std::printf("  gradient error against the equal-exposure reference / mean gradient: across seams blended %.3f, hard seams without gains %.3f, elsewhere %.3f\n",
              blended, plain, floor);
  CHECK(blended < 3.0 * floor);
  CHECK(plain > blended * 10.0);
}

TEST(photomerge_is_deterministic_across_thread_counts) {
  ThreadPool one(1);
  ThreadPool many(6);
  const ps::Image scene = ps::make_scene(2400, 900, 16);
  const Shot s = shoot(scene, 2400 / (2 * kPi), fan(3, 30.0, 520.0, {0.9, 1.0, 1.1}), 400, 300, one);
  PhotomergeParams p;
  const PhotomergeResult a = photomerge(sources(s), p, one);
  const PhotomergeResult b = photomerge(sources(s), p, many);
  REQUIRE(a.width == b.width && a.height == b.height);
  for (std::size_t k = 0; k < a.layers.size(); ++k) {
    std::vector<std::uint8_t> pa(static_cast<std::size_t>(a.width) * static_cast<std::size_t>(a.height) * 4);
    std::vector<std::uint8_t> pb(pa.size());
    read_pixels(a.layers[k], IRect{0, 0, a.width, a.height}, pa.data(), static_cast<std::size_t>(a.width) * 4, one);
    read_pixels(b.layers[k], IRect{0, 0, b.width, b.height}, pb.data(), static_cast<std::size_t>(b.width) * 4, one);
    CHECK(pa == pb);
    for (int y = 0; y < a.height; y += 3) {
      for (int x = 0; x < a.width; x += 3) {
        if (a.masks[k]->at(x, y) != b.masks[k]->at(x, y)) {
          CHECK(false);
          return;
        }
      }
    }
  }
}

TEST(photomerge_vignette_removal_flattens_falloff) {
  ThreadPool pool(4);
  const ps::Image scene = ps::make_scene(2400, 900, 17);
  std::vector<ps::View> views = fan(3, 24.0, 520.0, {});
  for (ps::View &v : views) {
    v.vignette = 0.35;
  }
  const Shot s = shoot(scene, 2400 / (2 * kPi), views, 480, 360, pool);
  PhotomergeParams p;
  p.layout = PanoLayout::Cylindrical;
  p.vignette = true;
  const PhotomergeResult r = photomerge(sources(s), p, pool);
  std::printf("  vignette fitted %d a %.3f b %.3f; corner gain %.3f (truth %.3f)\n", r.stats.vignette_fitted, r.stats.vignette_a,
              r.stats.vignette_b, std::exp(-(r.stats.vignette_a + r.stats.vignette_b)), 1.0 / (1.0 - 0.35));
  CHECK(r.stats.vignette_fitted);
  CHECK(std::fabs(std::exp(-(r.stats.vignette_a + r.stats.vignette_b)) - 1.0 / 0.65) < 0.12);
}

TEST(photomerge_distortion_correction_recovers_barrel) {
  ThreadPool pool(4);
  const ps::Image scene = ps::make_scene(2400, 900, 18);
  std::vector<ps::View> views = fan(3, 26.0, 520.0, {});
  for (ps::View &v : views) {
    v.k1 = -0.08;
  }
  const Shot s = shoot(scene, 2400 / (2 * kPi), views, 480, 360, pool);
  PhotomergeParams p;
  p.layout = PanoLayout::Cylindrical;
  p.distortion = true;
  const PhotomergeResult r = photomerge(sources(s), p, pool);
  PhotomergeParams q = p;
  q.distortion = false;
  const PhotomergeResult plain = photomerge(sources(s), q, pool);
  std::printf("  k1 %.4f (truth -0.08), rms %.3f px, without correction rms %.3f px\n", r.stats.k1, r.stats.rms, plain.stats.rms);
  CHECK(std::fabs(r.stats.k1 + 0.08) < 0.015);
  CHECK(r.stats.rms < plain.stats.rms);
}

TEST(layers_photomerge_op_grows_the_canvas_masks_each_layer_and_undoes) {
  ThreadPool pool(4);
  const ps::Image scene = ps::make_scene(2400, 1000, 11);
  const int w = 360;
  const int h = 270;
  const Shot s = shoot(scene, 2400 / (2 * kPi), fan(3, 30.0, 400.0, {0.9, 1.0, 1.15}), w, h, pool);
  Env env;
  Json snap = env.create(w, h, "transparent");
  const std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  const Json rect{{"x", 0}, {"y", 0}, {"w", w}, {"h", h}};
  for (int k = 0; k < 3; ++k) {
    const std::string name = "View " + std::to_string(k + 1);
    REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "pixels.paste"}, {"target_id", ""}, {"args", {{"rect", rect}, {"name", name}}}}}),
                       Json::object(), s.images[static_cast<std::size_t>(k)].rgba)
                .ok());
  }
  std::vector<std::string> ids;
  const Json placed = env.snapshot(doc);
  for (const Json &n : placed["nodes"]) {
    if (n["name"].get<std::string>().rfind("View ", 0) == 0) {
      ids.push_back(n["id"]);
    }
  }
  REQUIRE(ids.size() == 3);
  auto ops = [&](const Json &args) {
    Json a = args;
    a["ids"] = ids;
    return Json::array({{{"op", "layers.photomerge"}, {"target_id", ""}, {"args", a}}});
  };
  auto merge = [&](const Json &args) { return env.commit(doc, rev, ops(args)); };
  auto summary = [&](const Json &args) {
    Call v = env.call("edit.validate", {{"document_id", doc},
                                        {"transaction",
                                         {{"transaction_id", "v"},
                                          {"expected_revision", rev},
                                          {"origin", "human"},
                                          {"policy", {{"scopes", {"document:write"}}}},
                                          {"operations", ops(args)}}}});
    return v.ok() && !v.result()["warnings"].empty() ? v.result()["warnings"][0].get<std::string>() : std::string();
  };
  CHECK(!env.commit(doc, rev, Json::array({{{"op", "layers.photomerge"}, {"target_id", ""}, {"args", {{"ids", Json::array({ids[0]})}}}}})).ok());
  CHECK(!merge({{"layout", "fisheye"}}).ok());
  const std::string line = summary({{"layout", "cylindrical"}});
  CHECK(line.find("cylindrical layout, cylindrical projection, 3 of 3 images") != std::string::npos);
  Call done = merge({{"layout", "cylindrical"}});
  REQUIRE(done.ok());
  ++rev;
  const Json after = env.snapshot(doc);
  CHECK(after["width"].get<int>() > 2 * w);
  CHECK(after["height"].get<int>() >= h);
  const int cw = after["width"].get<int>();
  const int ch = after["height"].get<int>();
  std::vector<int> owners(static_cast<std::size_t>(cw) * static_cast<std::size_t>(ch), 0);
  for (const std::string &id : ids) {
    Call m = env.call("mask.read", {{"document_id", doc}, {"layer_id", id}});
    REQUIRE(m.ok());
    REQUIRE(m.binary.size == owners.size());
    int on = 0;
    for (std::size_t i = 0; i < owners.size(); ++i) {
      const std::uint8_t v = m.binary.bytes()[i];
      CHECK(v == 0 || v == 255);
      if (v == 255) {
        ++owners[i];
        ++on;
      }
    }
    CHECK(on > w * h / 3);
  }
  int doubled = 0;
  for (int o : owners) {
    doubled += o > 1 ? 1 : 0;
  }
  CHECK_EQ(doubled, 0);
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}}).ok());
  ++rev;
  CHECK_EQ(env.snapshot(doc)["width"].get<int>(), w);
  CHECK(summary({{"layout", "reposition"}, {"blend", false}}).find("reposition layout, planar projection") != std::string::npos);
  REQUIRE(merge({{"layout", "reposition"}, {"blend", false}}).ok());
  CHECK(!env.call("mask.read", {{"document_id", doc}, {"layer_id", ids[1]}}).ok());
}
