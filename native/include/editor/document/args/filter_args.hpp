#pragma once

#include "editor/base/geometry.hpp"
#include "editor/document/args/args.hpp"
#include "editor/operators/filter/filter.hpp"

#include <vector>

namespace editor {

class Mask;

FilterParams parse_filter_params(const Json &args);
void scope_filter(FilterParams &params, const IRect &canvas, const Mask *selection);
FilterParams parse_filter(const Json &args, const IRect &canvas, const Mask *selection);
const std::vector<const char *> &filter_arg_keys();

}
