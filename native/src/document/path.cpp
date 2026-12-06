#include "editor/document/path.hpp"

#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <unordered_map>

namespace editor {

namespace {

constexpr double kMaxPathCoord = 1e6;
constexpr std::size_t kMaxSubpaths = 1024;
constexpr std::size_t kMaxAnchors = 4096;

double coord(const Json &v) {
  if (!v.is_number()) {
    fail(StatusCode::InvalidArgument, "subpaths: anchors must be [x, y, in_x, in_y, out_x, out_y] numbers");
  }
  const double d = v.get<double>();
  if (!std::isfinite(d) || std::fabs(d) > kMaxPathCoord) {
    fail(StatusCode::InvalidArgument, "subpaths: coordinates must be finite and within +-1e6");
  }
  return d;
}

constexpr double kFlatness = 0.025;
constexpr int kMaxCubicSegments = 4096;

int segments(double x0, double y0, double x1, double y1, double x2, double y2, double x3, double y3) {
  const double len = std::hypot(x1 - x0, y1 - y0) + std::hypot(x2 - x1, y2 - y1) + std::hypot(x3 - x2, y3 - y2);
  return std::clamp(static_cast<int>(std::ceil(len / 4.0)), 1, 64);
}

int fine_segments(double x0, double y0, double x1, double y1, double x2, double y2, double x3, double y3) {
  const double bend = std::max(std::hypot(x0 - 2 * x1 + x2, y0 - 2 * y1 + y2), std::hypot(x1 - 2 * x2 + x3, y1 - 2 * y2 + y3));
  const double n = std::ceil(std::sqrt(0.75 * bend / kFlatness));
  return static_cast<int>(std::clamp(n, 1.0, static_cast<double>(kMaxCubicSegments)));
}

void cubic(std::vector<double> &out, const Json &a, const Json &b, bool fine) {
  const double x0 = a[0].get<double>();
  const double y0 = a[1].get<double>();
  const double x1 = a[4].get<double>();
  const double y1 = a[5].get<double>();
  const double x2 = b[2].get<double>();
  const double y2 = b[3].get<double>();
  const double x3 = b[0].get<double>();
  const double y3 = b[1].get<double>();
  const bool straight = x1 == x0 && y1 == y0 && x2 == x3 && y2 == y3;
  const int n = straight ? 1
                 : fine   ? fine_segments(x0, y0, x1, y1, x2, y2, x3, y3)
                          : segments(x0, y0, x1, y1, x2, y2, x3, y3);
  for (int i = 1; i <= n; ++i) {
    const double t = static_cast<double>(i) / n;
    const double u = 1.0 - t;
    const double w0 = u * u * u;
    const double w1 = 3 * u * u * t;
    const double w2 = 3 * u * t * t;
    const double w3 = t * t * t;
    out.push_back(w0 * x0 + w1 * x1 + w2 * x2 + w3 * x3);
    out.push_back(w0 * y0 + w1 * y1 + w2 * y2 + w3 * y3);
  }
}

}

Json parse_subpaths(const Json &value) {
  if (!value.is_array() || value.size() > kMaxSubpaths) {
    fail(StatusCode::InvalidArgument, "subpaths: must be an array of at most 1024 subpaths");
  }
  Json out = Json::array();
  for (const Json &sp : value) {
    if (!sp.is_object() || !sp.contains("anchors") || !sp["anchors"].is_array()) {
      fail(StatusCode::InvalidArgument, "subpaths: each subpath needs anchors");
    }
    const Json &anchors = sp["anchors"];
    if (anchors.empty() || anchors.size() > kMaxAnchors) {
      fail(StatusCode::InvalidArgument, "subpaths: a subpath has 1 to 4096 anchors");
    }
    Json list = Json::array();
    for (const Json &a : anchors) {
      if (!a.is_array() || a.size() != 6) {
        fail(StatusCode::InvalidArgument, "subpaths: anchors must be [x, y, in_x, in_y, out_x, out_y] numbers");
      }
      Json pt = Json::array();
      for (const Json &v : a) {
        pt.push_back(coord(v));
      }
      list.push_back(std::move(pt));
    }
    const bool closed = sp.contains("closed") && sp["closed"].is_boolean() && sp["closed"].get<bool>();
    Json item{{"closed", closed}, {"anchors", std::move(list)}};
    if (sp.contains("op")) {
      if (!sp["op"].is_string()) {
        fail(StatusCode::InvalidArgument, "subpaths: op must be add, subtract, intersect or exclude");
      }
      const std::string op = sp["op"].get<std::string>();
      if (op != "add" && op != "subtract" && op != "intersect" && op != "exclude") {
        fail(StatusCode::InvalidArgument, "subpaths: op must be add, subtract, intersect or exclude");
      }
      if (op != "add") {
        item["op"] = op;
      }
    }
    out.push_back(std::move(item));
  }
  return out;
}

namespace {

std::vector<std::vector<double>> flatten(const Json &subpaths, bool fine) {
  std::vector<std::vector<double>> out;
  for (const Json &sp : subpaths) {
    const Json &anchors = sp["anchors"];
    std::vector<double> pts{anchors[0][0].get<double>(), anchors[0][1].get<double>()};
    for (std::size_t i = 1; i < anchors.size(); ++i) {
      cubic(pts, anchors[i - 1], anchors[i], fine);
    }
    if (sp["closed"].get<bool>() && anchors.size() > 1) {
      cubic(pts, anchors[anchors.size() - 1], anchors[0], fine);
      pts.resize(pts.size() - 2);
    }
    out.push_back(std::move(pts));
  }
  return out;
}

}

std::vector<std::vector<double>> flatten_path(const Json &subpaths) { return flatten(subpaths, false); }

SelectionPtr path_area(const Json &subpaths, bool antialias, int width, int height, ThreadPool &pool) {
  SelectionPtr area;
  const std::vector<std::vector<double>> polys = flatten(subpaths, antialias);
  bool first = true;
  for (std::size_t i = 0; i < polys.size(); ++i) {
    const std::vector<double> &poly = polys[i];
    if (poly.size() < 6) {
      continue;
    }
    const std::string op = subpaths[i].value("op", std::string("add"));
    SelectionShape shape;
    shape.kind = ShapeKind::Polygon;
    shape.points = poly;
    const Coverage cov = antialias ? rasterize_area(poly, {}, width, height, pool)
                                   : rasterize_shape(shape, false, width, height, pool);
    if (first && (op == "subtract" || op == "intersect")) {
      SelectionShape all;
      all.kind = ShapeKind::All;
      area = apply_coverage(nullptr, rasterize_shape(all, false, width, height, pool), 0.0, SelectMode::Replace, pool);
    }
    first = false;
    if (op == "exclude" && area) {
      SelectionPtr both = apply_coverage(area.get(), cov, 0.0, SelectMode::Intersect, pool);
      area = apply_coverage(area.get(), cov, 0.0, SelectMode::Add, pool);
      if (both && area) {
        area = apply_coverage(area.get(), Coverage{*both, 255}, 0.0, SelectMode::Subtract, pool);
      }
      continue;
    }
    const SelectMode mode = op == "subtract"    ? SelectMode::Subtract
                            : op == "intersect" ? SelectMode::Intersect
                            : area              ? SelectMode::Add
                                                : SelectMode::Replace;
    area = apply_coverage(area.get(), cov, 0.0, mode, pool);
  }
  return area;
}

}

