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

namespace editor {

namespace ops {

namespace {

void op_layer_create(OpContext &c, const Json &args) {
  Layer layer;
  layer.id = new_layer_id(c);
  layer.name = get_string_or(args, "name", "Layer " + std::to_string(c.state.layers.size() + 1));
  layer.raster = Raster(c.state.width, c.state.height);
  std::size_t index = insert_index(c, args);
  layer.parent = parent_for_insert(c.state, index);
  if (has_field(args, "fill")) {
    fill_raw(layer.raster, parse_color(args["fill"], 4, "fill"));
  }
  c.touched.insert(layer.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(index), std::move(layer));
}

// Layer > New Adjustment Layer: like Photoshop, the new layer comes with a
// reveal-all mask so the adjustment can be painted out.
void op_adjustment_create(OpContext &c, const Json &args) {
  Layer layer;
  layer.id = new_layer_id(c);
  layer.adjust = parse_adjust(args);
  layer.name = get_string_or(args, "name", adjust_kind_name(layer.adjust->kind));
  layer.raster = Raster(c.state.width, c.state.height);
  layer.mask = make_layer_mask(MaskSource::RevealAll, nullptr, c.state.width, c.state.height, c.pool);
  std::size_t index = insert_index(c, args);
  layer.parent = parent_for_insert(c.state, index);
  c.touched.insert(layer.id);
  c.mask_rects[layer.id] = canvas_of(c.state);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(index), std::move(layer));
}

void op_adjustment_update(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  Layer &layer = c.state.layers[idx];
  if (!layer.adjust) {
    fail(StatusCode::InvalidArgument, "layer " + layer.id + " is not an adjustment layer");
  }
  require_unlocked(c, idx);
  AdjustParams params = parse_adjust(args);
  if (params.kind != layer.adjust->kind) {
    fail(StatusCode::InvalidArgument, std::string("kind: this layer is a ") + adjust_kind_name(layer.adjust->kind) +
                                          " adjustment and cannot change kind");
  }
  layer.adjust = params;
  ++layer.adjust_version;
}

void forget(OpContext &c, const std::string &id) {
  c.rects.erase(id);
  c.mask_rects.erase(id);
  c.touched.erase(id);
}

void op_layer_delete(OpContext &c, const Json &op) {
  std::size_t idx = target_index(c, op);
  const std::size_t start = subtree_start(c.state, idx);
  std::size_t remaining = 0;
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    if ((i < start || i > idx) && !c.state.layers[i].group) {
      ++remaining;
    }
  }
  if (remaining == 0) {
    fail(StatusCode::InvalidArgument, "the last layer cannot be deleted");
  }
  for (std::size_t i = start; i <= idx; ++i) {
    forget(c, c.state.layers[i].id);
  }
  c.state.layers.erase(c.state.layers.begin() + static_cast<std::ptrdiff_t>(start),
                       c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx) + 1);
}

void op_layer_duplicate(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  const std::size_t start = subtree_start(c.state, idx);
  std::vector<Layer> copies(c.state.layers.begin() + static_cast<std::ptrdiff_t>(start),
                            c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx) + 1);
  std::unordered_map<std::string, std::string> renamed;
  for (Layer &l : copies) {
    const std::string fresh = new_layer_id(c);
    renamed[l.id] = fresh;
    l.id = fresh;
    c.touched.insert(fresh);
  }
  for (Layer &l : copies) {
    if (auto it = renamed.find(l.parent); it != renamed.end()) {
      l.parent = it->second;
    }
  }
  copies.back().name = get_string_or(args, "name", c.state.layers[idx].name + " copy");
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx + 1),
                        std::make_move_iterator(copies.begin()), std::make_move_iterator(copies.end()));
}

