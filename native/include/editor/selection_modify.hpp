#pragma once

#include "editor/selection.hpp"

#include <cstdint>
#include <string>

namespace editor {

class ThreadPool;

// Select > Modify (protocol §5.6.1). Distances are exact Euclidean (the layer
// styles' transform) from the selection's 50 % edge; beyond the canvas the selection
// is taken to continue as at its edge ("Apply effect at canvas bounds" off).
enum class ModifyKind : std::uint8_t { Expand, Contract, Border, Smooth };

bool parse_modify_kind(const std::string &name, ModifyKind &kind);

// The modified selection, or null when nothing stays selected.
SelectionPtr modify_selection(const Mask &selection, ModifyKind kind, int radius, ThreadPool &pool);

// Edit > Stroke: the band of `width` px along the selection edge, inside, centred on
// or outside it (location 0, 1, 2), as coverage scaled by `opacity`; null if empty.
MaskPtr selection_stroke(const Mask &selection, int width, int location, double opacity, ThreadPool &pool);

}