namespace editor {

namespace {

struct Pt {
  double x;
  double y;
};

Pt operator+(const Pt &a, const Pt &b) { return {a.x + b.x, a.y + b.y}; }
Pt operator-(const Pt &a, const Pt &b) { return {a.x - b.x, a.y - b.y}; }
Pt operator*(const Pt &a, double k) { return {a.x * k, a.y * k}; }
double dot(const Pt &a, const Pt &b) { return a.x * b.x + a.y * b.y; }
double length(const Pt &a) { return std::hypot(a.x, a.y); }
Pt unit(const Pt &a) {
  const double l = length(a);
  return l > 1e-12 ? a * (1.0 / l) : Pt{0.0, 0.0};
}

struct Cubic {
  Pt p0, c1, c2, p3;
};

Pt bezier(const Cubic &b, double t) {
  const double u = 1.0 - t;
  return b.p0 * (u * u * u) + b.c1 * (3 * u * u * t) + b.c2 * (3 * u * t * t) + b.p3 * (t * t * t);
}

class Fitter {
public:
  Fitter(const std::vector<Pt> &pts, double tolerance) : pts_(pts), tol_(tolerance) {}

  void fit(std::size_t first, std::size_t last, Pt t1, Pt t2, std::vector<Cubic> &out) const {
    const std::size_t n = last - first + 1;
    if (n <= 2) {
      const double d = length(at(last) - at(first)) / 3.0;
      out.push_back({at(first), at(first) + t1 * d, at(last) + t2 * d, at(last)});
      return;
    }
    std::vector<double> u = chord_lengths(first, last);
    Cubic b = generate(first, last, u, t1, t2);
    std::size_t split = 0;
    double err = max_error(first, last, b, u, split);
    if (err <= tol_) {
      out.push_back(b);
      return;
    }
    if (err <= tol_ * 4.0) {
      for (int i = 0; i < 6; ++i) {
        reparameterize(first, last, b, u);
        b = generate(first, last, u, t1, t2);
        err = max_error(first, last, b, u, split);
        if (err <= tol_) {
          out.push_back(b);
          return;
        }
      }
    }
    const Pt tc = centre_tangent(split);
    fit(first, split, t1, tc * -1.0, out);
    fit(split, last, tc, t2, out);
  }