// Layer > New > Layer via Copy / Layer via Cut: the target's pixels under the selection
// (alpha times coverage) on a new layer just above it; Cut also removes them from the
// target (cleared, or `fill` composited at the coverage, as pixels.move does on the
// Background). Without a selection Layer via Copy copies all the pixels.
void op_layer_via_copy(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_raster(c, idx);
  const bool cut = get_bool_or(args, "cut", false);
  const bool has_fill = has_field(args, "fill") && !args["fill"].is_null();
  const Rgba8 fill = has_fill ? parse_color(args["fill"], 4, "fill") : Rgba8{};
  const SelectionPtr selection = selection_of(c.state) ? c.state.selection : nullptr;
  if (cut) {
    if (!selection) {
      fail(StatusCode::InvalidArgument, "Layer via Cut needs a selection");
    }
    require_paintable(c, idx);
    if (layer_locked(c, idx, kLockTransparent) && !has_fill) {
      fail(StatusCode::InvalidArgument, "the layer's transparent pixels are locked");
    }
  }
  Layer &src = c.state.layers[idx];
  Layer layer;
  layer.id = new_layer_id(c);
  layer.name = get_string_or(args, "name", "Layer");
  layer.parent = src.parent;
  layer.raster = Raster(c.state.width, c.state.height);
  merge_onto(layer.raster, src.raster, 1.0f, BlendMode::Normal, c.pool, selection.get(), 0);
  if (layer.raster.bounds().empty()) {
    fail(StatusCode::InvalidArgument, "the selected area is empty");
  }
  if (cut) {
    const IRect at = intersect(selection->bounds(), canvas_of(c.state));
    add_rect(c, src.id,
             has_fill ? fill_over(src.raster, at, fill, c.pool, selection.get())
                      : clear_pixels(src.raster, at, c.pool, selection.get()));
  }
  c.touched.insert(layer.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx + 1), std::move(layer));
}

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

void op_layer_translate(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  const std::int64_t dx = get_int(args, "dx");
  const std::int64_t dy = get_int(args, "dy");
  require_movable(c, idx);
  // Groups have no pixels, but a group's mask moves with its contents.
  for (std::size_t i = subtree_start(c.state, idx); i <= idx; ++i) {
    if (!c.state.layers[i].group || c.state.layers[i].mask) {
      translate_layer(c, i, dx, dy);
    }
  }
}

