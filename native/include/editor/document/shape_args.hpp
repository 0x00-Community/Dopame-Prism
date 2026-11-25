#pragma once

#include "editor/document/args.hpp"
#include "editor/operators/shape.hpp"

namespace editor {

ShapeSpec parse_shape(const Json &shape);
Json shape_json(const ShapeSpec &shape);

}
