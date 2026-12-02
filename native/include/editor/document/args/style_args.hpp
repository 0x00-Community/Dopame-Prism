#pragma once

#include "editor/document/args/args.hpp"
#include "editor/operators/style/layer_style.hpp"

namespace editor {

class ThreadPool;
struct DocState;

LayerStyle parse_style(const Json &style);
Json style_json(const LayerStyle &style);

void refresh_effects(DocState &state, ThreadPool &pool);

}