void op_layer_merge_down(OpContext &c, const Json &op) {
  std::size_t idx = target_index(c, op);
  if (idx == 0) {
    fail(StatusCode::InvalidArgument, "the bottom layer has no layer below");
  }
  if (c.state.layers[idx].group || c.state.layers[idx - 1].group ||
      c.state.layers[idx - 1].parent != c.state.layers[idx].parent) {
    fail(StatusCode::Unsupported, "merging layer groups is not supported yet");
  }
  if (c.state.layers[idx].adjust || c.state.layers[idx - 1].adjust) {
    fail(StatusCode::Unsupported, "merging adjustment layers is not supported yet");
  }
  require_unlocked(c, idx);
  if (layer_locked(c, idx - 1, kLockPixels)) {
    fail(StatusCode::InvalidArgument, "the layer below has its pixels locked");
  }
  if (c.state.layers[idx - 1].style && c.state.layers[idx - 1].style->any_enabled()) {
    fail(StatusCode::Unsupported, "merging into a layer with a layer style is not supported yet");
  }
  // The upper layer's effects are baked in (shadow, recoloured pixels, stroke), so
  // they must reflect its pixels as of this op, not the start of the transaction.
  refresh_effects(c.state, c.pool);
  Layer &upper = c.state.layers[idx];
  Layer &lower = c.state.layers[idx - 1];
  c.touched.insert(lower.id);
  lower.text.reset();
  if (lower.fill_layer) {
    lower.fill_layer.reset();
    ++lower.fill_layer_version;
  }
  if (lower.shape) {
    lower.shape.reset();
    ++lower.shape_version;
  }
  IRect rect;
  // Merging a clipped layer into its base applies the clip (protocol §6.3): the merge
  // runs as over an opaque base and the base keeps its alpha (source-atop).
  const bool atop = upper.clipped && !lower.clipped;
  const IRect base_rect = lower.raster.bounds();
  std::vector<std::uint8_t> base_alpha;
  if (atop && !base_rect.empty()) {
    const std::size_t stride = static_cast<std::size_t>(base_rect.w) * 4;
    std::vector<std::uint8_t> px(stride * static_cast<std::size_t>(base_rect.h));
    read_pixels(lower.raster, base_rect, px.data(), stride, c.pool);
    base_alpha.resize(px.size() / 4);
    for (std::size_t i = 0; i < base_alpha.size(); ++i) {
      base_alpha[i] = px[i * 4 + 3];
      px[i * 4 + 3] = px[i * 4 + 3] > 0 ? 255 : 0;
    }
    write_pixels(lower.raster, base_rect.x, base_rect.y, px.data(), base_rect.w, base_rect.h, stride, c.pool);
  }
  if (upper.visible && upper.opacity > 0.0 && (!atop || !base_rect.empty())) {
    const LayerMask *mask = upper.mask && upper.mask->enabled ? &*upper.mask : nullptr;
    const LayerEffects *fx = upper.effects.get();
    const float o = static_cast<float>(upper.opacity);
    if (fx && fx->has_shadow) {
      rect = unite(rect, merge_onto(lower.raster, fx->shadow, o * static_cast<float>(upper.style->shadow.opacity),
                                    upper.style->shadow.mode, c.pool, nullptr, 255));
    }
    if (fx && fx->has_glow) {
      rect = unite(rect, merge_onto(lower.raster, fx->glow, o * static_cast<float>(upper.style->glow.opacity),
                                    upper.style->glow.mode, c.pool, nullptr, 255));
    }
    rect = unite(rect, merge_onto(lower.raster, fx && fx->has_fill ? fx->fill : upper.raster,
                                  o * static_cast<float>(upper.fill), upper.blend, c.pool,
                                  mask ? mask->grid.get() : nullptr, mask ? mask->value : 255));
    if (fx && fx->has_satin) {
      rect = unite(rect, merge_onto(lower.raster, fx->satin, o * static_cast<float>(upper.style->satin.opacity),
                                    upper.style->satin.mode, c.pool, nullptr, 255));
    }
    if (fx && fx->has_inner_glow) {
      rect =
          unite(rect, merge_onto(lower.raster, fx->inner_glow, o * static_cast<float>(upper.style->inner_glow.opacity),
                                 upper.style->inner_glow.mode, c.pool, nullptr, 255));
    }
    if (fx && fx->has_inner) {
      rect = unite(rect, merge_onto(lower.raster, fx->inner, o * static_cast<float>(upper.style->inner.opacity),
                                    upper.style->inner.mode, c.pool, nullptr, 255));
    }
    if (fx && fx->has_bevel) {
      rect = unite(rect,
                   merge_onto(lower.raster, fx->bevel_shadow, o * static_cast<float>(upper.style->bevel.shadow_opacity),
                              upper.style->bevel.shadow_mode, c.pool, nullptr, 255));
      rect = unite(rect, merge_onto(lower.raster, fx->bevel_highlight,
                                    o * static_cast<float>(upper.style->bevel.highlight_opacity),
                                    upper.style->bevel.highlight_mode, c.pool, nullptr, 255));
    }
    if (fx && fx->has_stroke) {
      rect = unite(rect, merge_onto(lower.raster, fx->stroke, o * static_cast<float>(upper.style->stroke.opacity),
                                    upper.style->stroke.mode, c.pool, nullptr, 255));
    }
  }
  if (atop) {
    // Back to the base's own alpha: nothing outside it, its coverage at its edges.
    const IRect all = unite(rect, base_rect);
    if (!all.empty()) {
      const std::size_t stride = static_cast<std::size_t>(all.w) * 4;
      std::vector<std::uint8_t> px(stride * static_cast<std::size_t>(all.h));
      read_pixels(lower.raster, all, px.data(), stride, c.pool);
      for (int y = 0; y < all.h; ++y) {
        for (int x = 0; x < all.w; ++x) {
          const int bx = all.x + x - base_rect.x;
          const int by = all.y + y - base_rect.y;
          const bool in = bx >= 0 && by >= 0 && bx < base_rect.w && by < base_rect.h;
          const std::uint8_t a =
              in ? base_alpha[static_cast<std::size_t>(by) * static_cast<std::size_t>(base_rect.w) + bx] : 0;
          std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * all.w + x) * 4;
          if (a == 0) {
            p[0] = p[1] = p[2] = p[3] = 0;
          } else {
            p[3] = a;
          }
        }
      }
      write_pixels(lower.raster, all.x, all.y, px.data(), all.w, all.h, stride, c.pool);
      rect = all;
    }
  }
  add_rect(c, lower.id, rect);
  std::string id = upper.id;
  c.state.layers.erase(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx));
  forget(c, id);
}

