#include "editor/operators/filter/filter.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "filter_internal.hpp"

namespace editor {

using namespace filter_internal;

namespace {

IRect filter_region(const Raster &raster, const Mask *selection) {
  IRect region = raster.canvas();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  return region;
}

void load(const Raster &source, int x, int y, float *out) {
  const std::uint8_t *p = source.pixel(x, y);
  for (int c = 0; c < 4; ++c) {
    out[c] = p ? unorm8(p[c]) : 0.0f;
  }
}

void mix_premultiplied(const float *a, const float *b, float t, float *out) {
  const float alpha = a[3] + (b[3] - a[3]) * t;
  for (int c = 0; c < 3; ++c) {
    const float v = a[c] * a[3] * (1.0f - t) + b[c] * b[3] * t;
    out[c] = alpha > 0.0f ? std::clamp(v / alpha, 0.0f, 1.0f) : 0.0f;
  }
  out[3] = alpha;
}

IRect sharpen_edges(Raster &raster, ThreadPool &pool, const Mask *selection) {
  return apply_filter(raster, FilterParams(FilterKind::UnsharpMask, UnsharpMaskParams{1.0, 0.8, 6}), pool, selection);
}

IRect de_interlace(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const DeInterlaceParams &fields = params.as<DeInterlaceParams>();
  const IRect region = filter_region(raster, selection);
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  const int h = raster.canvas().h;
  const int drop = fields.odd_field ? 1 : 0;
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *orig, float *filtered) {
                            if ((y & 1) != drop) {
                              for (int c = 0; c < 4; ++c) {
                                filtered[c] = unorm8(orig[c]);
                              }
                              return;
                            }
                            const int above = y - 1;
                            const int below = y + 1;
                            const bool has_above = above >= 0;
                            const bool has_below = below < h;
                            float a[4];
                            float b[4];
                            load(source, x, has_above ? above : below, a);
                            if (!fields.interpolate || !has_above || !has_below) {
                              std::copy(a, a + 4, filtered);
                              return;
                            }
                            load(source, x, below, b);
                            mix_premultiplied(a, b, 0.5f, filtered);
                          });
}

IRect ntsc_colors(Raster &raster, ThreadPool &pool, const Mask *selection) {
  const IRect region = filter_region(raster, selection);
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  return run_pixel_filter(raster, source, region, pool, selection,
                          [](int, int, const std::uint8_t *orig, float *filtered) {
                            const float r = unorm8(orig[0]);
                            const float g = unorm8(orig[1]);
                            const float b = unorm8(orig[2]);
                            const float y = luma601(r, g, b);
                            const float i = 0.595716f * r - 0.274453f * g - 0.321263f * b;
                            const float q = 0.211456f * r - 0.522591f * g + 0.311135f * b;
                            const float chroma = std::sqrt(i * i + q * q);
                            float k = 1.0f;
                            if (chroma > 0.0f) {
                              k = std::min({1.0f, (1.2f - y) / chroma, (y + 0.2f) / chroma});
                            }
                            const float ki = i * k;
                            const float kq = q * k;
                            filtered[0] = std::clamp(y + 0.9563f * ki + 0.6210f * kq, 0.0f, 1.0f);
                            filtered[1] = std::clamp(y - 0.2721f * ki - 0.6474f * kq, 0.0f, 1.0f);
                            filtered[2] = std::clamp(y - 1.1070f * ki + 1.7046f * kq, 0.0f, 1.0f);
                            filtered[3] = unorm8(orig[3]);
                          });
}

}

double shear_offset(const std::vector<std::array<double, 2>> &curve, double t) {
  if (curve.empty()) {
    return 0.0;
  }
  if (curve.size() == 1 || t <= curve.front()[0]) {
    return curve.front()[1];
  }
  if (t >= curve.back()[0]) {
    return curve.back()[1];
  }
  std::size_t k = 1;
  while (k + 1 < curve.size() && curve[k][0] < t) {
    ++k;
  }
  const auto &p1 = curve[k - 1];
  const auto &p2 = curve[k];
  const auto &p0 = k >= 2 ? curve[k - 2] : p1;
  const auto &p3 = k + 1 < curve.size() ? curve[k + 1] : p2;
  const double span = p2[0] - p1[0];
  const double u = span > 0.0 ? (t - p1[0]) / span : 0.0;
  const double m1 = (p2[1] - p0[1]) / std::max(1e-9, p2[0] - p0[0]) * span;
  const double m2 = (p3[1] - p1[1]) / std::max(1e-9, p3[0] - p1[0]) * span;
  const double u2 = u * u;
  const double u3 = u2 * u;
  return (2 * u3 - 3 * u2 + 1) * p1[1] + (u3 - 2 * u2 + u) * m1 + (-2 * u3 + 3 * u2) * p2[1] + (u3 - u2) * m2;
}

namespace filter_internal {

IRect apply_video(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  if (params.kind == FilterKind::SharpenEdges) {
    return sharpen_edges(raster, pool, selection);
  }
  if (params.kind == FilterKind::DeInterlace) {
    return de_interlace(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::NtscColors) {
    return ntsc_colors(raster, pool, selection);
  }
  const IRect region = filter_region(raster, selection);
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  const IRect canvas = raster.canvas();
  const int w = canvas.w;
  const double top = std::max(1, canvas.h - 1);
  const ShearParams &shear = params.as<ShearParams>();
  std::vector<float> shift(static_cast<std::size_t>(canvas.h));
  for (int y = 0; y < canvas.h; ++y) {
    shift[static_cast<std::size_t>(y)] = static_cast<float>(shear_offset(shear.curve, y / top) * w);
  }
  auto column = [&](int x) {
    if (x >= 0 && x < w) {
      return x;
    }
    return shear.wrap ? ((x % w) + w) % w : std::clamp(x, 0, w - 1);
  };
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *, float *filtered) {
                            const float sx = static_cast<float>(x) - shift[static_cast<std::size_t>(y)];
                            const float fx = std::floor(sx);
                            const int x0 = static_cast<int>(fx);
                            float a[4];
                            float b[4];
                            load(source, column(x0), y, a);
                            load(source, column(x0 + 1), y, b);
                            mix_premultiplied(a, b, sx - fx, filtered);
                          });
}

}

}
