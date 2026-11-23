#include "editor/raster_ops.hpp"

#include "editor/adjust.hpp"
#include "editor/layer_mask.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cstring>
#include <memory>

#if defined(__clang__)
#define EDITOR_VECTORIZE_LOOP _Pragma("clang loop vectorize(enable) interleave(enable)")
#else
#define EDITOR_VECTORIZE_LOOP
#endif

namespace editor {

namespace {

struct TileSpan {
  int tx = 0;
  int ty = 0;
  IRect sub;
};

std::vector<TileSpan> spans_of(const Raster &raster, const IRect &rect) {
  std::vector<TileSpan> out;
  IRect r = intersect(rect, raster.canvas());
  if (r.empty()) {
    return out;
  }
  int tx0 = r.x / kTileSize;
  int ty0 = r.y / kTileSize;
  int tx1 = (r.right() - 1) / kTileSize;
  int ty1 = (r.bottom() - 1) / kTileSize;
  out.reserve(static_cast<std::size_t>(tx1 - tx0 + 1) * static_cast<std::size_t>(ty1 - ty0 + 1));
  for (int ty = ty0; ty <= ty1; ++ty) {
    for (int tx = tx0; tx <= tx1; ++tx) {
      out.push_back({tx, ty, intersect(raster.tile_rect(tx, ty), r)});
    }
  }
  return out;
}

inline std::uint8_t *tile_at(Tile &tile, int tx, int ty, int x, int y) {
  return tile.px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride +
         static_cast<std::size_t>(x - tx * kTileSize) * 4;
}

inline const std::uint8_t *tile_at(const Tile &tile, int tx, int ty, int x, int y) {
  return tile.px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride +
         static_cast<std::size_t>(x - tx * kTileSize) * 4;
}

void fill_span(Tile &tile, int tx, int ty, const IRect &sub, const Rgba8 &color) {
  for (int y = sub.y; y < sub.bottom(); ++y) {
    std::uint8_t *p = tile_at(tile, tx, ty, sub.x, y);
    for (int x = 0; x < sub.w; ++x, p += 4) {
      std::memcpy(p, color.data(), 4);
    }
  }
}

IRect absolute_bounds(const Tile &tile, int tx, int ty) {
  IRect b = tile.bounds;
  b.x += tx * kTileSize;
  b.y += ty * kTileSize;
  return b;
}

Rgba8 over_transparent(const Rgba8 &color) {
  Rgba8 out{{0, 0, 0, 0}};
  float src[3] = {unorm8(color[0]), unorm8(color[1]), unorm8(color[2])};
  over_pixel(out.data(), src, unorm8(color[3]));
  return out;
}

template <BlendMode M>
void merge_span(Tile &dst, const Tile &src, int tx, int ty, const IRect &sub, float opacity, const MaskTile *mask) {
  for (int y = sub.y; y < sub.bottom(); ++y) {
    std::uint8_t *d = tile_at(dst, tx, ty, sub.x, y);
    const std::uint8_t *s = tile_at(src, tx, ty, sub.x, y);
    const std::uint8_t *k = mask ? mask_row(*mask, sub.x - tx * kTileSize, y - ty * kTileSize) : nullptr;
    for (int x = 0; x < sub.w; ++x, d += 4, s += 4) {
      if (s[3] == 0) {
        continue;
      }
      float as = k ? unorm8(s[3]) * unorm8(k[x]) * opacity : unorm8(s[3]) * opacity;
      if (as == 0.0f) {
        continue;
      }
      float rgb[3] = {unorm8(d[0]), unorm8(d[1]), unorm8(d[2])};
      float ab = unorm8(d[3]);
      float cs[3] = {unorm8(s[0]), unorm8(s[1]), unorm8(s[2])};
      composite_pixel_t<M>(rgb, ab, cs, as);
      d[0] = quantize8(rgb[0]);
      d[1] = quantize8(rgb[1]);
      d[2] = quantize8(rgb[2]);
      d[3] = quantize8(ab);
    }
  }
}

template <BlendMode M, bool Masked>
void composite_row(float *__restrict cr, float *__restrict cg, float *__restrict cb, float *__restrict ca,
                   const std::uint8_t *__restrict src, const std::uint8_t *__restrict km, int n, float opacity) {
  constexpr int kChunk = 64;
  float sr[kChunk];
  float sg[kChunk];
  float sb[kChunk];
  float sa[kChunk];
  for (int base = 0; base < n; base += kChunk) {
    int m = std::min(kChunk, n - base);
    const std::uint8_t *p = src + static_cast<std::size_t>(base) * 4;
    if constexpr (Masked) {
      const std::uint8_t *k = km + base;
      EDITOR_VECTORIZE_LOOP
      for (int i = 0; i < m; ++i) {
        sr[i] = static_cast<float>(p[i * 4]) / 255.0f;
        sg[i] = static_cast<float>(p[i * 4 + 1]) / 255.0f;
        sb[i] = static_cast<float>(p[i * 4 + 2]) / 255.0f;
        sa[i] = static_cast<float>(p[i * 4 + 3]) / 255.0f * (static_cast<float>(k[i]) / 255.0f) * opacity;
      }
    } else {
      EDITOR_VECTORIZE_LOOP
      for (int i = 0; i < m; ++i) {
        sr[i] = static_cast<float>(p[i * 4]) / 255.0f;
        sg[i] = static_cast<float>(p[i * 4 + 1]) / 255.0f;
        sb[i] = static_cast<float>(p[i * 4 + 2]) / 255.0f;
        sa[i] = static_cast<float>(p[i * 4 + 3]) / 255.0f * opacity;
      }
    }
    float *r = cr + base;
    float *g = cg + base;
    float *b = cb + base;
    float *a = ca + base;
    EDITOR_VECTORIZE_LOOP
    for (int i = 0; i < m; ++i) {
      float as = sa[i];
      float ab = a[i];
      float ao = as + ab * (1.0f - as);
      float nr = composite_channel_t<M>(r[i], sr[i], ab, as, ao);
      float ng = composite_channel_t<M>(g[i], sg[i], ab, as, ao);
      float nb = composite_channel_t<M>(b[i], sb[i], ab, as, ao);
      bool keep = as == 0.0f;
      r[i] = keep ? r[i] : nr;
      g[i] = keep ? g[i] : ng;
      b[i] = keep ? b[i] : nb;
      a[i] = keep ? ab : ao;
    }
  }
}

template <BlendMode M>
void composite_span(float *acc, int acc_w, std::size_t plane, const IRect &origin, const Tile &src, int tx, int ty,
                    const IRect &sub, float opacity, const MaskTile *mask) {
  for (int y = sub.y; y < sub.bottom(); ++y) {
    std::size_t offset = static_cast<std::size_t>(y - origin.y) * static_cast<std::size_t>(acc_w) +
                         static_cast<std::size_t>(sub.x - origin.x);
    float *r = acc + offset;
    if (mask) {
      composite_row<M, true>(r, r + plane, r + 2 * plane, r + 3 * plane, tile_at(src, tx, ty, sub.x, y),
                             mask_row(*mask, sub.x - tx * kTileSize, y - ty * kTileSize), sub.w, opacity);
    } else {
      composite_row<M, false>(r, r + plane, r + 2 * plane, r + 3 * plane, tile_at(src, tx, ty, sub.x, y), nullptr,
                              sub.w, opacity);
    }
  }
}

void quantize_plane(const float *__restrict src, std::uint8_t *__restrict dst, int n) {
  for (int i = 0; i < n; ++i) {
    dst[i] = quantize8(src[i]);
  }
}

void interleave_row(const std::uint8_t *__restrict q, std::uint8_t *__restrict out, int n) {
  const std::uint8_t *r = q;
  const std::uint8_t *g = q + kTileSize;
  const std::uint8_t *b = q + 2 * kTileSize;
  const std::uint8_t *a = q + 3 * kTileSize;
  for (int i = 0; i < n; ++i) {
    out[i * 4] = r[i];
    out[i * 4 + 1] = g[i];
    out[i * 4 + 2] = b[i];
    out[i * 4 + 3] = a[i];
  }
}

using MergeFn = void (*)(Tile &, const Tile &, int, int, const IRect &, float, const MaskTile *);
using CompositeFn = void (*)(float *, int, std::size_t, const IRect &, const Tile &, int, int, const IRect &, float,
                             const MaskTile *);

template <BlendMode M> constexpr MergeFn merge_fn() { return &merge_span<M>; }
template <BlendMode M> constexpr CompositeFn composite_fn() { return &composite_span<M>; }

MergeFn select_merge(BlendMode mode) {
  switch (mode) {
  case BlendMode::Normal:
    return merge_fn<BlendMode::Normal>();
  case BlendMode::Multiply:
    return merge_fn<BlendMode::Multiply>();
  case BlendMode::Screen:
    return merge_fn<BlendMode::Screen>();
  case BlendMode::Overlay:
    return merge_fn<BlendMode::Overlay>();
  case BlendMode::Darken:
    return merge_fn<BlendMode::Darken>();
  case BlendMode::Lighten:
    return merge_fn<BlendMode::Lighten>();
  case BlendMode::ColorDodge:
    return merge_fn<BlendMode::ColorDodge>();
  case BlendMode::ColorBurn:
    return merge_fn<BlendMode::ColorBurn>();
  case BlendMode::HardLight:
    return merge_fn<BlendMode::HardLight>();
  case BlendMode::SoftLight:
    return merge_fn<BlendMode::SoftLight>();
  case BlendMode::Difference:
    return merge_fn<BlendMode::Difference>();
  case BlendMode::Exclusion:
    return merge_fn<BlendMode::Exclusion>();
  case BlendMode::LinearDodge:
    return merge_fn<BlendMode::LinearDodge>();
  }
  return merge_fn<BlendMode::Normal>();
}

CompositeFn select_composite(BlendMode mode) {
  switch (mode) {
  case BlendMode::Normal:
    return composite_fn<BlendMode::Normal>();
  case BlendMode::Multiply:
    return composite_fn<BlendMode::Multiply>();
  case BlendMode::Screen:
    return composite_fn<BlendMode::Screen>();
  case BlendMode::Overlay:
    return composite_fn<BlendMode::Overlay>();
  case BlendMode::Darken:
    return composite_fn<BlendMode::Darken>();
  case BlendMode::Lighten:
    return composite_fn<BlendMode::Lighten>();
  case BlendMode::ColorDodge:
    return composite_fn<BlendMode::ColorDodge>();
  case BlendMode::ColorBurn:
    return composite_fn<BlendMode::ColorBurn>();
  case BlendMode::HardLight:
    return composite_fn<BlendMode::HardLight>();
  case BlendMode::SoftLight:
    return composite_fn<BlendMode::SoftLight>();
  case BlendMode::Difference:
    return composite_fn<BlendMode::Difference>();
  case BlendMode::Exclusion:
    return composite_fn<BlendMode::Exclusion>();
  case BlendMode::LinearDodge:
    return composite_fn<BlendMode::LinearDodge>();
  }
  return composite_fn<BlendMode::Normal>();
}

struct ActiveLayers {
  std::vector<CompositeLayer> layers;
  std::vector<CompositeFn> fns;
  std::vector<std::shared_ptr<const AdjustMap>> maps;
};

ActiveLayers active_layers(const std::vector<CompositeLayer> &layers) {
  ActiveLayers out;
  for (const CompositeLayer &l : layers) {
    if (l.op == CompositeOp::Adjust) {
      if (l.adjust && l.opacity > 0.0f) {
        out.layers.push_back(l);
        out.fns.push_back(nullptr);
        out.maps.push_back(std::make_shared<const AdjustMap>(*l.adjust));
      }
    } else if (l.op != CompositeOp::Layer) {
      out.layers.push_back(l);
      out.fns.push_back(nullptr);
      out.maps.push_back(nullptr);
    } else if (l.raster && l.opacity > 0.0f) {
      out.layers.push_back(l);
      out.fns.push_back(select_composite(l.mode));
      out.maps.push_back(nullptr);
    }
  }
  return out;
}

// An adjustment layer (protocol §6): the colour composited so far, quantised to
// 8 bits, goes through the adjustment; the result is blended back with the layer's
// mode at coverage k = opacity * mask as if the backdrop were opaque, so alpha
// never changes and transparent pixels stay transparent.
void adjust_span(float *acc, std::size_t plane, const IRect &sub, int tx, int ty, const AdjustMap &map,
                 const CompositeLayer &entry, const MaskTile *mask) {
  for (int y = sub.y; y < sub.bottom(); ++y) {
    const std::size_t row = static_cast<std::size_t>(y - sub.y) * static_cast<std::size_t>(sub.w);
    const std::uint8_t *km = mask ? mask_row(*mask, sub.x - tx * kTileSize, y - ty * kTileSize) : nullptr;
    for (int x = 0; x < sub.w; ++x) {
      const std::size_t i = row + static_cast<std::size_t>(x);
      if (acc[i + 3 * plane] <= 0.0f) {
        continue;
      }
      const float k = km ? entry.opacity * unorm8(km[x]) : entry.opacity;
      if (k <= 0.0f) {
        continue;
      }
      float rgb[3] = {acc[i], acc[i + plane], acc[i + 2 * plane]};
      const std::uint8_t q[3] = {quantize8(rgb[0]), quantize8(rgb[1]), quantize8(rgb[2])};
      float target[3];
      map.apply(q, target);
      float opaque = 1.0f;
      composite_pixel(entry.mode, rgb, opaque, target, k);
      acc[i] = rgb[0];
      acc[i + plane] = rgb[1];
      acc[i + 2 * plane] = rgb[2];
    }
  }
}

// Closes a group: its result goes onto the backdrop with the group's opacity times its
// mask (isolated: blended with the group's mode; pass-through: mixed with the backdrop).
void end_group(float *acc, const float *back, std::size_t plane, const IRect &sub, const CompositeLayer &group,
               const MaskTile *mask) {
  for (std::size_t i = 0; i < plane; ++i) {
    float o = group.opacity;
    if (mask) {
      const int x = static_cast<int>(i % static_cast<std::size_t>(sub.w));
      const int y = static_cast<int>(i / static_cast<std::size_t>(sub.w));
      o *= unorm8(mask_row(*mask, sub.x % kTileSize + x, sub.y % kTileSize + y)[0]);
    }
    float rgb[3] = {back[i], back[i + plane], back[i + 2 * plane]};
    float a = back[i + 3 * plane];
    const float src[3] = {acc[i], acc[i + plane], acc[i + 2 * plane]};
    const float sa = acc[i + 3 * plane];
    if (group.isolated) {
      if (sa * o > 0.0f) {
        composite_pixel(group.mode, rgb, a, src, sa * o);
      }
    } else {
      const float mixed = a + (sa - a) * o;
      for (int c = 0; c < 3; ++c) {
        rgb[c] = mixed > 0.0f ? (rgb[c] * a * (1.0f - o) + src[c] * sa * o) / mixed : 0.0f;
      }
      a = mixed;
    }
    acc[i] = rgb[0];
    acc[i + plane] = rgb[1];
    acc[i + 2 * plane] = rgb[2];
    acc[i + 3 * plane] = a;
  }
}

void composite_span_out(const ActiveLayers &active, int tx, int ty, const IRect &sub, std::uint8_t *dst,
                        std::size_t stride) {
  thread_local std::vector<float> acc;
  std::size_t plane = static_cast<std::size_t>(sub.w) * static_cast<std::size_t>(sub.h);
  acc.assign(plane * 4, 0.0f);
  thread_local std::vector<std::vector<float>> stack;
  std::size_t depth = 0;
  for (std::size_t li = 0; li < active.layers.size(); ++li) {
    const CompositeLayer &entry = active.layers[li];
    if (entry.op == CompositeOp::Begin) {
      if (stack.size() <= depth) {
        stack.emplace_back();
      }
      stack[depth].assign(acc.begin(), acc.end());
      ++depth;
      if (entry.isolated) {
        std::fill(acc.begin(), acc.end(), 0.0f);
      }
      continue;
    }
    if (entry.op == CompositeOp::End) {
      if (depth == 0) {
        continue;
      }
      --depth;
      const MaskTile *mask = entry.mask ? layer_mask_tile(*entry.mask, entry.mask_value, tx, ty) : nullptr;
      end_group(acc.data(), stack[depth].data(), plane, sub, entry, mask && mask->uniform == 255 ? nullptr : mask);
      continue;
    }
    if (entry.op == CompositeOp::Adjust) {
      const MaskTile *mask = entry.mask ? layer_mask_tile(*entry.mask, entry.mask_value, tx, ty) : nullptr;
      if (mask && mask->uniform == 0) {
        continue;
      }
      adjust_span(acc.data(), plane, sub, tx, ty, *active.maps[li], entry,
                  mask && mask->uniform == 255 ? nullptr : mask);
      continue;
    }
    const Tile *tile = active.layers[li].raster->tile(tx, ty);
    if (!tile || tile->bounds.empty()) {
      continue;
    }
    IRect part = intersect(sub, absolute_bounds(*tile, tx, ty));
    if (part.empty()) {
      continue;
    }
    const MaskTile *mask = nullptr;
    if (const Mask *grid = active.layers[li].mask) {
      mask = layer_mask_tile(*grid, active.layers[li].mask_value, tx, ty);
      if (mask->uniform == 0) {
        continue;
      }
      if (mask->uniform == 255) {
        mask = nullptr;
      }
    }
    if (entry.atop) {
      // Clipped (source-atop): blend as if the clipping group so far were opaque where
      // it has pixels, then give it back its own alpha.
      thread_local std::vector<float> keep;
      keep.assign(acc.begin() + static_cast<std::ptrdiff_t>(3 * plane), acc.end());
      float *a = acc.data() + 3 * plane;
      for (std::size_t i = 0; i < plane; ++i) {
        a[i] = keep[i] > 0.0f ? 1.0f : 0.0f;
      }
      active.fns[li](acc.data(), sub.w, plane, sub, *tile, tx, ty, part, active.layers[li].opacity, mask);
      std::copy(keep.begin(), keep.end(), a);
      continue;
    }
    active.fns[li](acc.data(), sub.w, plane, sub, *tile, tx, ty, part, active.layers[li].opacity, mask);
  }
  thread_local std::vector<std::uint8_t> q;
  q.resize(static_cast<std::size_t>(kTileSize) * 4);
  for (int y = sub.y; y < sub.bottom(); ++y) {
    std::size_t row = static_cast<std::size_t>(y - sub.y) * static_cast<std::size_t>(sub.w);
    for (int c = 0; c < 4; ++c) {
      quantize_plane(acc.data() + row + static_cast<std::size_t>(c) * plane, q.data() + c * kTileSize, sub.w);
    }
    interleave_row(q.data(), dst + static_cast<std::size_t>(y - sub.y) * stride, sub.w);
  }
}

}

void read_pixels(const Raster &raster, const IRect &rect, std::uint8_t *dst, std::size_t stride, ThreadPool &pool) {
  std::vector<TileSpan> spans = spans_of(raster, rect);
  pool.parallel_for(spans.size(), [&](std::size_t i) {
    const TileSpan &s = spans[i];
    const Tile *tile = raster.tile(s.tx, s.ty);
    for (int y = s.sub.y; y < s.sub.bottom(); ++y) {
      std::uint8_t *out =
          dst + static_cast<std::size_t>(y - rect.y) * stride + static_cast<std::size_t>(s.sub.x - rect.x) * 4;
      if (tile) {
        std::memcpy(out, tile_at(*tile, s.tx, s.ty, s.sub.x, y), static_cast<std::size_t>(s.sub.w) * 4);
      } else {
        std::memset(out, 0, static_cast<std::size_t>(s.sub.w) * 4);
      }
    }
  });
}

IRect write_pixels(Raster &raster, int x, int y, const std::uint8_t *src, int width, int height, std::size_t stride,
                   ThreadPool &pool) {
  IRect target = clip_rect64(x, y, width, height, raster.canvas());
  std::vector<TileSpan> spans = spans_of(raster, target);
  pool.parallel_for(spans.size(), [&](std::size_t i) {
    const TileSpan &s = spans[i];
    Tile &tile = raster.writable(s.tx, s.ty);
    for (int row = s.sub.y; row < s.sub.bottom(); ++row) {
      const std::uint8_t *in =
          src + static_cast<std::size_t>(row - y) * stride + static_cast<std::size_t>(s.sub.x - x) * 4;
      std::memcpy(tile_at(tile, s.tx, s.ty, s.sub.x, row), in, static_cast<std::size_t>(s.sub.w) * 4);
    }
    raster.finish(s.tx, s.ty);
  });
  return target;
}

void fill_raw(Raster &raster, const Rgba8 &color) {
  bool zero = color[0] == 0 && color[1] == 0 && color[2] == 0 && color[3] == 0;
  TilePtr full;
  for (int ty = 0; ty < raster.tiles_y(); ++ty) {
    for (int tx = 0; tx < raster.tiles_x(); ++tx) {
      if (zero) {
        raster.set_tile(tx, ty, nullptr);
        continue;
      }
      IRect r = raster.tile_rect(tx, ty);
      bool whole = r.w == kTileSize && r.h == kTileSize;
      if (whole && full) {
        raster.set_tile(tx, ty, full);
        continue;
      }
      TilePtr tile = make_zero_tile();
      fill_span(*tile, tx, ty, r, color);
      update_tile_bounds(*tile);
      if (whole) {
        full = tile;
      }
      raster.set_tile(tx, ty, std::move(tile));
    }
  }
}

IRect fill_over(Raster &raster, const IRect &rect, const Rgba8 &color, ThreadPool &pool, const Mask *mask) {
  if (color[3] == 0) {
    return {};
  }
  IRect region = intersect(rect, raster.canvas());
  std::vector<TileSpan> spans = spans_of(raster, region);
  std::vector<const MaskTile *> masks(spans.size(), nullptr);
  std::vector<std::uint8_t> skip(spans.size(), 0);
  if (mask) {
    for (std::size_t i = 0; i < spans.size(); ++i) {
      TileSpan &s = spans[i];
      const MaskTile *m = mask->tile(s.tx, s.ty);
      s.sub = m ? intersect(s.sub, mask_tile_bounds(*m, s.tx, s.ty)) : IRect{};
      skip[i] = s.sub.empty() ? 1 : 0;
      masks[i] = m && m->uniform != 255 ? m : nullptr;
    }
  }
  Rgba8 fresh = over_transparent(color);
  TilePtr shared_full;
  for (std::size_t i = 0; i < spans.size(); ++i) {
    const TileSpan &s = spans[i];
    if (!skip[i] && !masks[i] && !raster.tile(s.tx, s.ty) && s.sub.w == kTileSize && s.sub.h == kTileSize) {
      shared_full = make_zero_tile();
      fill_span(*shared_full, s.tx, s.ty, s.sub, fresh);
      update_tile_bounds(*shared_full);
      break;
    }
  }
  float src[3] = {unorm8(color[0]), unorm8(color[1]), unorm8(color[2])};
  float as = unorm8(color[3]);
  pool.parallel_for(spans.size(), [&](std::size_t i) {
    const TileSpan &s = spans[i];
    if (skip[i]) {
      return;
    }
    if (const MaskTile *m = masks[i]) {
      Tile &tile = raster.writable(s.tx, s.ty);
      for (int y = s.sub.y; y < s.sub.bottom(); ++y) {
        std::uint8_t *d = tile_at(tile, s.tx, s.ty, s.sub.x, y);
        const std::uint8_t *k = mask_row(*m, s.sub.x - s.tx * kTileSize, y - s.ty * kTileSize);
        for (int x = 0; x < s.sub.w; ++x, d += 4) {
          if (k[x] != 0) {
            over_pixel(d, src, as * unorm8(k[x]));
          }
        }
      }
      raster.finish(s.tx, s.ty);
      return;
    }
    if (!raster.tile(s.tx, s.ty)) {
      if (shared_full && s.sub.w == kTileSize && s.sub.h == kTileSize) {
        raster.set_tile(s.tx, s.ty, shared_full);
        return;
      }
      Tile &tile = raster.writable(s.tx, s.ty);
      fill_span(tile, s.tx, s.ty, s.sub, fresh);
      raster.finish(s.tx, s.ty);
      return;
    }
    Tile &tile = raster.writable(s.tx, s.ty);
    for (int y = s.sub.y; y < s.sub.bottom(); ++y) {
      std::uint8_t *d = tile_at(tile, s.tx, s.ty, s.sub.x, y);
      for (int x = 0; x < s.sub.w; ++x, d += 4) {
        over_pixel(d, src, as);
      }
    }
    raster.finish(s.tx, s.ty);
  });
  if (!mask) {
    return region;
  }
  IRect out;
  for (std::size_t i = 0; i < spans.size(); ++i) {
    if (!skip[i]) {
      out = unite(out, spans[i].sub);
    }
  }
  return out;
}

IRect clear_pixels(Raster &raster, const IRect &rect, ThreadPool &pool, const Mask *mask) {
  std::vector<TileSpan> spans = spans_of(raster, rect);
  std::vector<std::uint8_t> touched(spans.size(), 0);
  pool.parallel_for(spans.size(), [&](std::size_t i) {
    TileSpan &s = spans[i];
    const Tile *current = raster.tile(s.tx, s.ty);
    if (!current) {
      return;
    }
    const MaskTile *m = nullptr;
    if (mask) {
      m = mask->tile(s.tx, s.ty);
      if (!m) {
        return;
      }
      s.sub = intersect(intersect(s.sub, mask_tile_bounds(*m, s.tx, s.ty)), absolute_bounds(*current, s.tx, s.ty));
      if (s.sub.empty()) {
        return;
      }
    }
    touched[i] = 1;
    if (!mask && s.sub == raster.tile_rect(s.tx, s.ty)) {
      raster.set_tile(s.tx, s.ty, nullptr);
      return;
    }
    Tile &tile = raster.writable(s.tx, s.ty);
    for (int y = s.sub.y; y < s.sub.bottom(); ++y) {
      std::uint8_t *d = tile_at(tile, s.tx, s.ty, s.sub.x, y);
      if (!m) {
        std::memset(d, 0, static_cast<std::size_t>(s.sub.w) * 4);
        continue;
      }
      const std::uint8_t *k = mask_row(*m, s.sub.x - s.tx * kTileSize, y - s.ty * kTileSize);
      for (int x = 0; x < s.sub.w; ++x, d += 4) {
        if (k[x] != 0 && d[3] != 0) {
          d[3] = quantize8(unorm8(d[3]) * (1.0f - unorm8(k[x])));
        }
      }
    }
    raster.finish(s.tx, s.ty);
  });
  IRect out;
  for (std::size_t i = 0; i < spans.size(); ++i) {
    if (touched[i]) {
      out = unite(out, spans[i].sub);
    }
  }
  return out;
}

Raster translate_raster(const Raster &raster, int dx, int dy, ThreadPool &pool) {
  Raster out(raster.width(), raster.height());
  std::size_t count = out.tile_count();
  pool.parallel_for(count, [&](std::size_t i) {
    int tx = static_cast<int>(i % static_cast<std::size_t>(out.tiles_x()));
    int ty = static_cast<int>(i / static_cast<std::size_t>(out.tiles_x()));
    IRect dest = out.tile_rect(tx, ty);
    IRect source = clip_rect64(static_cast<std::int64_t>(dest.x) - dx, static_cast<std::int64_t>(dest.y) - dy, dest.w,
                               dest.h, raster.canvas());
    std::vector<TileSpan> spans = spans_of(raster, source);
    TilePtr tile;
    for (const TileSpan &s : spans) {
      const Tile *src = raster.tile(s.tx, s.ty);
      if (!src) {
        continue;
      }
      if (!tile) {
        tile = make_zero_tile();
      }
      for (int y = s.sub.y; y < s.sub.bottom(); ++y) {
        std::memcpy(tile_at(*tile, tx, ty, s.sub.x + dx, y + dy), tile_at(*src, s.tx, s.ty, s.sub.x, y),
                    static_cast<std::size_t>(s.sub.w) * 4);
      }
    }
    if (tile && !update_tile_bounds(*tile)) {
      out.set_tile(tx, ty, std::move(tile));
    }
  });
  return out;
}

IRect merge_onto(Raster &dst, const Raster &src, float opacity, BlendMode mode, ThreadPool &pool, const Mask *mask,
                 std::uint8_t mask_value) {
  if (opacity <= 0.0f) {
    return {};
  }
  MergeFn fn = select_merge(mode);
  std::vector<TileSpan> spans;
  std::vector<const MaskTile *> masks;
  for (int ty = 0; ty < src.tiles_y(); ++ty) {
    for (int tx = 0; tx < src.tiles_x(); ++tx) {
      const Tile *t = src.tile(tx, ty);
      if (!t || t->bounds.empty()) {
        continue;
      }
      const MaskTile *m = nullptr;
      if (mask) {
        m = layer_mask_tile(*mask, mask_value, tx, ty);
        if (m->uniform == 0) {
          continue;
        }
        if (m->uniform == 255) {
          m = nullptr;
        }
      }
      spans.push_back({tx, ty, absolute_bounds(*t, tx, ty)});
      masks.push_back(m);
    }
  }
  pool.parallel_for(spans.size(), [&](std::size_t i) {
    const TileSpan &s = spans[i];
    Tile &tile = dst.writable(s.tx, s.ty);
    fn(tile, *src.tile(s.tx, s.ty), s.tx, s.ty, s.sub, opacity, masks[i]);
    dst.finish(s.tx, s.ty);
  });
  IRect out;
  for (const TileSpan &s : spans) {
    out = unite(out, s.sub);
  }
  return out;
}

void composite_region(const std::vector<CompositeLayer> &layers, const IRect &rect, std::uint8_t *dst,
                      std::size_t stride, ThreadPool &pool) {
  if (rect.empty()) {
    return;
  }
  ActiveLayers active = active_layers(layers);
  Raster grid(rect.right(), rect.bottom());
  std::vector<TileSpan> spans = spans_of(grid, rect);
  pool.parallel_for(spans.size(), [&](std::size_t i) {
    const TileSpan &s = spans[i];
    composite_span_out(active, s.tx, s.ty, s.sub,
                       dst + static_cast<std::size_t>(s.sub.y - rect.y) * stride +
                           static_cast<std::size_t>(s.sub.x - rect.x) * 4,
                       stride);
  });
}

void composite_tile(const std::vector<CompositeLayer> &layers, int tx, int ty, const IRect &sub, std::uint8_t *dst,
                    std::size_t stride) {
  if (sub.empty()) {
    return;
  }
  composite_span_out(active_layers(layers), tx, ty, sub, dst, stride);
}

void thumbnail_size(int width, int height, int max, int &out_width, int &out_height) {
  if (width <= max && height <= max) {
    out_width = width;
    out_height = height;
    return;
  }
  if (width >= height) {
    out_width = max;
    out_height = std::max(1, static_cast<int>((static_cast<std::int64_t>(height) * max * 2 + width) / (2 * width)));
  } else {
    out_height = max;
    out_width = std::max(1, static_cast<int>((static_cast<std::int64_t>(width) * max * 2 + height) / (2 * height)));
  }
}

std::vector<std::uint8_t> thumbnail(const Raster &raster, int max, int &out_width, int &out_height, ThreadPool &pool) {
  const int w = raster.width();
  const int h = raster.height();
  thumbnail_size(w, h, max, out_width, out_height);
  const int tw = out_width;
  const int th = out_height;
  std::vector<std::uint8_t> out(static_cast<std::size_t>(tw) * static_cast<std::size_t>(th) * 4, 0);
  std::vector<int> xmap(static_cast<std::size_t>(w));
  for (int ox = 0; ox < tw; ++ox) {
    int x0 = static_cast<int>(static_cast<std::int64_t>(ox) * w / tw);
    int x1 = static_cast<int>(static_cast<std::int64_t>(ox + 1) * w / tw);
    for (int x = x0; x < x1; ++x) {
      xmap[static_cast<std::size_t>(x)] = ox;
    }
  }
  pool.parallel_for(static_cast<std::size_t>(th), [&](std::size_t oy_index) {
    int oy = static_cast<int>(oy_index);
    int y0 = static_cast<int>(static_cast<std::int64_t>(oy) * h / th);
    int y1 = static_cast<int>(static_cast<std::int64_t>(oy + 1) * h / th);
    std::vector<std::uint64_t> sums(static_cast<std::size_t>(tw) * 4, 0);
    for (int y = y0; y < y1; ++y) {
      int ty = y / kTileSize;
      for (int tx = 0; tx < raster.tiles_x(); ++tx) {
        const Tile *tile = raster.tile(tx, ty);
        if (!tile) {
          continue;
        }
        IRect r = raster.tile_rect(tx, ty);
        const std::uint8_t *p = tile_at(*tile, tx, ty, r.x, y);
        for (int x = r.x; x < r.right(); ++x, p += 4) {
          std::uint64_t a = p[3];
          if (a == 0) {
            continue;
          }
          std::uint64_t *s = sums.data() + static_cast<std::size_t>(xmap[static_cast<std::size_t>(x)]) * 4;
          s[0] += p[0] * a;
          s[1] += p[1] * a;
          s[2] += p[2] * a;
          s[3] += a;
        }
      }
    }
    for (int ox = 0; ox < tw; ++ox) {
      int x0 = static_cast<int>(static_cast<std::int64_t>(ox) * w / tw);
      int x1 = static_cast<int>(static_cast<std::int64_t>(ox + 1) * w / tw);
      std::uint64_t count = static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0);
      const std::uint64_t *s = sums.data() + static_cast<std::size_t>(ox) * 4;
      std::uint8_t *o =
          out.data() + (static_cast<std::size_t>(oy) * static_cast<std::size_t>(tw) + static_cast<std::size_t>(ox)) * 4;
      if (s[3] == 0) {
        continue;
      }
      for (int c = 0; c < 3; ++c) {
        o[c] = static_cast<std::uint8_t>((s[c] + s[3] / 2) / s[3]);
      }
      o[3] = static_cast<std::uint8_t>((s[3] + count / 2) / count);
    }
  });
  return out;
}

}
