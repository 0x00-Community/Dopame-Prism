#pragma once

#include "editor/args.hpp"
#include "editor/fill_layer.hpp"

namespace editor {

// parse_fill_layer validates (INVALID_ARGUMENT); fill_layer_json writes it back so
// parse_fill_layer(fill_layer_json(s)) gives s.
FillLayerSpec parse_fill_layer(const Json &spec);
Json fill_layer_json(const FillLayerSpec &spec);

}
