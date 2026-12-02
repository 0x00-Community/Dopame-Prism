#include "editor/operators/paint/retouch.hpp"

#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <vector>

#include "brush_internal.hpp"

namespace editor {

IRect apply_patch(Raster &raster, const Mask &selection, int dx, int dy, bool destination, ThreadPool &pool) {
  const IRect canvas = raster.canvas();
  const IRect sel = intersect(selection.bounds(), canvas);
  if (sel.empty()) {
    return {};
  }
  const int sx = destination ? dx : 0;
  const int sy = destination ? dy : 0;
  const IRect box = intersect({sel.x + sx, sel.y + sy, sel.w, sel.h}, canvas);
  if (box.empty()) {
    return {};
  }
  const IRect work = intersect({box.x - 1, box.y - 1, box.w + 2, box.h + 2}, canvas);
  std::vector<float> s(static_cast<std::size_t>(work.w) * static_cast<std::size_t>(work.h), 0.0f);
  for (int y = box.y; y < box.bottom(); ++y) {
    for (int x = box.x; x < box.right(); ++x) {
      const std::size_t i = static_cast<std::size_t>(y - work.y) * static_cast<std::size_t>(work.w) +
                            static_cast<std::size_t>(x - work.x);
      s[i] = unorm8(selection.at(x - sx, y - sy));
    }
  }
  return brush_internal::heal_region(raster, box, work, s, destination ? dx : -dx, destination ? dy : -dy, pool);
}

namespace {

float redness(const std::uint8_t *p) {
  const float r = p[0];
  const float m = std::max(p[1], p[2]);
  return r > 40.0f ? std::max(0.0f, (r - m) / r) : 0.0f;
}

}

IRect apply_red_eye(Raster &raster, int x, int y, double pupil, double darken, ThreadPool &pool,
                    const Mask *selection) {
  const IRect canvas = raster.canvas();
  const int reach = std::clamp(std::min(canvas.w, canvas.h) / 6, 24, 400);
  const IRect win = intersect({x - reach, y - reach, 2 * reach + 1, 2 * reach + 1}, canvas);
  if (win.empty() || x < 0 || y < 0 || x >= canvas.w || y >= canvas.h) {
    return {};
  }
  const int w = win.w;
  const int h = win.h;
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  read_pixels(raster, win, px.data(), static_cast<std::size_t>(w) * 4, pool);
  const auto at = [&](int ix, int iy) {
    return px.data() + (static_cast<std::size_t>(iy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(ix)) * 4;
  };
  int seed_x = -1;
  int seed_y = -1;
  float best = 0.2f;
  const int near = std::max(6, reach / 8);
  for (int iy = std::max(0, y - win.y - near); iy <= std::min(h - 1, y - win.y + near); ++iy) {
    for (int ix = std::max(0, x - win.x - near); ix <= std::min(w - 1, x - win.x + near); ++ix) {
      const float v = redness(at(ix, iy));
      if (v > best) {
        best = v;
        seed_x = ix;
        seed_y = iy;
      }
    }
  }
  if (seed_x < 0) {
    return {};
  }
  const float threshold = static_cast<float>(0.45 - 0.35 * std::clamp(pupil, 0.0, 1.0)) * best / 0.8f;
  std::vector<float> region(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0.0f);
  std::deque<std::pair<int, int>> queue{{seed_x, seed_y}};
  region[static_cast<std::size_t>(seed_y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(seed_x)] = 1.0f;
  while (!queue.empty()) {
    const auto [cx, cy] = queue.front();
    queue.pop_front();
    for (int oy = -1; oy <= 1; ++oy) {
      for (int ox = -1; ox <= 1; ++ox) {
        const int nx = cx + ox;
        const int ny = cy + oy;
        if (nx < 0 || ny < 0 || nx >= w || ny >= h) {
          continue;
        }
        float &r = region[static_cast<std::size_t>(ny) * static_cast<std::size_t>(w) + static_cast<std::size_t>(nx)];
        if (r == 0.0f && redness(at(nx, ny)) > threshold) {
          r = 1.0f;
          queue.emplace_back(nx, ny);
        }
      }
    }
  }
  std::vector<float> soft(region.size(), 0.0f);
  for (int iy = 0; iy < h; ++iy) {
    for (int ix = 0; ix < w; ++ix) {
      float sum = 0.0f;
      for (int oy = -1; oy <= 1; ++oy) {
        for (int ox = -1; ox <= 1; ++ox) {
          const int nx = std::clamp(ix + ox, 0, w - 1);
          const int ny = std::clamp(iy + oy, 0, h - 1);
          sum += region[static_cast<std::size_t>(ny) * static_cast<std::size_t>(w) + static_cast<std::size_t>(nx)];
        }
      }
      const std::size_t i = static_cast<std::size_t>(iy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(ix);
      const float red = std::min(1.0f, redness(at(ix, iy)) / std::max(threshold, 0.05f));
      soft[i] = std::max(region[i], sum / 9.0f * red);
    }
  }
  IRect touched;
  const float keep = 1.0f - 0.85f * static_cast<float>(std::clamp(darken, 0.0, 1.0));
  for (int iy = 0; iy < h; ++iy) {
    for (int ix = 0; ix < w; ++ix) {
      const std::size_t i = static_cast<std::size_t>(iy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(ix);
      float k = soft[i];
      if (k <= 0.0f) {
        continue;
      }
      if (selection) {
        k *= unorm8(selection->at(win.x + ix, win.y + iy));
      }
      std::uint8_t *p = at(ix, iy);
      const float grey = (static_cast<float>(p[1]) + static_cast<float>(p[2])) * 0.5f * keep;
      for (int c = 0; c < 3; ++c) {
        p[c] = static_cast<std::uint8_t>(std::lround(p[c] + (grey - p[c]) * k));
      }
      touched = unite(touched, IRect{win.x + ix, win.y + iy, 1, 1});
    }
  }
  if (touched.empty()) {
    return {};
  }
  write_pixels(raster, win.x, win.y, px.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  return touched;
}

}
