#pragma once

#include "editor/base/tile_grid.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/selection.hpp"

#include "editor/base/sha256.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>

namespace editor {
namespace selection_internal {

struct Span {
  int a = 0;
  int b = 0;
};

enum class Field : std::uint8_t { Zero, One, Values };

MaskTilePtr uniform_tile(std::uint8_t value, const IRect &local);
std::vector<std::size_t> tiles_in(const Mask &grid, const IRect &rect);
void fill_rect(Mask &grid, const IRect &rect, std::uint8_t value, ThreadPool &pool);
SelectionPtr finish_selection(Mask mask);

inline std::shared_ptr<MaskTile> new_mask_tile() {
  auto tile = std::make_shared<MaskTile>();
  std::memset(tile->px, 0, kMaskTilePixels);
  tile->bounds = {};
  return tile;
}

}
}
