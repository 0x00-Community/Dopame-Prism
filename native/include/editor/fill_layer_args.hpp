#pragma once

#include "editor/args.hpp"
#include "editor/fill_layer.hpp"

namespace editor {

FillLayerSpec parse_fill_layer(const Json &spec);
Json fill_layer_json(const FillLayerSpec &spec);

}
