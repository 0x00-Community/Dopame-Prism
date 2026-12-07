#include "op_context_internal.hpp"

#include "editor/document/args/adjust_args.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/args/blend_if_args.hpp"
#include "editor/document/args/style_args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/filter/blend_stack.hpp"
#include "editor/operators/filter/exposure_fusion.hpp"
#include "editor/operators/filter/stack_mode.hpp"
#include "editor/operators/geometry/align.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/operators/stitch/photomerge.hpp"
#include "editor/operators/style/layer_style.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <unordered_map>

#include "layer_ops_internal.hpp"

namespace editor {

namespace ops {

using namespace layer_internal;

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

void drop_lonely_links(DocState &state);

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
  drop_lonely_links(c.state);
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
  const bool deep = deep_layer(c, src);
  layer.raster = Raster(c.state.width, c.state.height);
  if (deep) {
    layer.low = Raster(c.state.width, c.state.height);
    copy_masked_deep(src.raster, src.low, selection.get(), layer.raster, layer.low, c.pool);
  } else {
    merge_onto(layer.raster, src.raster, 1.0f, BlendMode::Normal, c.pool, selection.get(), 0);
  }
  if (layer.raster.bounds().empty()) {
    fail(StatusCode::InvalidArgument, "the selected area is empty");
  }
  if (cut) {
    const IRect at = intersect(selection->bounds(), canvas_of(c.state));
    if (deep) {
      add_rect(c, src.id,
               has_fill ? fill_over_deep(src.raster, src.low, at, fill, c.pool, selection.get())
                        : clear_pixels_deep(src.raster, src.low, at, c.pool, selection.get()));
    } else {
      add_rect(c, src.id,
               has_fill ? fill_over(src.raster, at, fill, c.pool, selection.get())
                        : clear_pixels(src.raster, at, c.pool, selection.get()));
    }
  }
  c.touched.insert(layer.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx + 1), std::move(layer));
}

void op_layer_translate(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  const std::int64_t dx = get_int(args, "dx");
  const std::int64_t dy = get_int(args, "dy");
  require_movable(c, idx);
  const std::string part = get_string_or(args, "part", "layer");
  if (part == "mask" || part == "vector_mask") {
    Layer &layer = c.state.layers[idx];
    if (part == "mask" ? !layer.mask : !layer.vmask) {
      fail(StatusCode::NotFound, "layer " + layer.id + " has no " + (part == "mask" ? "layer mask" : "vector mask"));
    }
    const std::int64_t lim = 2LL * kMaxCanvas;
    shift_mask_plane(c, layer, static_cast<int>(std::clamp<std::int64_t>(dx, -lim, lim)),
                     static_cast<int>(std::clamp<std::int64_t>(dy, -lim, lim)),
                     part == "mask" ? MaskPart::Pixel : MaskPart::Vector);
    return;
  }
  if (part != "layer") {
    fail(StatusCode::InvalidArgument, "part must be layer, mask or vector_mask");
  }
  for (std::size_t i = subtree_start(c.state, idx); i <= idx; ++i) {
    if (!c.state.layers[i].group || c.state.layers[i].mask || c.state.layers[i].vmask) {
      translate_layer(c, i, dx, dy);
    }
  }
  if (std::optional<Artboard> &board = c.state.layers[idx].artboard) {
    const std::int64_t lim = 2LL * kMaxCanvas;
    board->rect.x = static_cast<int>(std::clamp<std::int64_t>(board->rect.x + dx, -lim, lim));
    board->rect.y = static_cast<int>(std::clamp<std::int64_t>(board->rect.y + dy, -lim, lim));
    c.touched.insert(c.state.layers[idx].id);
    fit_canvas_to_artboards(c);
  }
}

