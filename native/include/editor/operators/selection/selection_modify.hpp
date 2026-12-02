#pragma once

#include "editor/operators/selection/selection.hpp"

#include <cstdint>
#include <string>

namespace editor {

class ThreadPool;

enum class ModifyKind : std::uint8_t { Expand, Contract, Border, Smooth };

bool parse_modify_kind(const std::string &name, ModifyKind &kind);

SelectionPtr modify_selection(const Mask &selection, ModifyKind kind, int radius, ThreadPool &pool);

MaskPtr selection_stroke(const Mask &selection, int width, int location, double opacity, ThreadPool &pool);

}
