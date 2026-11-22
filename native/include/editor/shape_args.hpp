#pragma once

#include "editor/args.hpp"
#include "editor/shape.hpp"

namespace editor {

// Shape layers on the wire (protocol §5.13): `{kind, x, y, w, h, radius?, fill}`.
// parse_shape validates (INVALID_ARGUMENT); shape_json writes it back so
// parse_shape(shape_json(s)) gives s.
ShapeSpec parse_shape(const Json &shape);
Json shape_json(const ShapeSpec &shape);

}
