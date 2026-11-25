#pragma once

#include "editor/base/color_math.hpp"
#include "editor/base/geometry.hpp"
#include "editor/base/off_canvas.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/operators/selection.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace editor {

class ThreadPool;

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
void refresh_mask_display(LayerMask &mask, int width, int height, ThreadPool &pool);

enum class MaskSource : std::uint8_t { RevealAll, HideAll, Selection, SelectionInverse };

inline float mask_grey(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
  int y = luma601_milli(r, g, b);
  return static_cast<float>(y) / 255000.0f;
}

inline float mask_paint(float c, float g, float s) { return c + (g - c) * s; }

bool parse_mask_source(const std::string &name, MaskSource &source);
LayerMask make_layer_mask(MaskSource source, const MaskPtr &selection, int width, int height, ThreadPool &pool);
const MaskTile *layer_mask_tile(const Mask &grid, std::uint8_t value, int tx, int ty);
std::uint8_t layer_mask_at(const LayerMask &mask, int x, int y);
IRect stored_bounds(const Mask &grid);
bool same_layer_mask(const LayerMask *a, const LayerMask *b);
std::shared_ptr<MaskTile> editable_mask_tile(const Mask &grid, std::uint8_t value, int tx, int ty);

void read_layer_mask(const LayerMask &mask, const IRect &rect, std::uint8_t *dst, std::size_t stride, ThreadPool &pool);
void read_level_mask(const LayerMask &mask, int width, int height, const IRect &rect, int level, std::uint8_t *dst,
                     std::size_t stride, ThreadPool &pool);
bool mask_uniform(const LayerMask &mask, int width, int height, const IRect &rect, int level, std::uint8_t &out);
std::vector<std::uint8_t> mask_thumbnail(const LayerMask &mask, int max, int &out_width, int &out_height,
                                         ThreadPool &pool);

IRect apply_mask_to_alpha(Raster &raster, const LayerMask &mask, ThreadPool &pool);
MaskPtr mask_from_bytes(int width, int height, std::uint8_t value, const IRect &rect, const std::uint8_t *bytes,
                        std::size_t stride, ThreadPool &pool);

}
