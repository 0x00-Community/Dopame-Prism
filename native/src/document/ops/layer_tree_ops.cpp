#include "op_context_internal.hpp"

#include "editor/document/args/adjust_args.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/args/style_args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/overflow.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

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
  require_top_level_artboards(c.state);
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
  require_top_level_artboards(c.state);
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
    require_top_level_artboards(c.state);
    return;
  }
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
  require_top_level_artboards(c.state);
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

IRect layers_bounds(const DocState &state, const std::vector<std::size_t> &roots) {
  IRect all;
  for (std::size_t r : roots) {
    for (std::size_t i = subtree_start(state, r); i <= r; ++i) {
      const Layer &l = state.layers[i];
      if (!l.group && !l.adjust && !l.fill_layer) {
        all = unite(all, content_bounds(l.raster, l.outside));
      }
    }
  }
  return all;
}

std::string next_artboard_name(const DocState &state) {
  for (int n = 1;; ++n) {
    const std::string name = "Artboard " + std::to_string(n);
    if (std::none_of(state.layers.begin(), state.layers.end(), [&](const Layer &l) { return l.name == name; })) {
      return name;
    }
  }
}

void op_artboard_create(OpContext &c, const Json &, const Json &args) {
  if (has_field(args, "group") && has_field(args, "layers")) {
    fail(StatusCode::InvalidArgument, "artboard.create takes group or layers, not both");
  }
  if (has_field(args, "group")) {
    const std::string id = get_string(args, "group");
    const int g = find_layer(c.state, id);
    if (g < 0) {
      fail(StatusCode::NotFound, "layer " + id + " not found");
    }
    Layer &group = c.state.layers[static_cast<std::size_t>(g)];
    if (!group.group || group.artboard || !group.parent.empty()) {
      fail(StatusCode::InvalidArgument, "layer " + id + " is not a top-level group");
    }
    Artboard base;
    base.rect = layers_bounds(c.state, {static_cast<std::size_t>(g)});
    group.artboard = parse_artboard(args, base);
    group.pass_through = true;
    if (has_field(args, "name")) {
      group.name = get_string(args, "name");
    }
    c.touched.insert(group.id);
    fit_canvas_to_artboards(c);
    return;
  }
  std::vector<std::string> ids;
  if (has_field(args, "layers")) {
    const Json &list = args["layers"];
    if (!list.is_array() || list.empty()) {
      fail(StatusCode::InvalidArgument, "layers must be a non-empty array of layer ids");
    }
    for (const Json &v : list) {
      if (!v.is_string()) {
        fail(StatusCode::InvalidArgument, "layers must be a non-empty array of layer ids");
      }
      const std::string id = v.get<std::string>();
      const int at = find_layer(c.state, id);
      if (at < 0) {
        fail(StatusCode::NotFound, "layer " + id + " not found");
      }
      if (c.state.layers[static_cast<std::size_t>(at)].artboard) {
        fail(StatusCode::InvalidArgument, "an artboard cannot be put into another artboard");
      }
      if (std::find(ids.begin(), ids.end(), id) == ids.end()) {
        ids.push_back(id);
      }
    }
  }
  LayerIndex index = index_layers(c.state);
  std::vector<std::string> moving;
  for (const std::string &id : ids) {
    bool nested = false;
    for (const std::string &other : ids) {
      nested = nested || (other != id && has_ancestor(c.state, index, index[id], other));
    }
    if (!nested) {
      moving.push_back(id);
    }
  }
  std::vector<std::size_t> roots;
  std::size_t top = c.state.layers.size();
  for (const std::string &id : moving) {
    roots.push_back(index[id]);
    std::size_t root = index[id];
    for (std::string p = c.state.layers[root].parent; !p.empty(); p = c.state.layers[root].parent) {
      root = index[p];
    }
    top = top == c.state.layers.size() ? root + 1 : std::max(top, root + 1);
  }
  Layer board;
  board.id = new_layer_id(c);
  board.group = true;
  board.pass_through = true;
  board.name = get_string_or(args, "name", next_artboard_name(c.state));
  board.raster = Raster(c.state.width, c.state.height);
  Artboard base;
  base.rect = roots.empty() ? IRect{} : layers_bounds(c.state, roots);
  board.artboard = parse_artboard(args, base);
  const std::string board_id = board.id;
  c.touched.insert(board_id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(top), std::move(board));
  index = index_layers(c.state);
  std::sort(moving.begin(), moving.end(),
            [&](const std::string &a, const std::string &b) { return index[a] > index[b]; });
  for (const std::string &id : moving) {
    const int at = find_layer(c.state, id);
    c.touched.insert(id);
    move_subtree(c.state, static_cast<std::size_t>(at), board_id, 0);
  }
  require_top_level_artboards(c.state);
  fit_canvas_to_artboards(c);
}

void op_artboard_set(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  Layer &layer = c.state.layers[idx];
  if (!layer.artboard) {
    fail(StatusCode::InvalidArgument, "layer " + layer.id + " is not an artboard");
  }
  layer.artboard = parse_artboard(args, *layer.artboard);
  c.touched.insert(layer.id);
  fit_canvas_to_artboards(c);
}

}

void require_top_level_artboards(const DocState &state) {
  for (const Layer &l : state.layers) {
    if (l.artboard && !l.parent.empty()) {
      fail(StatusCode::InvalidArgument, "artboards stay at the top level of the layer tree");
    }
  }
}

void fit_canvas_to_artboards(OpContext &c) {
  const IRect canvas{0, 0, c.state.width, c.state.height};
  IRect all = canvas;
  for (const Layer &l : c.state.layers) {
    if (l.artboard) {
      all = unite(all, l.artboard->rect);
    }
  }
  if (all == canvas) {
    return;
  }
  check_canvas(all.w, all.h, "the canvas holding every artboard");
  resize_canvas_to(c, all.w, all.h, -all.x, -all.y, nullptr);
}

void add_layer_tree_ops(OpTable &table) {
  table.insert(table.end(), {
      {"layer.reorder", op_layer_reorder, {"index"}, no_binary},
      {"layer.move", op_layer_move, {"index", "parent"}, no_binary},
      {"layer.group", op_layer_group, {"empty", "name", "with"}, no_binary},
      {"artboard.create", op_artboard_create, {"background", "color", "group", "layers", "name", "preset",
          "rect"}, no_binary},
      {"artboard.set", op_artboard_set, {"background", "color", "preset", "rect"}, no_binary},
      {"layer.ungroup", adapt_op<&op_layer_ungroup>(), {}, no_binary},
  });
}

}

}
