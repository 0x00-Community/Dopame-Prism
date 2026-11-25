#pragma once

#include "editor/document/args.hpp"
#include "editor/operators/selection.hpp"

#include <string>
#include <vector>

namespace editor {

class ThreadPool;

struct PathItem {
  std::string id;
  std::string name;
  Json subpaths = Json::array();
};

Json parse_subpaths(const Json &value);

std::vector<std::vector<double>> flatten_path(const Json &subpaths);

SelectionPtr path_area(const Json &subpaths, bool antialias, int width, int height, ThreadPool &pool);

Json trace_selection(const Mask &selection, double tolerance, ThreadPool &pool);

}
