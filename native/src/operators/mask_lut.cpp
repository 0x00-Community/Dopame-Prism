#include "editor/mask_lut.hpp"

#include "editor/adjust.hpp"
#include "editor/blend.hpp"
#include "editor/thread_pool.hpp"

#include "layer_mask_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace editor {

using namespace mask_internal;

MaskLut fill_mask_lut(const Rgba8 &color) {
  MaskLut lut(256 * 256);
  const float g = mask_grey(color[0], color[1], color[2]);
  const float s = unorm8(color[3]);
  for (int k = 0; k < 256; ++k) {
    const float sk = s * unorm8(static_cast<std::uint8_t>(k));
    for (int n = 0; n < 256; ++n) {
      std::uint8_t &o = lut[static_cast<std::size_t>(k) * 256 + static_cast<std::size_t>(n)];
      o = sk == 0.0f ? static_cast<std::uint8_t>(n)
                     : quantize8(mask_paint(unorm8(static_cast<std::uint8_t>(n)), g, sk));
    }
  }
  return lut;
}

MaskLut adjust_mask_lut(const AdjustParams &params, ThreadPool &pool) {
  MaskLut lut(256 * 256);
  float target[256];
  for (int n = 0; n < 256; ++n) {
    std::uint8_t rgb[3] = {static_cast<std::uint8_t>(n), static_cast<std::uint8_t>(n), static_cast<std::uint8_t>(n)};
    float out[3];
    adjust_target(params, rgb, out);
    target[n] = out[0];
  }
  pool.parallel_for(256, [&](std::size_t k) {
    for (int n = 0; n < 256; ++n) {
      lut[k * 256 + static_cast<std::size_t>(n)] =
          adjust_store(static_cast<std::uint8_t>(n), target[n], static_cast<std::uint8_t>(k));
    }
  });
  return lut;
}

IRect apply_mask_lut(LayerMask &mask, const IRect &region, const MaskLut &lut, const Mask *selection, bool whole,
                     ThreadPool &pool) {
  const Mask &src = *mask.grid;
  Mask next = src;
  const std::uint8_t *row255 = lut.data() + 255 * 256;
  if (whole) {
    const std::uint8_t value = row255[mask.value];
    std::vector<std::size_t> stored;
    for (std::size_t i = 0; i < src.tile_count(); ++i) {
      int tx = 0;
      int ty = 0;
      tile_xy(src, i, tx, ty);
      if (src.tile(tx, ty)) {
        stored.push_back(i);
      }
    }
    pool.parallel_for(stored.size(), [&](std::size_t j) {
      int tx = 0;
      int ty = 0;
      tile_xy(src, stored[j], tx, ty);
      const IRect local = local_of(src.tile_rect(tx, ty), tx, ty);
      auto tile = editable_mask_tile(src, mask.value, tx, ty);
      for (int y = local.y; y < local.bottom(); ++y) {
        std::uint8_t *p = tile->px + static_cast<std::size_t>(y) * kTileSize;
        for (int x = local.x; x < local.right(); ++x) {
          p[x] = row255[p[x]];
        }
      }
      next.set_tile(tx, ty, finish_mask_tile(std::move(tile), local, value));
    });
    const IRect canvas = src.canvas();
    mask.value = value;
    mask.grid = std::make_shared<const Mask>(std::move(next));
    return canvas;
  }
  IRect r = intersect(region, src.canvas());
  if (selection) {
    r = intersect(r, selection->bounds());
  }
  if (r.empty()) {
    return {};
  }
  std::vector<std::pair<int, int>> list;
  for (int ty = r.y / kTileSize; ty <= (r.bottom() - 1) / kTileSize; ++ty) {
    for (int tx = r.x / kTileSize; tx <= (r.right() - 1) / kTileSize; ++tx) {
      list.emplace_back(tx, ty);
    }
  }
  std::vector<IRect> boxes(list.size());
  pool.parallel_for(list.size(), [&](std::size_t i) {
    const int tx = list[i].first;
    const int ty = list[i].second;
    IRect sub = intersect(src.tile_rect(tx, ty), r);
    const MaskTile *k = nullptr;
    if (selection) {
      k = selection->tile(tx, ty);
      if (!k) {
        return;
      }
      sub = intersect(sub, mask_tile_bounds(*k, tx, ty));
      if (sub.empty()) {
        return;
      }
      if (k->uniform == 255) {
        k = nullptr;
      }
    }
    const IRect ls = local_of(sub, tx, ty);
    auto tile = editable_mask_tile(src, mask.value, tx, ty);
    for (int y = ls.y; y < ls.bottom(); ++y) {
      std::uint8_t *p = tile->px + static_cast<std::size_t>(y) * kTileSize;
      const std::uint8_t *kr = k ? mask_row(*k, 0, y) : nullptr;
      for (int x = ls.x; x < ls.right(); ++x) {
        const std::size_t kk = kr ? kr[x] : 255;
        p[x] = lut[kk * 256 + p[x]];
      }
    }
    next.set_tile(tx, ty, finish_mask_tile(std::move(tile), local_of(src.tile_rect(tx, ty), tx, ty), mask.value));
    boxes[i] = sub;
  });
  IRect out;
  for (const IRect &b : boxes) {
    out = unite(out, b);
  }
  mask.grid = std::make_shared<const Mask>(std::move(next));
  return out;
}

}
