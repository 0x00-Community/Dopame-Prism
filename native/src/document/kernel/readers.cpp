#include "editor/document/kernel/readers.hpp"

#include "editor/base/color_math.hpp"
#include "editor/color/color_profile.hpp"
#include "editor/operators/composite/plane.hpp"
#include "editor/operators/segment/find_photos.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/limits.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/psd/psd_document.hpp"
#include "editor/operators/composite/overflow.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/segment/edge_map.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/style/layer_style.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <sys/stat.h>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

namespace editor {

const Raster *Readers::mask_gray(const Document &doc, const LayerMask &mask) {
  return read_cache_.mask_gray(mask, doc.state.width, doc.state.height, pool_);
}

const Raster *Readers::fitted_outside(const Document &doc, const Layer &layer) {
  return read_cache_.fitted_outside(layer, doc.state.width, doc.state.height, pool_);
}

OverflowPtr Readers::outside(const Layer &layer) { return read_cache_.outside(layer, pool_); }

Raster Readers::outside_ghost(const Document &doc, const Overflow &o, const IRect &rect, int level, int dx, int dy) {
  const IRect whole{0, 0, doc.state.width, doc.state.height};
  const IRect want = intersect({rect.x << level, rect.y << level, rect.w << level, rect.h << level}, whole);
  Raster ghost(doc.state.width, doc.state.height);
  for (const IRect &s : subtract_rect(overflow_bounds(o), whole)) {
    const IRect moved = intersect({s.x + dx, s.y + dy, s.w, s.h}, want);
    copy_pixels(o.pixels, o.frame.x + dx, o.frame.y + dy, ghost, 0, 0, moved, pool_);
  }
  return ghost;
}

FoundPhotos Readers::find_photos(const Document &doc, int threshold) {
  const int w = doc.state.width;
  const int h = doc.state.height;
  const int step = std::max(1, (std::max(w, h) + 1023) / 1024);
  const int sw = (w + step - 1) / step;
  const int sh = (h + step - 1) / step;
  const std::vector<CompositeLayer> layers = composite_program(doc.state);
  std::vector<std::uint8_t> small(static_cast<std::size_t>(sw) * static_cast<std::size_t>(sh) * 4);
  std::vector<std::uint8_t> band(static_cast<std::size_t>(w) * 4 * static_cast<std::size_t>(step));
  for (int sy = 0; sy < sh; ++sy) {
    const int y0 = sy * step;
    const int rows = std::min(step, h - y0);
    composite_region(layers, IRect{0, y0, w, rows}, band.data(), static_cast<std::size_t>(w) * 4, pool_);
    pool_.parallel_for(static_cast<std::size_t>(sw), [&](std::size_t sx) {
      const int x0 = static_cast<int>(sx) * step;
      const int cols = std::min(step, w - x0);
      std::array<unsigned, 4> sum{0, 0, 0, 0};
      for (int r = 0; r < rows; ++r) {
        const std::uint8_t *p = band.data() + (static_cast<std::size_t>(r) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x0)) * 4;
        for (int c = 0; c < cols * 4; ++c) {
          sum[static_cast<std::size_t>(c % 4)] += p[c];
        }
      }
      const unsigned count = static_cast<unsigned>(rows * cols);
      std::uint8_t *o = small.data() + (static_cast<std::size_t>(sy) * static_cast<std::size_t>(sw) + sx) * 4;
      for (int c = 0; c < 4; ++c) {
        o[c] = static_cast<std::uint8_t>((sum[static_cast<std::size_t>(c)] + count / 2) / count);
      }
    });
  }
  return FoundPhotos{editor::find_photos(small.data(), sw, sh, threshold), step};
}

std::array<std::uint32_t, 1024> Readers::histogram(const Document &doc) {
  const int w = doc.state.width;
  const int h = doc.state.height;
  constexpr int kBand = 512;
  constexpr int kChunkRows = 16;
  const int bands = (h + kBand - 1) / kBand;
  const std::vector<CompositeLayer> layers = composite_program(doc.state);
  std::vector<std::array<std::uint32_t, 1024>> bins;
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * kBand * 4);
  for (int b = 0; b < bands; ++b) {
    const IRect band{0, b * kBand, w, std::min(kBand, h - b * kBand)};
    composite_region(layers, band, px.data(), static_cast<std::size_t>(band.w) * 4, pool_);
    const int chunks = (band.h + kChunkRows - 1) / kChunkRows;
    const std::size_t base = bins.size();
    bins.resize(base + static_cast<std::size_t>(chunks));
    pool_.parallel_for(static_cast<std::size_t>(chunks), [&](std::size_t c) {
      std::array<std::uint32_t, 1024> &bin = bins[base + c];
      bin.fill(0);
      const std::size_t from = c * kChunkRows * static_cast<std::size_t>(band.w) * 4;
      const std::size_t to =
          std::min<std::size_t>(static_cast<std::size_t>(band.h) * static_cast<std::size_t>(band.w) * 4,
                                (c + 1) * kChunkRows * static_cast<std::size_t>(band.w) * 4);
      for (std::size_t i = from; i < to; i += 4) {
        if (px[i + 3] == 0) {
          continue;
        }
        ++bin[px[i]];
        ++bin[256 + px[i + 1]];
        ++bin[512 + px[i + 2]];
        const int l = (luma601_milli(px[i], px[i + 1], px[i + 2]) + 500) / 1000;
        ++bin[768 + static_cast<std::size_t>(l)];
      }
    });
  }
  std::array<std::uint32_t, 1024> total{};
  for (const auto &bin : bins) {
    for (std::size_t i = 0; i < total.size(); ++i) {
      total[i] += bin[i];
    }
  }
  return total;
}

