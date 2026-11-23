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

}

void add_layer_merge_ops(OpTable &table) {
  table.insert(table.end(), {
                                {"layer.merge_down",
                                 [](OpContext &c, const Json &op, const Json &) { op_layer_merge_down(c, op); }, false},
                                {"layer.merge", op_layer_merge, false},
                            });
}

}

}
