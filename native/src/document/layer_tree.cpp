#include "editor/document/layer_tree.hpp"

#include "editor/operators/adjust/adjust.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/style/layer_style.hpp"

#include <algorithm>
#include <map>

namespace editor {

LayerIndex index_layers(const DocState &state) {
  LayerIndex out;
  for (std::size_t i = 0; i < state.layers.size(); ++i) {
    out[state.layers[i].id] = i;
  }
  return out;
}

bool has_ancestor(const DocState &state, const LayerIndex &index, std::size_t i, const std::string &ancestor) {
  std::string p = state.layers[i].parent;
  for (std::size_t guard = 0; !p.empty() && guard <= state.layers.size(); ++guard) {
    if (p == ancestor) {
      return true;
    }
    auto it = index.find(p);
    if (it == index.end()) {
      return false;
    }
    p = state.layers[it->second].parent;
  }
  return false;
}

std::size_t subtree_start(const DocState &state, std::size_t i) {
  if (!state.layers[i].group) {
    return i;
  }
  const LayerIndex index = index_layers(state);
  std::size_t j = i;
  while (j > 0 && has_ancestor(state, index, j - 1, state.layers[i].id)) {
    --j;
  }
  return j;
}

std::string parent_for_insert(const DocState &state, std::size_t position) {
  if (position == 0 || position > state.layers.size()) {
    return position == 0 ? std::string() : (state.layers.empty() ? std::string() : state.layers.back().parent);
  }
  return state.layers[position - 1].parent;
}

std::size_t sibling_position(const DocState &state, const std::string &parent, std::size_t index) {
  std::vector<std::size_t> siblings;
  for (std::size_t i = 0; i < state.layers.size(); ++i) {
    if (state.layers[i].parent == parent) {
      siblings.push_back(i);
    }
  }
  if (index < siblings.size()) {
    return subtree_start(state, siblings[index]);
  }
  if (parent.empty()) {
    return state.layers.size();
  }
  const LayerIndex lookup = index_layers(state);
  auto it = lookup.find(parent);
  return it == lookup.end() ? state.layers.size() : it->second;
}

std::size_t move_subtree(DocState &state, std::size_t i, const std::string &parent, std::size_t index) {
  const std::size_t start = subtree_start(state, i);
  std::vector<Layer> moving(std::make_move_iterator(state.layers.begin() + static_cast<std::ptrdiff_t>(start)),
                            std::make_move_iterator(state.layers.begin() + static_cast<std::ptrdiff_t>(i) + 1));
  state.layers.erase(state.layers.begin() + static_cast<std::ptrdiff_t>(start),
                     state.layers.begin() + static_cast<std::ptrdiff_t>(i) + 1);
  moving.back().parent = parent;
  const std::size_t at = sibling_position(state, parent, index);
  const std::size_t count = moving.size();
  state.layers.insert(state.layers.begin() + static_cast<std::ptrdiff_t>(at), std::make_move_iterator(moving.begin()),
                      std::make_move_iterator(moving.end()));
  return at + count - 1;
}

bool effectively_visible(const DocState &state, const LayerIndex &index, std::size_t i) {
  const Layer *l = &state.layers[i];
  for (std::size_t guard = 0; guard <= state.layers.size(); ++guard) {
    if (!l->visible || l->opacity <= 0.0) {
      return false;
    }
    if (l->parent.empty()) {
      return true;
    }
    auto it = index.find(l->parent);
    if (it == index.end()) {
      return true;
    }
    l = &state.layers[it->second];
  }
  return true;
}

IRect subtree_bounds(const DocState &state, std::size_t i) {
  IRect out;
  for (std::size_t j = subtree_start(state, i); j <= i; ++j) {
    if (!state.layers[j].group) {
      out = unite(out, state.layers[j].raster.bounds());
    }
  }
  return out;
}

std::string check_tree(const DocState &state) {
  const LayerIndex index = index_layers(state);
  for (std::size_t i = 0; i < state.layers.size(); ++i) {
    const Layer &l = state.layers[i];
    if (!l.parent.empty()) {
      auto it = index.find(l.parent);
      if (it == index.end() || !state.layers[it->second].group) {
        return "layer " + l.id + " has a parent that is not a group";
      }
      if (it->second <= i) {
        return "layer " + l.id + " is not below its group";
      }
    }
    if (l.artboard && (!l.group || !l.parent.empty())) {
      return "artboard " + l.id + " is not a top-level group";
    }
    if (!l.group) {
      continue;
    }
    const std::size_t start = subtree_start(state, i);
    for (std::size_t j = 0; j < state.layers.size(); ++j) {
      const bool inside = j >= start && j < i;
      if (inside != has_ancestor(state, index, j, l.id)) {
        return "group " + l.id + " is not contiguous";
      }
    }
  }
  return "";
}

namespace {

std::vector<CompositeLayer> layer_program(const DocState &state);

}

std::vector<CompositeLayer> composite_program(const DocState &state) {
  std::vector<CompositeLayer> out = layer_program(state);
  if (state.gray) {
    CompositeLayer g;
    g.op = CompositeOp::Adjust;
    g.adjust = &grayscale_mixer();
    g.index = state.layers.size();
    out.push_back(g);
    if (state.duotone_map) {
      g.adjust = state.duotone_map.get();
      out.push_back(g);
    }
  }
  return out;
}

namespace {

std::vector<CompositeLayer> layer_program(const DocState &state) {
  const LayerIndex index = index_layers(state);
  std::map<std::size_t, std::vector<std::size_t>> begins;
  for (std::size_t i = 0; i < state.layers.size(); ++i) {
    if (state.layers[i].group) {
      begins[subtree_start(state, i)].push_back(i);
    }
  }
  for (auto &kv : begins) {
    std::sort(kv.second.begin(), kv.second.end(), std::greater<std::size_t>());
  }
  const std::size_t none = static_cast<std::size_t>(-1);
  std::vector<std::size_t> base_of(state.layers.size(), none);
  std::vector<std::size_t> run_end(state.layers.size(), none);
  {
    std::map<std::string, std::vector<std::size_t>> siblings;
    for (std::size_t i = 0; i < state.layers.size(); ++i) {
      siblings[state.layers[i].parent].push_back(i);
    }
    for (const auto &kv : siblings) {
      const std::vector<std::size_t> &s = kv.second;
      for (std::size_t p = 0; p < s.size(); ++p) {
        if (state.layers[s[p]].clipped) {
          continue;
        }
        std::size_t q = p + 1;
        while (q < s.size() && state.layers[s[q]].clipped) {
          base_of[s[q]] = s[p];
          ++q;
        }
        if (q > p + 1) {
          run_end[s[p]] = s[q - 1];
        }
      }
    }
  }
  auto drawn = [&](std::size_t i) {
    if (!effectively_visible(state, index, i)) {
      return false;
    }
    std::size_t a = i;
    for (std::size_t guard = 0; guard <= state.layers.size(); ++guard) {
      if (base_of[a] != none && !effectively_visible(state, index, base_of[a])) {
        return false;
      }
      const auto it = index.find(state.layers[a].parent);
      if (state.layers[a].parent.empty() || it == index.end()) {
        return true;
      }
      a = it->second;
    }
    return true;
  };
  auto pass_base = [&](std::size_t g) {
    const Layer &l = state.layers[g];
    return l.group && l.pass_through && !l.artboard && run_end[g] != none;
  };
  std::vector<std::size_t> children_from(state.layers.size(), none);
  std::map<std::size_t, std::size_t> clip_starts;
  std::map<std::size_t, std::size_t> clip_ends;
  for (std::size_t b = 0; b < state.layers.size(); ++b) {
    if (run_end[b] != none && drawn(b)) {
      clip_starts[state.layers[b].group ? subtree_start(state, b) : b] = b;
      clip_ends[run_end[b]] = b;
    }
  }
  // Knockout (native.md §6.118). A knockout layer or group is drawn isolated and its End replaces the backdrop by
  // the knockout target K: shallow knocks out to the start of its parent group, deep to the start of the nearest
  // isolated ancestor; at the top level both knock out to the Background layer, or to transparency without one.
  // A target that is not transparent is a Mark entry right after the group's Begin (or after the Background).
  // Clipped layers, clipping bases, adjustment layers and children of pass-through clipping bases keep no
  // knockout.
  const std::size_t background =
      !state.layers.empty() && state.layers.front().background && state.layers.front().parent.empty() &&
              !state.layers.front().group && !state.layers.front().adjust && drawn(0)
          ? 0
          : none;
  std::vector<bool> knocks(state.layers.size(), false);
  for (std::size_t i = 0; i < state.layers.size(); ++i) {
    const Layer &l = state.layers[i];
    knocks[i] = l.knockout != kKnockoutNone && !l.adjust && !l.artboard && base_of[i] == none && run_end[i] == none &&
                drawn(i);
  }
  // Anything inside a pass-through clipping base keeps no knockout, however deep (before any target is chosen,
  // since a knockout group's Begin is isolated).
  for (std::size_t i = 0; i < state.layers.size(); ++i) {
    for (auto it = index.find(state.layers[i].parent); knocks[i] && it != index.end();
         it = index.find(state.layers[it->second].parent)) {
      knocks[i] = !pass_base(it->second);
    }
  }
  auto isolated_begin = [&](std::size_t g) {
    const Layer &l = state.layers[g];
    return !l.pass_through || run_end[g] != none || base_of[g] != none || knocks[g];
  };
  auto board_filled = [&](std::size_t g) {
    const std::optional<Artboard> &board = state.layers[g].artboard;
    return board && artboard_fill(*board)[3] != 0;
  };
  // The target of each knockout entry: a layer index whose Mark holds it, or none for transparent.
  std::vector<std::size_t> target(state.layers.size(), none);
  std::map<std::size_t, std::int32_t> mark_slot;
  for (std::size_t i = 0; i < state.layers.size(); ++i) {
    if (!knocks[i]) {
      continue;
    }
    std::size_t at = none;
    bool top = true;
    for (auto it = index.find(state.layers[i].parent); it != index.end(); it = index.find(state.layers[it->second].parent)) {
      const std::size_t g = it->second;
      if (isolated_begin(g) || state.layers[i].knockout == kKnockoutShallow) {
        at = isolated_begin(g) && !board_filled(g) ? none : g;
        top = false;
        break;
      }
    }
    if (top) {
      at = background;
    }
    target[i] = at;
    if (at != none && mark_slot.find(at) == mark_slot.end()) {
      const std::int32_t slot = static_cast<std::int32_t>(mark_slot.size());
      mark_slot[at] = slot;
    }
  }
  // The GPU compositor keeps kKnockoutMarks marks per pixel (KNOCKOUT_MARKS in the page); past that the target
  // becomes transparent on both sides.
  constexpr std::int32_t kKnockoutMarks = 4;
  auto mark_after = [&](std::vector<CompositeLayer> &list, std::size_t at) {
    if (const auto it = mark_slot.find(at); it != mark_slot.end() && it->second < kKnockoutMarks) {
      CompositeLayer m;
      m.op = CompositeOp::Mark;
      m.mark = it->second;
      m.index = at;
      list.push_back(m);
    }
  };
  auto knock_end = [&](CompositeLayer &e, std::size_t i) {
    const Layer &l = state.layers[i];
    e.knockout = true;
    e.isolated = true;
    e.atop = false;
    e.blend_if = nullptr;
    e.opacity = static_cast<float>(l.opacity);
    e.fill = static_cast<float>(l.fill);
    e.mode = l.group && l.pass_through ? BlendMode::Normal : l.blend;
    const std::int32_t slot = target[i] == none ? -1 : mark_slot.at(target[i]);
    e.mark = slot < kKnockoutMarks ? slot : -1;
  };
  std::vector<CompositeLayer> out;
  for (std::size_t i = 0; i < state.layers.size(); ++i) {
    const auto clip_start = clip_starts.find(i);
    bool clip_begun = false;
    auto begin_clip = [&]() {
      if (clip_start == clip_starts.end() || clip_begun) {
        return;
      }
      clip_begun = true;
      CompositeLayer b;
      b.op = CompositeOp::Begin;
      b.isolated = !state.layers[clip_start->second].adjust && !pass_base(clip_start->second);
      b.index = clip_start->second;
      out.push_back(b);
    };
    if (auto it = begins.find(i); it != begins.end()) {
      for (std::size_t g : it->second) {
        if (clip_start != clip_starts.end() && g <= clip_start->second) {
          begin_clip();
        }
        if (drawn(g) && pass_base(g)) {
          children_from[g] = out.size();
        } else if (drawn(g)) {
          CompositeLayer b;
          b.op = CompositeOp::Begin;
          b.isolated = !state.layers[g].pass_through || run_end[g] != none || base_of[g] != none;
          b.index = g;
          b.isolated = b.isolated || knocks[g];
          if (const std::optional<Artboard> &board = state.layers[g].artboard) {
            b.board = true;
            b.clip = board->rect;
            b.board_fill = artboard_fill(*board);
          }
          out.push_back(b);
          mark_after(out, g);
        }
      }
    }
    begin_clip();
    const std::size_t entries_from = out.size();
    auto close_clip = [&]() {
      const auto end = clip_ends.find(i);
      if (end == clip_ends.end()) {
        return;
      }
      const Layer &base = state.layers[end->second];
      CompositeLayer e;
      e.op = CompositeOp::End;
      e.isolated = true;
      e.opacity = static_cast<float>(base.opacity);
      e.mode = base.blend;
      e.index = end->second;
      if (!base.blend_if.is_default()) {
        e.blend_if = &base.blend_if;
      }
      if (base.adjust) {
        e.isolated = false;
        e.keep_alpha = true;
        if (const std::optional<LayerMask> m = effective_mask(base)) {
          e.mask = m->grid.get();
          e.mask_value = m->value;
        }
      }
      out.push_back(e);
    };
    const Layer &l = state.layers[i];
    const bool clipped = base_of[i] != none;
    if (!drawn(i)) {
      close_clip();
      continue;
    }
    const bool base = run_end[i] != none;
    if (l.group && pass_base(i) && children_from[i] != none) {
      const std::vector<CompositeLayer> children(out.begin() + static_cast<std::ptrdiff_t>(children_from[i]), out.end());
      CompositeLayer b;
      b.op = CompositeOp::Begin;
      b.isolated = true;
      b.index = i;
      out.push_back(b);
      out.insert(out.end(), children.begin(), children.end());
      CompositeLayer e;
      e.op = CompositeOp::End;
      e.uncomposite = true;
      e.opacity = static_cast<float>(l.fill);
      e.index = i;
      if (const std::optional<LayerMask> m = effective_mask(l)) {
        e.mask = m->grid.get();
        e.mask_value = m->value;
      }
      out.push_back(e);
      close_clip();
      continue;
    }
    if (l.group) {
      CompositeLayer e;
      e.op = CompositeOp::End;
      e.isolated = !l.pass_through || base || clipped;
      e.atop = clipped;
      e.opacity = static_cast<float>((base ? 1.0 : l.opacity) * l.fill);
      e.mode = base ? BlendMode::Normal : l.blend;
      e.index = i;
      if (!base && !l.blend_if.is_default()) {
        e.blend_if = &l.blend_if;
      }
      if (const std::optional<LayerMask> m = effective_mask(l)) {
        e.mask = m->grid.get();
        e.mask_value = m->value;
      }
      if (l.artboard) {
        e.board = true;
        e.clip = l.artboard->rect;
      }
      if (knocks[i]) {
        knock_end(e, i);
      }
      out.push_back(e);
      close_clip();
      continue;
    }
    const double lo = base ? 1.0 : l.opacity;
    const bool knock = knocks[i];
    // A knockout layer is drawn at full opacity, fill and Normal inside an isolated pair; its End applies them.
    const double inner = knock ? 1.0 : lo;
    const LayerEffects *fx = l.effects.get();
    auto draw = [&](EffectStage stage) {
      if (!fx || !l.style) {
        return;
      }
      for (const EffectDraw &d : effect_draws(*fx, *l.style, stage)) {
        CompositeLayer s{d.raster, static_cast<float>((stage == EffectStage::Overlay ? inner : lo) * d.opacity), d.mode};
        s.index = i;
        out.push_back(s);
      }
    };
    draw(EffectStage::Below);
    if (knock) {
      CompositeLayer b;
      b.op = CompositeOp::Begin;
      b.isolated = true;
      b.index = i;
      out.push_back(b);
    }
    const BlendMode own = base || knock ? BlendMode::Normal : l.blend;
    const double fill = knock ? 1.0 : l.fill;
    const bool special = fill_special(own) && fill < 1.0;
    CompositeLayer c{&l.raster, static_cast<float>(special ? inner : inner * fill), own};
    c.fill = special ? static_cast<float>(fill) : 1.0f;
    c.index = i;
    if (!base && !knock && !l.blend_if.is_default()) {
      c.blend_if = &l.blend_if;
    }
    c.low = l.low.width() == l.raster.width() && l.low.height() == l.raster.height() ? &l.low : nullptr;
    if (l.adjust) {
      c.op = CompositeOp::Adjust;
      c.raster = nullptr;
      c.adjust = &*l.adjust;
    }
    if (const std::optional<LayerMask> m = effective_mask(l); m && !(base && l.adjust)) {
      c.mask = m->grid.get();
      c.mask_value = m->value;
    }
    out.push_back(c);
    if (!l.adjust) {
      draw(EffectStage::Overlay);
    }
    if (knock) {
      CompositeLayer e;
      e.op = CompositeOp::End;
      e.index = i;
      knock_end(e, i);
      out.push_back(e);
    }
    draw(EffectStage::Above);
    if (i == background) {
      mark_after(out, i);
    }
    if (clipped) {
      for (std::size_t k = entries_from; k < out.size(); ++k) {
        out[k].atop = true;
      }
    }
    close_clip();
  }
  return out;
}

}

}
