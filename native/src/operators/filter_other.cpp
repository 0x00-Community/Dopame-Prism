#include "editor/filter.hpp"

#include "editor/blend.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>

#include "filter_internal.hpp"

namespace editor {

using namespace filter_internal;

namespace filter_internal {

// HSB/HSL: each pixel's hue (0..360 -> 0..255), saturation and brightness (HSB) or
// lightness (HSL) written into R, G and B; alpha unchanged.
IRect apply_hsb_hsl(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(raster, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> out(orig.size());
  const bool hsl = params.angle != 0.0;
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    for (int x = 0; x < region.w; ++x) {
      const std::size_t o = ry * stride + static_cast<std::size_t>(x) * 4;
      const float r = static_cast<float>(orig[o]);
      const float g = static_cast<float>(orig[o + 1]);
      const float b = static_cast<float>(orig[o + 2]);
      const float mx = std::max({r, g, b});
      const float mn = std::min({r, g, b});
      const float d = mx - mn;
      float h = 0.0f;
      if (d > 0.0f) {
        h = mx == r ? (g - b) / d : mx == g ? (b - r) / d + 2.0f : (r - g) / d + 4.0f;
        h = h < 0.0f ? h + 6.0f : h;
      }
      float s = 0.0f;
      float v = 0.0f;
      if (hsl) {
        v = (mx + mn) * 0.5f;
        const float denom = 255.0f - std::fabs(mx + mn - 255.0f);
        s = denom > 0.0f ? d / denom * 255.0f : 0.0f;
      } else {
        v = mx;
        s = mx > 0.0f ? d / mx * 255.0f : 0.0f;
      }
      const float filtered[4] = {std::floor(h / 6.0f * 255.0f + 0.5f) / 255.0f, std::floor(s + 0.5f) / 255.0f,
                                 std::floor(v + 0.5f) / 255.0f, unorm8(orig[o + 3])};
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x)]) : 1.0f;
      mix_straight(orig.data() + o, filtered, k, out.data() + o);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Custom: per colour channel floor(sum(k * v) / scale + offset + 0.5) over the 5x5
// neighbourhood of straight bytes (edges repeated), clamped; alpha unchanged.
IRect apply_custom(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const IRect src = intersect(expand(region, 2), canvas);
  const std::size_t sstride = static_cast<std::size_t>(src.w) * 4;
  std::vector<std::uint8_t> in(sstride * static_cast<std::size_t>(src.h));
  read_pixels(raster, src, in.data(), sstride, pool);
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  auto at = [&](int x, int y) {
    const int sx = std::min(std::max(x, 0), canvas.w - 1) - src.x;
    const int sy = std::min(std::max(y, 0), canvas.h - 1) - src.y;
    return in.data() + static_cast<std::size_t>(sy) * sstride + static_cast<std::size_t>(sx) * 4;
  };
  const float scale = static_cast<float>(params.scale);
  const float offset = static_cast<float>(params.offset);
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      float sum[3] = {};
      for (int j = -2; j <= 2; ++j) {
        for (int i = -2; i <= 2; ++i) {
          const int k = params.kernel[static_cast<std::size_t>((j + 2) * 5 + i + 2)];
          if (k == 0) {
            continue;
          }
          const std::uint8_t *p = at(x + i, y + j);
          for (int c = 0; c < 3; ++c) {
            sum[c] += static_cast<float>(k) * static_cast<float>(p[c]);
          }
        }
      }
      const std::uint8_t *o = at(x, y);
      float filtered[4];
      for (int c = 0; c < 3; ++c) {
        filtered[c] = std::clamp(std::floor(sum[c] / scale + offset + 0.5f), 0.0f, 255.0f) / 255.0f;
      }
      filtered[3] = unorm8(o[3]);
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(o, filtered, k, out.data() + ry * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Average: the premultiplied mean over the selection (weighted by its coverage) or the
// canvas, written over it through the selection.
IRect apply_average(Raster &raster, ThreadPool &pool, const Mask *selection) {
  IRect region = raster.canvas();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(raster, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  double acc[4] = {};
  double total = 0.0;
  for (std::size_t i = 0; i < static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h); ++i) {
    const double w = selection ? sel[i] / 255.0 : 1.0;
    const double pa = orig[i * 4 + 3] / 255.0;
    for (int c = 0; c < 3; ++c) {
      acc[c] += w * orig[i * 4 + c] / 255.0 * pa;
    }
    acc[3] += w * pa;
    total += w;
  }
  float mean[4] = {};
  for (int c = 0; c < 3; ++c) {
    mean[c] = acc[3] > 0.0 ? static_cast<float>(std::min(1.0, acc[c] / acc[3])) : 0.0f;
  }
  mean[3] = total > 0.0 ? static_cast<float>(acc[3] / total) : 0.0f;
  std::vector<std::uint8_t> out(orig.size());
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    for (int x = 0; x < region.w; ++x) {
      const std::size_t i = ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x);
      mix_straight(orig.data() + i * 4, mean, selection ? unorm8(sel[i]) : 1.0f, out.data() + i * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

}

}