// Layer > Merge Layers (several selected) / Merge Visible / Flatten Image: the target
// (the topmost) and the `with` layers, composited by themselves over transparent (or
// over `background`), become one raster layer in the target's place; the others go.
void op_layer_merge(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  std::vector<std::string> chosen{c.state.layers[idx].id};
  if (has_field(args, "with")) {
    const Json &with = args["with"];
    if (!with.is_array()) {
      fail(StatusCode::InvalidArgument, "with must be an array of layer ids");
    }
    for (const Json &v : with) {
      if (!v.is_string() || find_layer(c.state, v.get<std::string>()) < 0) {
        fail(StatusCode::NotFound, "layer " + (v.is_string() ? v.get<std::string>() : v.dump()) + " not found");
      }
      chosen.push_back(v.get<std::string>());
    }
  }
  const bool has_background = has_field(args, "background") && !args["background"].is_null();
  Rgba8 background{};
  if (has_background) {
    background = parse_color(args["background"], 3, "background");
    background[3] = 255;
  }
  // Layer > Merge Group (a group alone): the children are composited by themselves and
  // the group's opacity, blend mode and mask stay on the result, so it looks the same.
  const bool merge_group = !has_field(args, "with") && !has_background && c.state.layers[idx].group;
  refresh_effects(c.state, c.pool);
  // Everything chosen, with the contents of chosen groups.
  LayerIndex index = index_layers(c.state);
  std::vector<bool> in(c.state.layers.size(), false);
  for (const std::string &id : chosen) {
    const std::size_t i = index[id];
    for (std::size_t k = subtree_start(c.state, i); k <= i; ++k) {
      in[k] = true;
    }
  }
  for (std::size_t i = 0; i < in.size(); ++i) {
    if (in[i] && locked(c.state.layers[i], kLockAll)) {
      fail(StatusCode::InvalidArgument, "layer " + c.state.layers[i].id + " is locked");
    }
  }
  for (std::size_t i = 0; i < in.size(); ++i) {
    if (in[i] && i > idx && !has_ancestor(c.state, index, idx, c.state.layers[i].id)) {
      fail(StatusCode::InvalidArgument, "the target must be the topmost of the layers to merge");
    }
  }
  DocState sub;
  sub.width = c.state.width;
  sub.height = c.state.height;
  for (std::size_t i = 0; i < in.size(); ++i) {
    if (!in[i] || (merge_group && i == idx)) {
      continue;
    }
    Layer l = c.state.layers[i];
    auto p = l.parent.empty() ? index.end() : index.find(l.parent);
    if (p != index.end() && (!in[p->second] || (merge_group && p->second == idx))) {
      l.parent.clear();
    }
    sub.layers.push_back(std::move(l));
  }
  const IRect canvas = canvas_of(c.state);
  IRect bounds = has_background ? canvas : IRect{};
  for (const CompositeLayer &cl : composite_program(sub)) {
    if (cl.op == CompositeOp::Layer && cl.raster) {
      bounds = unite(bounds, cl.raster->bounds());
    }
  }
  Raster merged(c.state.width, c.state.height);
  bounds = intersect(bounds, canvas);
  if (!bounds.empty()) {
    const std::size_t stride = static_cast<std::size_t>(bounds.w) * 4;
    std::vector<std::uint8_t> rgba(stride * static_cast<std::size_t>(bounds.h));
    composite_region(composite_program(sub), bounds, rgba.data(), stride, c.pool);
    if (has_background) {
      for (std::size_t i = 0; i < rgba.size(); i += 4) {
        const float a = rgba[i + 3] / 255.0f;
        for (int ch = 0; ch < 3; ++ch) {
          rgba[i + ch] = static_cast<std::uint8_t>(std::lround(rgba[i + ch] * a + background[ch] * (1.0f - a)));
        }
        rgba[i + 3] = 255;
      }
    }
    write_pixels(merged, bounds.x, bounds.y, rgba.data(), bounds.w, bounds.h, stride, c.pool);
  }
  // The target becomes a plain raster layer; the rest of the chosen layers go.
  Layer &target = c.state.layers[idx];
  const std::string target_id = target.id;
  const bool was_pass_through = target.pass_through;
  target.raster = std::move(merged);
  target.group = false;
  target.pass_through = true;
  target.fill = 1.0;
  if (merge_group) {
    if (was_pass_through) {
      target.blend = BlendMode::Normal;
    }
  } else {
    target.visible = true;
    target.opacity = 1.0;
    target.blend = BlendMode::Normal;
    target.mask.reset();
  }
  target.text.reset();
  target.adjust.reset();
  target.style.reset();
  ++target.style_version;
  target.effects.reset();
  if (target.fill_layer) {
    target.fill_layer.reset();
    ++target.fill_layer_version;
  }
  if (target.shape) {
    target.shape.reset();
    ++target.shape_version;
  }
  if (has_field(args, "name")) {
    target.name = get_string(args, "name");
  }
  c.rects[target_id] = canvas;
  c.mask_rects[target_id] = canvas;
  c.touched.insert(target_id);
  std::vector<std::string> gone;
  for (std::size_t i = 0; i < in.size(); ++i) {
    if (in[i] && i != idx) {
      gone.push_back(c.state.layers[i].id);
    }
  }
  for (const std::string &id : gone) {
    const int at = find_layer(c.state, id);
    if (at >= 0) {
      c.state.layers.erase(c.state.layers.begin() + at);
      forget(c, id);
    }
  }
}