void op_layer_style_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_unlocked(c, idx);
  Layer &layer = c.state.layers[idx];
  if (layer.group || layer.adjust) {
    fail(StatusCode::Unsupported, "layer styles on groups and adjustment layers are not supported yet");
  }
  if (args.is_object() && args.contains("style") && args["style"].is_null()) {
    layer.style.reset();
    ++layer.style_version;
    return;
  }
  const Json &spec = require_field(args, "style");
  LayerStyle style = parse_style(spec);
  auto attach = [&](PatternOverlay &po, const Json *pat, const PatternOverlay *old, bool needed, const char *label) {
    if (pat && has_field(*pat, "binary_index")) {
      const BinarySlice &slice = request_binary(c, *pat);
      const std::size_t stride = static_cast<std::size_t>(po.w) * 4;
      if (po.w <= 0 || po.h <= 0 || slice.size != stride * static_cast<std::size_t>(po.h)) {
        fail(StatusCode::InvalidArgument, "the pattern binary must hold w * h * 4 bytes");
      }
      auto pattern = std::make_shared<Raster>(po.w, po.h);
      write_pixels(*pattern, 0, 0, slice.data, po.w, po.h, stride, c.pool);
      po.pattern = std::move(pattern);
    } else if (po.w > 0 && po.h > 0) {
      if (old && old->pattern && old->pattern_id == po.pattern_id && old->w == po.w && old->h == po.h) {
        po.pattern = old->pattern;
      } else if (needed) {
        fail(StatusCode::InvalidArgument, std::string(label) + ".binary_index: a new pattern needs its pixels");
      }
    }
  };
  const Json *pat = spec.is_object() && has_field(spec, "pattern_overlay") ? &spec["pattern_overlay"] : nullptr;
  attach(style.pattern_overlay, pat, layer.style ? &layer.style->pattern_overlay : nullptr, style.pattern_overlay.enabled,
         "pattern_overlay");
  const Json *stroke = spec.is_object() && has_field(spec, "stroke") && spec["stroke"].is_object() ? &spec["stroke"] : nullptr;
  const Json *spat = stroke && has_field(*stroke, "pattern") ? &(*stroke)["pattern"] : nullptr;
  attach(style.stroke.pattern, spat, layer.style ? &layer.style->stroke.pattern : nullptr,
         style.stroke.enabled && style.stroke.fill == StrokeFill::Pattern, "stroke.pattern");
  const Json *bevel =
      spec.is_object() && has_field(spec, "bevel_emboss") && spec["bevel_emboss"].is_object() ? &spec["bevel_emboss"] : nullptr;
  const Json *btex = bevel && has_field(*bevel, "texture") ? &(*bevel)["texture"] : nullptr;
  attach(style.bevel.texture, btex, layer.style ? &layer.style->bevel.texture : nullptr,
         style.bevel.enabled && style.bevel.texture_enabled, "bevel_emboss.texture");
  layer.style = std::move(style);
  ++layer.style_version;
}

void op_layer_fill_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_unlocked(c, idx);
  c.state.layers[idx].fill = get_unit(args, "fill", 1.0, true);
}

void op_layer_knockout_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_unlocked(c, idx);
  const Json &value = require_field(args, "knockout");
  if (!value.is_string() || (value != "none" && value != "shallow" && value != "deep")) {
    fail(StatusCode::InvalidArgument, "knockout must be \"none\", \"shallow\" or \"deep\"");
  }
  c.state.layers[idx].knockout = knockout_from_name(value.get<std::string>());
}

void op_layer_blend_if_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_unlocked(c, idx);
  if (!args.is_object() || !args.contains("blend_if")) {
    fail(StatusCode::InvalidArgument, "blend_if is required (null resets it)");
  }
  c.state.layers[idx].blend_if = parse_blend_if(args.at("blend_if"));
}

std::vector<std::size_t> link_targets(OpContext &c, const Json &args) {
  const Json &ids = require_field(args, "ids");
  if (!ids.is_array() || ids.empty() || ids.size() > 4096) {
    fail(StatusCode::InvalidArgument, "ids must be a non-empty array of layer ids");
  }
  std::vector<std::size_t> out;
  for (const Json &id : ids) {
    if (!id.is_string()) {
      fail(StatusCode::InvalidArgument, "ids must hold layer id strings");
    }
    const int at = find_layer(c.state, id.get<std::string>());
    if (at < 0) {
      fail(StatusCode::NotFound, "layer " + id.get<std::string>() + " not found");
    }
    out.push_back(static_cast<std::size_t>(at));
  }
  return out;
}

