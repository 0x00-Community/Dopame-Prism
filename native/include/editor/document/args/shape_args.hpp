#pragma once

#include "editor/document/args/args.hpp"
#include "editor/model/shape.hpp"

namespace editor {

ShapeSpec parse_shape(const Json &shape);
Json shape_json(const ShapeSpec &shape);

}