  Pt centre_tangent(std::size_t i) const {
    const std::size_t k = std::min<std::size_t>(3, pts_.size() / 4 + 1);
    return unit(at(i + k) - at(i + pts_.size() * 4 - k));
  }

  Pt at(std::size_t i) const { return pts_[i % pts_.size()]; }

private:
  std::vector<double> chord_lengths(std::size_t first, std::size_t last) const {
    std::vector<double> u(last - first + 1, 0.0);
    for (std::size_t i = first + 1; i <= last; ++i) {
      u[i - first] = u[i - first - 1] + length(at(i) - at(i - 1));
    }
    const double total = u.back();
    for (double &v : u) {
      v = total > 0.0 ? v / total : 0.0;
    }
    return u;
  }

  Cubic generate(std::size_t first, std::size_t last, const std::vector<double> &u, Pt t1, Pt t2) const {
    const Pt p0 = at(first);
    const Pt p3 = at(last);
    double c00 = 0, c01 = 0, c11 = 0, x0 = 0, x1 = 0;
    for (std::size_t i = 0; i < u.size(); ++i) {
      const double t = u[i];
      const double s = 1.0 - t;
      const Pt a1 = t1 * (3 * s * s * t);
      const Pt a2 = t2 * (3 * s * t * t);
      c00 += dot(a1, a1);
      c01 += dot(a1, a2);
      c11 += dot(a2, a2);
      const Pt tmp = at(first + i) - (p0 * (s * s * s + 3 * s * s * t) + p3 * (3 * s * t * t + t * t * t));
      x0 += dot(a1, tmp);
      x1 += dot(a2, tmp);
    }
    const double det = c00 * c11 - c01 * c01;
    double alpha1 = std::fabs(det) > 1e-12 ? (x0 * c11 - x1 * c01) / det : 0.0;
    double alpha2 = std::fabs(det) > 1e-12 ? (c00 * x1 - c01 * x0) / det : 0.0;
    const double seg = length(p3 - p0);
    const double eps = 1e-6 * seg;
    if (alpha1 < eps || alpha2 < eps) {
      alpha1 = alpha2 = seg / 3.0;
    }
    return {p0, p0 + t1 * alpha1, p3 + t2 * alpha2, p3};
  }

  double max_error(std::size_t first, std::size_t last, const Cubic &b, const std::vector<double> &u,
                   std::size_t &split) const {
    double worst = 0.0;
    split = (first + last) / 2;
    for (std::size_t i = first + 1; i < last; ++i) {
      const double d = length(bezier(b, u[i - first]) - at(i));
      if (d > worst) {
        worst = d;
        split = i;
      }
    }
    return worst;
  }

  void reparameterize(std::size_t first, std::size_t last, const Cubic &b, std::vector<double> &u) const {
    const Pt d1[3] = {(b.c1 - b.p0) * 3.0, (b.c2 - b.c1) * 3.0, (b.p3 - b.c2) * 3.0};
    const Pt d2[2] = {(d1[1] - d1[0]) * 2.0, (d1[2] - d1[1]) * 2.0};
    for (std::size_t i = first; i <= last; ++i) {
      double &t = u[i - first];
      const double s = 1.0 - t;
      const Pt q = bezier(b, t);
      const Pt q1 = d1[0] * (s * s) + d1[1] * (2 * s * t) + d1[2] * (t * t);
      const Pt q2 = d2[0] * s + d2[1] * t;
      const Pt diff = q - at(i);
      const double den = dot(q1, q1) + dot(diff, q2);
      if (std::fabs(den) > 1e-12) {
        t = std::clamp(t - dot(diff, q1) / den, 0.0, 1.0);
      }
    }
  }