void drop_lonely_links(DocState &state) {
  std::map<std::string, int> members;
  for (const Layer &l : state.layers) {
    if (!l.link.empty()) {
      ++members[l.link];
    }
  }
  for (Layer &l : state.layers) {
    if (!l.link.empty() && members[l.link] < 2) {
      l.link.clear();
    }
  }
}

void op_layer_link(OpContext &c, const Json &, const Json &args) {
  const std::vector<std::size_t> targets = link_targets(c, args);
  if (targets.size() < 2) {
    fail(StatusCode::InvalidArgument, "linking needs at least two layers");
  }
  std::string group;
  for (std::size_t idx : targets) {
    if (group.empty() && !c.state.layers[idx].link.empty()) {
      group = c.state.layers[idx].link;
    }
  }
  if (group.empty()) {
    group = "link-" + c.state.layers[targets.front()].id;
  }
  std::set<std::string> merged;
  for (std::size_t idx : targets) {
    if (!c.state.layers[idx].link.empty()) {
      merged.insert(c.state.layers[idx].link);
    }
  }
  for (Layer &l : c.state.layers) {
    if (merged.count(l.link)) {
      l.link = group;
      c.touched.insert(l.id);
    }
  }
  for (std::size_t idx : targets) {
    c.state.layers[idx].link = group;
    c.touched.insert(c.state.layers[idx].id);
  }
}

void op_layer_unlink(OpContext &c, const Json &, const Json &args) {
  for (std::size_t idx : link_targets(c, args)) {
    c.state.layers[idx].link.clear();
    c.touched.insert(c.state.layers[idx].id);
  }
  drop_lonely_links(c.state);
}

void op_layers_auto_align(OpContext &c, const Json &, const Json &args) {
  std::vector<std::size_t> targets = link_targets(c, args);
  if (targets.size() < 2) {
    fail(StatusCode::InvalidArgument, "Auto-Align needs at least two layers");
  }
  std::size_t reference = *std::min_element(targets.begin(), targets.end());
  if (has_field(args, "reference_id")) {
    const int at = find_layer(c.state, get_string(args, "reference_id"));
    if (at < 0 || std::find(targets.begin(), targets.end(), static_cast<std::size_t>(at)) == targets.end()) {
      fail(StatusCode::InvalidArgument, "reference_id must be one of ids");
    }
    reference = static_cast<std::size_t>(at);
  }
  for (std::size_t idx : targets) {
    const Layer &l = c.state.layers[idx];
    if (l.group || l.adjust) {
      fail(StatusCode::InvalidArgument, "Auto-Align works on layers with pixels");
    }
  }
  if (get_bool_or(args, "chain", false)) {
    std::sort(targets.begin(), targets.end());
    targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
    std::vector<Raster> unmoved;
    for (std::size_t idx : targets) {
      unmoved.push_back(c.state.layers[idx].raster);
    }
    int ox = 0;
    int oy = 0;
    for (std::size_t k = 1; k < targets.size(); ++k) {
      require_movable(c, targets[k]);
      const std::pair<int, int> d = estimate_shift(unmoved[k - 1], unmoved[k], c.pool);
      ox -= d.first;
      oy -= d.second;
      if (ox != 0 || oy != 0) {
        translate_layer(c, targets[k], ox, oy);
      }
    }
    return;
  }
  const Raster ref = c.state.layers[reference].raster;
  for (std::size_t idx : targets) {
    if (idx == reference) {
      continue;
    }
    require_movable(c, idx);
    const std::pair<int, int> d = estimate_shift(ref, c.state.layers[idx].raster, c.pool);
    if (d.first != 0 || d.second != 0) {
      translate_layer(c, idx, -d.first, -d.second);
    }
  }
}

