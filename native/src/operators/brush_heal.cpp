#include "editor/brush.hpp"

#include "editor/blend.hpp"
#include "editor/layer_mask.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "brush_internal.hpp"

namespace editor {

using namespace brush_internal;

namespace brush_internal {

// Healing Brush (protocol §5): over the stroke's box plus a one-pixel ring, d = target -
// source is kept outside the stroke and made harmonic inside it (red-black SOR), so the
// source's texture takes the target's colours at the stroke's edge; f = source + d is
// mixed in by the brush coverage.
IRect apply_heal(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask) {
  const IRect canvas = raster.canvas();
  const IRect box = stroke_bounds(params, canvas);
  if (box.empty()) {
    return {};
  }
  const IRect work = intersect({box.x - 1, box.y - 1, box.w + 2, box.h + 2}, canvas);
  const int w = work.w;
  const int h = work.h;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  // Coverage, as the brush computes it.
  std::vector<float> keep(n, 1.0f);
  const float r = brush_radius(params.size);
  const float inner = brush_inner(r, params.hardness);
  const float den = 1.0f - inner;
  const IRect region = stroke_region(params, canvas);
  for (std::size_t i = 0; i + 1 < params.dabs.size(); i += 2) {
    const float cx = params.dabs[i];
    const float cy = params.dabs[i + 1];
    const IRect b = intersect(dab_box(cx, cy, r, region), work);
    for (int y = b.y; y < b.bottom(); ++y) {
      const float dy = (static_cast<float>(y) + 0.5f) - cy;
      dab_row(keep.data() + static_cast<std::size_t>(y - work.y) * static_cast<std::size_t>(w) + (b.x - work.x), b.x,
              b.w, cx, dy, r, inner, den, params.flow, tip_of(params));
    }
  }
  std::vector<float> s(n, 0.0f);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
      float v = (1.0f - keep[i]) * params.opacity;
      if (mask && v > 0.0f) {
        v *= unorm8(mask->at(work.x + x, work.y + y));
      }
      s[i] = v;
    }
  }
  // Target and source (the layer before the stroke, at the offset; transparent outside).
  const Raster before = raster;
  std::vector<std::uint8_t> tgt(n * 4);
  std::vector<std::uint8_t> src(n * 4);
  for (int y = 0; y < h; ++y) {
    source_row(before, work.x, work.y + y, w,
               tgt.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4);
    source_row(before, work.x - params.clone_dx, work.y + y - params.clone_dy, w,
               src.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4);
  }
  std::vector<float> d(n * 3);
  for (std::size_t i = 0; i < n; ++i) {
    for (int c = 0; c < 3; ++c) {
      d[i * 3 + c] = s[i] > 0.0f ? 0.0f : unorm8(tgt[i * 4 + c]) - unorm8(src[i * 4 + c]);
    }
  }
  // Inside pixels start from the mean of the boundary differences, then relax.
  {
    double sum[3] = {0, 0, 0};
    std::size_t count = 0;
    for (std::size_t i = 0; i < n; ++i) {
      if (s[i] <= 0.0f) {
        for (int c = 0; c < 3; ++c) {
          sum[c] += d[i * 3 + c];
        }
        ++count;
      }
    }
    for (std::size_t i = 0; i < n && count > 0; ++i) {
      if (s[i] > 0.0f) {
        for (int c = 0; c < 3; ++c) {
          d[i * 3 + c] = static_cast<float>(sum[c] / static_cast<double>(count));
        }
      }
    }
  }
  const float omega = 1.9f;
  for (int iter = 0; iter < 4000; ++iter) {
    std::vector<float> worst(static_cast<std::size_t>(h), 0.0f);
    for (int colour = 0; colour < 2; ++colour) {
      pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t yy) {
        const int y = static_cast<int>(yy);
        for (int x = (y + colour) % 2; x < w; x += 2) {
          const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
          if (s[i] <= 0.0f || x == 0 || y == 0 || x == w - 1 || y == h - 1) {
            continue;
          }
          for (int c = 0; c < 3; ++c) {
            const float avg =
                0.25f * (d[(i - 1) * 3 + c] + d[(i + 1) * 3 + c] + d[(i - static_cast<std::size_t>(w)) * 3 + c] +
                         d[(i + static_cast<std::size_t>(w)) * 3 + c]);
            const float delta = omega * (avg - d[i * 3 + c]);
            d[i * 3 + c] += delta;
            worst[yy] = std::max(worst[yy], std::fabs(delta));
          }
        }
      });
    }
    if (*std::max_element(worst.begin(), worst.end()) < 0.2f / 255.0f) {
      break;
    }
  }
  // Mix the healed colours in by coverage; alpha follows the source like the clone.
  std::vector<std::uint8_t> out(static_cast<std::size_t>(box.w) * static_cast<std::size_t>(box.h) * 4);
  for (int y = box.y; y < box.bottom(); ++y) {
    for (int x = box.x; x < box.right(); ++x) {
      const std::size_t i =
          static_cast<std::size_t>(y - work.y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x - work.x);
      std::uint8_t *o = out.data() + (static_cast<std::size_t>(y - box.y) * static_cast<std::size_t>(box.w) +
                                      static_cast<std::size_t>(x - box.x)) *
                                         4;
      const float k = s[i];
      for (int c = 0; c < 3; ++c) {
        const float t = unorm8(tgt[i * 4 + c]);
        const float f = std::clamp(unorm8(src[i * 4 + c]) + d[i * 3 + c], 0.0f, 1.0f);
        o[c] = quantize8(t + (f - t) * k);
      }
      const float ta = unorm8(tgt[i * 4 + 3]);
      o[3] = quantize8(ta + (unorm8(src[i * 4 + 3]) - ta) * k);
    }
  }
  write_pixels(raster, box.x, box.y, out.data(), box.w, box.h, static_cast<std::size_t>(box.w) * 4, pool);
  return box;
}