Blob Readers::composite_planes(const Document &doc, const IRect &rect) {
  const std::size_t n = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
  std::vector<std::uint8_t> split(n * 8);
  composite_region_deep(composite_program(doc.state), rect, split.data(), static_cast<std::size_t>(rect.w) * 8, pool_);
  Blob blob = make_blob(n * 8);
  std::uint8_t *hi = blob.bytes();
  std::uint8_t *lo = hi + n * 4;
  pool_.parallel_for(static_cast<std::size_t>(rect.h), [&](std::size_t r) {
    for (std::size_t i = r * static_cast<std::size_t>(rect.w); i < (r + 1) * static_cast<std::size_t>(rect.w); ++i) {
      std::memcpy(hi + i * 4, split.data() + i * 8, 4);
      std::memcpy(lo + i * 4, split.data() + i * 8 + 4, 4);
    }
  });
  return blob;
}

Blob Readers::composite(const Document &doc, const IRect &rect, int level) {
  const std::size_t stride = static_cast<std::size_t>(rect.w) * 4;
  Blob blob = make_blob(stride * static_cast<std::size_t>(rect.h));
  if (level == 0) {
    composite_region(composite_program(doc.state), rect, blob.bytes(), stride, pool_);
  } else {
    std::vector<CompositeLayer> layers = composite_program(doc.state);
    std::vector<Raster> rasters;
    std::vector<MaskPtr> masks;
    rasters.reserve(layers.size());
    masks.reserve(layers.size());
    std::vector<std::uint8_t> rgba(stride * static_cast<std::size_t>(rect.h));
    std::vector<std::uint8_t> grey(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h));
    for (CompositeLayer &c : layers) {
      if (c.board) {
        c.clip = level_clip(c.clip, level);
      }
      if (c.op != CompositeOp::Layer && c.op != CompositeOp::Adjust) {
        continue;
      }
      if (c.index >= doc.state.layers.size()) {
        continue;
      }
      const Layer &l = doc.state.layers[c.index];
      if (c.op == CompositeOp::Layer) {
        read_level_rgba(*c.raster, rect, level, rgba.data(), stride, pool_);
        rasters.emplace_back(rect.right(), rect.bottom());
        write_pixels(rasters.back(), rect.x, rect.y, rgba.data(), rect.w, rect.h, stride, pool_);
        c.raster = &rasters.back();
        c.low = nullptr;
      }
      if (c.mask) {
        read_level_mask(*l.mask, doc.state.width, doc.state.height, rect, level, grey.data(),
                        static_cast<std::size_t>(rect.w), pool_);
        masks.push_back(mask_from_bytes(rect.right(), rect.bottom(), l.mask->value, rect, grey.data(),
                                        static_cast<std::size_t>(rect.w), pool_));
        c.mask = masks.back().get();
      }
    }
    composite_region(layers, rect, blob.bytes(), stride, pool_);
  }
  return blob;
}

void Readers::composite_to_srgb(const Document &doc, const IRect &rect, Blob &blob) {
  if (doc.state.profile) {
    transform_rgba(ColorTransform(*doc.state.profile, *srgb_profile()), blob.bytes(),
                   static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h), &pool_);
  }
}

Blob Readers::edges(const Document &doc, const IRect &rect) {
  const IRect canvas{0, 0, doc.state.width, doc.state.height};
  const IRect source = edge_source_rect(rect, canvas);
  std::vector<std::uint8_t> rgba(static_cast<std::size_t>(source.w) * static_cast<std::size_t>(source.h) * 4);
  composite_region(composite_program(doc.state), source, rgba.data(), static_cast<std::size_t>(source.w) * 4, pool_);
  Blob blob = make_blob(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h) * 4);
  edge_features(rgba.data(), source, rect, blob.bytes(), pool_);
  return blob;
}

std::vector<std::uint8_t> Readers::thumbnail(const Layer &layer, ThumbnailChannel channel, int max, int &w, int &h) {
  if (channel == ThumbnailChannel::Mask) {
    if (!layer.mask) {
      fail(StatusCode::NotFound, "layer " + layer.id + " has no mask");
    }
    return mask_thumbnail(*layer.mask, max, w, h, pool_);
  }
  if (channel == ThumbnailChannel::FilterMask) {
    if (!layer.smart || !layer.smart->mask) {
      fail(StatusCode::NotFound, "layer " + layer.id + " has no smart filter mask");
    }
    return mask_thumbnail(*layer.smart->mask, max, w, h, pool_);
  }
  return editor::thumbnail(layer.raster, max, w, h, pool_);
}

Json Readers::trace_alpha(const std::uint8_t *rgba, int w, int h, double tolerance) {
  std::vector<std::uint8_t> alpha(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
  for (std::size_t i = 0; i < alpha.size(); ++i) {
    alpha[i] = rgba[i * 4 + 3];
  }
  const MaskPtr mask = mask_from_bytes(w, h, 0, IRect{0, 0, w, h}, alpha.data(), static_cast<std::size_t>(w), pool_);
  return trace_selection(*mask, tolerance, pool_);
}

}