constexpr NameEntry<PanoLayout> kPanoLayouts[] = {{"auto", PanoLayout::Auto},
                                                  {"perspective", PanoLayout::Perspective},
                                                  {"cylindrical", PanoLayout::Cylindrical},
                                                  {"spherical", PanoLayout::Spherical},
                                                  {"collage", PanoLayout::Collage},
                                                  {"reposition", PanoLayout::Reposition}};

std::string photomerge_summary(const PhotomergeStats &s, int count) {
  char line[256];
  std::snprintf(line, sizeof line, "photomerge: %s layout, %s projection, %d of %d images, %d pairs, rms %.2f px, %d bands",
                pano_layout_name(s.layout), pano_projection_name(s.projection), s.placed, count, s.pairs, s.rms, s.bands);
  return line;
}

void op_layers_photomerge(OpContext &c, const Json &, const Json &args) {
  std::vector<std::size_t> targets = link_targets(c, args);
  std::sort(targets.begin(), targets.end());
  targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
  if (targets.size() < 2) {
    fail(StatusCode::InvalidArgument, "Photomerge needs at least two layers");
  }
  PhotomergeParams params;
  params.layout = get_enum_or(args, "layout", kPanoLayouts, PanoLayout::Auto, true);
  params.blend = get_bool_or(args, "blend", true);
  params.vignette = get_bool_or(args, "vignette", false);
  params.distortion = get_bool_or(args, "distortion", false);
  params.seed = static_cast<std::uint64_t>(has_field(args, "seed") ? get_int_in(args, "seed", 0, 0x7FFFFFFF) : 1);
  params.max_canvas = kMaxCanvas;
  const IRect canvas = canvas_of(c.state);
  std::vector<PanoSource> sources;
  for (std::size_t idx : targets) {
    const Layer &l = c.state.layers[idx];
    if (l.group || l.adjust || l.text || l.shape || l.smart || l.fill_layer) {
      fail(StatusCode::InvalidArgument, "Photomerge works on raster layers; rasterize the others first");
    }
    require_unlocked(c, idx);
    const IRect b = intersect(l.raster.bounds(), canvas);
    if (b.empty()) {
      fail(StatusCode::InvalidArgument, "layer " + l.id + " has no pixels on the canvas");
    }
    sources.push_back({&l.raster, b});
  }
  PhotomergeResult r = photomerge(sources, params, c.pool);
  if (r.width != c.state.width || r.height != c.state.height) {
    resize_canvas_to(c, r.width, r.height, 0, 0, nullptr);
  }
  const IRect all{0, 0, r.width, r.height};
  for (std::size_t k = 0; k < targets.size(); ++k) {
    Layer &l = c.state.layers[targets[k]];
    if (!r.placed[k]) {
      if (l.visible) {
        l.visible = false;
        c.touched.insert(l.id);
      }
      continue;
    }
    l.raster = std::move(r.layers[k]);
    l.outside = nullptr;
    l.low = Raster();
    l.low_outside = nullptr;
    if (r.masks[k]) {
      l.mask = LayerMask(r.masks[k], 0, true, 0);
      add_mask_rect(c, l.id, all);
    } else if (l.mask) {
      l.mask.reset();
      add_mask_rect(c, l.id, all);
    }
    c.touched.insert(l.id);
    add_rect(c, l.id, all);
  }
  c.warnings.push_back(c.prefix + photomerge_summary(r.stats, static_cast<int>(targets.size())));
  for (const std::string &note : r.stats.notes) {
    c.warnings.push_back(c.prefix + "photomerge: " + note);
  }
}

