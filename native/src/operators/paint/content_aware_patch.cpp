#include "editor/operators/paint/content_aware.hpp"

#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <vector>

namespace editor {

namespace {

constexpr int kPatch = 7;

std::vector<std::uint8_t> read_clamped(const Raster &raster, const IRect &rect, ThreadPool &pool) {
  const IRect canvas = raster.canvas();
  const IRect inside = intersect(rect, canvas);
  std::vector<std::uint8_t> out(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h) * 4, 0);
  if (inside.empty()) {
    return out;
  }
  std::vector<std::uint8_t> got(static_cast<std::size_t>(inside.w) * static_cast<std::size_t>(inside.h) * 4);
  read_pixels(raster, inside, got.data(), static_cast<std::size_t>(inside.w) * 4, pool);
  for (int y = 0; y < rect.h; ++y) {
    const int sy = std::clamp(rect.y + y, inside.y, inside.bottom() - 1) - inside.y;
    for (int x = 0; x < rect.w; ++x) {
      const int sx = std::clamp(rect.x + x, inside.x, inside.right() - 1) - inside.x;
      const std::uint8_t *s = &got[(static_cast<std::size_t>(sy) * inside.w + sx) * 4];
      std::copy_n(s, 4, &out[(static_cast<std::size_t>(y) * rect.w + x) * 4]);
    }
  }
  return out;
}

}

IRect content_aware_patch(Raster &raster, const Mask &selection, const ContentAwarePatch &patch, ThreadPool &pool,
                          ContentAwareStats *stats, std::string &error) {
  const IRect canvas = raster.canvas();
  const IRect sel = intersect(selection.bounds(), canvas);
  if (sel.empty()) {
    error = "the selection is empty";
    return {};
  }
  if (patch.dx == 0 && patch.dy == 0) {
    error = "the patch source must be away from the selection";
    return {};
  }
  const int side = std::max(sel.w, sel.h);
  int scale = 1;
  while (side / (2 * scale) >= 2 * kPatch) {
    scale *= 2;
  }
  const int pad = (kPatch / 2 + 3) * scale;
  const int structure = std::clamp(patch.structure, 1, 7);
  const int reach = structure >= 7 ? 0 : structure <= 1 ? -1 : std::max(2, side >> (structure - 1));
  const IRect a = expand(sel, std::max(32, side / 2));
  const IRect b = expand(IRect{sel.x + patch.dx, sel.y + patch.dy, sel.w, sel.h}, (reach < 0 ? side : reach) + pad);
  const int gap = pad;
  const int tw = a.w + gap + b.w;
  const int th = std::max(a.h, b.h);
  Raster work(tw, th);
  const std::vector<std::uint8_t> near = read_clamped(raster, a, pool);
  const std::vector<std::uint8_t> far = read_clamped(raster, b, pool);
  write_pixels(work, 0, 0, near.data(), a.w, a.h, static_cast<std::size_t>(a.w) * 4, pool);
  write_pixels(work, a.w + gap, 0, far.data(), b.w, b.h, static_cast<std::size_t>(b.w) * 4, pool);
  const IRect spot{sel.x - a.x, sel.y - a.y, sel.w, sel.h};
  std::vector<std::uint8_t> holes(static_cast<std::size_t>(sel.w) * static_cast<std::size_t>(sel.h));
  read_selection(selection, sel, holes.data(), static_cast<std::size_t>(sel.w), pool);
  MaskPtr hole = mask_from_bytes(tw, th, 0, spot, holes.data(), static_cast<std::size_t>(sel.w), pool);
  std::vector<std::uint8_t> allowed(static_cast<std::size_t>(tw) * static_cast<std::size_t>(th), 0);
  for (int y = 0; y < th; ++y) {
    std::uint8_t *row = &allowed[static_cast<std::size_t>(y) * tw];
    if (y < a.h) {
      std::fill(row, row + a.w, std::uint8_t{255});
    }
    if (y < b.h) {
      std::fill(row + a.w + gap, row + tw, std::uint8_t{255});
    }
  }
  MaskPtr allow = mask_from_bytes(tw, th, 0, IRect{0, 0, tw, th}, allowed.data(), static_cast<std::size_t>(tw), pool);
  ContentAwareParams params;
  params.patch = kPatch;
  params.seed = patch.seed;
  params.context = std::max(tw, th);
  params.sample = allow.get();
  params.adapt = patch.color > 0;
  params.adapt_strength = static_cast<float>(std::clamp(patch.color, 0, 10)) / 10.0f;
  params.seamless = true;
  params.anchor_dx = patch.dx + a.w + gap + a.x - b.x;
  params.anchor_dy = patch.dy + a.y - b.y;
  params.reach = reach < 0 ? std::max(tw, th) : reach;
  content_aware_fill(work, *hole, params, pool, stats, error);
  if (!error.empty()) {
    return {};
  }
  std::vector<std::uint8_t> out(static_cast<std::size_t>(sel.w) * static_cast<std::size_t>(sel.h) * 4);
  read_pixels(work, spot, out.data(), static_cast<std::size_t>(sel.w) * 4, pool);
  write_pixels(raster, sel.x, sel.y, out.data(), sel.w, sel.h, static_cast<std::size_t>(sel.w) * 4, pool);
  return sel;
}

}