// Spot Healing (Photoshop's Proximity Match): of the 8 directions at 1.5 x the brush
// size from the stroke, the offset whose shifted ring (the box's one-pixel border)
// best matches the target's ring, with the shifted box inside the canvas.
std::pair<int, int> spot_source(const Raster &raster, const StrokeParams &params) {
  const IRect canvas = raster.canvas();
  const IRect box = stroke_bounds(params, canvas);
  const IRect ring = intersect({box.x - 1, box.y - 1, box.w + 2, box.h + 2}, canvas);
  const int dist = std::max(2, static_cast<int>(std::lround(params.size * 1.5f)));
  std::vector<std::uint8_t> row(static_cast<std::size_t>(ring.w) * 4);
  std::vector<std::uint8_t> other(row.size());
  auto edge = [&](int y) { return y == ring.y || y == ring.bottom() - 1; };
  double best = -1.0;
  std::pair<int, int> pick{dist, 0};
  for (int k = 0; k < 8; ++k) {
    const double a = k * 3.14159265358979323846 / 4.0;
    const int dx = static_cast<int>(std::lround(std::cos(a) * dist));
    const int dy = static_cast<int>(std::lround(std::sin(a) * dist));
    const IRect shifted{ring.x - dx, ring.y - dy, ring.w, ring.h};
    if (intersect(shifted, canvas) != shifted) {
      continue;
    }
    double sum = 0.0;
    for (int y = ring.y; y < ring.bottom(); ++y) {
      source_row(raster, ring.x, y, ring.w, row.data());
      source_row(raster, ring.x - dx, y - dy, ring.w, other.data());
      for (int x = 0; x < ring.w; ++x) {
        if (!edge(y) && x != 0 && x != ring.w - 1) {
          continue;
        }
        for (int c = 0; c < 4; ++c) {
          const double e = static_cast<double>(row[static_cast<std::size_t>(x) * 4 + c]) -
                           other[static_cast<std::size_t>(x) * 4 + c];
          sum += e * e;
        }
      }
    }
    if (best < 0.0 || sum < best) {
      best = sum;
      pick = {dx, dy};
    }
  }
  return pick;
}

}

}