void op_layers_auto_blend(OpContext &c, const Json &, const Json &args) {
  std::vector<std::size_t> targets = link_targets(c, args);
  if (targets.size() < 2) {
    fail(StatusCode::InvalidArgument, "Auto-Blend needs at least two layers");
  }
  std::sort(targets.begin(), targets.end());
  targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
  std::vector<const Raster *> rasters;
  for (std::size_t idx : targets) {
    const Layer &l = c.state.layers[idx];
    if (l.group || l.adjust || l.text || l.shape || l.smart || l.fill_layer) {
      fail(StatusCode::InvalidArgument, "Auto-Blend works on raster layers; rasterize the others first");
    }
    require_unlocked(c, idx);
    rasters.push_back(&l.raster);
  }
  const std::vector<std::vector<std::uint8_t>> masks = stack_masks(rasters, c.pool);
  const IRect canvas = canvas_of(c.state);
  for (std::size_t k = 0; k < targets.size(); ++k) {
    Layer &layer = c.state.layers[targets[k]];
    MaskPtr grid = mask_from_bytes(canvas.w, canvas.h, 0, canvas, masks[k].data(), static_cast<std::size_t>(canvas.w), c.pool);
    layer.mask = LayerMask(grid, 0, true, 0);
    add_mask_rect(c, layer.id, canvas);
  }
}

void op_layer_effects_visible(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  Layer &layer = c.state.layers[idx];
  const bool hidden = !get_bool(args, "visible");
  if (layer.fx_hidden == hidden) {
    return;
  }
  layer.fx_hidden = hidden;
  ++layer.style_version;
  c.touched.insert(layer.id);
}

const char *effect_layer_name(Raster LayerEffects::*raster) {
  if (raster == &LayerEffects::shadow) return "Drop Shadow";
  if (raster == &LayerEffects::glow) return "Outer Glow";
  if (raster == &LayerEffects::gradient_fill) return "Gradient Fill";
  if (raster == &LayerEffects::color_fill) return "Color Fill";
  if (raster == &LayerEffects::pattern_fill) return "Pattern Fill";
  if (raster == &LayerEffects::satin) return "Satin";
  if (raster == &LayerEffects::inner_glow) return "Inner Glow";
  if (raster == &LayerEffects::inner) return "Inner Shadow";
  if (raster == &LayerEffects::bevel_shadow) return "Inner Bevel Shadows";
  if (raster == &LayerEffects::bevel_highlight) return "Inner Bevel Highlights";
  return "Outer Stroke";
}

void op_layer_effects_create_layers(OpContext &c, const Json &op, const Json &) {
  const std::size_t idx = target_index(c, op);
  require_unlocked(c, idx);
  const Layer &src = c.state.layers[idx];
  const LayerEffects *fx = src.effects.get();
  if (!src.style || !fx || src.fx_hidden) {
    fail(StatusCode::InvalidArgument, "the layer has no visible layer effects to turn into layers");
  }
  auto make = [&](const EffectDraw &d) {
    Layer l;
    l.id = new_layer_id(c);
    l.name = src.name + "'s " + effect_layer_name(d.member);
    l.parent = src.parent;
    l.raster = *d.raster;
    l.opacity = std::clamp(src.opacity * d.opacity, 0.0, 1.0);
    l.blend = d.mode;
    l.clipped = src.clipped;
    c.touched.insert(l.id);
    return l;
  };
  std::vector<Layer> below;
  std::vector<Layer> above;
  for (const EffectDraw &d : effect_draws(*fx, *src.style, EffectStage::Below)) {
    below.push_back(make(d));
  }
  for (const EffectDraw &d : effect_draws(*fx, *src.style, EffectStage::Overlay)) {
    above.push_back(make(d));
  }
  for (const EffectDraw &d : effect_draws(*fx, *src.style, EffectStage::Above)) {
    above.push_back(make(d));
  }
  if (below.empty() && above.empty()) {
    fail(StatusCode::InvalidArgument, "the layer has no layer effects to turn into layers");
  }
  Layer &layer = c.state.layers[idx];
  layer.style.reset();
  layer.effects.reset();
  ++layer.style_version;
  c.touched.insert(layer.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx) + 1, above.begin(), above.end());
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx), below.begin(), below.end());
}