// Layer > Layer Style: replaces the whole style (null removes it). Groups and
// adjustment layers have no pixels to derive effects from.
void op_layer_style_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_unlocked(c, idx);
  Layer &layer = c.state.layers[idx];
  if (layer.group || layer.adjust) {
    fail(StatusCode::Unsupported, "layer styles on groups and adjustment layers are not supported yet");
  }
  if (args.is_object() && args.contains("style") && args["style"].is_null()) {
    layer.style.reset();
  } else {
    layer.style = parse_style(require_field(args, "style"));
  }
  ++layer.style_version;
}

void op_layer_fill_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_unlocked(c, idx);
  c.state.layers[idx].fill = get_unit(args, "fill", 1.0, true);
}

void op_layer_rename(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  c.state.layers[idx].name = get_string(args, "name");
}

void op_layer_opacity_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_unlocked(c, idx);
  c.state.layers[idx].opacity = get_unit(args, "opacity", 1.0, true);
}

// Layers panel lock buttons: replaces all four locks (a missing field is unlocked).
void op_layer_locks_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  if (!args.is_object()) {
    fail(StatusCode::InvalidArgument, "args must be an object");
  }
  std::uint8_t locks = 0;
  const std::pair<const char *, std::uint8_t> names[] = {
      {"transparent", kLockTransparent}, {"pixels", kLockPixels}, {"position", kLockPosition}, {"all", kLockAll}};
  for (const auto &[name, bit] : names) {
    if (has_field(args, name) && get_bool(args, name)) {
      locks |= bit;
    }
  }
  c.state.layers[idx].locks = locks;
}

