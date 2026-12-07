#include "op_context_internal.hpp"

#include "editor/document/args/adjust_args.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/args/style_args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/operators/style/layer_style.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <unordered_map>

#include "layer_ops_internal.hpp"

namespace editor {

namespace ops {

using namespace layer_internal;

namespace {

Raster flatten(const DocState &doc, const IRect &canvas, const Rgba8 *background, ThreadPool &pool,
               Raster *low = nullptr) {
  const bool deep = low && doc.depth == 16;
  IRect bounds = background ? canvas : IRect{};
  const std::vector<CompositeLayer> program = composite_program(doc);
  for (const CompositeLayer &cl : program) {
    if (cl.op == CompositeOp::Layer && cl.raster) {
      bounds = unite(bounds, cl.raster->bounds());
      if (cl.low) {
        bounds = unite(bounds, cl.low->bounds());
      }
    }
  }
  Raster out(canvas.w, canvas.h);
  if (deep) {
    *low = Raster(canvas.w, canvas.h);
  }
  bounds = intersect(bounds, canvas);
  if (bounds.empty()) {
    return out;
  }
  if (deep) {
    const std::size_t wide = static_cast<std::size_t>(bounds.w) * 8;
    const std::size_t line = static_cast<std::size_t>(bounds.w) * 4;
    std::vector<std::uint8_t> both(wide * static_cast<std::size_t>(bounds.h));
    composite_region_deep(program, bounds, both.data(), wide, pool);
    std::vector<std::uint8_t> hi(line * static_cast<std::size_t>(bounds.h));
    std::vector<std::uint8_t> lo(hi.size());
    for (std::size_t p = 0; p < static_cast<std::size_t>(bounds.w) * static_cast<std::size_t>(bounds.h); ++p) {
      unsigned v[4];
      for (int ch = 0; ch < 4; ++ch) {
        v[ch] = (static_cast<unsigned>(both[p * 8 + static_cast<std::size_t>(ch)]) << 8) |
                both[p * 8 + 4 + static_cast<std::size_t>(ch)];
      }
      if (background) {
        const double a = v[3] / 65535.0;
        for (int ch = 0; ch < 3; ++ch) {
          v[ch] = static_cast<unsigned>(std::lround(v[ch] * a + (*background)[ch] * 257.0 * (1.0 - a)));
        }
        v[3] = 65535;
      }
      for (int ch = 0; ch < 4; ++ch) {
        hi[p * 4 + static_cast<std::size_t>(ch)] = static_cast<std::uint8_t>(v[ch] >> 8);
        lo[p * 4 + static_cast<std::size_t>(ch)] = static_cast<std::uint8_t>(v[ch] & 255u);
      }
    }
    write_pixels(out, bounds.x, bounds.y, hi.data(), bounds.w, bounds.h, line, pool);
    write_plane(*low, bounds.x, bounds.y, lo.data(), bounds.w, bounds.h, line, pool);
    return out;
  }
  const std::size_t stride = static_cast<std::size_t>(bounds.w) * 4;
  std::vector<std::uint8_t> rgba(stride * static_cast<std::size_t>(bounds.h));
  composite_region(program, bounds, rgba.data(), stride, pool);
  if (background) {
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
      const float a = rgba[i + 3] / 255.0f;
      for (int ch = 0; ch < 3; ++ch) {
        rgba[i + ch] = static_cast<std::uint8_t>(std::lround(rgba[i + ch] * a + (*background)[ch] * (1.0f - a)));
      }
      rgba[i + 3] = 255;
    }
  }
  write_pixels(out, bounds.x, bounds.y, rgba.data(), bounds.w, bounds.h, stride, pool);
  return out;
}

DocState subset(const OpContext &c, const LayerIndex &index, const std::vector<bool> &in, std::size_t skip) {
  DocState sub;
  sub.width = c.state.width;
  sub.height = c.state.height;
  sub.depth = c.state.depth;
  for (std::size_t i = 0; i < in.size(); ++i) {
    if (!in[i] || i == skip) {
      continue;
    }
    Layer l = c.state.layers[i];
    auto p = l.parent.empty() ? index.end() : index.find(l.parent);
    if (p != index.end() && (!in[p->second] || p->second == skip)) {
      l.parent.clear();
    }
    // A subset cannot resolve the knockout targets of the whole document, so merging bakes knockout as none
    // (native.md §6.118).
    l.knockout = kKnockoutNone;
    l.background = false;
    sub.layers.push_back(std::move(l));
  }
  return sub;
}

std::vector<bool> chosen_subtrees(OpContext &c, const LayerIndex &index, std::size_t idx, const Json &with) {
  if (!with.is_array()) {
    fail(StatusCode::InvalidArgument, "with must be an array of layer ids");
  }
  std::vector<bool> in(c.state.layers.size(), false);
  std::vector<std::size_t> roots{idx};
  for (const Json &v : with) {
    if (!v.is_string() || find_layer(c.state, v.get<std::string>()) < 0) {
      fail(StatusCode::NotFound, "layer " + (v.is_string() ? v.get<std::string>() : v.dump()) + " not found");
    }
    roots.push_back(index.at(v.get<std::string>()));
  }
  for (const std::size_t i : roots) {
    for (std::size_t k = subtree_start(c.state, i); k <= i; ++k) {
      in[k] = true;
    }
  }
  return in;
}

IRect bake_style(Layer &layer, ThreadPool &pool) {
  Raster baked(layer.raster.width(), layer.raster.height());
  IRect rect = layer.raster.bounds();
  const LayerEffects *fx = layer.effects.get();
  auto draw = [&](EffectStage stage) {
    if (!fx) {
      return;
    }
    for (const EffectDraw &d : effect_draws(*fx, *layer.style, stage)) {
      rect = unite(rect, merge_onto(baked, *d.raster, static_cast<float>(d.opacity), d.mode, pool, nullptr, 255));
    }
  };
  draw(EffectStage::Below);
  merge_onto(baked, layer.raster, static_cast<float>(layer.fill), BlendMode::Normal, pool);
  draw(EffectStage::Overlay);
  draw(EffectStage::Above);
  layer.raster = std::move(baked);
  layer.low = Raster();
  layer.fill = 1.0;
  layer.style.reset();
  ++layer.style_version;
  layer.effects.reset();
  return rect;
}

IRect effect_bounds(const Layer &layer) {
  IRect rect;
  if (!layer.effects || !layer.style) {
    return rect;
  }
  for (const EffectStage stage : {EffectStage::Below, EffectStage::Overlay, EffectStage::Above}) {
    for (const EffectDraw &d : effect_draws(*layer.effects, *layer.style, stage)) {
      rect = unite(rect, d.raster->bounds());
    }
  }
  return rect;
}

DocState merge_down_pair(const Layer &lower, const Layer &upper, bool styled, int width, int height) {
  DocState sub;
  sub.width = width;
  sub.height = height;
  sub.depth = 16;
  Layer base = lower;
  base.parent.clear();
  base.visible = true;
  base.opacity = 1.0;
  base.blend = BlendMode::Normal;
  base.blend_if = BlendIf{};
  base.clipped = false;
  base.mask.reset();
  base.vmask.reset();
  base.knockout = kKnockoutNone;
  base.background = false;
  if (!styled) {
    base.fill = 1.0;
    base.style.reset();
    base.effects.reset();
  }
  Layer top = upper;
  top.parent.clear();
  top.clipped = upper.clipped && !lower.clipped;
  top.vmask.reset();
  top.knockout = kKnockoutNone;
  sub.layers.push_back(std::move(base));
  sub.layers.push_back(std::move(top));
  return sub;
}

IRect merge_down_deep(OpContext &c, std::size_t idx, bool styled) {
  Layer &upper = c.state.layers[idx];
  Layer &lower = c.state.layers[idx - 1];
  IRect region = styled ? unite(lower.raster.bounds(), effect_bounds(lower)) : IRect{};
  if (styled && deep_layer(c, lower)) {
    region = unite(region, lower.low.bounds());
  }
  if (upper.visible && upper.opacity > 0.0) {
    region = unite(region, unite(upper.raster.bounds(), effect_bounds(upper)));
    if (deep_layer(c, upper)) {
      region = unite(region, upper.low.bounds());
    }
  }
  region = intersect(region, canvas_of(c.state));
  if (!region.empty()) {
    if (!deep_layer(c, lower)) {
      lower.low = Raster(lower.raster.width(), lower.raster.height());
    }
    const DocState sub = merge_down_pair(lower, upper, styled, c.state.width, c.state.height);
    const std::size_t wide = static_cast<std::size_t>(region.w) * 8;
    const std::size_t line = static_cast<std::size_t>(region.w) * 4;
    std::vector<std::uint8_t> both(wide * static_cast<std::size_t>(region.h));
    composite_region_deep(composite_program(sub), region, both.data(), wide, c.pool);
    std::vector<std::uint8_t> hi(line * static_cast<std::size_t>(region.h));
    std::vector<std::uint8_t> lo(hi.size());
    for (std::size_t p = 0; p < static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h); ++p) {
      std::copy_n(both.data() + p * 8, 4, hi.data() + p * 4);
      std::copy_n(both.data() + p * 8 + 4, 4, lo.data() + p * 4);
    }
    write_pixels(lower.raster, region.x, region.y, hi.data(), region.w, region.h, line, c.pool);
    write_plane(lower.low, region.x, region.y, lo.data(), region.w, region.h, line, c.pool);
  }
  if (styled) {
    lower.fill = 1.0;
    lower.style.reset();
    ++lower.style_version;
    lower.effects.reset();
  }
  return region;
}

void op_layer_merge_down(OpContext &c, const Json &op, const Json &args) {
  const bool keep = get_bool_or(args, "keep", false);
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
  if (!keep) {
    require_unlocked(c, idx);
  }
  if (layer_locked(c, idx - 1, kLockPixels)) {
    fail(StatusCode::InvalidArgument, "the layer below has its pixels locked");
  }
  const bool styled = c.state.layers[idx - 1].style && c.state.layers[idx - 1].style->any_enabled();
  if (styled && (c.state.layers[idx - 1].mask || c.state.layers[idx - 1].vmask)) {
    fail(StatusCode::Unsupported, "merging into a masked layer with a layer style is not supported yet");
  }
  refresh_effects(c.state, c.pool);
  Layer &upper = c.state.layers[idx];
  Layer &lower = c.state.layers[idx - 1];
  c.touched.insert(lower.id);
  IRect rect;
  if (c.state.depth == 16) {
    rect = merge_down_deep(c, idx, styled);
  } else if (styled) {
    rect = bake_style(lower, c.pool);
  }
  lower.text.reset();
  if (lower.fill_layer) {
    lower.fill_layer.reset();
    ++lower.fill_layer_version;
    lower.smart.reset();
    ++lower.smart_version;
  }
  if (lower.shape) {
    lower.shape.reset();
    ++lower.shape_version;
  }
  if (c.state.depth == 16) {
    add_rect(c, lower.id, rect);
    if (!keep) {
      std::string id = upper.id;
      c.state.layers.erase(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx));
      forget(c, id);
    }
    return;
  }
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
    auto draw = [&](EffectStage stage) {
      if (!fx || !upper.style) {
        return;
      }
      for (const EffectDraw &d : effect_draws(*fx, *upper.style, stage)) {
        rect = unite(rect, merge_onto(lower.raster, *d.raster, o * static_cast<float>(d.opacity), d.mode, c.pool,
                                      nullptr, 255));
      }
    };
    draw(EffectStage::Below);
    const bool special = fill_special(upper.blend) && upper.fill < 1.0;
    rect = unite(rect, merge_onto(lower.raster, upper.raster, special ? o : o * static_cast<float>(upper.fill),
                                  upper.blend, c.pool, mask ? display_grid(*mask) : nullptr,
                                  mask ? display_value(*mask) : 255, special ? static_cast<float>(upper.fill) : 1.0f,
                                  upper.blend_if.is_default() ? nullptr : &upper.blend_if));
    draw(EffectStage::Overlay);
    draw(EffectStage::Above);
  }
  if (atop) {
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
  if (keep) {
    return;
  }
  std::string id = upper.id;
  c.state.layers.erase(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx));
  forget(c, id);
}