void op_layers_stack(OpContext &c, const Json &, const Json &args) {
  std::vector<std::size_t> targets = link_targets(c, args);
  if (targets.size() < 2) {
    fail(StatusCode::InvalidArgument, "a stack needs at least two layers");
  }
  StackMode mode = StackMode::Median;
  const std::string name = get_string_or(args, "mode", "median");
  const bool fusion = name == "exposure_fusion";
  if (!fusion && !parse_stack_mode(name, mode)) {
    fail(StatusCode::InvalidArgument, "mode must be mean, median, minimum, maximum, range, sum, std_dev, variance, entropy, skewness or exposure_fusion");
  }
  std::sort(targets.begin(), targets.end());
  std::vector<const Raster *> rasters;
  for (std::size_t idx : targets) {
    const Layer &l = c.state.layers[idx];
    if (l.group || l.adjust) {
      fail(StatusCode::InvalidArgument, "stack modes work on layers with pixels");
    }
    rasters.push_back(&l.raster);
  }
  Layer out;
  out.id = new_layer_id(c);
  out.name = has_field(args, "name") ? get_string(args, "name") : name;
  out.parent = c.state.layers[targets.back()].parent;
  out.raster = fusion ? fuse_exposures(rasters, c.pool) : stack_rasters(rasters, mode, c.pool);
  c.touched.insert(out.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(targets.back()) + 1, std::move(out));
}

void op_layer_rename(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  c.state.layers[idx].name = get_string(args, "name");
}

void op_layer_color_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  const std::string name = get_string(args, "color");
  if (!parse_layer_color(name, c.state.layers[idx].color_label)) {
    fail(StatusCode::InvalidArgument, "color must be none, red, orange, yellow, green, blue, violet or gray");
  }
}

void op_layer_opacity_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_unlocked(c, idx);
  c.state.layers[idx].opacity = get_unit(args, "opacity", 1.0, true);
}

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

void check_points(const Json &list, const char *what) {
  if (!list.is_array() || list.size() > 10000) {
    fail(StatusCode::InvalidArgument, std::string(what) + " must be an array of at most 10000 items");
  }
}

void op_global_light_set(OpContext &c, const Json &, const Json &args) {
  const double angle = has_field(args, "angle") ? get_number_in(args, "angle", -180.0, 360.0) : c.state.light_angle;
  const double altitude = has_field(args, "altitude") ? get_number_in(args, "altitude", 0.0, 90.0) : c.state.light_altitude;
  c.state.light_angle = angle;
  c.state.light_altitude = altitude;
  for (Layer &layer : c.state.layers) {
    if (!layer.style) {
      continue;
    }
    LayerStyle s = *layer.style;
    bool changed = false;
    if (s.shadow.global && s.shadow.angle != angle) {
      s.shadow.angle = angle;
      changed = true;
    }
    if (s.inner.global && s.inner.angle != angle) {
      s.inner.angle = angle;
      changed = true;
    }
    if (s.bevel.global && (s.bevel.angle != angle || s.bevel.altitude != altitude)) {
      s.bevel.angle = angle;
      s.bevel.altitude = altitude;
      changed = true;
    }
    if (changed) {
      layer.style = std::move(s);
      ++layer.style_version;
      c.touched.insert(layer.id);
    }
  }
}

void op_annotations_set(OpContext &c, const Json &, const Json &args) {
  Json next = c.state.annotations.is_object() ? c.state.annotations : Json::object();
  if (has_field(args, "notes")) {
    const Json &notes = args.at("notes");
    check_points(notes, "notes");
    for (const Json &n : notes) {
      if (!n.is_object() || !n.contains("x") || !n.contains("y") || !n["x"].is_number() || !n["y"].is_number() ||
          (n.contains("text") && !n["text"].is_string())) {
        fail(StatusCode::InvalidArgument, "each note needs numeric x and y and an optional text string");
      }
    }
    next["notes"] = notes;
  }
  if (has_field(args, "counts")) {
    const Json &groups = args.at("counts");
    check_points(groups, "counts");
    for (const Json &g : groups) {
      if (!g.is_object() || !g.contains("points") || !g["points"].is_array()) {
        fail(StatusCode::InvalidArgument, "each count group needs a points array");
      }
      check_points(g["points"], "count points");
      for (const Json &p : g["points"]) {
        if (!p.is_array() || p.size() != 2 || !p[0].is_number() || !p[1].is_number()) {
          fail(StatusCode::InvalidArgument, "count points are [x, y] number pairs");
        }
      }
    }
    next["counts"] = groups;
  }
  if (next.dump().size() > 1u << 20) {
    fail(StatusCode::OutOfBudget, "notes and counts are limited to 1 MiB of JSON");
  }
  c.state.annotations = std::move(next);
}

