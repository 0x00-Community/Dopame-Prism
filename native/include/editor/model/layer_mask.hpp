#pragma once

#include "editor/base/off_canvas.hpp"
#include "editor/model/mask.hpp"

#include <cstdint>
#include <utility>

namespace editor {

struct LayerMask {
  LayerMask() = default;
  LayerMask(MaskPtr g, std::uint8_t v, bool e, std::uint64_t gen)
      : grid(std::move(g)), value(v), enabled(e), generation(gen) {}

  MaskPtr grid;
  OffCanvasPtr<Mask> outside;
  std::uint8_t value = 255;
  bool enabled = true;
  bool linked = true;
  std::uint64_t generation = 0;
  double density = 1.0;
  double feather = 0.0;
  MaskPtr shown;
  std::uint8_t shown_value = 255;
  MaskPtr shown_from;
  double shown_density = 1.0;
  double shown_feather = 0.0;
};

inline const Mask *display_grid(const LayerMask &m) { return m.shown ? m.shown.get() : m.grid.get(); }
inline std::uint8_t display_value(const LayerMask &m) { return m.shown ? m.shown_value : m.value; }
inline LayerMask display_view(const LayerMask &m) {
  LayerMask view;
  view.grid = m.shown ? m.shown : m.grid;
  view.value = display_value(m);
  view.enabled = m.enabled;
  return view;
}

}
