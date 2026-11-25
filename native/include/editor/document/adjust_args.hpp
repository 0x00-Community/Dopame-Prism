#pragma once

#include "editor/document/args.hpp"
#include "editor/operators/adjust.hpp"

namespace editor {

AdjustParams parse_adjust(const Json &args);
Json adjust_json(const AdjustParams &params);

}
