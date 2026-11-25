#include "editor/operators/color_convert.hpp"

#include "editor/scheduler/thread_pool.hpp"

#include <map>
#include <utility>
#include <vector>

namespace editor {

IRect convert_raster(Raster &raster, const ColorTransform &transform, ThreadPool &pool) {
  if (transform.identity()) {
    return {};
  }
  std::map<const Tile *, std::size_t> index;
  std::vector<const Tile *> sources;
  std::vector<std::pair<int, int>> slots;
  std::vector<std::size_t> slot_source;
  for (int ty = 0; ty < raster.tiles_y(); ++ty) {
    for (int tx = 0; tx < raster.tiles_x(); ++tx) {
      const Tile *t = raster.tile(tx, ty);
      if (!t || t->bounds.empty()) {
        continue;
      }
      auto [it, added] = index.emplace(t, sources.size());
      if (added) {
        sources.push_back(t);
      }
      slots.emplace_back(tx, ty);
      slot_source.push_back(it->second);
    }
  }
  std::vector<TilePtr> converted(sources.size());
  constexpr std::size_t kPixels = static_cast<std::size_t>(kTileSize) * static_cast<std::size_t>(kTileSize);
  pool.parallel_for(sources.size(), [&](std::size_t i) {
    TilePtr tile = clone_tile(*sources[i]);
    transform.apply_rgba(tile->px, kPixels);
    tile->digest_valid = false;
    converted[i] = std::move(tile);
  });
  IRect changed;
  for (std::size_t s = 0; s < slots.size(); ++s) {
    const auto [tx, ty] = slots[s];
    raster.set_tile(tx, ty, converted[slot_source[s]]);
    changed = unite(changed, intersect(raster.tile_rect(tx, ty), raster.canvas()));
  }
  return changed;
}

}
