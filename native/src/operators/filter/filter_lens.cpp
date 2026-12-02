#include "editor/operators/filter/filter.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>

#include "filter_internal.hpp"

namespace editor {

using namespace filter_internal;

namespace filter_internal {

namespace {

struct IrisRow {
  int left = 1;
  int right = 0;
};

std::vector<std::vector<IrisRow>> iris_table(int max_radius, int blades, double curvature, double rotation) {
  std::vector<std::vector<IrisRow>> table(static_cast<std::size_t>(max_radius) + 1);
  const double pi = 3.14159265358979323846;
  const double turn = rotation * pi / 180.0;
  const double half = pi / blades;
  for (int r = 0; r <= max_radius; ++r) {
    auto &rows = table[static_cast<std::size_t>(r)];
    rows.resize(static_cast<std::size_t>(2 * r + 1));
    const double radius = r + 0.5;
    for (int dy = -r; dy <= r; ++dy) {
      IrisRow row;
      for (int dx = -r; dx <= r; ++dx) {
        const double dist = std::hypot(static_cast<double>(dx), static_cast<double>(dy));
        double angle = std::atan2(static_cast<double>(dy), static_cast<double>(dx)) - turn;
        angle = std::fmod(std::fmod(angle, 2.0 * half) + 2.0 * half, 2.0 * half) - half;
        const double polygon = radius * std::cos(half) / std::cos(angle);
        const double edge = polygon + (radius - polygon) * curvature;
        if (dist <= edge) {
          row.left = std::min(row.left, dx);
          row.right = std::max(row.right, dx);
          if (row.left > row.right) {
            row.left = dx;
          }
        }
      }
      rows[static_cast<std::size_t>(dy + r)] = row;
    }
  }
  return table;
}

}

IRect apply_lens_blur(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  IRect region = canvas;
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const int w = canvas.w;
  const int h = canvas.h;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  const Raster source = raster;
  std::vector<std::uint8_t> px(n * 4);
  read_pixels(source, canvas, px.data(), static_cast<std::size_t>(w) * 4, pool);
  const LensBlurParams &lens = params.as<LensBlurParams>();
  const int max_radius = std::clamp(static_cast<int>(std::lround(lens.radius)), 0, 100);
  const int blades = std::clamp(static_cast<int>(lens.blades), 3, 8);
  const float boost = static_cast<float>(lens.brightness) / 100.0f * 4.0f;
  const float threshold = static_cast<float>(lens.threshold) / 255.0f;
  const float noise = static_cast<float>(lens.noise) / 100.0f * 0.25f;
  const int focal = static_cast<int>(lens.focal);
  const bool invert = lens.invert;
  const auto iris = iris_table(max_radius, blades, lens.curvature / 100.0, lens.rotation);
  const std::size_t row_len = static_cast<std::size_t>(w) + 1;
  std::vector<float> prefix(row_len * static_cast<std::size_t>(h) * 4, 0.0f);
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t y) {
    float acc[4] = {0, 0, 0, 0};
    float *row = prefix.data() + y * row_len * 4;
    for (int x = 0; x < w; ++x) {
      const std::uint8_t *p = px.data() + (y * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
      const float a = p[3] / 255.0f;
      float rgb[3] = {p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f};
      const float lum = luma601(rgb[0], rgb[1], rgb[2]);
      const float gain = boost > 0.0f && lum >= threshold ? 1.0f + boost : 1.0f;
      for (int c = 0; c < 3; ++c) {
        acc[c] += rgb[c] * a * gain;
      }
      acc[3] += a;
      float *cell = row + (static_cast<std::size_t>(x) + 1) * 4;
      for (int c = 0; c < 4; ++c) {
        cell[c] = acc[c];
      }
    }
  });
  const int source_kind = lens.depth;
  const std::vector<std::uint8_t> *depth = lens.depth_map ? lens.depth_map.get() : nullptr;
  auto radius_at = [&](int x, int y) {
    if (source_kind == 0 || (source_kind == 2 && !depth)) {
      return max_radius;
    }
    const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
    int d = source_kind == 1 ? px[i * 4 + 3] : (*depth)[i];
    if (invert) {
      d = 255 - d;
    }
    return static_cast<int>(std::lround(max_radius * std::abs(d - focal) / 255.0));
  };
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *orig, float *filtered) {
                            const int r = radius_at(x, y);
                            if (r == 0) {
                              for (int c = 0; c < 4; ++c) {
                                filtered[c] = unorm8(orig[c]);
                              }
                              return;
                            }
                            const auto &rows = iris[static_cast<std::size_t>(r)];
                            float sum[4] = {0, 0, 0, 0};
                            float count = 0.0f;
                            for (int dy = -r; dy <= r; ++dy) {
                              const IrisRow &span = rows[static_cast<std::size_t>(dy + r)];
                              if (span.left > span.right) {
                                continue;
                              }
                              const int sy = std::clamp(y + dy, 0, h - 1);
                              const int x0 = std::clamp(x + span.left, 0, w - 1);
                              const int x1 = std::clamp(x + span.right, 0, w - 1);
                              const float *row = prefix.data() + static_cast<std::size_t>(sy) * row_len * 4;
                              const float *hi = row + (static_cast<std::size_t>(x1) + 1) * 4;
                              const float *lo = row + static_cast<std::size_t>(x0) * 4;
                              for (int c = 0; c < 4; ++c) {
                                sum[c] += hi[c] - lo[c];
                              }
                              count += static_cast<float>(x1 - x0 + 1);
                            }
                            const float alpha = sum[3] / count;
                            const float grain = noise > 0.0f ? (unit_hash(227u, x, y, 0, 0u) - 0.5f) * noise : 0.0f;
                            for (int c = 0; c < 3; ++c) {
                              filtered[c] = sum[3] > 0.0f ? std::clamp(sum[c] / sum[3] + grain, 0.0f, 1.0f) : 0.0f;
                            }
                            filtered[3] = alpha;
                          });
}

}

}
