#pragma once

#include "editor/args.hpp"
#include "editor/filter.hpp"
#include "editor/geometry.hpp"

namespace editor {

class Mask;

FilterParams parse_filter(const Json &args, const IRect &canvas, const Mask *selection);

}