void op_document_comps_set(OpContext &c, const Json &, const Json &args) {
  const Json &comps = require_field(args, "comps");
  if (!comps.is_array() || comps.size() > 200) {
    fail(StatusCode::InvalidArgument, "comps must be an array of at most 200 layer comps");
  }
  for (const Json &comp : comps) {
    if (!comp.is_object() || !comp.contains("name") || !comp.at("name").is_string() || !comp.contains("layers") ||
        !comp.at("layers").is_object()) {
      fail(StatusCode::InvalidArgument, "each comp needs a name and a layers object");
    }
  }
  if (comps.dump().size() > 1u << 20) {
    fail(StatusCode::OutOfBudget, "layer comps are limited to 1 MiB of JSON");
  }
  c.state.comps = comps;
}

void op_document_guides_set(OpContext &c, const Json &, const Json &args) { c.state.guides = parse_guides(args); }

void op_document_info_set(OpContext &c, const Json &, const Json &args) { c.state.info = parse_doc_info(require_field(args, "info")); }

void op_history_snapshot_restore(OpContext &c, const Json &, const Json &args) {
  const std::int64_t index = get_int_in(args, "index", 0, 63);
  if (static_cast<std::size_t>(index) >= c.doc.snapshots.size()) {
    fail(StatusCode::InvalidArgument, "snapshot " + std::to_string(index) + " does not exist");
  }
  for (const Layer &l : c.state.layers) {
    c.rects[l.id] = canvas_of(c.state);
    if (l.mask) {
      c.mask_rects[l.id] = canvas_of(c.state);
    }
    c.touched.insert(l.id);
  }
  c.state = c.doc.snapshots[static_cast<std::size_t>(index)].second;
  for (const Layer &l : c.state.layers) {
    c.rects[l.id] = canvas_of(c.state);
    if (l.mask) {
      c.mask_rects[l.id] = canvas_of(c.state);
    }
    c.touched.insert(l.id);
  }
}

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
  const float opacity = static_cast<float>(get_number_in(args, "opacity", 0.0, 1.0));
  BlendMode mode = BlendMode::Normal;
  if (has_field(args, "mode") && !parse_blend_mode(get_string(args, "mode"), mode)) {
    fail(StatusCode::InvalidArgument, "unknown blend mode");
  }
  const Raster &old_px = before.layers[static_cast<std::size_t>(b)].raster;
  const Raster &new_px = after.layers[static_cast<std::size_t>(a)].raster;
  const IRect rect = unite(unite(old_px.bounds(), new_px.bounds()), layer.raster.bounds());
  if (deep_layer(c, layer)) {
    const auto low_of = [](const Layer &l) {
      return l.low.width() == l.raster.width() && l.low.height() == l.raster.height() ? &l.low : nullptr;
    };
    fade_raster_deep(layer.raster, layer.low, old_px, low_of(before.layers[static_cast<std::size_t>(b)]), new_px,
                     low_of(after.layers[static_cast<std::size_t>(a)]), rect, opacity, mode, c.pool);
    add_rect(c, layer.id, rect);
    return;
  }
  fade_raster(layer.raster, old_px, new_px, rect, opacity, mode, c.pool);
  add_rect(c, layer.id, rect);
}

