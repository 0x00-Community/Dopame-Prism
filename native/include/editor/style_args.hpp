#pragma once

#include "editor/args.hpp"
#include "editor/layer_style.hpp"

namespace editor {

class ThreadPool;
struct DocState;

LayerStyle parse_style(const Json &style);
Json style_json(const LayerStyle &style);

void refresh_effects(DocState &state, ThreadPool &pool);

}
