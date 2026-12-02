#include "editor/operators/filter/bitmap_mode.hpp"

#include "editor/operators/composite/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace editor {

namespace {

constexpr int kBayer[8][8] = {{0, 32, 8, 40, 2, 34, 10, 42},  {48, 16, 56, 24, 50, 18, 58, 26},
                              {12, 44, 4, 36, 14, 46, 6, 38},  {60, 28, 52, 20, 62, 30, 54, 22},
                              {3, 35, 11, 43, 1, 33, 9, 41},   {51, 19, 59, 27, 49, 17, 57, 25},
                              {15, 47, 7, 39, 13, 45, 5, 37},  {63, 31, 55, 23, 61, 29, 53, 21}};

float spot_rank(HalftoneShape shape, float u, float v) {
  const float au = std::fabs(u);
  const float av = std::fabs(v);
  switch (shape) {
  case HalftoneShape::Round:
    return (u * u + v * v) * 0.5f;
  case HalftoneShape::Ellipse:
    return (u * u + 1.96f * v * v) / 2.96f;
  case HalftoneShape::Line:
    return av;
  case HalftoneShape::Square:
    return std::max(au, av);
  case HalftoneShape::Cross:
    return std::min(au, av);
  case HalftoneShape::Diamond:
    return (au + av) * 0.5f;
  }
  return 0.0f;
}

std::uint8_t gray_of(const std::uint8_t *p) {
  return static_cast<std::uint8_t>((30 * p[0] + 59 * p[1] + 11 * p[2] + 50) / 100);
}

void set_bw(std::uint8_t *p, bool white) {
  const std::uint8_t v = white ? 255 : 0;
  p[0] = v;
  p[1] = v;
  p[2] = v;
}

}

IRect bitmap_raster(Raster &raster, const IRect &rect, const BitmapParams &params, ThreadPool &pool) {
  const IRect area = intersect(rect, raster.canvas());
  if (area.empty()) {
    return {};
  }
  const std::size_t stride = static_cast<std::size_t>(area.w) * 4;
  std::vector<std::uint8_t> px(stride * static_cast<std::size_t>(area.h));
  read_pixels(raster, area, px.data(), stride, pool);
  if (params.method == BitmapMethod::Diffusion) {
    std::vector<float> cur(static_cast<std::size_t>(area.w) + 2, 0.0f);
    std::vector<float> next(cur.size(), 0.0f);
    for (int y = 0; y < area.h; ++y) {
      std::fill(next.begin(), next.end(), 0.0f);
      std::uint8_t *row = px.data() + static_cast<std::size_t>(y) * stride;
      for (int x = 0; x < area.w; ++x) {
        std::uint8_t *p = row + static_cast<std::size_t>(x) * 4;
        if (p[3] == 0) {
          continue;
        }
        const float v = std::clamp(gray_of(p) + cur[static_cast<std::size_t>(x) + 1], 0.0f, 255.0f);
        const bool white = v >= 128.0f;
        const float e = v - (white ? 255.0f : 0.0f);
        set_bw(p, white);
        cur[static_cast<std::size_t>(x) + 2] += e * 7.0f / 16.0f;
        next[static_cast<std::size_t>(x)] += e * 3.0f / 16.0f;
        next[static_cast<std::size_t>(x) + 1] += e * 5.0f / 16.0f;
        next[static_cast<std::size_t>(x) + 2] += e * 1.0f / 16.0f;
      }
      std::swap(cur, next);
    }
  } else {
    const float cell = static_cast<float>(std::max(1.0, params.resolution / std::max(0.1, params.frequency)));
    const float rad = static_cast<float>(params.angle * 3.14159265358979323846 / 180.0);
    const float ca = std::cos(rad);
    const float sa = std::sin(rad);
    pool.parallel_for(static_cast<std::size_t>(area.h), [&](std::size_t yy) {
      const int y = static_cast<int>(yy) + area.y;
      std::uint8_t *row = px.data() + yy * stride;
      for (int i = 0; i < area.w; ++i) {
        std::uint8_t *p = row + static_cast<std::size_t>(i) * 4;
        if (p[3] == 0) {
          continue;
        }
        const int x = i + area.x;
        const int g = gray_of(p);
        bool white = g >= 128;
        if (params.method == BitmapMethod::Pattern) {
          const int t = kBayer[y & 7][x & 7] * 4 + 2;
          white = g > t;
        } else if (params.method == BitmapMethod::Halftone) {
          const float fx = static_cast<float>(x) + 0.5f;
          const float fy = static_cast<float>(y) + 0.5f;
          const float rx = (fx * ca + fy * sa) / cell;
          const float ry = (-fx * sa + fy * ca) / cell;
          const float u = 2.0f * (rx - std::floor(rx)) - 1.0f;
          const float v = 2.0f * (ry - std::floor(ry)) - 1.0f;
          const float darkness = 1.0f - static_cast<float>(g) / 255.0f;
          white = darkness <= spot_rank(params.shape, u, v);
        }
        set_bw(p, white);
      }
    });
  }
  write_pixels(raster, area.x, area.y, px.data(), area.w, area.h, stride, pool);
  return area;
}

}