void op_layer_clip_set(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  Layer &layer = c.state.layers[idx];
  layer.clipped = get_bool(args, "clipped");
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

std::size_t style_binary_slots(const Json &args) {
  if (!args.contains("style") || !args["style"].is_object()) {
    return 1;
  }
  const Json &style = args["style"];
  std::size_t n = 0;
  if (style.contains("pattern_overlay") && style["pattern_overlay"].is_object() &&
      style["pattern_overlay"].contains("binary_index")) {
    ++n;
  }
  if (style.contains("stroke") && style["stroke"].is_object() && style["stroke"].contains("pattern") &&
      style["stroke"]["pattern"].is_object() && style["stroke"]["pattern"].contains("binary_index")) {
    ++n;
  }
  if (style.contains("bevel_emboss") && style["bevel_emboss"].is_object() && style["bevel_emboss"].contains("texture") &&
      style["bevel_emboss"]["texture"].is_object() && style["bevel_emboss"]["texture"].contains("binary_index")) {
    ++n;
  }
  return std::max<std::size_t>(n, 1);
}

}

void add_layer_ops(OpTable &table) {
  table.insert(table.end(), {
      {"layer.create", adapt<&op_layer_create>(), {"fill", "index", "name"}, no_binary},
      {"layer.via_copy", op_layer_via_copy, {"cut", "fill", "name"}, no_binary},
      {"layer.delete", adapt_op<&op_layer_delete>(), {}, no_binary},
      {"layer.duplicate", op_layer_duplicate, {"name"}, no_binary},
      {"layer.translate", op_layer_translate, {"dx", "dy", "part"}, no_binary},
      {"adjustment.create", adapt<&op_adjustment_create>(), with_keys(adjust_arg_keys(), {"index", "name"}), no_binary},
      {"adjustment.update", op_adjustment_update, adjust_arg_keys(), no_binary},
      {"layer.style.set", op_layer_style_set, {"style"}, style_binary_slots},
      {"layer.fill.set", op_layer_fill_set, {"fill"}, no_binary},
      {"layer.blend_if.set", op_layer_blend_if_set, {"blend_if"}, no_binary},
      {"layer.knockout.set", op_layer_knockout_set, {"knockout"}, no_binary},
      {"history.snapshot.restore", op_history_snapshot_restore, {"index"}, no_binary},
      {"document.comps.set", op_document_comps_set, {"comps"}, no_binary},
      {"annotations.set", op_annotations_set, {"counts", "notes"}, no_binary},
      {"document.global_light.set", op_global_light_set, {"altitude", "angle"}, no_binary},
      {"document.guides.set", op_document_guides_set, {"h", "v"}, no_binary},
      {"document.info.set", op_document_info_set, {"info"}, no_binary},
      {"layer.rename", op_layer_rename, {"name"}, no_binary},
      {"layer.color.set", op_layer_color_set, {"color"}, no_binary},
      {"layer.link", op_layer_link, {"ids"}, no_binary},
      {"layer.unlink", op_layer_unlink, {"ids"}, no_binary},
      {"layers.auto_align", op_layers_auto_align, {"chain", "ids", "reference_id"}, no_binary},
      {"layers.auto_blend", op_layers_auto_blend, {"ids"}, no_binary},
      {"layers.photomerge", op_layers_photomerge, {"blend", "distortion", "ids", "layout", "seed", "vignette"}, no_binary},
      {"layer.effects.visible", op_layer_effects_visible, {"visible"}, no_binary},
      {"layer.effects.create_layers", op_layer_effects_create_layers, {}, no_binary},
      {"layers.stack", op_layers_stack, {"ids", "mode", "name"}, no_binary},
      {"layer.opacity.set", op_layer_opacity_set, {"opacity"}, no_binary},
      {"layer.clip.set", op_layer_clip_set, {"clipped"}, no_binary},
      {"history.fade", op_history_fade, {"mode", "opacity", "step"}, no_binary},
      {"layer.locks.set", op_layer_locks_set, {"all", "pixels", "position", "transparent"}, no_binary},
      {"layer.visibility.set", op_layer_visibility_set, {"visible"}, no_binary},
      {"layer.blend.set", op_layer_blend_set, {"mode"}, no_binary},
  });
}

}

}