// Edit > Fade (protocol §5.15): the layer as History step `step` left it, faded back
// towards the state before that step. Normal: the premultiplied mix at `opacity`;
// another mode: the step's result blended over the previous pixels at `opacity`.
void op_history_fade(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  const std::int64_t step = get_int(args, "step");
  if (step < 1) {
    fail(StatusCode::InvalidArgument, "step must be a History step (1 or more)");
  }
  const DocState &before = history_state(c.doc, step - 1);
  const DocState &after = history_state(c.doc, step);
  Layer &layer = c.state.layers[idx];
  const int b = find_layer(before, layer.id);
  const int a = find_layer(after, layer.id);
  if (b < 0 || a < 0 || canvas_changed(before, c.state) || canvas_changed(after, c.state)) {
    fail(StatusCode::InvalidArgument, "Could not fade because the step did not change this layer's pixels.");
  }
  require_paintable(c, idx);
  const double opacity_arg = get_number(args, "opacity");
  if (!(opacity_arg >= 0.0 && opacity_arg <= 1.0)) {
    fail(StatusCode::InvalidArgument, "opacity must be between 0 and 1");
  }
  const float opacity = static_cast<float>(opacity_arg);
  BlendMode mode = BlendMode::Normal;
  if (has_field(args, "mode") && !parse_blend_mode(get_string(args, "mode"), mode)) {
    fail(StatusCode::InvalidArgument, "unknown blend mode");
  }
  const Raster &old_px = before.layers[static_cast<std::size_t>(b)].raster;
  const Raster &new_px = after.layers[static_cast<std::size_t>(a)].raster;
  const IRect rect = unite(unite(old_px.bounds(), new_px.bounds()), layer.raster.bounds());
  if (mode != BlendMode::Normal) {
    Raster out = old_px;
    merge_onto(out, new_px, opacity, mode, c.pool, nullptr, 255);
    layer.raster = std::move(out);
  } else if (!rect.empty()) {
    const std::size_t stride = static_cast<std::size_t>(rect.w) * 4;
    std::vector<std::uint8_t> o(stride * static_cast<std::size_t>(rect.h));
    std::vector<std::uint8_t> n(o.size());
    read_pixels(old_px, rect, o.data(), stride, c.pool);
    read_pixels(new_px, rect, n.data(), stride, c.pool);
    c.pool.parallel_for(static_cast<std::size_t>(rect.h), [&](std::size_t r) {
      for (int x = 0; x < rect.w; ++x) {
        std::uint8_t *p = o.data() + r * stride + static_cast<std::size_t>(x) * 4;
        const std::uint8_t *q = n.data() + r * stride + static_cast<std::size_t>(x) * 4;
        const float ao = unorm8(p[3]);
        const float an = unorm8(q[3]);
        const float am = ao + (an - ao) * opacity;
        for (int k = 0; k < 3; ++k) {
          const float v = unorm8(p[k]) * ao + (unorm8(q[k]) * an - unorm8(p[k]) * ao) * opacity;
          p[k] = am > 0.0f ? quantize8(std::min(v / am, 1.0f)) : 0;
        }
        p[3] = quantize8(am);
        if (p[3] == 0) {
          p[0] = p[1] = p[2] = 0;
        }
      }
    });
    write_pixels(layer.raster, rect.x, rect.y, o.data(), rect.w, rect.h, stride, c.pool);
  }
  add_rect(c, layer.id, rect);
}

