#include "editor/layer_tree.hpp"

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

std::vector<CompositeLayer> composite_program(const DocState &state) {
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
  std::vector<CompositeLayer> out;
  for (std::size_t i = 0; i < state.layers.size(); ++i) {
    if (auto it = begins.find(i); it != begins.end()) {
      for (std::size_t g : it->second) {
        if (effectively_visible(state, index, g)) {
          CompositeLayer b;
          b.op = CompositeOp::Begin;
          b.isolated = !state.layers[g].pass_through;
          b.index = g;
          out.push_back(b);
        }
      }
    }
    const Layer &l = state.layers[i];
    if (!effectively_visible(state, index, i)) {
      continue;
    }
    if (l.group) {
      CompositeLayer e;
      e.op = CompositeOp::End;
      e.isolated = !l.pass_through;
      e.opacity = static_cast<float>(l.opacity);
      e.mode = l.blend;
      e.index = i;
      out.push_back(e);
      continue;
    }
    const LayerEffects *fx = l.effects.get();
    if (fx && fx->has_shadow && l.style) {
      CompositeLayer s{&fx->shadow, static_cast<float>(l.opacity * l.style->shadow.opacity), l.style->shadow.mode};
      s.index = i;
      out.push_back(s);
    }
    if (fx && fx->has_glow && l.style) {
      CompositeLayer g{&fx->glow, static_cast<float>(l.opacity * l.style->glow.opacity), l.style->glow.mode};
      g.index = i;
      out.push_back(g);
    }
    CompositeLayer c{fx && fx->has_fill ? &fx->fill : &l.raster, static_cast<float>(l.opacity * l.fill), l.blend};
    c.index = i;
    if (l.adjust) {
      c.op = CompositeOp::Adjust;
      c.raster = nullptr;
      c.adjust = &*l.adjust;
    }
    if (l.mask && l.mask->enabled) {
      c.mask = l.mask->grid.get();
      c.mask_value = l.mask->value;
    }
    out.push_back(c);
    if (fx && fx->has_satin && l.style) {
      CompositeLayer s{&fx->satin, static_cast<float>(l.opacity * l.style->satin.opacity), l.style->satin.mode};
      s.index = i;
      out.push_back(s);
    }
    if (fx && fx->has_inner_glow && l.style) {
      CompositeLayer s{&fx->inner_glow, static_cast<float>(l.opacity * l.style->inner_glow.opacity),
                       l.style->inner_glow.mode};
      s.index = i;
      out.push_back(s);
    }
    if (fx && fx->has_inner && l.style) {
      CompositeLayer s{&fx->inner, static_cast<float>(l.opacity * l.style->inner.opacity), l.style->inner.mode};
      s.index = i;
      out.push_back(s);
    }
    if (fx && fx->has_bevel && l.style) {
      CompositeLayer s{&fx->bevel_shadow, static_cast<float>(l.opacity * l.style->bevel.shadow_opacity),
                       l.style->bevel.shadow_mode};
      s.index = i;
      out.push_back(s);
      CompositeLayer hl{&fx->bevel_highlight, static_cast<float>(l.opacity * l.style->bevel.highlight_opacity),
                        l.style->bevel.highlight_mode};
      hl.index = i;
      out.push_back(hl);
    }
    if (fx && fx->has_stroke && l.style) {
      CompositeLayer s{&fx->stroke, static_cast<float>(l.opacity * l.style->stroke.opacity), l.style->stroke.mode};
      s.index = i;
      out.push_back(s);
    }
  }
  return out;
}

}
