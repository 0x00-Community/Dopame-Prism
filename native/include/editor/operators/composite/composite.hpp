#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/model/blend_if.hpp"
#include "editor/model/blend_mode.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;
class Mask;
struct AdjustParams;

// Mark snapshots the accumulator into slot `mark`; a knockout End reads it back as the knockout target
// (native.md §6.117).
enum class CompositeOp : std::uint8_t { Layer, Begin, End, Adjust, Mark };

struct CompositeLayer {
  const Raster *raster = nullptr;
  float opacity = 1.0f;
  BlendMode mode = BlendMode::Normal;
  const Mask *mask = nullptr;
  std::uint8_t mask_value = 255;
  CompositeOp op = CompositeOp::Layer;
  bool isolated = false;
  bool atop = false;
  bool keep_alpha = false;
  bool uncomposite = false;
  std::size_t index = 0;
  const AdjustParams *adjust = nullptr;
  const Raster *low = nullptr;
  float fill = 1.0f;
  const BlendIf *blend_if = nullptr;
  bool board = false;
  IRect clip{};
  Rgba8 board_fill{0, 0, 0, 0};
  // End of a knockout layer or group: the isolated content E replaces the backdrop by the knockout target K
  // composited with opaque E (mode, fill), with coverage E.alpha * opacity * mask. K is mark slot `mark`, or transparent
  // when `mark` is -1.
  bool knockout = false;
  std::int32_t mark = -1;
};

IRect level_clip(const IRect &clip, int level);

IRect merge_onto(Raster &dst, const Raster &src, float opacity, BlendMode mode, ThreadPool &pool,
                 const Mask *mask = nullptr, std::uint8_t mask_value = 255, float fill = 1.0f,
                 const BlendIf *blend_if = nullptr);
void composite_region(const std::vector<CompositeLayer> &layers, const IRect &rect, std::uint8_t *dst,
                      std::size_t stride, ThreadPool &pool);
void composite_region_deep(const std::vector<CompositeLayer> &layers, const IRect &rect, std::uint8_t *dst,
                           std::size_t stride, ThreadPool &pool);
void composite_tile(const std::vector<CompositeLayer> &layers, int tx, int ty, const IRect &sub, std::uint8_t *dst,
                    std::size_t stride);

}
