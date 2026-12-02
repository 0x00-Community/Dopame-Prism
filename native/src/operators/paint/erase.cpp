#include "editor/operators/paint/erase.hpp"

#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/paint/brush.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace editor {

IRect background_erase(Raster &raster, const BackgroundEraseParams &params, ThreadPool &pool, const Mask *selection) {
  const Raster before = raster;
  const IRect canvas = raster.canvas();
  const int tol = params.tolerance;
  const bool once = params.once;
  const bool contiguous = params.contiguous;
  const bool protect = params.protect;
  const Rgba8 &keep = params.keep;
  const std::vector<double> &dabs = params.dabs;
  const float r = brush_radius(static_cast<float>(params.size));
  const float inner = brush_inner(r, params.hardness);
  auto sample = [&](int x, int y) -> Rgba8 {
    const std::uint8_t *p = before.pixel(std::clamp(x, 0, canvas.w - 1), std::clamp(y, 0, canvas.h - 1));
    return p ? Rgba8{{p[0], p[1], p[2], p[3]}} : Rgba8{{0, 0, 0, 0}};
  };
  auto near = [&](const std::uint8_t *p, const Rgba8 &ref) {
    return std::abs(p[0] - ref[0]) <= tol && std::abs(p[1] - ref[1]) <= tol && std::abs(p[2] - ref[2]) <= tol;
  };
  Rgba8 ref = sample(static_cast<int>(dabs[0]), static_cast<int>(dabs[1]));
  IRect affected;
  for (std::size_t k = 0; k + 1 < dabs.size(); k += 2) {
    const float cx = static_cast<float>(dabs[k]);
    const float cy = static_cast<float>(dabs[k + 1]);
    if (!once) {
      ref = sample(static_cast<int>(std::floor(cx)), static_cast<int>(std::floor(cy)));
    }
    const IRect box = intersect({static_cast<int>(std::floor(cx - r)), static_cast<int>(std::floor(cy - r)),
                                 static_cast<int>(std::ceil(2 * r)) + 2, static_cast<int>(std::ceil(2 * r)) + 2},
                                canvas);
    if (box.empty() || ref[3] == 0) {
      continue;
    }
    const std::size_t stride = static_cast<std::size_t>(box.w) * 4;
    std::vector<std::uint8_t> src(stride * static_cast<std::size_t>(box.h));
    std::vector<std::uint8_t> px(src.size());
    read_pixels(before, box, src.data(), stride, pool);
    read_pixels(raster, box, px.data(), stride, pool);
    const std::size_t n = static_cast<std::size_t>(box.w) * static_cast<std::size_t>(box.h);
    std::vector<float> cov(n, 0.0f);
    std::vector<std::uint8_t> match(n, 0);
    for (int y = 0; y < box.h; ++y) {
      for (int x = 0; x < box.w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * box.w + x;
        const float dx = (box.x + x + 0.5f) - cx;
        const float dy = (box.y + y + 0.5f) - cy;
        cov[i] = brush_falloff(std::sqrt(dx * dx + dy * dy) / r, inner);
        const std::uint8_t *p = src.data() + i * 4;
        match[i] = cov[i] > 0.0f && p[3] > 0 && near(p, ref) && !(protect && near(p, keep)) ? 1 : 0;
      }
    }
    if (contiguous) {
      std::vector<std::uint8_t> reach(n, 0);
      std::vector<std::uint32_t> queue;
      const int sx = std::clamp(static_cast<int>(std::floor(cx)) - box.x, 0, box.w - 1);
      const int sy = std::clamp(static_cast<int>(std::floor(cy)) - box.y, 0, box.h - 1);
      const std::size_t s0 = static_cast<std::size_t>(sy) * box.w + sx;
      if (match[s0]) {
        reach[s0] = 1;
        queue.push_back(static_cast<std::uint32_t>(s0));
      }
      while (!queue.empty()) {
        const std::uint32_t i = queue.back();
        queue.pop_back();
        const int x = static_cast<int>(i % static_cast<std::uint32_t>(box.w));
        const int y = static_cast<int>(i / static_cast<std::uint32_t>(box.w));
        const int nx[4] = {x - 1, x + 1, x, x};
        const int ny[4] = {y, y, y - 1, y + 1};
        for (int q = 0; q < 4; ++q) {
          if (nx[q] < 0 || ny[q] < 0 || nx[q] >= box.w || ny[q] >= box.h) {
            continue;
          }
          const std::size_t j = static_cast<std::size_t>(ny[q]) * box.w + nx[q];
          if (match[j] && !reach[j]) {
            reach[j] = 1;
            queue.push_back(static_cast<std::uint32_t>(j));
          }
        }
      }
      match.swap(reach);
    }
    bool any = false;
    for (std::size_t i = 0; i < n; ++i) {
      if (!match[i]) {
        continue;
      }
      float k = cov[i];
      if (selection) {
        k *= unorm8(selection->at(box.x + static_cast<int>(i % box.w), box.y + static_cast<int>(i / box.w)));
      }
      if (k <= 0.0f) {
        continue;
      }
      std::uint8_t *p = px.data() + i * 4;
      p[3] = quantize8(unorm8(p[3]) * (1.0f - k));
      any = true;
    }
    if (any) {
      write_pixels(raster, box.x, box.y, px.data(), box.w, box.h, stride, pool);
      affected = unite(affected, box);
    }
  }
  return affected;
}

IRect magic_erase(Raster &raster, const Mask &region, const MagicEraseParams &params, ThreadPool &pool,
                  const Mask *selection) {
  const IRect canvas = raster.canvas();
  const bool antialias = params.antialias;
  const float opacity = params.opacity;
  IRect rect = intersect(region.bounds(), raster.bounds());
  if (antialias && !rect.empty()) {
    rect = intersect({rect.x - 1, rect.y - 1, rect.w + 2, rect.h + 2}, canvas);
  }
  if (selection) {
    rect = intersect(rect, selection->bounds());
  }
  if (rect.empty() || opacity == 0.0f) {
    return {};
  }
  const std::size_t stride = static_cast<std::size_t>(rect.w) * 4;
  std::vector<std::uint8_t> px(stride * static_cast<std::size_t>(rect.h));
  read_pixels(raster, rect, px.data(), stride, pool);
  auto cover = [&](int qx, int qy) -> float {
    if (!antialias) {
      return unorm8(region.at(qx, qy));
    }
    int sum = 0;
    for (int j = -1; j <= 1; ++j) {
      for (int i = -1; i <= 1; ++i) {
        const int sx = std::min(std::max(qx + i, 0), canvas.w - 1);
        const int sy = std::min(std::max(qy + j, 0), canvas.h - 1);
        sum += region.at(sx, sy);
      }
    }
    return static_cast<float>(sum) / (9.0f * 255.0f);
  };
  pool.parallel_for(static_cast<std::size_t>(rect.h), [&](std::size_t r) {
    const int qy = rect.y + static_cast<int>(r);
    std::uint8_t *row = px.data() + r * stride;
    for (int i = 0; i < rect.w; ++i) {
      const int qx = rect.x + i;
      float k = cover(qx, qy) * opacity;
      if (selection) {
        k *= unorm8(selection->at(qx, qy));
      }
      if (k > 0.0f) {
        row[i * 4 + 3] = quantize8(unorm8(row[i * 4 + 3]) * (1.0f - k));
      }
    }
  });
  write_pixels(raster, rect.x, rect.y, px.data(), rect.w, rect.h, stride, pool);
  return rect;
}

}
