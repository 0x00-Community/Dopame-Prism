#include "editor/operators/stitch/photomerge.hpp"

#include "editor/base/status.hpp"
#include "editor/scheduler/interrupt.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "stitch_internal.hpp"
#include "stitch_math.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace editor {

namespace {

using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t) {
  return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

constexpr double kDeg = 180.0 / 3.141592653589793;

struct Extent {
  bool ok = true;
  double x0 = 1e300;
  double y0 = 1e300;
  double x1 = -1e300;
  double y1 = -1e300;
  void add(double x, double y) {
    x0 = std::min(x0, x);
    y0 = std::min(y0, y);
    x1 = std::max(x1, x);
    y1 = std::max(y1, y);
  }
  bool empty() const { return x1 < x0 || y1 < y0; }
};

template <class Fn> void each_outline_point(const PanoView &v, int per_edge, Fn &&fn) {
  const double w = v.width - 1;
  const double h = v.height - 1;
  for (int i = 0; i <= per_edge; ++i) {
    const double t = static_cast<double>(i) / per_edge;
    fn(-0.5 + t * (w + 1), -0.5);
    fn(-0.5 + t * (w + 1), h + 0.5);
    fn(-0.5, -0.5 + t * (h + 1));
    fn(w + 0.5, -0.5 + t * (h + 1));
  }
  for (int j = 1; j < 8; ++j) {
    for (int i = 1; i < 8; ++i) {
      fn(w * i / 8.0, h * j / 8.0);
    }
  }
}

Extent image_extent(const PanoMap &map, int k) {
  Extent e;
  each_outline_point(map.views[static_cast<std::size_t>(k)], 64, [&](double x, double y) {
    double cx = 0.0;
    double cy = 0.0;
    if (map.to_canvas(k, x, y, cx, cy)) {
      e.add(cx, cy);
    } else {
      e.ok = false;
    }
  });
  return e;
}

void angular_span(const PanoAlignment &a, const std::vector<PanoView> &views, double &hspan, double &vspan) {
  PanoMap m;
  m.projection = PanoProjection::Spherical;
  m.views = views;
  m.rotation = a.rotation;
  m.k1 = a.k1;
  m.s = 1.0;
  const double ref_diag = std::hypot(static_cast<double>(views[static_cast<std::size_t>(a.reference)].width),
                                     static_cast<double>(views[static_cast<std::size_t>(a.reference)].height));
  for (std::size_t k = 0; k < views.size(); ++k) {
    m.focal.push_back(a.focal * std::hypot(static_cast<double>(views[k].width), static_cast<double>(views[k].height)) / ref_diag);
    const stitch::Mat3 &r = a.rotation[k];
    m.theta_center.push_back(std::atan2(r[6], r[8]));
  }
  Extent e;
  for (int k = 0; k < static_cast<int>(views.size()); ++k) {
    if (!a.placed[static_cast<std::size_t>(k)]) {
      continue;
    }
    const Extent one = image_extent(m, k);
    if (!one.empty()) {
      e.add(one.x0, one.y0);
      e.add(one.x1, one.y1);
    }
  }
  hspan = e.empty() ? 0.0 : (e.x1 - e.x0) * kDeg;
  vspan = e.empty() ? 0.0 : (e.y1 - e.y0) * kDeg;
}

PanoMap make_map(const PanoAlignment &a, PanoProjection projection, const std::vector<PanoView> &views) {
  PanoMap m;
  m.projection = projection;
  m.views = views;
  const std::size_t n = views.size();
  if (a.kind == AlignKind::Planar) {
    m.planar = a.planar;
    m.planar_inv.resize(n);
    for (std::size_t k = 0; k < n; ++k) {
      if (!stitch::invert3(a.planar[k], m.planar_inv[k])) {
        m.planar_inv[k] = stitch::identity3();
      }
    }
    return m;
  }
  m.rotation = a.rotation;
  m.k1 = a.k1;
  const double ref_diag = std::hypot(static_cast<double>(views[static_cast<std::size_t>(a.reference)].width),
                                     static_cast<double>(views[static_cast<std::size_t>(a.reference)].height));
  for (std::size_t k = 0; k < n; ++k) {
    m.focal.push_back(a.focal * std::hypot(static_cast<double>(views[k].width), static_cast<double>(views[k].height)) / ref_diag);
    const stitch::Mat3 &r = a.rotation[k];
    m.theta_center.push_back(std::atan2(r[6], r[8]));
  }
  m.s = a.focal;
  return m;
}

bool place_canvas(PanoMap &m, const std::vector<bool> &placed, int reference, int max_canvas, double area_limit,
                  std::vector<IRect> &boxes, std::string &why) {
  m.q = 1.0;
  m.ox = 0.0;
  m.oy = 0.0;
  const int n = static_cast<int>(m.views.size());
  std::vector<Extent> ext(static_cast<std::size_t>(n));
  Extent all;
  for (int k = 0; k < n; ++k) {
    if (!placed[static_cast<std::size_t>(k)]) {
      continue;
    }
    ext[static_cast<std::size_t>(k)] = image_extent(m, k);
    const Extent &e = ext[static_cast<std::size_t>(k)];
    if (!e.ok || e.empty()) {
      why = "an image would wrap behind the camera in this projection";
      return false;
    }
    all.add(e.x0, e.y0);
    all.add(e.x1, e.y1);
  }
  if (all.empty()) {
    why = "nothing to place";
    return false;
  }
  double w = all.x1 - all.x0;
  double h = all.y1 - all.y0;
  if (!(w * h <= area_limit)) {
    why = "the projected canvas would be " + std::to_string(static_cast<long long>(w)) + " × " +
          std::to_string(static_cast<long long>(h)) + " px";
    return false;
  }
  const double side = std::max(w, h) + 2.0;
  if (side > max_canvas) {
    m.q = (max_canvas - 2.0) / side;
  }
  const PanoView &rv = m.views[static_cast<std::size_t>(reference)];
  const double bx = m.q == 1.0 ? 0.5 * ((rv.width - 1) % 2) : 0.0;
  const double by = m.q == 1.0 ? 0.5 * ((rv.height - 1) % 2) : 0.0;
  m.ox = std::round(all.x0 * m.q + 0.5 - bx) + bx;
  m.oy = std::round(all.y0 * m.q + 0.5 - by) + by;
  m.width = std::min(max_canvas, static_cast<int>(std::round(all.x1 * m.q - 0.5 - bx) + bx - m.ox) + 1);
  m.height = std::min(max_canvas, static_cast<int>(std::round(all.y1 * m.q - 0.5 - by) + by - m.oy) + 1);
  boxes.assign(static_cast<std::size_t>(n), IRect{});
  for (int k = 0; k < n; ++k) {
    if (!placed[static_cast<std::size_t>(k)]) {
      continue;
    }
    const Extent &e = ext[static_cast<std::size_t>(k)];
    const int x0 = static_cast<int>(std::floor(e.x0 * m.q - m.ox)) - 2;
    const int y0 = static_cast<int>(std::floor(e.y0 * m.q - m.oy)) - 2;
    const int x1 = static_cast<int>(std::ceil(e.x1 * m.q - m.ox)) + 3;
    const int y1 = static_cast<int>(std::ceil(e.y1 * m.q - m.oy)) + 3;
    boxes[static_cast<std::size_t>(k)] = intersect(IRect{x0, y0, x1 - x0, y1 - y0}, IRect{0, 0, m.width, m.height});
  }
  return true;
}

bool homography_sane(const Homography &h, const std::vector<PointPair> &pts, const std::vector<int> &inliers) {
  double x0 = 1e300;
  double y0 = 1e300;
  double x1 = -1e300;
  double y1 = -1e300;
  for (int k : inliers) {
    const PointPair &p = pts[static_cast<std::size_t>(k)];
    x0 = std::min(x0, p.ax);
    y0 = std::min(y0, p.ay);
    x1 = std::max(x1, p.ax);
    y1 = std::max(y1, p.ay);
  }
  if (!(x1 - x0 > 4.0 && y1 - y0 > 4.0)) {
    return false;
  }
  const double hw = 0.5 * (x1 - x0);
  const double hh = 0.5 * (y1 - y0);
  const double mx = 0.5 * (x0 + x1);
  const double my = 0.5 * (y0 + y1);
  const double cx[4] = {mx - hw, mx + hw, mx + hw, mx - hw};
  const double cy[4] = {my - hh, my - hh, my + hh, my + hh};
  double px[4];
  double py[4];
  for (int i = 0; i < 4; ++i) {
    if (h[6] * cx[i] + h[7] * cy[i] + h[8] <= 0.0 || !stitch::apply_h(h, cx[i], cy[i], px[i], py[i])) {
      return false;
    }
  }
  double area = 0.0;
  int sign = 0;
  for (int i = 0; i < 4; ++i) {
    const int a = i;
    const int b = (i + 1) % 4;
    const int c = (i + 2) % 4;
    const double cross = (px[b] - px[a]) * (py[c] - py[b]) - (py[b] - py[a]) * (px[c] - px[b]);
    const int s = cross > 0 ? 1 : -1;
    if (sign == 0) {
      sign = s;
    } else if (s != sign) {
      return false;
    }
    area += px[a] * py[b] - px[b] * py[a];
  }
  const double ratio = std::fabs(0.5 * area) / (4.0 * hw * hh);
  return ratio > 0.2 && ratio < 5.0;
}

int auto_bands(int width, int height) {
  const double blend_width = 0.05 * std::sqrt(static_cast<double>(width) * static_cast<double>(height));
  const int b = static_cast<int>(std::ceil(std::log2(std::max(blend_width, 2.0)))) - 1;
  return std::clamp(b, 1, 10);
}

}

