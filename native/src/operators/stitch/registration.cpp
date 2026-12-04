#include "editor/operators/stitch/registration.hpp"

#include "editor/scheduler/interrupt.hpp"
#include "stitch_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace editor {

namespace {

using stitch::Mat3;

struct Normalizer {
  double cx = 0.0;
  double cy = 0.0;
  double s = 1.0;
  Mat3 forward() const { return {s, 0, -s * cx, 0, s, -s * cy, 0, 0, 1}; }
  Mat3 inverse() const { return {1 / s, 0, cx, 0, 1 / s, cy, 0, 0, 1}; }
};

Normalizer normalizer(const std::vector<PointPair> &pts, const std::vector<int> &idx, bool side_b) {
  Normalizer n;
  if (idx.empty()) {
    return n;
  }
  for (int k : idx) {
    const PointPair &p = pts[static_cast<std::size_t>(k)];
    n.cx += side_b ? p.bx : p.ax;
    n.cy += side_b ? p.by : p.ay;
  }
  n.cx /= static_cast<double>(idx.size());
  n.cy /= static_cast<double>(idx.size());
  double d = 0.0;
  for (int k : idx) {
    const PointPair &p = pts[static_cast<std::size_t>(k)];
    const double x = (side_b ? p.bx : p.ax) - n.cx;
    const double y = (side_b ? p.by : p.ay) - n.cy;
    d += std::sqrt(x * x + y * y);
  }
  d /= static_cast<double>(idx.size());
  n.s = d > 1e-9 ? std::sqrt(2.0) / d : 1.0;
  return n;
}

bool homography_minimal(const std::vector<PointPair> &pts, const int *idx, Mat3 &out) {
  std::vector<int> sample(idx, idx + 4);
  const Normalizer na = normalizer(pts, sample, false);
  const Normalizer nb = normalizer(pts, sample, true);
  std::vector<double> a(64, 0.0);
  std::vector<double> b(8, 0.0);
  for (int k = 0; k < 4; ++k) {
    const PointPair &p = pts[static_cast<std::size_t>(idx[k])];
    const double x = (p.ax - na.cx) * na.s;
    const double y = (p.ay - na.cy) * na.s;
    const double u = (p.bx - nb.cx) * nb.s;
    const double v = (p.by - nb.cy) * nb.s;
    double *r0 = a.data() + static_cast<std::size_t>(k * 2) * 8;
    double *r1 = r0 + 8;
    r0[0] = x;
    r0[1] = y;
    r0[2] = 1;
    r0[6] = -u * x;
    r0[7] = -u * y;
    r1[3] = x;
    r1[4] = y;
    r1[5] = 1;
    r1[6] = -v * x;
    r1[7] = -v * y;
    b[static_cast<std::size_t>(k * 2)] = u;
    b[static_cast<std::size_t>(k * 2 + 1)] = v;
  }
  std::vector<double> h;
  if (!stitch::solve_dense(a, b, 8, h)) {
    return false;
  }
  const Mat3 hn{h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7], 1.0};
  out = stitch::normalize_h(stitch::mul3(stitch::mul3(nb.inverse(), hn), na.forward()));
  for (int k = 0; k < 4; ++k) {
    const PointPair &p = pts[static_cast<std::size_t>(idx[k])];
    if (out[6] * p.ax + out[7] * p.ay + out[8] <= 0.0) {
      return false;
    }
  }
  return true;
}

