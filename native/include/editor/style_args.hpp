#pragma once

#include "editor/args.hpp"
#include "editor/document.hpp"
#include "editor/layer_style.hpp"

namespace editor {

class ThreadPool;

// Layer styles on the wire (protocol §5.12): `{drop_shadow?, stroke?, color_overlay?}`,
// each `{enabled, ...}`. parse_style validates (INVALID_ARGUMENT); missing fields take
// Photoshop's defaults. style_json writes every effect, so parse_style(style_json(s)) == s.
LayerStyle parse_style(const Json &style);
Json style_json(const LayerStyle &style);

// Brings every layer's derived effect rasters up to date with its pixels, mask and
// style: a layer without enabled effects drops them, a layer whose source changed
// re-renders, everything else keeps the shared result (so undo/redo costs nothing).
void refresh_effects(DocState &state, ThreadPool &pool);

}
