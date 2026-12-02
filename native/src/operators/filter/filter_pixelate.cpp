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

float mezzotint_noise(int type, std::uint32_t seed, int x, int y, int c) {
  if (type <= 3) {
    static const int kBlock[4] = {1, 2, 1, 3};
    const int b = kBlock[type];
    const int bx = x >= 0 ? x / b : (x - b + 1) / b;
    const int by = y >= 0 ? y / b : (y - b + 1) / b;
    const float n = unit_hash(seed, bx, by, c, 0u);
    return type == 2 ? (n + unit_hash(seed, bx, by, c, 1u)) * 0.5f : n;
  }
  static const int kLength[3] = {4, 8, 16};
  const int length = kLength[(type - 4) % 3];
  if (type <= 6) {
    const int phase = static_cast<int>(unit_hash(seed, 0, y, c, 2u) * static_cast<float>(length));
    const int run = (x + phase) / length;
    return unit_hash(seed, run, y, c, 3u);
  }
  const int line = x - y;
  const int along = x + y;
  const int phase = static_cast<int>(unit_hash(seed, line, 0, c, 4u) * static_cast<float>(2 * length));
  const int run = (along + phase) / (2 * length);
  return unit_hash(seed, line, run, c, 5u);
}

}

IRect apply_pixelate(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  IRect region = canvas;
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  if (params.kind == FilterKind::Mezzotint) {
    const MezzotintParams &mezzotint = params.as<MezzotintParams>();
    const int type = mezzotint.type;
    const std::uint32_t seed = mezzotint.seed;
    return run_pixel_filter(raster, source, region, pool, selection,
                            [&](int x, int y, const std::uint8_t *orig, float *filtered) {
                              for (int c = 0; c < 3; ++c) {
                                filtered[c] = unorm8(orig[c]) > mezzotint_noise(type, seed, x, y, c) ? 1.0f : 0.0f;
                              }
                              filtered[3] = unorm8(orig[3]);
                            });
  }
  const int margin = params.kind == FilterKind::Fragment ? 4 : 2;
  const IRect src =
      intersect(IRect{region.x - margin, region.y - margin, region.w + 2 * margin, region.h + 2 * margin}, canvas);
  const PixelWindow window(source, src, canvas, pool);
  if (params.kind == FilterKind::Fragment) {
    static const int kOffsets[4][2] = {{-4, -4}, {4, -4}, {-4, 4}, {4, 4}};
    return run_pixel_filter(raster, source, region, pool, selection,
                            [&](int x, int y, const std::uint8_t *, float *filtered) {
                              float acc[4] = {0, 0, 0, 0};
                              for (const auto &o : kOffsets) {
                                const std::uint8_t *p = window.at(x + o[0], y + o[1]);
                                const float a = unorm8(p[3]);
                                for (int c = 0; c < 3; ++c) {
                                  acc[c] += unorm8(p[c]) * a;
                                }
                                acc[3] += a;
                              }
                              for (int c = 0; c < 3; ++c) {
                                filtered[c] = acc[3] > 0.0f ? acc[c] / acc[3] : 0.0f;
                              }
                              filtered[3] = acc[3] * 0.25f;
                            });
  }
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *, float *filtered) {
                            float best = 1e30f;
                            for (int qy = -2; qy <= 0; qy += 2) {
                              for (int qx = -2; qx <= 0; qx += 2) {
                                float sum[4] = {0, 0, 0, 0};
                                float lum = 0.0f;
                                float lum2 = 0.0f;
                                for (int dy = 0; dy < 3; ++dy) {
                                  for (int dx = 0; dx < 3; ++dx) {
                                    const std::uint8_t *p = window.at(x + qx + dx, y + qy + dy);
                                    const float l = luma601(p[0], p[1], p[2]);
                                    lum += l;
                                    lum2 += l * l;
                                    for (int c = 0; c < 4; ++c) {
                                      sum[c] += p[c];
                                    }
                                  }
                                }
                                const float variance = lum2 / 9.0f - (lum / 9.0f) * (lum / 9.0f);
                                if (variance < best) {
                                  best = variance;
                                  for (int c = 0; c < 4; ++c) {
                                    filtered[c] = sum[c] / (9.0f * 255.0f);
                                  }
                                }
                              }
                            }
                          });
}

}

}
