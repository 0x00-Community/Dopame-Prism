#pragma once

#include "editor/adjust.hpp"
#include "editor/args.hpp"

namespace editor {

// Adjustment parameters on the wire (protocol §5.7): `{kind, ...params}`.
// parse_adjust validates them (INVALID_ARGUMENT); adjust_json writes the fields of
// the kind only, so parse_adjust(adjust_json(p)) gives p back.
AdjustParams parse_adjust(const Json &args);
Json adjust_json(const AdjustParams &params);

}
