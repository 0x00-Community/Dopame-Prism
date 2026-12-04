#include "path_internal.hpp"

#include "editor/text/text_path.hpp"

#include <algorithm>
#include <cmath>

namespace editor {

namespace text {

namespace {

constexpr double kPi = 3.14159265358979323846;

void push(Polyline &p, double x, double y) {
  if (!p.x.empty()) {
    const double d = std::hypot(x - p.x.back(), y - p.y.back());
    if (d <= 1e-9) {
      return;
    }
    p.s.push_back(p.s.back() + d);
  } else {
    p.s.push_back(0.0);
  }
  p.x.push_back(x);
  p.y.push_back(y);
}

void cubic(Polyline &p, const std::array<double, 6> &a, const std::array<double, 6> &b, double scale) {
  const double x0 = a[0] * scale;
  const double y0 = a[1] * scale;
  const double x1 = a[4] * scale;
  const double y1 = a[5] * scale;
  const double x2 = b[2] * scale;
  const double y2 = b[3] * scale;
  const double x3 = b[0] * scale;
  const double y3 = b[1] * scale;
  const int n = cubic_steps(x0, y0, x1, y1, x2, y2, x3, y3);
  for (int i = 1; i <= n; ++i) {
    const double t = static_cast<double>(i) / n;
    const double u = 1.0 - t;
    const double w0 = u * u * u;
    const double w1 = 3.0 * u * u * t;
    const double w2 = 3.0 * u * t * t;
    const double w3 = t * t * t;
    push(p, w0 * x0 + w1 * x1 + w2 * x2 + w3 * x3, w0 * y0 + w1 * y1 + w2 * y2 + w3 * y3);
  }
}

std::vector<Span> intersect(const std::vector<Span> &a, const std::vector<Span> &b) {
  std::vector<Span> out;
  std::size_t i = 0;
  std::size_t j = 0;
  while (i < a.size() && j < b.size()) {
    const double lo = std::max(a[i].first, b[j].first);
    const double hi = std::min(a[i].second, b[j].second);
    if (hi > lo) {
      out.push_back({lo, hi});
    }
    if (a[i].second < b[j].second) {
      ++i;
    } else {
      ++j;
    }
  }
  return out;
}

}

int cubic_steps(double x0, double y0, double x1, double y1, double x2, double y2, double x3, double y3) {
  if (x1 == x0 && y1 == y0 && x2 == x3 && y2 == y3) {
    return 1;
  }
  const double poly = std::hypot(x1 - x0, y1 - y0) + std::hypot(x2 - x1, y2 - y1) + std::hypot(x3 - x2, y3 - y2);
  if (!std::isfinite(poly)) {
    return 1;
  }
  return std::clamp(static_cast<int>(std::ceil(poly)), 4, 1024);
}

Polyline flatten(const TextSubpath &sp, double scale) {
  Polyline p;
  p.closed = sp.closed;
  if (sp.anchors.empty()) {
    return p;
  }
  push(p, sp.anchors[0][0] * scale, sp.anchors[0][1] * scale);
  for (std::size_t i = 1; i < sp.anchors.size(); ++i) {
    cubic(p, sp.anchors[i - 1], sp.anchors[i], scale);
  }
  if (sp.closed && sp.anchors.size() > 1) {
    cubic(p, sp.anchors.back(), sp.anchors.front(), scale);
  }
  return p;
}

Polyline reversed(const Polyline &p) {
  Polyline r;
  r.closed = p.closed;
  for (std::size_t i = p.x.size(); i-- > 0;) {
    push(r, p.x[i], p.y[i]);
  }
  return r;
}

PathSample sample_at(const Polyline &p, double s) {
  PathSample out;
  const std::size_t n = p.x.size();
  if (n == 0) {
    return out;
  }
  if (n == 1) {
    out.x = p.x[0];
    out.y = p.y[0];
    return out;
  }
  const double len = p.length();
  if (p.closed && len > 0.0) {
    s = std::fmod(s, len);
    if (s < 0.0) {
      s += len;
    }
  }
  std::size_t k = 0;
  if (s <= 0.0) {
    k = 0;
  } else if (s >= len) {
    k = n - 2;
  } else {
    k = static_cast<std::size_t>(std::upper_bound(p.s.begin(), p.s.end(), s) - p.s.begin()) - 1;
    k = std::min(k, n - 2);
  }
  const double dx = p.x[k + 1] - p.x[k];
  const double dy = p.y[k + 1] - p.y[k];
  const double seg = p.s[k + 1] - p.s[k];
  const double t = seg > 0.0 ? (s - p.s[k]) / seg : 0.0;
  out.x = p.x[k] + dx * t;
  out.y = p.y[k] + dy * t;
  out.angle = std::atan2(dy, dx);
  if (!(out.angle > -kPi)) {
    out.angle = kPi;
  }
  return out;
}

std::vector<Span> spans_at(const std::vector<Polyline> &rings, double y) {
  std::vector<double> xs;
  for (const Polyline &r : rings) {
    const std::size_t n = r.x.size();
    if (n < 3) {
      continue;
    }
    for (std::size_t i = 0; i < n; ++i) {
      const std::size_t j = (i + 1) % n;
      const double y0 = r.y[i];
      const double y1 = r.y[j];
      if ((y0 <= y) == (y1 <= y)) {
        continue;
      }
      xs.push_back(r.x[i] + (y - y0) * (r.x[j] - r.x[i]) / (y1 - y0));
    }
  }
  std::sort(xs.begin(), xs.end());
  std::vector<Span> out;
  for (std::size_t i = 0; i + 1 < xs.size(); i += 2) {
    if (xs[i + 1] > xs[i]) {
      out.push_back({xs[i], xs[i + 1]});
    }
  }
  return out;
}

std::vector<Span> band_spans(const std::vector<Polyline> &rings, double top, double bottom) {
  std::vector<double> ys{top, bottom};
  for (const Polyline &r : rings) {
    for (double v : r.y) {
      if (v > top && v < bottom) {
        ys.push_back(v);
      }
    }
  }
  std::sort(ys.begin(), ys.end());
  ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
  std::vector<Span> out = spans_at(rings, ys[0]);
  for (std::size_t i = 1; i < ys.size() && !out.empty(); ++i) {
    out = intersect(out, spans_at(rings, ys[i]));
  }
  return out;
}

}

namespace {

std::vector<std::vector<double>> segment_arcs(const TextSubpath &sp) {
  std::vector<std::vector<double>> out;
  const std::size_t n = sp.anchors.size();
  const std::size_t count = n < 2 ? 0 : sp.closed ? n : n - 1;
  for (std::size_t k = 0; k < count; ++k) {
    const std::array<double, 6> &a = sp.anchors[k];
    const std::array<double, 6> &b = sp.anchors[(k + 1) % n];
    const int steps = text::cubic_steps(a[0], a[1], a[4], a[5], b[2], b[3], b[0], b[1]);
    std::vector<double> cum{0.0};
    double px = a[0];
    double py = a[1];
    for (int i = 1; i <= steps; ++i) {
      const double t = static_cast<double>(i) / steps;
      const double u = 1.0 - t;
      const double w0 = u * u * u;
      const double w1 = 3.0 * u * u * t;
      const double w2 = 3.0 * u * t * t;
      const double w3 = t * t * t;
      const double x = w0 * a[0] + w1 * a[4] + w2 * b[2] + w3 * b[0];
      const double y = w0 * a[1] + w1 * a[5] + w2 * b[3] + w3 * b[1];
      cum.push_back(cum.back() + std::hypot(x - px, y - py));
      px = x;
      py = y;
    }
    out.push_back(std::move(cum));
  }
  return out;
}

}

double text_path_length(const TextSubpath &sp) {
  double total = 0.0;
  for (const std::vector<double> &cum : segment_arcs(sp)) {
    total += cum.back();
  }
  return total;
}

double text_path_arc_at(const TextSubpath &sp, double position) {
  const std::vector<std::vector<double>> segs = segment_arcs(sp);
  if (segs.empty() || !std::isfinite(position)) {
    return 0.0;
  }
  position = std::clamp(position, 0.0, static_cast<double>(segs.size()));
  const std::size_t i = std::min(static_cast<std::size_t>(position), segs.size() - 1);
  double base = 0.0;
  for (std::size_t k = 0; k < i; ++k) {
    base += segs[k].back();
  }
  const std::vector<double> &cum = segs[i];
  const double steps = static_cast<double>(cum.size() - 1);
  const double u = std::clamp((position - static_cast<double>(i)) * steps, 0.0, steps);
  const std::size_t k = std::min(static_cast<std::size_t>(u), cum.size() - 2);
  return base + cum[k] + (cum[k + 1] - cum[k]) * (u - static_cast<double>(k));
}

double text_path_position_at(const TextSubpath &sp, double arc) {
  const std::vector<std::vector<double>> segs = segment_arcs(sp);
  if (segs.empty() || !std::isfinite(arc)) {
    return 0.0;
  }
  double left = std::max(arc, 0.0);
  for (std::size_t i = 0; i < segs.size(); ++i) {
    const std::vector<double> &cum = segs[i];
    if (left > cum.back() && i + 1 < segs.size()) {
      left -= cum.back();
      continue;
    }
    left = std::min(left, cum.back());
    const std::size_t steps = cum.size() - 1;
    std::size_t k = static_cast<std::size_t>(std::upper_bound(cum.begin(), cum.end(), left) - cum.begin());
    k = std::clamp<std::size_t>(k, 1, steps) - 1;
    const double piece = cum[k + 1] - cum[k];
    const double f = piece > 0.0 ? std::clamp((left - cum[k]) / piece, 0.0, 1.0) : 0.0;
    return static_cast<double>(i) + (static_cast<double>(k) + f) / static_cast<double>(steps);
  }
  return static_cast<double>(segs.size());
}

}