void op_layer_merge(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  const bool has_background = has_field(args, "background") && !args["background"].is_null();
  Rgba8 background{};
  if (has_background) {
    background = parse_color(args["background"], 3, "background");
    background[3] = 255;
  }
  const bool merge_group = !has_field(args, "with") && !has_background && c.state.layers[idx].group;
  refresh_effects(c.state, c.pool);
  const LayerIndex index = index_layers(c.state);
  const std::vector<bool> in = chosen_subtrees(c, index, idx, has_field(args, "with") ? args["with"] : Json::array());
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
  const DocState sub = subset(c, index, in, merge_group ? idx : in.size());
  Raster merged_low;
  Raster merged = flatten(sub, canvas_of(c.state), has_background ? &background : nullptr, c.pool, &merged_low);
  Layer &target = c.state.layers[idx];
  const std::string target_id = target.id;
  const bool was_pass_through = target.pass_through;
  target.raster = std::move(merged);
  target.low = std::move(merged_low);
  target.group = false;
  target.artboard.reset();
  target.pass_through = true;
  target.fill = 1.0;
  target.blend_if = BlendIf{};
  if (merge_group) {
    if (was_pass_through) {
      target.blend = BlendMode::Normal;
    }
  } else {
    target.visible = true;
    target.opacity = 1.0;
    target.blend = BlendMode::Normal;
    target.mask.reset();
    target.knockout = kKnockoutNone;
  }
  target.background = false;
  target.text.reset();
  target.adjust.reset();
  target.style.reset();
  ++target.style_version;
  target.effects.reset();
  if (target.fill_layer) {
    target.fill_layer.reset();
    ++target.fill_layer_version;
    target.smart.reset();
    ++target.smart_version;
  }
  if (target.shape) {
    target.shape.reset();
    ++target.shape_version;
  }
  if (has_field(args, "name")) {
    target.name = get_string(args, "name");
  }
  c.rects[target_id] = canvas_of(c.state);
  c.mask_rects[target_id] = canvas_of(c.state);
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

void op_layer_stamp(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  refresh_effects(c.state, c.pool);
  Layer layer;
  if (has_field(args, "with")) {
    const LayerIndex index = index_layers(c.state);
    const std::vector<bool> in = chosen_subtrees(c, index, idx, args["with"]);
    for (std::size_t i = 0; i < in.size(); ++i) {
      if (in[i] && i > idx && !has_ancestor(c.state, index, idx, c.state.layers[i].id)) {
        fail(StatusCode::InvalidArgument, "the target must be the topmost of the layers to stamp");
      }
    }
    layer.raster = flatten(subset(c, index, in, in.size()), canvas_of(c.state), nullptr, c.pool, &layer.low);
  } else {
    layer.raster = flatten(c.state, canvas_of(c.state), nullptr, c.pool, &layer.low);
  }
  if (layer.raster.bounds().empty() && layer.low.bounds().empty()) {
    fail(StatusCode::InvalidArgument, "nothing is visible to stamp");
  }
  layer.id = new_layer_id(c);
  layer.name = get_string_or(args, "name", "Layer");
  layer.parent = c.state.layers[idx].parent;
  c.touched.insert(layer.id);
  c.rects[layer.id] = canvas_of(c.state);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx + 1), std::move(layer));
}

}

void add_layer_merge_ops(OpTable &table) {
  table.insert(table.end(), {
      {"layer.merge_down", op_layer_merge_down, {"keep"}, no_binary},
      {"layer.merge", op_layer_merge, {"background", "name", "with"}, no_binary},
      {"layer.stamp", op_layer_stamp, {"name", "with"}, no_binary},
  });
}

}

}
