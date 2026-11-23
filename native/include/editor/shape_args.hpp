#pragma once

#include "editor/args.hpp"
#include "editor/shape.hpp"

namespace editor {

ShapeSpec parse_shape(const Json &shape);
Json shape_json(const ShapeSpec &shape);

}
