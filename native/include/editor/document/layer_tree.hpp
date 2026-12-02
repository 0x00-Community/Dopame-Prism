#pragma once

#include "editor/document/document.hpp"
#include "editor/operators/composite/raster_ops.hpp"

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace editor {

using LayerIndex = std::unordered_map<std::string, std::size_t>;

LayerIndex index_layers(const DocState &state);
bool has_ancestor(const DocState &state, const LayerIndex &index, std::size_t i, const std::string &ancestor);
std::size_t subtree_start(const DocState &state, std::size_t i);
std::string parent_for_insert(const DocState &state, std::size_t position);
std::size_t sibling_position(const DocState &state, const std::string &parent, std::size_t index);
std::size_t move_subtree(DocState &state, std::size_t i, const std::string &parent, std::size_t index);
bool effectively_visible(const DocState &state, const LayerIndex &index, std::size_t i);
IRect subtree_bounds(const DocState &state, std::size_t i);
std::string check_tree(const DocState &state);
std::vector<CompositeLayer> composite_program(const DocState &state);

}
