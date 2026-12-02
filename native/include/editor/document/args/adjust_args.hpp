#pragma once

#include "editor/document/args/args.hpp"
#include "editor/operators/adjust/adjust.hpp"

#include <vector>

namespace editor {

AdjustParams parse_adjust(const Json &args);
Json adjust_json(const AdjustParams &params);
const std::vector<const char *> &adjust_arg_keys();

}
