#include "editor/path.hpp"

#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <unordered_map>

namespace editor {

namespace {

constexpr double kMaxPathCoord = 1e6;
constexpr std::size_t kMaxSubpaths = 64;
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

// Segments for one cubic: about one per 4 px of control polygon, 1..64.
int segments(double x0, double y0, double x1, double y1, double x2, double y2, double x3, double y3) {
  const double len = std::hypot(x1 - x0, y1 - y0) + std::hypot(x2 - x1, y2 - y1) + std::hypot(x3 - x2, y3 - y2);
  return std::clamp(static_cast<int>(std::ceil(len / 4.0)), 1, 64);
}

void cubic(std::vector<double> &out, const Json &a, const Json &b) {
  const double x0 = a[0].get<double>();
  const double y0 = a[1].get<double>();
  const double x1 = a[4].get<double>();
  const double y1 = a[5].get<double>();
  const double x2 = b[2].get<double>();
  const double y2 = b[3].get<double>();
  const double x3 = b[0].get<double>();
  const double y3 = b[1].get<double>();
  const bool straight = x1 == x0 && y1 == y0 && x2 == x3 && y2 == y3;
  const int n = straight ? 1 : segments(x0, y0, x1, y1, x2, y2, x3, y3);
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
    fail(StatusCode::InvalidArgument, "subpaths: must be an array of at most 64 subpaths");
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
    out.push_back(Json{{"closed", closed}, {"anchors", std::move(list)}});
  }
  return out;
}

std::vector<std::vector<double>> flatten_path(const Json &subpaths) {
  std::vector<std::vector<double>> out;
  for (const Json &sp : subpaths) {
    const Json &anchors = sp["anchors"];
    std::vector<double> pts{anchors[0][0].get<double>(), anchors[0][1].get<double>()};
    for (std::size_t i = 1; i < anchors.size(); ++i) {
      cubic(pts, anchors[i - 1], anchors[i]);
    }
    if (sp["closed"].get<bool>() && anchors.size() > 1) {
      cubic(pts, anchors[anchors.size() - 1], anchors[0]);
      pts.resize(pts.size() - 2);
    }
    out.push_back(std::move(pts));
  }
  return out;
}

SelectionPtr path_area(const Json &subpaths, bool antialias, int width, int height, ThreadPool &pool) {
  SelectionPtr area;
  for (const std::vector<double> &poly : flatten_path(subpaths)) {
    if (poly.size() < 6) {
      continue;
    }
    SelectionShape shape;
    shape.kind = ShapeKind::Polygon;
    shape.points = poly;
    const Coverage cov = rasterize_shape(shape, antialias, width, height, pool);
    area = apply_coverage(area.get(), cov, 0.0, area ? SelectMode::Add : SelectMode::Replace, pool);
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

double segment_distance(const Pt &p, const Pt &a, const Pt &b) {
  const double dx = b.x - a.x;
  const double dy = b.y - a.y;
  const double len2 = dx * dx + dy * dy;
  if (len2 == 0.0) {
    return std::hypot(p.x - a.x, p.y - a.y);
  }
  const double t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.0, 1.0);
  return std::hypot(a.x + t * dx - p.x, a.y + t * dy - p.y);
}

void douglas_peucker(const std::vector<Pt> &pts, std::size_t first, std::size_t last, double tol,
                     std::vector<bool> &keep) {
  double worst = 0.0;
  std::size_t at = first;
  for (std::size_t i = first + 1; i < last; ++i) {
    const double d = segment_distance(pts[i], pts[first], pts[last]);
    if (d > worst) {
      worst = d;
      at = i;
    }
  }
  if (worst > tol) {
    keep[at] = true;
    douglas_peucker(pts, first, at, tol, keep);
    douglas_peucker(pts, at, last, tol, keep);
  }
}

// A closed loop simplified: split at the point farthest from the first, then each half.
std::vector<Pt> simplify(const std::vector<Pt> &loop, double tol) {
  if (loop.size() < 4) {
    return loop;
  }
  std::size_t far = 0;
  double best = -1.0;
  for (std::size_t i = 1; i < loop.size(); ++i) {
    const double d = std::hypot(loop[i].x - loop[0].x, loop[i].y - loop[0].y);
    if (d > best) {
      best = d;
      far = i;
    }
  }
  std::vector<Pt> ring(loop);
  ring.push_back(loop[0]);
  std::vector<bool> keep(ring.size(), false);
  keep[0] = keep[far] = keep[ring.size() - 1] = true;
  douglas_peucker(ring, 0, far, tol, keep);
  douglas_peucker(ring, far, ring.size() - 1, tol, keep);
  std::vector<Pt> out;
  for (std::size_t i = 0; i + 1 < ring.size(); ++i) {
    if (keep[i]) {
      out.push_back(ring[i]);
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
  // Inside = coverage >= 50 %, read with a one-pixel empty border.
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
  // Directed boundary edges between pixel corners, inside on the right (clockwise in
  // screen coordinates), keyed by their start corner.
  const auto key = [w](int x, int y) { return static_cast<std::int64_t>(y) * (w + 1) + x; };
  std::unordered_multimap<std::int64_t, std::pair<int, int>> edges; // start -> end corner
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
  while (!edges.empty() && subpaths.size() < 64) {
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
      // At a corner shared by two diagonal pixels, turn right (keep regions apart).
      auto pick = range.first;
      if (std::distance(range.first, range.second) > 1 && !first) {
        for (auto e = range.first; e != range.second; ++e) {
          const int dx = e->second.first - cx;
          const int dy = e->second.second - cy;
          if (dx == -py && dy == px) { // a right turn of (px, py)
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
    // Drop corners on straight runs, then simplify within the tolerance.
    std::vector<Pt> corners;
    for (std::size_t i = 0; i < loop.size(); ++i) {
      const Pt &a = loop[(i + loop.size() - 1) % loop.size()];
      const Pt &p = loop[i];
      const Pt &c = loop[(i + 1) % loop.size()];
      if ((p.x - a.x) * (c.y - p.y) - (p.y - a.y) * (c.x - p.x) != 0.0) {
        corners.push_back(p);
      }
    }
    std::vector<Pt> pts = simplify(corners, tolerance);
    if (pts.size() < 3) {
      continue;
    }
    // Sharp turns stay corners; gentle ones become smooth anchors (Catmull-Rom handles).
    Json anchors = Json::array();
    const std::size_t n = pts.size();
    for (std::size_t i = 0; i < n; ++i) {
      const Pt &a = pts[(i + n - 1) % n];
      const Pt &p = pts[i];
      const Pt &c = pts[(i + 1) % n];
      const double v1x = p.x - a.x, v1y = p.y - a.y, v2x = c.x - p.x, v2y = c.y - p.y;
      const double cosang = (v1x * v2x + v1y * v2y) / (std::hypot(v1x, v1y) * std::hypot(v2x, v2y) + 1e-12);
      auto r = [](double v) { return std::round(v * 100.0) / 100.0; };
      if (cosang < 0.5) { // turning more than 60 degrees
        anchors.push_back(Json::array({r(p.x), r(p.y), r(p.x), r(p.y), r(p.x), r(p.y)}));
      } else {
        const double tx = (c.x - a.x) / 6.0;
        const double ty = (c.y - a.y) / 6.0;
        anchors.push_back(Json::array({r(p.x), r(p.y), r(p.x - tx), r(p.y - ty), r(p.x + tx), r(p.y + ty)}));
      }
    }
    subpaths.push_back(Json{{"closed", true}, {"anchors", std::move(anchors)}});
  }
  return subpaths;
}

}
