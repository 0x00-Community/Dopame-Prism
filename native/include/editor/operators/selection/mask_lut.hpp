#pragma once

#include "editor/base/geometry.hpp"
#include "editor/operators/selection/layer_mask.hpp"

#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;
struct AdjustParams;

using MaskLut = std::vector<std::uint8_t>;

MaskLut fill_mask_lut(const Rgba8 &color);
MaskLut adjust_mask_lut(const AdjustParams &params, ThreadPool &pool);
IRect apply_mask_lut(LayerMask &mask, const IRect &region, const MaskLut &lut, const Mask *selection, bool whole,
                     ThreadPool &pool);

}