PhotomergeResult photomerge(const std::vector<PanoSource> &sources, const PhotomergeParams &params, ThreadPool &pool) {
  PhotomergeResult res;
  PhotomergeStats &st = res.stats;
  st.layout = params.layout;
  const int n = static_cast<int>(sources.size());
  if (n < 2) {
    fail(StatusCode::InvalidArgument, "Photomerge needs at least two images");
  }
  if (n > 250) {
    fail(StatusCode::InvalidArgument, "Photomerge takes at most 250 images");
  }
  Interrupt::progress(0.0, "reading");
  auto t = Clock::now();
  std::vector<stitch::WorkImage> work(static_cast<std::size_t>(n));
  std::vector<PanoView> views(static_cast<std::size_t>(n));
  for (int k = 0; k < n; ++k) {
    const PanoSource &s = sources[static_cast<std::size_t>(k)];
    if (!s.raster || s.rect.empty()) {
      fail(StatusCode::InvalidArgument, "Photomerge needs every image to have pixels");
    }
    work[static_cast<std::size_t>(k)] = stitch::make_work_image(s, params.work_pixels, pool);
    Interrupt::progress(0.08 * (k + 1) / n, nullptr);
    views[static_cast<std::size_t>(k)] = {s.rect.w, s.rect.h};
  }
  st.ms_prepare = ms_since(t);
  Interrupt::progress(0.08, "finding features");
  t = Clock::now();
  std::vector<FeatureSet> feats(static_cast<std::size_t>(n));
  pool.parallel_for(static_cast<std::size_t>(n), [&](std::size_t k) {
    FeatureParams fp;
    feats[k] = detect_features(work[k].gray, fp);
  });
  for (const FeatureSet &f : feats) {
    st.features.push_back(static_cast<int>(f.points.size()));
  }
  st.ms_features = ms_since(t);
  Interrupt::progress(0.15, "matching");
  t = Clock::now();
  const MotionModel motion = params.layout == PanoLayout::Reposition
                                 ? MotionModel::Translation
                                 : (params.layout == PanoLayout::Collage ? MotionModel::Similarity : MotionModel::Homography);
  st.motion = motion;
  std::vector<std::pair<int, int>> candidates;
  for (int i = 0; i < n; ++i) {
    for (int j = i + 1; j < n; ++j) {
      candidates.push_back({i, j});
    }
  }
  std::vector<PanoPair> found(candidates.size());
  std::vector<std::uint8_t> good(candidates.size(), 0);
  std::vector<std::array<int, 4>> counts(candidates.size());
  pool.parallel_for(candidates.size(), [&](std::size_t c) {
    const int i = candidates[c].first;
    const int j = candidates[c].second;
    const stitch::WorkImage &wi = work[static_cast<std::size_t>(i)];
    const stitch::WorkImage &wj = work[static_cast<std::size_t>(j)];
    const FeatureSet &fi = feats[static_cast<std::size_t>(i)];
    const FeatureSet &fj = feats[static_cast<std::size_t>(j)];
    const std::vector<FeatureMatch> matches = match_features(fi, fj, 0.8f, 80);
    std::vector<PointPair> pts;
    pts.reserve(matches.size());
    const PanoView &vi = views[static_cast<std::size_t>(i)];
    const PanoView &vj = views[static_cast<std::size_t>(j)];
    for (const FeatureMatch &m : matches) {
      const Keypoint &a = fi.points[static_cast<std::size_t>(m.a)];
      const Keypoint &b = fj.points[static_cast<std::size_t>(m.b)];
      pts.push_back({(a.x + 0.5) * wi.factor - 0.5 - 0.5 * (vi.width - 1), (a.y + 0.5) * wi.factor - 0.5 - 0.5 * (vi.height - 1),
                     (b.x + 0.5) * wj.factor - 0.5 - 0.5 * (vj.width - 1), (b.y + 0.5) * wj.factor - 0.5 - 0.5 * (vj.height - 1)});
    }
    const double threshold = 3.0 * std::max(wi.factor, wj.factor);
    const PairEstimate est = estimate_pair(pts, motion, threshold, params.seed * 1000003ull + static_cast<std::uint64_t>(i) * 4099ull + static_cast<std::uint64_t>(j));
    counts[c] = {i, j, static_cast<int>(matches.size()), static_cast<int>(est.inliers.size())};
    if (!est.ok) {
      return;
    }
    if (motion == MotionModel::Homography && !homography_sane(est.h, pts, est.inliers)) {
      return;
    }
    PanoPair p;
    p.i = i;
    p.j = j;
    p.h = est.h;
    p.confidence = est.confidence;
    for (int k : est.inliers) {
      p.points.push_back(pts[static_cast<std::size_t>(k)]);
    }
    found[c] = std::move(p);
    good[c] = 1;
  });
  std::vector<PanoPair> pairs;
  for (std::size_t c = 0; c < found.size(); ++c) {
    if (good[c]) {
      pairs.push_back(std::move(found[c]));
    }
  }
  st.pair_counts = counts;
  st.pairs = static_cast<int>(pairs.size());
  st.ms_match = ms_since(t);
  if (pairs.empty()) {
    fail(StatusCode::InvalidArgument, "Photomerge found no overlapping images: no pair shares enough matching features");
  }
  Interrupt::check();
  Interrupt::progress(0.25, "aligning");
  t = Clock::now();
  double robust = 1.5;
  for (const stitch::WorkImage &w : work) {
    robust = std::max(robust, 1.5 * w.factor);
  }
  PanoAlignment chosen;
  PanoProjection projection = PanoProjection::Planar;
  const double area_sum = [&] {
    double s = 0.0;
    for (const PanoView &v : views) {
      s += static_cast<double>(v.width) * static_cast<double>(v.height);
    }
    return s;
  }();
  const double area_limit = std::max(4.0 * area_sum, 64.0 * 1024.0 * 1024.0);
  std::vector<IRect> boxes;
  PanoMap map;
  std::string why;
  if (params.layout == PanoLayout::Reposition || params.layout == PanoLayout::Collage) {
    chosen = align_planar(views, pairs, motion, robust);
    map = make_map(chosen, PanoProjection::Planar, views);
    if (!place_canvas(map, chosen.placed, chosen.reference, params.max_canvas, area_limit, boxes, why)) {
      fail(StatusCode::InvalidArgument, "Photomerge cannot lay out these images: " + why);
    }
  } else {
    PanoAlignment rot = align_rotation(views, pairs, params.distortion, robust);
    st.rotation_rms = rot.rms;
    PanoAlignment hom;
    const bool want_hom = params.layout == PanoLayout::Auto || params.layout == PanoLayout::Perspective;
    if (want_hom) {
      hom = align_planar(views, pairs, MotionModel::Homography, robust);
      st.homography_rms = hom.rms;
    }
    const bool rot_good = rot.ok && (!want_hom || rot.rms <= std::max(1.5 * hom.rms, hom.rms + 1.0));
    if (rot.ok) {
      st.wave = wave_correct(rot);
      angular_span(rot, views, st.hspan_deg, st.vspan_deg);
    }
    auto try_rot = [&](PanoProjection p) {
      map = make_map(rot, p, views);
      if (place_canvas(map, rot.placed, rot.reference, params.max_canvas, area_limit, boxes, why)) {
        chosen = rot;
        projection = p;
        return true;
      }
      return false;
    };
    auto try_hom = [&]() {
      map = make_map(hom, PanoProjection::Planar, views);
      if (place_canvas(map, hom.placed, hom.reference, params.max_canvas, area_limit, boxes, why)) {
        chosen = hom;
        projection = PanoProjection::Planar;
        return true;
      }
      return false;
    };
    bool placed_ok = false;
    switch (params.layout) {
    case PanoLayout::Cylindrical:
      placed_ok = try_rot(PanoProjection::Cylindrical);
      break;
    case PanoLayout::Spherical:
      placed_ok = try_rot(PanoProjection::Spherical);
      break;
    case PanoLayout::Perspective:
      placed_ok = rot_good ? try_rot(PanoProjection::Perspective) : try_hom();
      if (!placed_ok && rot_good) {
        placed_ok = try_hom();
      }
      if (!placed_ok) {
        fail(StatusCode::InvalidArgument,
             "Perspective cannot hold these images (" + why + "); use Cylindrical or Auto");
      }
      break;
    default: {
      if (rot_good) {
        if (st.vspan_deg > 100.0) {
          placed_ok = try_rot(PanoProjection::Spherical);
        } else if (st.hspan_deg <= 100.0 && st.vspan_deg <= 70.0) {
          const double limit = std::min(area_limit, 2.5 * area_sum);
          placed_ok = try_rot(PanoProjection::Perspective);
          if (placed_ok && static_cast<double>(map.width) * map.height / (map.q * map.q) > limit) {
            placed_ok = false;
          }
          if (!placed_ok) {
            placed_ok = try_rot(PanoProjection::Cylindrical);
          }
        } else {
          placed_ok = try_rot(PanoProjection::Cylindrical);
        }
        if (!placed_ok) {
          placed_ok = try_rot(PanoProjection::Spherical);
        }
      } else {
        placed_ok = try_hom();
        if (!placed_ok) {
          placed_ok = try_rot(PanoProjection::Cylindrical);
        }
      }
      break;
    }
    }
    if (!placed_ok) {
      fail(StatusCode::InvalidArgument, "Photomerge cannot lay out these images: " + why);
    }
    if (params.distortion && chosen.kind != AlignKind::Rotation) {
      st.notes.push_back("Geometric Distortion Correction was not applied: the images fit a plane better than a rotating camera");
    }
  }
  if (chosen.kind == AlignKind::Planar) {
    projection = PanoProjection::Planar;
  }
  map.projection = projection;
  st.projection = projection;
  st.rotation_model = chosen.kind == AlignKind::Rotation;
  st.rms = chosen.rms;
  st.max_error = chosen.max_error;
  st.focal = chosen.focal;
  st.k1 = chosen.k1;
  st.scale = map.q;
  res.placed = chosen.placed;
  st.placed = static_cast<int>(std::count(chosen.placed.begin(), chosen.placed.end(), true));
  if (map.q < 1.0) {
    st.notes.push_back("scaled to " + std::to_string(static_cast<int>(std::lround(map.q * 100))) + " % to fit the " +
                       std::to_string(params.max_canvas) + " px canvas limit");
  }
  if (st.placed < n) {
    st.notes.push_back(std::to_string(n - st.placed) + " image(s) did not overlap the others and were left out");
  }
  st.ms_align = ms_since(t);
  Interrupt::check();
  Interrupt::progress(0.3, "matching exposure");
  t = Clock::now();
  const int width = map.width;
  const int height = map.height;
  const double r = std::min(1.0, std::sqrt(params.seam_pixels / (static_cast<double>(width) * static_cast<double>(height))));
  const int low_w = std::max(1, static_cast<int>(std::ceil(width * r)));
  const int low_h = std::max(1, static_cast<int>(std::ceil(height * r)));
  std::vector<stitch::LowImage> lows(static_cast<std::size_t>(n));
  std::vector<stitch::Correction> corr(static_cast<std::size_t>(n));
  if (params.blend || params.vignette) {
    for (int k = 0; k < n; ++k) {
      if (res.placed[static_cast<std::size_t>(k)]) {
        lows[static_cast<std::size_t>(k)] =
            stitch::warp_low(map, k, work[static_cast<std::size_t>(k)], r, low_w, low_h, boxes[static_cast<std::size_t>(k)], pool);
      }
    }
  }
  if (params.vignette) {
    double a = 0.0;
    double b = 0.0;
    if (stitch::fit_vignette(lows, res.placed, chosen.reference, a, b)) {
      st.vignette_fitted = true;
      st.vignette_a = a;
      st.vignette_b = b;
      stitch::Correction v;
      v.va = a;
      v.vb = b;
      for (int k = 0; k < n; ++k) {
        corr[static_cast<std::size_t>(k)].va = a;
        corr[static_cast<std::size_t>(k)].vb = b;
        stitch::correct_low(lows[static_cast<std::size_t>(k)], v);
      }
    } else {
      st.notes.push_back("Vignette Removal found too little overlap with radial variety to fit a falloff; not applied");
    }
  }
  if (params.blend) {
    const std::vector<std::array<double, 3>> gains = stitch::solve_gains(lows, res.placed, chosen.reference);
    for (int k = 0; k < n; ++k) {
      stitch::Correction g;
      g.gain = gains[static_cast<std::size_t>(k)];
      corr[static_cast<std::size_t>(k)].gain = g.gain;
      stitch::correct_low(lows[static_cast<std::size_t>(k)], g);
    }
    st.gains = gains;
  }
  st.ms_low = ms_since(t);
  Interrupt::check();
  Interrupt::progress(0.35, "finding seams");
  t = Clock::now();
  stitch::SeamLabels seams;
  if (params.blend) {
    seams.width = low_w;
    seams.height = low_h;
    seams.r = r;
    seams.labels = stitch::find_seams(lows, res.placed, low_w, low_h, pool);
  }
  st.ms_seams = ms_since(t);
  lows.clear();
  Interrupt::check();
  Interrupt::progress(0.4, "warping");
  t = Clock::now();
  res.layers.resize(static_cast<std::size_t>(n));
  for (int k = 0; k < n; ++k) {
    if (res.placed[static_cast<std::size_t>(k)]) {
      res.layers[static_cast<std::size_t>(k)] = stitch::warp_full(map, k, sources[static_cast<std::size_t>(k)], corr[static_cast<std::size_t>(k)],
                                                                  boxes[static_cast<std::size_t>(k)], width, height, pool);
      Interrupt::progress(0.4 + 0.3 * (k + 1) / n, nullptr);
    } else {
      res.layers[static_cast<std::size_t>(k)] = Raster(width, height);
      boxes[static_cast<std::size_t>(k)] = IRect{};
    }
  }
  st.ms_warp = ms_since(t);
  Interrupt::check();
  Interrupt::progress(0.7, "blending");
  t = Clock::now();
  res.masks.assign(static_cast<std::size_t>(n), nullptr);
  if (params.blend) {
    const int bands = params.bands > 0 ? std::min(params.bands, 10) : auto_bands(width, height);
    const stitch::BlendOutcome o = stitch::blend_layers(res.layers, res.masks, boxes, seams, width, height, bands, true, pool,
                                                         [interrupt = Interrupt::current()](double f) {
                                                           if (interrupt) {
                                                             interrupt->report(0.7 + 0.3 * f, nullptr);
                                                           }
                                                         });
    st.bands = o.bands;
    st.blended_tiles = o.blended_tiles;
    st.corrected_tiles = o.corrected_tiles;
  }
  st.ms_blend = ms_since(t);
  Interrupt::progress(1.0, "placing layers");
  res.width = width;
  res.height = height;
  res.boxes = boxes;
  res.map = std::move(map);
  return res;
}

}
