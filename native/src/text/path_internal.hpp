#pragma once

#include "editor/text/text_spec.hpp"

#include <utility>
#include <vector>

namespace editor {

namespace text {

struct Polyline {
  std::vector<double> x;
  std::vector<double> y;
  std::vector<double> s;
  bool closed = false;

  double length() const { return s.empty() ? 0.0 : s.back(); }
};

struct PathSample {
  double x = 0.0;
  double y = 0.0;
  double angle = 0.0;
};

using Span = std::pair<double, double>;

int cubic_steps(double x0, double y0, double x1, double y1, double x2, double y2, double x3, double y3);
Polyline flatten(const TextSubpath &sp, double scale);
Polyline reversed(const Polyline &p);
PathSample sample_at(const Polyline &p, double s);
std::vector<Span> spans_at(const std::vector<Polyline> &rings, double y);
std::vector<Span> band_spans(const std::vector<Polyline> &rings, double top, double bottom);

}

}
