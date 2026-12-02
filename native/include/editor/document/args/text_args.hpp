#pragma once

#include "editor/base/json_types.hpp"
#include "editor/text/text_spec.hpp"

namespace editor {

Json parse_text(const Json &args);
TextSpec text_spec_from_json(const Json &spec);

}
