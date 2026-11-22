#pragma once

#include "editor/args.hpp"
#include "editor/selection.hpp"

#include <string>
#include <vector>

namespace editor {

class ThreadPool;

// A vector path (Paths panel; protocol §5.16): subpaths of cubic Bezier anchors
// [x, y, in_x, in_y, out_x, out_y] in document pixels, kept as validated JSON.
struct PathItem {
  std::string id;
  std::string name;
  Json subpaths = Json::array();
};

// Validates `subpaths` (throws INVALID_ARGUMENT) and returns it normalised.
Json parse_subpaths(const Json &value);

// Each subpath flattened to a polyline [x0, y0, x1, y1, ...] (closed ones repeat no point).
std::vector<std::vector<double>> flatten_path(const Json &subpaths);

// The area the path encloses: every subpath with three or more points, filled as a
// polygon (open ones as if closed) and united, Photoshop's "combine shapes".
SelectionPtr path_area(const Json &subpaths, bool antialias, int width, int height, ThreadPool &pool);

// Make Work Path: the selection's 50 % boundary traced along pixel edges and fitted
// with cubic Beziers to within `tolerance` px; turns over 60 degrees (between 4 px
// chords) stay exact corners, a shape without corners starts from 4 smooth anchors.
Json trace_selection(const Mask &selection, double tolerance, ThreadPool &pool);

}