bool homography_ls(const std::vector<PointPair> &pts, const std::vector<int> &idx, Mat3 &out) {
  if (idx.size() < 4) {
    return false;
  }
  const Normalizer na = normalizer(pts, idx, false);
  const Normalizer nb = normalizer(pts, idx, true);
  std::vector<double> ata(81, 0.0);
  for (int k : idx) {
    const PointPair &p = pts[static_cast<std::size_t>(k)];
    const double x = (p.ax - na.cx) * na.s;
    const double y = (p.ay - na.cy) * na.s;
    const double u = (p.bx - nb.cx) * nb.s;
    const double v = (p.by - nb.cy) * nb.s;
    const double r0[9] = {x, y, 1, 0, 0, 0, -u * x, -u * y, -u};
    const double r1[9] = {0, 0, 0, x, y, 1, -v * x, -v * y, -v};
    for (int i = 0; i < 9; ++i) {
      for (int j = 0; j < 9; ++j) {
        ata[static_cast<std::size_t>(i * 9 + j)] += r0[i] * r0[j] + r1[i] * r1[j];
      }
    }
  }
  std::vector<double> values;
  std::vector<double> vectors;
  stitch::jacobi_eigen(ata, 9, values, vectors);
  int best = 0;
  for (int i = 1; i < 9; ++i) {
    if (values[static_cast<std::size_t>(i)] < values[static_cast<std::size_t>(best)]) {
      best = i;
    }
  }
  Mat3 hn{};
  for (int i = 0; i < 9; ++i) {
    hn[static_cast<std::size_t>(i)] = vectors[static_cast<std::size_t>(i * 9 + best)];
  }
  const Mat3 h = stitch::mul3(stitch::mul3(nb.inverse(), hn), na.forward());
  if (!(std::fabs(h[8]) > 1e-12)) {
    return false;
  }
  out = stitch::normalize_h(h);
  return true;
}

bool similarity_fit(const std::vector<PointPair> &pts, const std::vector<int> &idx, Mat3 &out) {
  if (idx.size() < 2) {
    return false;
  }
  double max_ = 0.0;
  double may = 0.0;
  double mbx = 0.0;
  double mby = 0.0;
  for (int k : idx) {
    const PointPair &p = pts[static_cast<std::size_t>(k)];
    max_ += p.ax;
    may += p.ay;
    mbx += p.bx;
    mby += p.by;
  }
  const double n = static_cast<double>(idx.size());
  max_ /= n;
  may /= n;
  mbx /= n;
  mby /= n;
  double sxx = 0.0;
  double sp = 0.0;
  double sq = 0.0;
  for (int k : idx) {
    const PointPair &p = pts[static_cast<std::size_t>(k)];
    const double x = p.ax - max_;
    const double y = p.ay - may;
    const double u = p.bx - mbx;
    const double v = p.by - mby;
    sxx += x * x + y * y;
    sp += x * u + y * v;
    sq += x * v - y * u;
  }
  if (!(sxx > 1e-12)) {
    return false;
  }
  const double a = sp / sxx;
  const double b = sq / sxx;
  out = {a, -b, mbx - (a * max_ - b * may), b, a, mby - (b * max_ + a * may), 0, 0, 1};
  return a * a + b * b > 1e-6;
}

bool translation_fit(const std::vector<PointPair> &pts, const std::vector<int> &idx, Mat3 &out) {
  if (idx.empty()) {
    return false;
  }
  double tx = 0.0;
  double ty = 0.0;
  for (int k : idx) {
    const PointPair &p = pts[static_cast<std::size_t>(k)];
    tx += p.bx - p.ax;
    ty += p.by - p.ay;
  }
  const double n = static_cast<double>(idx.size());
  out = {1, 0, tx / n, 0, 1, ty / n, 0, 0, 1};
  return true;
}

bool fit(MotionModel model, const std::vector<PointPair> &pts, const std::vector<int> &idx, Mat3 &out) {
  switch (model) {
  case MotionModel::Translation:
    return translation_fit(pts, idx, out);
  case MotionModel::Similarity:
    return similarity_fit(pts, idx, out);
  case MotionModel::Homography:
    break;
  }
  return homography_ls(pts, idx, out);
}

double transfer_error(const Mat3 &h, const PointPair &p) {
  double x = 0.0;
  double y = 0.0;
  if (!stitch::apply_h(h, p.ax, p.ay, x, y)) {
    return 1e30;
  }
  return std::hypot(x - p.bx, y - p.by);
}

