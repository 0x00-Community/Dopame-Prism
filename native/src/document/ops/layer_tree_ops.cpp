#include "op_context.hpp"

#include "editor/adjust_args.hpp"
#include "editor/args.hpp"
#include "editor/blend.hpp"
#include "editor/layer_mask.hpp"
#include "editor/layer_tree.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/style_args.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <unordered_map>

#include "layer_ops_internal.hpp"

namespace editor {

namespace ops {

using namespace layer_internal;

namespace {

void op_layer_reorder(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  std::size_t to =
      static_cast<std::size_t>(get_int_in(args, "index", 0, static_cast<std::int64_t>(c.state.layers.size()) - 1));
  if (to == idx) {
    return;
  }
  const std::size_t start = subtree_start(c.state, idx);
  if (to >= start && to <= idx) {
    return;
  }
  std::vector<Layer> moving(std::make_move_iterator(c.state.layers.begin() + static_cast<std::ptrdiff_t>(start)),
                            std::make_move_iterator(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx) + 1));
  c.state.layers.erase(c.state.layers.begin() + static_cast<std::ptrdiff_t>(start),
                       c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx) + 1);
  std::size_t at = to > idx ? to - moving.size() + 1 : to;
  at = std::min(at, c.state.layers.size());
  moving.back().parent = parent_for_insert(c.state, at);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(at),
                        std::make_move_iterator(moving.begin()), std::make_move_iterator(moving.end()));
}

void op_layer_move(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  std::string parent;
  if (has_field(args, "parent") && !args["parent"].is_null()) {
    parent = get_string(args, "parent");
    int p = find_layer(c.state, parent);
    if (p < 0 || !c.state.layers[static_cast<std::size_t>(p)].group) {
      fail(StatusCode::InvalidArgument, "parent " + parent + " is not a layer group");
    }
    const LayerIndex index = index_layers(c.state);
    if (parent == c.state.layers[idx].id ||
        has_ancestor(c.state, index, static_cast<std::size_t>(p), c.state.layers[idx].id)) {
      fail(StatusCode::InvalidArgument, "a group cannot be moved into itself");
    }
  }
  const std::int64_t index = get_int_in(args, "index", 0, static_cast<std::int64_t>(c.state.layers.size()));
  move_subtree(c.state, idx, parent, static_cast<std::size_t>(index));
}

void op_layer_group(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  Layer group;
  group.id = new_layer_id(c);
  group.group = true;
  group.name = get_string_or(args, "name",
                             "Group " + std::to_string(std::count_if(c.state.layers.begin(), c.state.layers.end(),
                                                                     [](const Layer &l) { return l.group; }) +
                                                       1));
  group.raster = Raster(c.state.width, c.state.height);
  group.parent = c.state.layers[idx].parent;
  if (!get_bool_or(args, "empty", false)) {
    c.state.layers[idx].parent = group.id;
  }
  const std::string group_id = group.id;
  const std::string target_id = c.state.layers[idx].id;
  c.touched.insert(group.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx + 1), std::move(group));
  if (!has_field(args, "with")) {
    return;
  }
  // Group Layers with several layers selected: the others join the new group below
  // the target, keeping their stacking order; one inside another selected layer moves
  // with it.
  const Json &with = args["with"];
  if (!with.is_array()) {
    fail(StatusCode::InvalidArgument, "with must be an array of layer ids");
  }
  std::vector<std::string> ids;
  for (const Json &v : with) {
    if (!v.is_string()) {
      fail(StatusCode::InvalidArgument, "with must be an array of layer ids");
    }
    const std::string id = v.get<std::string>();
    if (find_layer(c.state, id) < 0) {
      fail(StatusCode::NotFound, "layer " + id + " not found");
    }
    if (id == target_id || id == group_id) {
      continue;
    }
    ids.push_back(id);
  }
  LayerIndex index = index_layers(c.state);
  for (const std::string &id : ids) {
    if (has_ancestor(c.state, index, index[target_id], id)) {
      fail(StatusCode::InvalidArgument, "a group cannot be grouped with a layer inside it");
    }
  }
  std::vector<std::string> moving;
  for (const std::string &id : ids) {
    bool nested = has_ancestor(c.state, index, index[id], target_id);
    for (const std::string &other : ids) {
      nested = nested || (other != id && has_ancestor(c.state, index, index[id], other));
    }
    if (!nested && std::find(moving.begin(), moving.end(), id) == moving.end()) {
      moving.push_back(id);
    }
  }
  std::sort(moving.begin(), moving.end(),
            [&](const std::string &a, const std::string &b) { return index[a] > index[b]; });
  for (const std::string &id : moving) {
    const int at = find_layer(c.state, id);
    c.touched.insert(id);
    move_subtree(c.state, static_cast<std::size_t>(at), group_id, 0);
  }
}

void op_layer_ungroup(OpContext &c, const Json &op) {
  std::size_t idx = target_index(c, op);
  Layer &group = c.state.layers[idx];
  if (!group.group) {
    fail(StatusCode::InvalidArgument, "layer " + group.id + " is not a layer group");
  }
  const std::string id = group.id;
  const std::string parent = group.parent;
  for (Layer &l : c.state.layers) {
    if (l.parent == id) {
      l.parent = parent;
    }
  }
  forget(c, id);
  c.state.layers.erase(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx));
}

}

void add_layer_tree_ops(OpTable &table) {
  table.insert(table.end(), {
                                {"layer.reorder", op_layer_reorder, false},
                                {"layer.move", op_layer_move, false},
                                {"layer.group", op_layer_group, false},
                                {"layer.ungroup",
                                 [](OpContext &c, const Json &op, const Json &) { op_layer_ungroup(c, op); }, false},
                            });
}

}

}
