#pragma once

#include "editor/adjust.hpp"
#include "editor/args.hpp"

namespace editor {

AdjustParams parse_adjust(const Json &args);
Json adjust_json(const AdjustParams &params);

}