  const std::vector<Pt> &pts_;
  double tol_;
};

std::vector<Cubic> fit_loop(const std::vector<Pt> &loop, double tolerance) {
  const std::size_t n = loop.size();
  const std::size_t k = std::min<std::size_t>(4, n / 4);
  auto ring = [&](std::size_t i) { return loop[i % n]; };
  std::vector<double> turn(n, 0.0);
  for (std::size_t i = 0; i < n && k > 0; ++i) {
    const Pt a = unit(ring(i + n) - ring(i + n - k));
    const Pt b = unit(ring(i + k) - ring(i));
    turn[i] = std::acos(std::clamp(dot(a, b), -1.0, 1.0));
  }
  std::vector<std::size_t> corners;
  const double kCorner = 60.0 * 3.14159265358979323846 / 180.0;
  for (std::size_t i = 0; i < n; ++i) {
    if (turn[i] <= kCorner) {
      continue;
    }
    bool peak = true;
    for (std::size_t j = 1; j <= k && peak; ++j) {
      const double l = turn[(i + n - j) % n];
      const double r = turn[(i + j) % n];
      peak = turn[i] > l && turn[i] >= r;
    }
    if (peak) {
      corners.push_back(i);
    }
  }
  std::vector<bool> fixed(n, false);
  for (std::size_t c : corners) {
    fixed[c] = true;
  }
  std::vector<Pt> pts(loop);
  for (int pass = 0; pass < 2; ++pass) {
    std::vector<Pt> next(pts);
    for (std::size_t i = 0; i < n; ++i) {
      if (!fixed[i]) {
        next[i] = (pts[(i + n - 1) % n] + pts[i] * 2.0 + pts[(i + 1) % n]) * 0.25;
      }
    }
    pts.swap(next);
  }
  Fitter fitter(pts, tolerance);
  std::vector<Cubic> out;
  if (corners.empty()) {
    double top = pts[0].y;
    for (const Pt &q : pts) {
      top = std::min(top, q.y);
    }
    std::size_t lo = 0;
    while (lo < n && !(pts[lo].y <= top + 1e-9 && pts[(lo + n - 1) % n].y > top + 1e-9)) {
      ++lo;
    }
    std::size_t hi = lo;
    while (hi + 1 < lo + n && pts[(hi + 1) % n].y <= top + 1e-9) {
      ++hi;
    }
    const std::size_t start = lo < n ? ((lo + hi) / 2) % n : 0;
    for (std::size_t q = 0; q < 4; ++q) {
      const std::size_t first = start + n * q / 4;
      const std::size_t last = start + n * (q + 1) / 4;
      fitter.fit(first, last, fitter.centre_tangent(first), fitter.centre_tangent(last) * -1.0, out);
    }
  } else {
    const std::size_t m = std::min<std::size_t>(3, n / 8 + 1);
    for (std::size_t c = 0; c < corners.size(); ++c) {
      const std::size_t first = corners[c];
      std::size_t last = corners[(c + 1) % corners.size()];
      if (last <= first) {
        last += n;
      }
      const std::size_t reach = std::min(m, last - first);
      const Pt t1 = unit(fitter.at(first + reach) - fitter.at(first));
      const Pt t2 = unit(fitter.at(last - reach) - fitter.at(last));
      fitter.fit(first, last, t1, t2, out);
    }
  }
  for (Cubic &b : out) {
    const Pt d = b.p3 - b.p0;
    const double len = length(d);
    auto off = [&](const Pt &q) {
      return len > 1e-9 ? std::fabs((q.x - b.p0.x) * d.y - (q.y - b.p0.y) * d.x) / len : length(q - b.p0);
    };
    if (off(b.c1) < 0.25 && off(b.c2) < 0.25) {
      b.c1 = b.p0;
      b.c2 = b.p3;
    }
  }
  return out;
}

}

Json trace_selection(const Mask &selection, double tolerance, ThreadPool &pool) {
  const IRect b = selection.bounds();
  Json subpaths = Json::array();
  if (b.empty()) {
    return subpaths;
  }
  const int w = b.w + 2;
  const int h = b.h + 2;
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(b.w) * static_cast<std::size_t>(b.h));
  read_selection(selection, b, bytes.data(), static_cast<std::size_t>(b.w), pool);
  std::vector<std::uint8_t> in(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
  for (int y = 0; y < b.h; ++y) {
    for (int x = 0; x < b.w; ++x) {
      in[static_cast<std::size_t>(y + 1) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x + 1)] =
          bytes[static_cast<std::size_t>(y) * static_cast<std::size_t>(b.w) + static_cast<std::size_t>(x)] >= 128;
    }
  }
  auto inside = [&](int x, int y) {
    return x >= 0 && y >= 0 && x < w && y < h &&
           in[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
  };
  const auto key = [w](int x, int y) { return static_cast<std::int64_t>(y) * (w + 1) + x; };
  std::unordered_multimap<std::int64_t, std::pair<int, int>> edges;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      if (!inside(x, y)) {
        continue;
      }
      if (!inside(x, y - 1)) {
        edges.emplace(key(x, y), std::make_pair(x + 1, y));
      }
      if (!inside(x + 1, y)) {
        edges.emplace(key(x + 1, y), std::make_pair(x + 1, y + 1));
      }
      if (!inside(x, y + 1)) {
        edges.emplace(key(x + 1, y + 1), std::make_pair(x, y + 1));
      }
      if (!inside(x - 1, y)) {
        edges.emplace(key(x, y + 1), std::make_pair(x, y));
      }
    }
  }
  std::vector<std::vector<Pt>> loops;
  while (!edges.empty() && loops.size() < kMaxSubpaths) {
    auto it = edges.begin();
    const int sx = static_cast<int>(it->first % (w + 1));
    const int sy = static_cast<int>(it->first / (w + 1));
    std::vector<Pt> loop;
    int cx = sx;
    int cy = sy;
    int px = 0;
    int py = 0;
    bool first = true;
    while (true) {
      auto range = edges.equal_range(key(cx, cy));
      if (range.first == range.second) {
        break;
      }
      auto pick = range.first;
      if (std::distance(range.first, range.second) > 1 && !first) {
        for (auto e = range.first; e != range.second; ++e) {
          const int dx = e->second.first - cx;
          const int dy = e->second.second - cy;
          if (dx == -py && dy == px) {
            pick = e;
          }
        }
      }
      const int nx = pick->second.first;
      const int ny = pick->second.second;
      px = nx - cx;
      py = ny - cy;
      edges.erase(pick);
      loop.push_back({static_cast<double>(cx + b.x - 1), static_cast<double>(cy + b.y - 1)});
      cx = nx;
      cy = ny;
      first = false;
      if (cx == sx && cy == sy) {
        break;
      }
    }
    if (loop.size() < 4) {
      continue;
    }
    loops.push_back(std::move(loop));
  }
  auto signed_area = [](const std::vector<Pt> &l) {
    double a = 0.0;
    for (std::size_t i = 0; i < l.size(); ++i) {
      const Pt &p = l[i];
      const Pt &q = l[(i + 1) % l.size()];
      a += p.x * q.y - q.x * p.y;
    }
    return a * 0.5;
  };
  std::vector<std::pair<double, std::size_t>> order;
  for (std::size_t i = 0; i < loops.size(); ++i) {
    order.emplace_back(signed_area(loops[i]), i);
  }
  std::stable_sort(order.begin(), order.end(),
                   [](const auto &a, const auto &b) { return std::fabs(a.first) > std::fabs(b.first); });
  for (const auto &[area, index] : order) {
    const std::vector<Pt> &loop = loops[index];
    const std::vector<Cubic> segs = fit_loop(loop, tolerance);
    Json anchors = Json::array();
    auto r = [](double v) { return std::round(v * 100.0) / 100.0; };
    for (std::size_t i = 0; i < segs.size(); ++i) {
      const Cubic &prev = segs[(i + segs.size() - 1) % segs.size()];
      const Cubic &seg = segs[i];
      anchors.push_back(Json::array({r(seg.p0.x), r(seg.p0.y), r(prev.c2.x), r(prev.c2.y), r(seg.c1.x), r(seg.c1.y)}));
    }
    Json item{{"closed", true}, {"anchors", std::move(anchors)}};
    if (area < 0.0) {
      item["op"] = "subtract";
    }
    subpaths.push_back(std::move(item));
  }
  return subpaths;
}

}
