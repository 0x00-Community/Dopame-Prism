#include "editor/document/document.hpp"

#include "editor/base/hex.hpp"
#include "editor/document/args/adjust_args.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/args/blend_if_args.hpp"
#include "editor/document/args/fill_layer_args.hpp"
#include "editor/document/args/gradient_args.hpp"
#include "editor/document/args/shape_args.hpp"
#include "editor/document/args/style_args.hpp"
#include "editor/document/kernel/transaction.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/smart_filter.hpp"
#include "editor/operators/composite/overflow.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/operators/style/layer_style.hpp"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace editor {

int find_layer(const DocState &state, const std::string &id) {
  for (std::size_t i = 0; i < state.layers.size(); ++i) {
    if (state.layers[i].id == id) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

namespace {

bool same_meta(const Layer &a, const Layer &b) {
  bool masks = a.mask.has_value() == b.mask.has_value() &&
               (!a.mask || (a.mask->enabled == b.mask->enabled && a.mask->linked == b.mask->linked)) &&
               same_vector_mask(a.vmask ? &*a.vmask : nullptr, b.vmask ? &*b.vmask : nullptr);
  bool text =
      a.text.has_value() == b.text.has_value() && a.text_version == b.text_version && (!a.text || *a.text == *b.text);
  bool adjust = a.adjust.has_value() == b.adjust.has_value() && a.adjust_version == b.adjust_version;
  bool style = a.style.has_value() == b.style.has_value() && a.style_version == b.style_version && a.fill == b.fill;
  bool shape = a.shape.has_value() == b.shape.has_value() && a.shape_version == b.shape_version;
  bool fill_layer =
      a.fill_layer.has_value() == b.fill_layer.has_value() && a.fill_layer_version == b.fill_layer_version;
  const bool smart = a.smart == b.smart && a.smart_version == b.smart_version;
  return masks && text && adjust && style && shape && fill_layer && smart && a.name == b.name &&
         a.visible == b.visible && a.opacity == b.opacity && a.blend == b.blend && a.group == b.group &&
         a.pass_through == b.pass_through && a.clipped == b.clipped && a.link == b.link && a.fx_hidden == b.fx_hidden && a.color_label == b.color_label && a.parent == b.parent && a.locks == b.locks && a.artboard == b.artboard &&
         a.knockout == b.knockout && a.background == b.background;
}

const LayerMask *mask_of(const Layer &layer) { return layer.mask ? &*layer.mask : nullptr; }

bool same_mask_values(const Layer &a, const Layer &b) {
  if (!a.mask || !b.mask) {
    return !a.mask && !b.mask;
  }
  return a.mask->value == b.mask->value && same_selection(a.mask->grid.get(), b.mask->grid.get());
}

void add_effect_rects(Affected &out, const std::string &id, const LayerEffects *before, const LayerEffects *after) {
  if (before == after) {
    return;
  }
  auto content = [](const Raster &raster, int tx, int ty) {
    const Tile *t = raster.tile(tx, ty);
    if (!t || t->bounds.empty()) {
      return IRect{};
    }
    IRect b = t->bounds;
    b.x += tx * kTileSize;
    b.y += ty * kTileSize;
    return b;
  };
  auto channel = [&](const std::string &name, const LayerEffects *before, const LayerEffects *after,
                     bool LayerEffects::*has, Raster LayerEffects::*raster) {
    if (before == after) {
      return;
    }
    IRect r;
    const Raster *was = before && before->*has ? &(before->*raster) : nullptr;
    const Raster *now = after && after->*has ? &(after->*raster) : nullptr;
    if (was && now && was->width() == now->width() && was->height() == now->height()) {
      for (int ty = 0; ty < now->tiles_y(); ++ty) {
        for (int tx = 0; tx < now->tiles_x(); ++tx) {
          if (!now->shares_tile(*was, tx, ty)) {
            r = unite(unite(r, content(*was, tx, ty)), content(*now, tx, ty));
          }
        }
      }
    } else {
      if (was) {
        r = unite(r, was->bounds());
      }
      if (now) {
        r = unite(r, now->bounds());
      }
    }
    if (!r.empty()) {
      out.effect_rects.emplace_back(id, name, r);
    }
  };
  const std::size_t more = std::max(before ? before->more.size() : 0, after ? after->more.size() : 0);
  for (const EffectChannel &c : kEffectChannels) {
    channel(c.name, before, after, c.has, c.raster);
    for (std::size_t k = 0; k < more; ++k) {
      const LayerEffects *was = before && k < before->more.size() ? before->more[k].get() : nullptr;
      const LayerEffects *now = after && k < after->more.size() ? after->more[k].get() : nullptr;
      channel(std::string(c.name) + "~" + std::to_string(k + 1), was, now, c.has, c.raster);
    }
  }
}

bool contains(const std::vector<std::string> &v, const std::string &id) {
  return std::find(v.begin(), v.end(), id) != v.end();
}

}

const DocState &history_state(const Document &doc, std::int64_t step) {
  if (step < 0 || static_cast<std::uint64_t>(step) > doc.cursor) {
    fail(StatusCode::InvalidArgument, "source_step must be a History step up to the current one");
  }
  if (step == 0) {
    return doc.history.empty() ? doc.state : doc.history[0].before;
  }
  return doc.history[static_cast<std::size_t>(step - 1)].after;
}

const DocState &history_source(const Document &doc, const Json &args, const char *step_key) {
  if (!has_field(args, "source_snapshot")) {
    return history_state(doc, get_int(args, step_key));
  }
  if (has_field(args, step_key)) {
    fail(StatusCode::InvalidArgument, std::string("give either ") + step_key + " or source_snapshot, not both");
  }
  const std::int64_t index = get_int(args, "source_snapshot");
  if (index < 0 || static_cast<std::uint64_t>(index) >= doc.snapshots.size()) {
    fail(StatusCode::InvalidArgument, "source_snapshot " + std::to_string(index) + " does not exist");
  }
  return doc.snapshots[static_cast<std::size_t>(index)].second;
}

bool canvas_changed(const DocState &from, const DocState &to) {
  return from.width != to.width || from.height != to.height;
}

bool profile_changed(const DocState &from, const DocState &to) {
  if (!from.profile || !to.profile) {
    return from.profile != to.profile;
  }
  return from.profile->hash != to.profile->hash;
}

Json profile_json(const ColorProfile *profile) {
  const ColorProfile &p = profile ? *profile : *srgb_profile();
  Matrix3 inv{};
  invert(srgb_profile()->to_pcs, inv);
  const Matrix3 to_srgb = multiply(inv, p.to_pcs);
  Json curves = Json::array();
  for (const ToneCurve &c : p.trc) {
    if (c.kind == ToneCurve::Kind::Table) {
      curves.push_back(Json{{"table", c.table}});
    } else {
      curves.push_back(Json{{"function", c.function}, {"params", c.params}});
    }
  }
  return Json{{"name", profile ? p.name : std::string("Untagged RGB")},
              {"hash", profile ? p.hash : std::string()},
              {"tagged", profile != nullptr},
              {"srgb", is_srgb(profile)},
              {"exact_srgb", is_exact_srgb(profile)},
              {"to_srgb", to_srgb},
              {"curves", std::move(curves)}};
}

Json profile_record(const DocState &state) {
  if (!state.profile) {
    return nullptr;
  }
  return Json{{"name", state.profile->name}, {"icc", to_hex(state.profile->icc.data(), state.profile->icc.size())}};
}

ProfilePtr profile_from_record(const Json &record) {
  if (!record.is_object() || !record.contains("icc") || !record.at("icc").is_string()) {
    return nullptr;
  }
  const std::vector<std::uint8_t> bytes = hex_decode(record.at("icc").get<std::string>());
  std::string reason;
  return profile_from_icc(bytes.data(), bytes.size(), reason);
}

Affected diff_states(const DocState &from, const DocState &to, const PixelRects &pixel_rects,
                     const PixelRects &mask_rects, const TouchedSet &touched) {
  Affected out;
  std::unordered_map<std::string, std::size_t> from_index;
  std::unordered_map<std::string, std::size_t> to_index;
  for (std::size_t i = 0; i < from.layers.size(); ++i) {
    from_index[from.layers[i].id] = i;
  }
  for (std::size_t i = 0; i < to.layers.size(); ++i) {
    to_index[to.layers[i].id] = i;
  }
  std::vector<std::string> common_from;
  std::vector<std::string> common_to;
  for (const Layer &l : from.layers) {
    if (to_index.count(l.id)) {
      common_from.push_back(l.id);
    } else {
      out.deleted.push_back(l.id);
    }
  }
  for (const Layer &l : to.layers) {
    if (from_index.count(l.id)) {
      common_to.push_back(l.id);
    } else {
      out.created.push_back(l.id);
    }
  }
  const bool resized = canvas_changed(from, to);
  const IRect canvas{0, 0, to.width, to.height};
  out.structure = resized || !out.created.empty() || !out.deleted.empty() || common_from != common_to;
  for (const std::string &id : common_to) {
    const Layer &before = from.layers[from_index[id]];
    const Layer &after = to.layers[to_index[id]];
    bool meta_changed = !same_meta(before, after);
    if (meta_changed) {
      out.structure = true;
    }
    auto rect_it = pixel_rects.find(id);
    bool pixels = resized || (rect_it != pixel_rects.end() && !rect_it->second.empty());
    IRect mask_rect;
    if (after.mask || after.vmask || before.vmask) {
      auto mask_it = mask_rects.find(id);
      const bool vector_changed =
          !same_vector_mask(before.vmask ? &*before.vmask : nullptr, after.vmask ? &*after.vmask : nullptr) ||
          (after.vmask && after.mask && before.mask && before.mask->enabled != after.mask->enabled);
      const bool path_only = before.vmask && after.vmask && before.vmask->invert == after.vmask->invert &&
                             before.vmask->enabled == after.vmask->enabled &&
                             before.vmask->density == after.vmask->density &&
                             before.vmask->feather == after.vmask->feather && same_mask_values(before, after) &&
                             (!after.mask || after.mask->enabled == before.mask->enabled);
      const bool has_rect = mask_it != mask_rects.end() && !mask_it->second.empty();
      if (resized || (vector_changed && !(path_only && has_rect))) {
        mask_rect = canvas;
      } else if (has_rect) {
        mask_rect = intersect(mask_it->second, canvas);
      } else if (!same_mask_values(before, after)) {
        mask_rect = canvas;
      }
    }
    if (meta_changed || pixels || !mask_rect.empty() || touched.count(id)) {
      out.objects.push_back(id);
    }
    if (pixels) {
      out.rects.emplace_back(id, resized ? canvas : rect_it->second);
    }
    if (!mask_rect.empty()) {
      out.mask_rects.emplace_back(id, mask_rect);
    }
    add_effect_rects(out, id, before.effects.get(), after.effects.get());
  }
  for (const std::string &id : out.created) {
    const Layer &layer = to.layers[to_index[id]];
    IRect b = layer.raster.bounds();
    if (!b.empty()) {
      out.rects.emplace_back(id, b);
    }
    if (layer.mask || layer.vmask) {
      out.mask_rects.emplace_back(id, canvas);
    }
    add_effect_rects(out, id, nullptr, layer.effects.get());
  }
  out.selection = !same_selection(from.selection.get(), to.selection.get());
  bool list_changed = from.channels.size() != to.channels.size();
  for (std::size_t i = 0; i < to.channels.size(); ++i) {
    const AlphaChannel &ch = to.channels[i];
    const int prev = find_channel(from, ch.id);
    const AlphaChannel *before = prev >= 0 ? &from.channels[static_cast<std::size_t>(prev)] : nullptr;
    list_changed = list_changed || !before || static_cast<std::size_t>(prev) != i || before->name != ch.name ||
                   !same_channel_options(*before, ch);
    IRect rect;
    auto it = mask_rects.find(channel_key(ch.id));
    if (!before || resized) {
      rect = canvas;
    } else if (it != mask_rects.end() && !it->second.empty()) {
      rect = intersect(it->second, canvas);
    } else if (before->mask.value != ch.mask.value || !same_selection(before->mask.grid.get(), ch.mask.grid.get())) {
      rect = canvas;
    }
    if (!rect.empty()) {
      out.channel_rects.emplace_back(ch.id, rect);
    }
  }
  out.channels = list_changed || !out.channel_rects.empty();
  out.paths = from.paths.size() != to.paths.size();
  for (std::size_t i = 0; i < to.paths.size() && !out.paths; ++i) {
    const PathItem &a = from.paths[i];
    const PathItem &b = to.paths[i];
    out.paths = a.id != b.id || a.name != b.name || a.subpaths != b.subpaths;
  }
  for (const auto &[id, i] : to_index) {
    auto it = from_index.find(id);
    const Layer &after = to.layers[i];
    const Layer *before = it == from_index.end() ? nullptr : &from.layers[it->second];
    const VectorMask *was = before && before->vmask ? &*before->vmask : nullptr;
    out.paths = out.paths || (was == nullptr) != !after.vmask ||
                (was && after.vmask && (was->subpaths != after.vmask->subpaths || before->name != after.name));
  }
  for (const auto &[id, i] : from_index) {
    out.paths = out.paths || (!to_index.count(id) && from.layers[i].vmask);
  }
  return out;
}

std::uint64_t assign_generations(DocState &to, const Affected &affected, std::uint64_t clock) {
  for (Layer &l : to.layers) {
    bool changed = contains(affected.created, l.id);
    if (!changed) {
      for (const auto &r : affected.rects) {
        if (r.first == l.id) {
          changed = true;
          break;
        }
      }
    }
    if (changed) {
      l.generation = ++clock;
    }
    for (const auto &r : affected.mask_rects) {
      if (r.first != l.id) {
        continue;
      }
      if (l.mask) {
        l.mask->generation = ++clock;
      }
      if (l.vmask) {
        l.vmask->generation = ++clock;
      }
      break;
    }
  }
  if (affected.selection) {
    to.selection_generation = ++clock;
  }
  for (AlphaChannel &ch : to.channels) {
    for (const auto &r : affected.channel_rects) {
      if (r.first == ch.id) {
        ch.mask.generation = ++clock;
        break;
      }
    }
  }
  return clock;
}

void assign_content(DocState &to, const Affected &affected) {
  for (Layer &l : to.layers) {
    bool changed = contains(affected.created, l.id);
    for (std::size_t i = 0; !changed && i < affected.rects.size(); ++i) {
      changed = affected.rects[i].first == l.id;
    }
    if (changed) {
      l.content = l.generation;
    }
  }
}

std::string smart_source_key(const std::string &id) { return id + "~src"; }

std::string filter_mask_key(const std::string &id) { return id + "~fmask"; }

std::string fill_pattern_key(const std::string &id) { return id + "~pat"; }

std::string style_pattern_key(const std::string &id) { return id + "~spat"; }
std::string stroke_pattern_key(const std::string &id) { return id + "~sspat"; }
std::string bevel_texture_key(const std::string &id) { return id + "~btex"; }

std::string outside_key(const std::string &id) { return id + "~out"; }

std::string mask_outside_key(const std::string &id) { return id + "~mout"; }

std::string low_key(const std::string &id) { return id + "~lo"; }

void complete_low_planes(DocState &state) {
  state.depth = 16;
  for (Layer &l : state.layers) {
    if (l.low.width() != l.raster.width() || l.low.height() != l.raster.height()) {
      l.low = l.raster;
    }
    if (!l.low_outside) {
      l.low_outside = l.outside;
    }
  }
}

std::string low_outside_key(const std::string &id) { return id + "~loout"; }

namespace {

template <class Grid, class Emit> void grid_delta(const Grid *before, const Grid &after, Emit &&emit) {
  if (before == &after) {
    return;
  }
  const bool same = before && before->width() == after.width() && before->height() == after.height();
  for (int ty = 0; ty < after.tiles_y(); ++ty) {
    for (int tx = 0; tx < after.tiles_x(); ++tx) {
      const bool was = before && tx < before->tiles_x() && ty < before->tiles_y() && before->tile(tx, ty);
      if (same ? before->tile_ptr(tx, ty) != after.tile_ptr(tx, ty) : after.tile(tx, ty) || was) {
        emit(tx, ty, after.tile(tx, ty));
      }
    }
  }
}

const Layer *previous_layer(const DocState &from, const std::string &id) {
  const int prev = find_layer(from, id);
  return prev >= 0 ? &from.layers[static_cast<std::size_t>(prev)] : nullptr;
}

template <class T, class F> const T *field_of(const Layer *layer, F &&get) { return layer ? get(*layer) : nullptr; }

std::vector<MaskTileChange> mask_delta(const Mask *before, const Mask &after) {
  std::vector<MaskTileChange> out;
  grid_delta(before, after, [&](int tx, int ty, const MaskTile *tile) { out.push_back({tx, ty, tile}); });
  return out;
}

}

std::vector<TileChange> changed_tiles(const DocState &from, const DocState &to, const Affected &affected) {
  std::vector<TileChange> out;
  auto side = [&](const std::string &key, const Raster *before, const Raster *after) {
    if (after) {
      grid_delta(before, *after, [&](int tx, int ty, const Tile *tile) { out.push_back({key, tx, ty, tile}); });
    }
  };
  for (const Layer &l : to.layers) {
    const Layer *old = previous_layer(from, l.id);
    auto fill = [](const Layer &x) { return x.fill_layer ? x.fill_layer->pattern.get() : nullptr; };
    auto style = [](const Layer &x) { return x.style ? x.style->pattern_overlay.pattern.get() : nullptr; };
    auto outside = [](const Layer &x) { return x.outside ? &x.outside->pixels : nullptr; };
    auto smart = [](const Layer &x) { return x.smart ? &x.smart->source : nullptr; };
    side(fill_pattern_key(l.id), field_of<Raster>(old, fill), fill(l));
    side(style_pattern_key(l.id), field_of<Raster>(old, style), style(l));
    auto stroke = [](const Layer &x) { return x.style ? x.style->stroke.pattern.pattern.get() : nullptr; };
    side(stroke_pattern_key(l.id), field_of<Raster>(old, stroke), stroke(l));
    auto texture = [](const Layer &x) { return x.style ? x.style->bevel.texture.pattern.get() : nullptr; };
    side(bevel_texture_key(l.id), field_of<Raster>(old, texture), texture(l));
    side(outside_key(l.id), field_of<Raster>(old, outside), outside(l));
    side(smart_source_key(l.id), field_of<Raster>(old, smart), smart(l));
    auto low = [](const Layer &x) { return x.low.width() > 0 ? &x.low : nullptr; };
    auto low_outside = [](const Layer &x) { return x.low_outside ? &x.low_outside->pixels : nullptr; };
    side(low_key(l.id), field_of<Raster>(old, low), low(l));
    side(low_outside_key(l.id), field_of<Raster>(old, low_outside), low_outside(l));
    const bool created = contains(affected.created, l.id);
    const bool pixels =
        std::any_of(affected.rects.begin(), affected.rects.end(), [&](const auto &r) { return r.first == l.id; });
    if (created || (pixels && old)) {
      side(l.id, created ? nullptr : &old->raster, &l.raster);
    }
  }
  return out;
}

std::vector<MaskTileChange> changed_mask_tiles(const DocState &from, const DocState &to) {
  if (!to.selection) {
    return {};
  }
  return mask_delta(from.selection.get(), *to.selection);
}

std::vector<MaskPlaneChange> changed_mask_planes(const DocState &from, const DocState &to) {
  std::vector<MaskPlaneChange> out;
  auto consider = [&](const std::string &key, const LayerMask *before, const LayerMask *after) {
    if (!same_layer_mask(before, after)) {
      out.push_back(
          {key, after,
           after ? mask_delta(before ? before->grid.get() : nullptr, *after->grid) : std::vector<MaskTileChange>{}});
    }
    const OffCanvas<Mask> *was = before ? before->outside.get() : nullptr;
    const OffCanvas<Mask> *now = after ? after->outside.get() : nullptr;
    if (was == now) {
      return;
    }
    const std::string mout = mask_outside_key(key);
    out.push_back({mout, now ? after : nullptr,
                   now ? mask_delta(was ? &was->pixels : nullptr, now->pixels) : std::vector<MaskTileChange>{}});
  };
  for (const Layer &l : to.layers) {
    const Layer *old = previous_layer(from, l.id);
    consider(l.id, old && old->mask ? &*old->mask : nullptr, l.mask ? &*l.mask : nullptr);
    const LayerMask *was = old && old->smart && old->smart->mask ? &*old->smart->mask : nullptr;
    const LayerMask *now = l.smart && l.smart->mask ? &*l.smart->mask : nullptr;
    if (was || now) {
      consider(filter_mask_key(l.id), was, now);
    }
  }
  for (const AlphaChannel &ch : to.channels) {
    const int prev = find_channel(from, ch.id);
    consider(channel_key(ch.id), prev >= 0 ? &from.channels[static_cast<std::size_t>(prev)].mask : nullptr, &ch.mask);
  }
  return out;
}

Json rect_json(const IRect &rect) {
  if (rect.empty()) {
    return Json{{"x", 0}, {"y", 0}, {"w", 0}, {"h", 0}};
  }
  return Json{{"x", rect.x}, {"y", rect.y}, {"w", rect.w}, {"h", rect.h}};
}

std::array<std::uint8_t, 4> artboard_fill(const Artboard &a) {
  switch (a.background) {
  case ArtboardBackground::White:
    return {255, 255, 255, 255};
  case ArtboardBackground::Black:
    return {0, 0, 0, 255};
  case ArtboardBackground::Transparent:
    return {0, 0, 0, 0};
  case ArtboardBackground::Custom:
    break;
  }
  return {a.color[0], a.color[1], a.color[2], 255};
}

namespace {

const char *const kArtboardBackgrounds[] = {"white", "black", "transparent", "custom"};

}

Json artboard_json(const Artboard &a) {
  Json out{{"rect", rect_json(a.rect)},
           {"background", kArtboardBackgrounds[static_cast<int>(a.background) - 1]},
           {"color", Json::array({a.color[0], a.color[1], a.color[2]})}};
  if (!a.preset.empty()) {
    out["preset"] = a.preset;
  }
  return out;
}

Artboard parse_artboard(const Json &value, const Artboard &base) {
  if (!value.is_object()) {
    fail(StatusCode::InvalidArgument, "artboard must be an object");
  }
  Artboard a = base;
  if (has_field(value, "rect")) {
    const Json &r = value["rect"];
    if (!r.is_object()) {
      fail(StatusCode::InvalidArgument, "artboard.rect must be {x, y, w, h}");
    }
    const std::int64_t lim = 2LL * kMaxCanvas;
    a.rect = IRect{static_cast<int>(get_int_in(r, "x", -lim, lim)), static_cast<int>(get_int_in(r, "y", -lim, lim)),
                   static_cast<int>(get_int_in(r, "w", 1, kMaxCanvas)),
                   static_cast<int>(get_int_in(r, "h", 1, kMaxCanvas))};
  }
  if (has_field(value, "background")) {
    const std::string bg = get_string(value, "background");
    bool found = false;
    for (int k = 0; k < 4; ++k) {
      if (bg == kArtboardBackgrounds[k]) {
        a.background = static_cast<ArtboardBackground>(k + 1);
        found = true;
      }
    }
    if (!found) {
      fail(StatusCode::InvalidArgument, "artboard.background must be white, black, transparent or custom");
    }
  }
  if (has_field(value, "color")) {
    const Rgba8 c = parse_color(value["color"], 3, "artboard.color");
    a.color = {c[0], c[1], c[2]};
  }
  if (has_field(value, "preset")) {
    a.preset = get_string(value, "preset");
  }
  if (a.rect.empty()) {
    fail(StatusCode::InvalidArgument, "artboard.rect is required");
  }
  return a;
}

std::vector<IRect> artboard_rects(const DocState &state) {
  std::vector<IRect> out;
  for (const Layer &l : state.layers) {
    if (l.artboard) {
      out.push_back(l.artboard->rect);
    }
  }
  return out;
}

namespace {

Json layer_json(const DocState &state, std::size_t i) {
  const Layer &layer = state.layers[i];
  Json out{{"id", layer.id},
           {"kind", layer.group        ? "group"
                    : layer.text       ? "text"
                    : layer.adjust     ? "adjustment"
                    : layer.shape      ? "shape"
                    : layer.fill_layer ? "fill"
                    : layer.smart      ? "smart"
                                       : "raster"},
           {"parent_id", layer.parent.empty() ? Json(nullptr) : Json(layer.parent)},
           {"name", layer.name},
           {"visible", layer.visible},
           {"opacity", layer.opacity},
           {"blend_mode", layer.group && layer.pass_through ? "pass-through" : blend_mode_name(layer.blend)},
           {"generation", layer.generation},
           {"content", layer.content},
           {"bounds", rect_json(layer.group ? subtree_bounds(state, i) : layer.raster.bounds())}};
  if (layer.text) {
    out["text"] = *layer.text;
  }
  if (layer.adjust) {
    out["adjustment"] = adjust_json(*layer.adjust);
  }
  out["fill"] = layer.fill;
  if (!layer.blend_if.is_default()) {
    out["blend_if"] = blend_if_json(layer.blend_if);
  }
  if (!layer.link.empty()) {
    out["link"] = layer.link;
  }
  if (layer.color_label != 0) {
    out["color_label"] = layer_color_name(layer.color_label);
  }
  if (layer.fx_hidden) {
    out["effects_hidden"] = true;
  }
  if (layer.clipped) {
    out["clipped"] = true;
  }
  if (layer.knockout != kKnockoutNone) {
    out["knockout"] = knockout_name(layer.knockout);
  }
  if (layer.background) {
    out["background"] = true;
  }
  if (layer.artboard) {
    out["artboard"] = artboard_json(*layer.artboard);
  }
  out["locks"] = Json{{"transparent", (layer.locks & kLockTransparent) != 0},
                      {"pixels", (layer.locks & kLockPixels) != 0},
                      {"position", (layer.locks & kLockPosition) != 0},
                      {"all", (layer.locks & kLockAll) != 0}};
  if (layer.shape) {
    out["shape"] = shape_json(*layer.shape);
  }
  if (layer.fill_layer) {
    out["fill_layer"] = fill_layer_json(*layer.fill_layer);
  }
  if (layer.outside) {
    out["outside"] = rect_json(layer.outside->frame);
    out["content_bounds"] = rect_json(content_bounds(layer.raster, layer.outside));
  }
  if (layer.group) {
    IRect full;
    bool hidden = false;
    for (std::size_t j = subtree_start(state, i); j < i; ++j) {
      const Layer &child = state.layers[j];
      if (!child.group) {
        full = unite(full, content_bounds(child.raster, child.outside));
        hidden = hidden || child.outside;
      }
    }
    if (hidden) {
      out["content_bounds"] = rect_json(full);
    }
  }
  if (layer.smart) {
    Json filters = Json::array();
    for (const SmartFilter &f : layer.smart->filters) {
      filters.push_back(
          {{"args", f.args->json}, {"enabled", f.enabled}, {"blend", blend_mode_name(f.blend)}, {"opacity", f.opacity}});
    }
    out["smart"] =
        Json{{"w", layer.smart->source.width()},
             {"h", layer.smart->source.height()},
             {"matrix", std::vector<double>(std::begin(layer.smart->matrix.m), std::end(layer.smart->matrix.m))},
             {"version", layer.smart_version},
             {"filters", std::move(filters)}};
    if (const std::optional<LayerMask> &m = layer.smart->mask) {
      out["smart"]["mask"] = Json{{"enabled", m->enabled},
                                  {"linked", m->linked},
                                  {"default", m->value},
                                  {"generation", m->generation},
                                  {"stored", rect_json(stored_bounds(*m->grid))}};
    }
    if (const SmartFile *f = layer.smart->file.get()) {
      out["smart"]["file"] = Json{{"id", f->id},
                                  {"name", f->name},
                                  {"type", f->type},
                                  {"sha256", to_hex(f->digest)},
                                  {"size", f->data ? f->data->size() : 0}};
      if (!f->data) {
        out["smart"]["file"]["linked"] = true;
      }
    }
  }
  if (layer.style) {
    out["style"] = style_json(*layer.style);
  }
  if (layer.vmask) {
    out["vector_mask"] = vector_mask_json(*layer.vmask);
  }
  if (layer.psd_kept) {
    out["psd_kept"] = layer_kept_json(*layer.psd_kept);
  }
  if (const std::optional<LayerMask> shown = display_mask(layer)) {
    out["display_mask"] = Json{{"enabled", shown->enabled},
                               {"default", shown->value},
                               {"generation", display_mask_generation(layer)},
                               {"stored", rect_json(stored_bounds(*shown->grid))}};
  }
  if (const LayerMask *mask = mask_of(layer)) {
    out["mask"] = Json{{"enabled", mask->enabled},       {"default", mask->value},
                       {"generation", mask->generation}, {"stored", rect_json(stored_bounds(*mask->grid))},
                       {"density", mask->density},       {"feather", mask->feather},
                       {"linked", mask->linked}};
    if (mask->outside) {
      out["mask"]["outside"] = rect_json(mask->outside->frame);
    }
  }
  return out;
}

}

Json precision_json(const std::vector<PrecisionNote> &notes) {
  Json out = Json::array();
  for (const PrecisionNote &n : notes) {
    out.push_back(Json{{"op", n.op}, {"when", n.when}, {"loss", n.loss}});
  }
  return out;
}

std::vector<PrecisionNote> precision_from_json(const Json &notes) {
  std::vector<PrecisionNote> out;
  if (!notes.is_array()) {
    return out;
  }
  for (const Json &n : notes) {
    if (n.is_object() && n.contains("op") && n["op"].is_string() && n.contains("loss") && n["loss"].is_string()) {
      const auto when = n.find("when");
      merge_precision(out, {PrecisionNote{n["op"].get<std::string>(),
                                          when != n.end() && when->is_string() ? when->get<std::string>() : "",
                                          n["loss"].get<std::string>()}});
    }
  }
  return out;
}

void merge_precision(std::vector<PrecisionNote> &into, const std::vector<PrecisionNote> &notes) {
  for (const PrecisionNote &n : notes) {
    const bool known = std::any_of(into.begin(), into.end(),
                                   [&](const PrecisionNote &k) { return k.op == n.op && k.loss == n.loss; });
    if (!known) {
      into.push_back(n);
    }
  }
}

std::vector<PrecisionNote> precision_through(const Document &doc, std::size_t steps) {
  std::vector<PrecisionNote> out = doc.base_precision;
  for (std::size_t i = 0; i < steps && i < doc.history.size(); ++i) {
    merge_precision(out, doc.history[i].precision);
  }
  return out;
}

Json nodes_json(const DocState &state) {
  Json nodes = Json::array();
  for (std::size_t i = 0; i < state.layers.size(); ++i) {
    nodes.push_back(layer_json(state, i));
  }
  return nodes;
}

Json snapshot_json(const Document &doc) {
  Json nodes = nodes_json(doc.state);
  const bool srgb = is_srgb(doc.state.profile.get());
  Json out{{"schema_version", "1.0"},
              {"document_id", doc.id},
              {"name", doc.name},
              {"revision", doc.revision},
              {"width", doc.state.width},
              {"height", doc.state.height},
              {"working_color_space", srgb ? "srgb" : "profile"},
              {"color",
               {{"transfer", srgb ? "srgb" : "icc"},
                {"alpha_mode", "straight"},
                {"pixel_format", doc.state.depth == 16 ? "rgba16" : "rgba8"},
                {"blend_space", srgb ? "srgb-nonlinear" : "document-nonlinear"},
                {"profile", profile_json(doc.state.profile.get())}}},
              {"nodes", std::move(nodes)},
              {"selection", selection_json(doc.state)},
              {"channels", channels_json(doc.state)},
              {"paths", snapshot_paths_json(doc.state)},
              {"comps", doc.state.comps},
              {"annotations", doc.state.annotations},
              {"global_light", {{"angle", doc.state.light_angle}, {"altitude", doc.state.light_altitude}}},
              {"guides", guides_json(doc.state.guides)},
              {"info", doc.state.info},
              {"bit_depth", doc.state.depth},
              {"color_mode", color_mode_name(doc.state)},
              {"palette", palette_json(doc.state)},
              {"duotone", duotone_json(doc.state)},
              {"can_reselect", doc.state.last_selection != nullptr}};
  if (doc.state.psd_kept) {
    out["psd_kept"] = doc_kept_json(*doc.state.psd_kept);
  }
  return out;
}

namespace {

const char *const kLayerColors[] = {"none", "red", "orange", "yellow", "green", "blue", "violet", "gray"};

}

const char *layer_color_name(std::uint8_t label) { return label < 8 ? kLayerColors[label] : "none"; }

const char *knockout_name(std::uint8_t knockout) {
  return knockout == kKnockoutDeep ? "deep" : knockout == kKnockoutShallow ? "shallow" : "none";
}

std::uint8_t knockout_from_name(const std::string &name) {
  return name == "deep" ? kKnockoutDeep : name == "shallow" ? kKnockoutShallow : kKnockoutNone;
}

bool parse_layer_color(const std::string &name, std::uint8_t &label) {
  for (std::uint8_t i = 0; i < 8; ++i) {
    if (name == kLayerColors[i]) {
      label = i;
      return true;
    }
  }
  return false;
}

namespace {

const char *const kInfoText[] = {"title", "author", "description", "copyright_notice", "copyright_url"};

std::string xml_escape(const std::string &s) {
  std::string out;
  for (char c : s) {
    switch (c) {
    case '&':
      out += "&amp;";
      break;
    case '<':
      out += "&lt;";
      break;
    case '>':
      out += "&gt;";
      break;
    case '"':
      out += "&quot;";
      break;
    default:
      out += c;
    }
  }
  return out;
}

std::string xml_unescape(const std::string &s) {
  std::string out;
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (s[i] != '&') {
      out += s[i];
      continue;
    }
    static const std::pair<const char *, char> kEntities[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
    bool hit = false;
    for (const auto &e : kEntities) {
      const std::size_t n = std::strlen(e.first);
      if (s.compare(i, n, e.first) == 0) {
        out += e.second;
        i += n - 1;
        hit = true;
        break;
      }
    }
    if (!hit) {
      out += s[i];
    }
  }
  return out;
}

std::vector<std::string> xmp_items(const std::string &xmp, const std::string &tag) {
  std::vector<std::string> out;
  const std::size_t open = xmp.find("<" + tag + ">");
  if (open == std::string::npos) {
    return out;
  }
  const std::size_t close = xmp.find("</" + tag + ">", open);
  std::size_t at = open;
  while (true) {
    const std::size_t li = xmp.find("<rdf:li", at);
    if (li == std::string::npos || li > close) {
      break;
    }
    const std::size_t start = xmp.find('>', li);
    const std::size_t end = xmp.find("</rdf:li>", start);
    if (start == std::string::npos || end == std::string::npos || end > close) {
      break;
    }
    out.push_back(xml_unescape(xmp.substr(start + 1, end - start - 1)));
    at = end;
  }
  return out;
}

std::string xmp_simple(const std::string &xmp, const std::string &tag) {
  const std::size_t open = xmp.find("<" + tag + ">");
  if (open == std::string::npos) {
    const std::size_t attr = xmp.find(tag + "=\"");
    if (attr == std::string::npos) {
      return "";
    }
    const std::size_t start = attr + tag.size() + 2;
    const std::size_t end = xmp.find('"', start);
    return end == std::string::npos ? "" : xml_unescape(xmp.substr(start, end - start));
  }
  const std::size_t start = open + tag.size() + 2;
  const std::size_t end = xmp.find("</" + tag + ">", start);
  return end == std::string::npos ? "" : xml_unescape(xmp.substr(start, end - start));
}

}

Json parse_doc_info(const Json &value) {
  if (!value.is_object()) {
    fail(StatusCode::InvalidArgument, "info must be an object");
  }
  Json out = Json::object();
  for (const char *key : kInfoText) {
    if (value.contains(key)) {
      if (!value[key].is_string() || value[key].get<std::string>().size() > 4096) {
        fail(StatusCode::InvalidArgument, std::string("info.") + key + " must be a string of at most 4096 bytes");
      }
      if (!value[key].get<std::string>().empty()) {
        out[key] = value[key];
      }
    }
  }
  if (value.contains("keywords")) {
    const Json &k = value["keywords"];
    if (!k.is_array() || k.size() > 256) {
      fail(StatusCode::InvalidArgument, "info.keywords must be a list of at most 256 strings");
    }
    Json list = Json::array();
    for (const Json &w : k) {
      if (!w.is_string() || w.get<std::string>().size() > 256) {
        fail(StatusCode::InvalidArgument, "info.keywords must be strings of at most 256 bytes");
      }
      if (!w.get<std::string>().empty()) {
        list.push_back(w);
      }
    }
    if (!list.empty()) {
      out["keywords"] = list;
    }
  }
  if (value.contains("copyright_status")) {
    const std::string s = value["copyright_status"].is_string() ? value["copyright_status"].get<std::string>() : "";
    if (s != "unknown" && s != "copyrighted" && s != "public") {
      fail(StatusCode::InvalidArgument, "info.copyright_status must be unknown, copyrighted or public");
    }
    if (s != "unknown") {
      out["copyright_status"] = s;
    }
  }
  return out;
}

std::string info_xmp(const Json &info) {
  auto text = [&](const char *key) { return info.contains(key) ? xml_escape(info[key].get<std::string>()) : std::string(); };
  std::string x = "<?xpacket begin=\"\xEF\xBB\xBF\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n"
                  "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
                  "<rdf:Description rdf:about=\"\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
                  "xmlns:xmpRights=\"http://ns.adobe.com/xap/1.0/rights/\" xmlns:photoshop=\"http://ns.adobe.com/photoshop/1.0/\"";
  if (info.contains("copyright_status")) {
    x += std::string(" xmpRights:Marked=\"") + (info["copyright_status"] == "copyrighted" ? "True" : "False") + "\"";
  }
  if (info.contains("copyright_url")) {
    x += " xmpRights:WebStatement=\"" + text("copyright_url") + "\"";
  }
  x += ">";
  if (info.contains("title")) {
    x += "<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">" + text("title") + "</rdf:li></rdf:Alt></dc:title>";
  }
  if (info.contains("author")) {
    x += "<dc:creator><rdf:Seq><rdf:li>" + text("author") + "</rdf:li></rdf:Seq></dc:creator>";
  }
  if (info.contains("description")) {
    x += "<dc:description><rdf:Alt><rdf:li xml:lang=\"x-default\">" + text("description") + "</rdf:li></rdf:Alt></dc:description>";
  }
  if (info.contains("keywords")) {
    x += "<dc:subject><rdf:Bag>";
    for (const Json &w : info["keywords"]) {
      x += "<rdf:li>" + xml_escape(w.get<std::string>()) + "</rdf:li>";
    }
    x += "</rdf:Bag></dc:subject>";
  }
  if (info.contains("copyright_notice")) {
    x += "<dc:rights><rdf:Alt><rdf:li xml:lang=\"x-default\">" + text("copyright_notice") + "</rdf:li></rdf:Alt></dc:rights>";
  }
  x += "</rdf:Description></rdf:RDF></x:xmpmeta>\n<?xpacket end=\"w\"?>";
  return x;
}

Json info_from_xmp(const std::string &xmp) {
  Json out = Json::object();
  auto first = [&](const std::string &tag) {
    const std::vector<std::string> items = xmp_items(xmp, tag);
    return items.empty() ? std::string() : items.front();
  };
  if (std::string v = first("dc:title"); !v.empty()) {
    out["title"] = v;
  }
  if (std::string v = first("dc:creator"); !v.empty()) {
    out["author"] = v;
  }
  if (std::string v = first("dc:description"); !v.empty()) {
    out["description"] = v;
  }
  if (std::string v = first("dc:rights"); !v.empty()) {
    out["copyright_notice"] = v;
  }
  const std::vector<std::string> keywords = xmp_items(xmp, "dc:subject");
  if (!keywords.empty()) {
    out["keywords"] = keywords;
  }
  const std::string marked = xmp_simple(xmp, "xmpRights:Marked");
  if (marked == "True") {
    out["copyright_status"] = "copyrighted";
  } else if (marked == "False") {
    out["copyright_status"] = "public";
  }
  if (std::string v = xmp_simple(xmp, "xmpRights:WebStatement"); !v.empty()) {
    out["copyright_url"] = v;
  }
  return out;
}

std::string color_mode_name(const DocState &state) {
  if (!state.duotone.empty()) {
    return "duotone";
  }
  if (state.bitmap) {
    return "bitmap";
  }
  return state.gray ? "gray" : state.palette.empty() ? "rgb" : "indexed";
}

Json duotone_json(const DocState &state) {
  if (state.duotone.empty()) {
    return nullptr;
  }
  return Json{{"inks", duotone_inks_json(state.duotone)},
              {"stops", state.duotone_map ? color_stops_json(state.duotone_map->gradient_stops) : Json::array()}};
}

Json palette_json(const DocState &state) {
  Json out = Json::array();
  for (const PaletteColor &p : state.palette) {
    out.push_back(Json::array({p[0], p[1], p[2]}));
  }
  return out;
}

Json channels_json(const DocState &state) {
  Json out = Json::array();
  for (const AlphaChannel &ch : state.channels) {
    out.push_back(Json{{"id", ch.id},
                       {"name", ch.name},
                       {"default", ch.mask.value},
                       {"generation", ch.mask.generation},
                       {"stored", rect_json(stored_bounds(*ch.mask.grid))},
                       {"quick_mask", ch.id == kQuickMaskId},
                       {"color", {ch.color[0], ch.color[1], ch.color[2]}},
                       {"opacity", ch.opacity},
                       {"selected_areas", ch.selected_areas}});
  }
  return out;
}

Json guides_json(const Guides &guides) { return Json{{"h", guides.h}, {"v", guides.v}}; }

Guides parse_guides(const Json &value) {
  if (!value.is_object()) {
    fail(StatusCode::InvalidArgument, "guides must be {h: [y...], v: [x...]}");
  }
  Guides out;
  for (const char *axis : {"h", "v"}) {
    const Json &list = value.contains(axis) ? value.at(axis) : Json::array();
    if (!list.is_array() || list.size() > 1000) {
      fail(StatusCode::InvalidArgument, std::string("guides.") + axis + " must be an array of at most 1000 positions");
    }
    std::vector<double> &dst = axis[0] == 'h' ? out.h : out.v;
    for (const Json &p : list) {
      double v = as_number(p, axis);
      if (!std::isfinite(v) || std::abs(v) > static_cast<double>(1 << 20)) {
        fail(StatusCode::InvalidArgument, std::string("guides.") + axis + " positions must be finite and within 2^20");
      }
      dst.push_back(std::round(v * 100.0) / 100.0);
    }
  }
  return out;
}

Json paths_json(const DocState &state) {
  Json out = Json::array();
  for (const PathItem &p : state.paths) {
    out.push_back(Json{{"id", p.id}, {"name", p.name}, {"subpaths", p.subpaths}});
  }
  return out;
}

Json snapshot_paths_json(const DocState &state) {
  Json out = paths_json(state);
  for (const Layer &l : state.layers) {
    if (l.vmask) {
      out.push_back(Json{{"id", vector_mask_path_id(l.id)},
                         {"name", l.name + " Vector Mask"},
                         {"subpaths", l.vmask->subpaths},
                         {"vector_mask", l.id}});
    }
    if (l.text && l.text->contains("path")) {
      out.push_back(Json{{"id", type_path_id(l.id)},
                         {"name", l.name + " Type Path"},
                         {"subpaths", (*l.text)["path"]["subpaths"]},
                         {"type_path", l.id}});
    }
  }
  return out;
}

int find_path(const DocState &state, const std::string &id) {
  for (std::size_t i = 0; i < state.paths.size(); ++i) {
    if (state.paths[i].id == id) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

int find_channel(const DocState &state, const std::string &id) {
  for (std::size_t i = 0; i < state.channels.size(); ++i) {
    if (state.channels[i].id == id) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

Json selection_json(const DocState &state) {
  if (!state.selection) {
    return nullptr;
  }
  return Json{{"bounds", rect_json(state.selection->bounds())}, {"generation", state.selection_generation}};
}

Json affected_json(const Affected &affected) {
  Json rects = Json::array();
  for (const auto &r : affected.rects) {
    rects.push_back(
        Json{{"layer_id", r.first}, {"x", r.second.x}, {"y", r.second.y}, {"w", r.second.w}, {"h", r.second.h}});
  }
  for (const auto &r : affected.mask_rects) {
    rects.push_back(Json{{"layer_id", r.first},
                         {"channel", "mask"},
                         {"x", r.second.x},
                         {"y", r.second.y},
                         {"w", r.second.w},
                         {"h", r.second.h}});
  }
  for (const auto &[id, channel, r] : affected.effect_rects) {
    rects.push_back(Json{{"layer_id", id}, {"channel", channel}, {"x", r.x}, {"y", r.y}, {"w", r.w}, {"h", r.h}});
  }
  Json channel_rects = Json::array();
  for (const auto &[id, r] : affected.channel_rects) {
    channel_rects.push_back(Json{{"channel_id", id}, {"x", r.x}, {"y", r.y}, {"w", r.w}, {"h", r.h}});
  }
  return Json{{"objects", affected.objects},   {"created", affected.created},
              {"deleted", affected.deleted},   {"structure", affected.structure},
              {"rects", std::move(rects)},     {"selection", affected.selection},
              {"channels", affected.channels}, {"channel_rects", std::move(channel_rects)},
              {"paths", affected.paths}};
}

}
