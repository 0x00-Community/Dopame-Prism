#include "editor/document/kernel/read_cache.hpp"

#include "editor/operators/composite/overflow.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"

#include <vector>

namespace editor {

OverflowPtr ReadCache::outside(const Layer &layer, ThreadPool &pool) {
  if (!layer.outside || !layer.mask || !layer.mask->enabled) {
    return layer.outside;
  }
  const LayerMask view = display_view(*layer.mask);
  if (masked_source_ != layer.outside || masked_grid_ != view.grid || masked_outside_ != layer.mask->outside ||
      masked_value_ != view.value) {
    masked_ = masked_overflow(layer.outside, &*layer.mask, pool);
    masked_source_ = layer.outside;
    masked_grid_ = view.grid;
    masked_outside_ = layer.mask->outside;
    masked_value_ = view.value;
  }
  return masked_;
}

const Raster *ReadCache::fitted_outside(const Layer &layer, int width, int height, ThreadPool &pool) {
  const OverflowPtr source = outside(layer, pool);
  if (!source) {
    return nullptr;
  }
  if (ghost_source_ != source || ghost_.width() != width || ghost_.height() != height) {
    ghost_ = fit_overflow(*source, width, height, pool);
    ghost_source_ = source;
  }
  return &ghost_;
}

const Raster *ReadCache::mask_gray(const LayerMask &mask, int width, int height, ThreadPool &pool) {
  const LayerMask m = display_view(mask);
  if (mask_view_source_ != m.grid || mask_view_value_ != m.value || mask_view_.width() != width ||
      mask_view_.height() != height) {
    const IRect whole{0, 0, width, height};
    const std::size_t n = static_cast<std::size_t>(whole.w) * static_cast<std::size_t>(whole.h);
    std::vector<std::uint8_t> grey(n);
    read_layer_mask(m, whole, grey.data(), static_cast<std::size_t>(whole.w), pool);
    std::vector<std::uint8_t> rgba(n * 4);
    for (std::size_t i = 0; i < n; ++i) {
      rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = grey[i];
      rgba[i * 4 + 3] = 255;
    }
    mask_view_ = Raster(whole.w, whole.h);
    write_pixels(mask_view_, 0, 0, rgba.data(), whole.w, whole.h, static_cast<std::size_t>(whole.w) * 4, pool);
    mask_view_source_ = m.grid;
    mask_view_value_ = m.value;
  }
  return &mask_view_;
}

}
