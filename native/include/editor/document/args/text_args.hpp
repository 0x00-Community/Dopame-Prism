#pragma once

#include "editor/base/json_types.hpp"
#include "editor/text/text_spec.hpp"

namespace editor {

TextSpec text_spec_from_json(const Json &spec);

}
