#pragma once

#include "editor/document/args/args.hpp"
#include "editor/model/fill_layer.hpp"

namespace editor {

FillLayerSpec parse_fill_layer(const Json &spec);
Json fill_layer_json(const FillLayerSpec &spec);

}
