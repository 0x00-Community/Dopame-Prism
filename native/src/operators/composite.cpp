#include "editor/operators/composite.hpp"

#include "editor/operators/adjust.hpp"
#include "editor/operators/layer_mask.hpp"
#include "editor/operators/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cstring>
#include <memory>

#if defined(__clang__)
#define EDITOR_VECTORIZE_LOOP _Pragma("clang loop vectorize(enable) interleave(enable)")
#else
#define EDITOR_VECTORIZE_LOOP
#endif

#include "raster_internal.hpp"

namespace editor {

using namespace raster_internal;

namespace {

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
                   const std::uint8_t *__restrict src, const std::uint8_t *__restrict lo,
                   const std::uint8_t *__restrict km, int n, float opacity) {
  constexpr int kChunk = 64;
  float sr[kChunk];
  float sg[kChunk];
  float sb[kChunk];
  float sa[kChunk];
  for (int base = 0; base < n; base += kChunk) {
    int m = std::min(kChunk, n - base);
    const std::uint8_t *p = src + static_cast<std::size_t>(base) * 4;
    if (lo) {
      const std::uint8_t *q = lo + static_cast<std::size_t>(base) * 4;
      for (int i = 0; i < m; ++i) {
        const float k = Masked ? static_cast<float>(km[base + i]) / 255.0f : 1.0f;
        sr[i] = static_cast<float>((p[i * 4] << 8) | q[i * 4]) / 65535.0f;
        sg[i] = static_cast<float>((p[i * 4 + 1] << 8) | q[i * 4 + 1]) / 65535.0f;
        sb[i] = static_cast<float>((p[i * 4 + 2] << 8) | q[i * 4 + 2]) / 65535.0f;
        sa[i] = static_cast<float>((p[i * 4 + 3] << 8) | q[i * 4 + 3]) / 65535.0f * k * opacity;
      }
    } else if constexpr (Masked) {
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
void composite_span(float *acc, int acc_w, std::size_t plane, const IRect &origin, const Tile &src, const Tile *low,
                    int tx, int ty, const IRect &sub, float opacity, const MaskTile *mask) {
  for (int y = sub.y; y < sub.bottom(); ++y) {
    std::size_t offset = static_cast<std::size_t>(y - origin.y) * static_cast<std::size_t>(acc_w) +
                         static_cast<std::size_t>(sub.x - origin.x);
    float *r = acc + offset;
    const std::uint8_t *lo = low ? tile_at(*low, tx, ty, sub.x, y) : nullptr;
    if (mask) {
      composite_row<M, true>(r, r + plane, r + 2 * plane, r + 3 * plane, tile_at(src, tx, ty, sub.x, y), lo,
                             mask_row(*mask, sub.x - tx * kTileSize, y - ty * kTileSize), sub.w, opacity);
    } else {
      composite_row<M, false>(r, r + plane, r + 2 * plane, r + 3 * plane, tile_at(src, tx, ty, sub.x, y), lo, nullptr,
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

using CompositeFn = void (*)(float *, int, std::size_t, const IRect &, const Tile &, const Tile *, int, int,
                             const IRect &, float, const MaskTile *);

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

void adjust_span(float *acc, std::size_t plane, const IRect &sub, int tx, int ty, const AdjustMap &map,
                 const CompositeLayer &entry, const MaskTile *mask, bool deep) {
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
      float target[3];
      if (deep) {
        map.apply_deep(rgb, target);
      } else {
        const std::uint8_t q[3] = {quantize8(rgb[0]), quantize8(rgb[1]), quantize8(rgb[2])};
        map.apply(q, target);
      }
      float opaque = 1.0f;
      composite_pixel(entry.mode, rgb, opaque, target, k);
      acc[i] = rgb[0];
      acc[i + plane] = rgb[1];
      acc[i + 2 * plane] = rgb[2];
    }
  }
}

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
                        std::size_t stride, bool deep = false) {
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
                  mask && mask->uniform == 255 ? nullptr : mask, deep);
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
    const Tile *low = nullptr;
    if (deep && entry.low) {
      low = entry.low->tile(tx, ty) ? entry.low->tile(tx, ty) : tile;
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
      thread_local std::vector<float> keep;
      keep.assign(acc.begin() + static_cast<std::ptrdiff_t>(3 * plane), acc.end());
      float *a = acc.data() + 3 * plane;
      for (std::size_t i = 0; i < plane; ++i) {
        a[i] = keep[i] > 0.0f ? 1.0f : 0.0f;
      }
      active.fns[li](acc.data(), sub.w, plane, sub, *tile, low, tx, ty, part, active.layers[li].opacity, mask);
      std::copy(keep.begin(), keep.end(), a);
      continue;
    }
    active.fns[li](acc.data(), sub.w, plane, sub, *tile, low, tx, ty, part, active.layers[li].opacity, mask);
  }
  if (deep) {
    for (int y = sub.y; y < sub.bottom(); ++y) {
      const std::size_t row = static_cast<std::size_t>(y - sub.y) * static_cast<std::size_t>(sub.w);
      std::uint8_t *out = dst + static_cast<std::size_t>(y - sub.y) * stride;
      for (int x = 0; x < sub.w; ++x) {
        for (int c = 0; c < 4; ++c) {
          const float v = std::clamp(acc[row + static_cast<std::size_t>(x) + static_cast<std::size_t>(c) * plane], 0.0f, 1.0f);
          const unsigned w = static_cast<unsigned>(std::lround(v * 65535.0f));
          out[x * 8 + c] = static_cast<std::uint8_t>(w >> 8);
          out[x * 8 + 4 + c] = static_cast<std::uint8_t>(w & 255u);
        }
      }
    }
    return;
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

void composite_region_deep(const std::vector<CompositeLayer> &layers, const IRect &rect, std::uint8_t *dst,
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
                           static_cast<std::size_t>(s.sub.x - rect.x) * 8,
                       stride, true);
  });
}

void composite_tile(const std::vector<CompositeLayer> &layers, int tx, int ty, const IRect &sub, std::uint8_t *dst,
                    std::size_t stride) {
  if (sub.empty()) {
    return;
  }
  composite_span_out(active_layers(layers), tx, ty, sub, dst, stride);
}

}
