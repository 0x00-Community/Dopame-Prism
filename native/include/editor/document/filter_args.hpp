#pragma once

#include "editor/base/geometry.hpp"
#include "editor/document/args.hpp"
#include "editor/operators/filter.hpp"

namespace editor {

class Mask;

FilterParams parse_filter(const Json &args, const IRect &canvas, const Mask *selection);

}
