#include "editor/path.hpp"

#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>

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