// Layer > Create / Release Clipping Mask (protocol §6.3).
void op_layer_clip_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  Layer &layer = c.state.layers[idx];
  const bool clipped = get_bool(args, "clipped");
  if (clipped && layer.group) {
    fail(StatusCode::Unsupported, "a group cannot be clipped in this version");
  }
  layer.clipped = clipped;
}

void op_layer_visibility_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  c.state.layers[idx].visible = get_bool(args, "visible");
}

void op_layer_blend_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  const std::string name = get_string(args, "mode");
  require_unlocked(c, idx);
  Layer &layer = c.state.layers[idx];
  if (name == "pass-through") {
    if (!layer.group) {
      fail(StatusCode::InvalidArgument, "pass-through is only for layer groups");
    }
    layer.pass_through = true;
    return;
  }
  BlendMode mode;
  if (!parse_blend_mode(name, mode)) {
    fail(StatusCode::InvalidArgument, "unknown blend mode " + name);
  }
  layer.blend = mode;
  layer.pass_through = false;
}

}

void add_layer_ops(OpTable &table) {
  table.insert(
      table.end(),
      {
          {"layer.create", [](OpContext &c, const Json &, const Json &args) { op_layer_create(c, args); }, false},
          {"layer.via_copy", [](OpContext &c, const Json &op, const Json &args) { op_layer_via_copy(c, op, args); },
           false},
          {"layer.delete", [](OpContext &c, const Json &op, const Json &) { op_layer_delete(c, op); }, false},
          {"layer.duplicate", [](OpContext &c, const Json &op, const Json &args) { op_layer_duplicate(c, op, args); },
           false},
          {"layer.reorder", [](OpContext &c, const Json &op, const Json &args) { op_layer_reorder(c, op, args); },
           false},
          {"layer.translate", [](OpContext &c, const Json &op, const Json &args) { op_layer_translate(c, op, args); },
           false},
          {"layer.merge_down", [](OpContext &c, const Json &op, const Json &) { op_layer_merge_down(c, op); }, false},
          {"adjustment.create", [](OpContext &c, const Json &, const Json &args) { op_adjustment_create(c, args); },
           false},
          {"adjustment.update",
           [](OpContext &c, const Json &op, const Json &args) { op_adjustment_update(c, op, args); }, false},
          {"layer.move", [](OpContext &c, const Json &op, const Json &args) { op_layer_move(c, op, args); }, false},
          {"layer.group", [](OpContext &c, const Json &op, const Json &args) { op_layer_group(c, op, args); }, false},
          {"layer.ungroup", [](OpContext &c, const Json &op, const Json &) { op_layer_ungroup(c, op); }, false},
          {"layer.style.set", [](OpContext &c, const Json &op, const Json &args) { op_layer_style_set(c, op, args); },
           false},
          {"layer.fill.set", [](OpContext &c, const Json &op, const Json &args) { op_layer_fill_set(c, op, args); },
           false},
          {"layer.rename", [](OpContext &c, const Json &op, const Json &args) { op_layer_rename(c, op, args); }, false},
          {"layer.opacity.set",
           [](OpContext &c, const Json &op, const Json &args) { op_layer_opacity_set(c, op, args); }, false},
          {"layer.merge", [](OpContext &c, const Json &op, const Json &args) { op_layer_merge(c, op, args); }, false},
          {"layer.clip.set", [](OpContext &c, const Json &op, const Json &args) { op_layer_clip_set(c, op, args); },
           false},
          {"history.fade", [](OpContext &c, const Json &op, const Json &args) { op_history_fade(c, op, args); }, false},
          {"layer.locks.set", [](OpContext &c, const Json &op, const Json &args) { op_layer_locks_set(c, op, args); },
           false},
          {"layer.visibility.set",
           [](OpContext &c, const Json &op, const Json &args) { op_layer_visibility_set(c, op, args); }, false},
          {"layer.blend.set", [](OpContext &c, const Json &op, const Json &args) { op_layer_blend_set(c, op, args); },
           false},
      });
}

}

}