std::vector<int> inliers_of(const Mat3 &h, const std::vector<PointPair> &pts, double threshold, double &cost) {
  std::vector<int> out;
  cost = 0.0;
  const double t2 = threshold * threshold;
  for (std::size_t k = 0; k < pts.size(); ++k) {
    const double e = transfer_error(h, pts[k]);
    const double e2 = e * e;
    if (e2 < t2) {
      out.push_back(static_cast<int>(k));
      cost += e2;
    } else {
      cost += t2;
    }
  }
  return out;
}

int sample_size(MotionModel model) {
  switch (model) {
  case MotionModel::Translation:
    return 1;
  case MotionModel::Similarity:
    return 2;
  case MotionModel::Homography:
    break;
  }
  return 4;
}

}

PairEstimate estimate_pair(const std::vector<PointPair> &points, MotionModel model, double threshold,
                           std::uint64_t seed) {
  PairEstimate out;
  const int m = sample_size(model);
  const int n = static_cast<int>(points.size());
  const int floor_inliers = model == MotionModel::Homography ? 8 : (model == MotionModel::Similarity ? 6 : 4);
  if (n < std::max(m, floor_inliers)) {
    return out;
  }
  stitch::Rng rng(seed * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull);
  int best_count = -1;
  double best_cost = 1e300;
  Mat3 best = stitch::identity3();
  int limit = model == MotionModel::Homography ? 2000 : 500;
  int it = 0;
  for (; it < limit; ++it) {
    if ((it & 63) == 0) {
      Interrupt::check();
    }
    int idx[4] = {0, 0, 0, 0};
    for (int k = 0; k < m; ++k) {
      bool fresh = false;
      for (int tries = 0; tries < 16 && !fresh; ++tries) {
        idx[k] = rng.below(n);
        fresh = true;
        for (int q = 0; q < k; ++q) {
          if (idx[q] == idx[k]) {
            fresh = false;
          }
        }
      }
    }
    Mat3 h;
    bool ok = false;
    if (model == MotionModel::Homography) {
      ok = homography_minimal(points, idx, h);
    } else {
      ok = fit(model, points, std::vector<int>(idx, idx + m), h);
    }
    if (!ok) {
      continue;
    }
    double cost = 0.0;
    const std::vector<int> in = inliers_of(h, points, threshold, cost);
    const int count = static_cast<int>(in.size());
    if (count > best_count || (count == best_count && cost < best_cost)) {
      best_count = count;
      best_cost = cost;
      best = h;
      const double w = static_cast<double>(count) / static_cast<double>(n);
      const double p = std::pow(w, m);
      if (p > 1e-9 && p < 1.0) {
        const int need = static_cast<int>(std::ceil(std::log(1.0 - 0.995) / std::log(1.0 - p)));
        limit = std::min(limit, std::max(need, 32));
      } else if (p >= 1.0) {
        limit = std::min(limit, 32);
      }
    }
  }
  out.iterations = it;
  if (best_count < floor_inliers) {
    return out;
  }
  double cost = 0.0;
  std::vector<int> in = inliers_of(best, points, threshold, cost);
  for (int round = 0; round < 3; ++round) {
    Mat3 h;
    if (!fit(model, points, in, h)) {
      break;
    }
    std::vector<int> next = inliers_of(h, points, threshold, cost);
    if (next.size() < in.size()) {
      break;
    }
    best = h;
    const bool same = next == in;
    in = std::move(next);
    if (same) {
      break;
    }
  }
  out.h = best;
  out.inliers = std::move(in);
  out.confidence = static_cast<double>(out.inliers.size()) / (8.0 + 0.3 * static_cast<double>(n));
  out.ok = static_cast<int>(out.inliers.size()) >= floor_inliers && out.confidence > 1.0;
  return out;
}

}
