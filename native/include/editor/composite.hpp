#pragma once

#include "editor/blend.hpp"
#include "editor/geometry.hpp"
#include "editor/tile_store.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;
class Mask;
struct AdjustParams;

// Layer composites a raster; Begin/End bracket a group (protocol §6); Adjust applies
// an adjustment layer to everything composited so far.
enum class CompositeOp : std::uint8_t { Layer, Begin, End, Adjust };

struct CompositeLayer {
  const Raster *raster = nullptr;
  float opacity = 1.0f;
  BlendMode mode = BlendMode::Normal;
  const Mask *mask = nullptr;
  std::uint8_t mask_value = 255;
  CompositeOp op = CompositeOp::Layer;
  bool isolated = false;
  // A clipped layer's entries: blended as if the group so far were opaque, keeping its
  // alpha (source-atop), so they show only where the clipping base has pixels.
  bool atop = false;
  std::size_t index = 0;
  const AdjustParams *adjust = nullptr;
};

IRect merge_onto(Raster &dst, const Raster &src, float opacity, BlendMode mode, ThreadPool &pool,
                 const Mask *mask = nullptr, std::uint8_t mask_value = 255);
void composite_region(const std::vector<CompositeLayer> &layers, const IRect &rect, std::uint8_t *dst,
                      std::size_t stride, ThreadPool &pool);
void composite_tile(const std::vector<CompositeLayer> &layers, int tx, int ty, const IRect &sub, std::uint8_t *dst,
                    std::size_t stride);

}
