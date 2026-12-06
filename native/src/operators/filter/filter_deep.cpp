#include "editor/operators/filter/filter.hpp"

#include "editor/operators/composite/deep_pixels.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/kernels/box_blur.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "filter_internal.hpp"

namespace editor {

using namespace filter_internal;

namespace {

void box_row_deep(const float *in, float *out, int n, const Box &b) {
  box_line<BoxClamp, BoxScale, double, 4>(in, 4, out, 4, n, b.left, b.right, nullptr);
}

void box_columns_deep(const float *in, float *out, int width, int rows, const Box &b, ThreadPool &pool) {
  const std::size_t row = static_cast<std::size_t>(width) * 4;
  constexpr int kStrip = 256;
  const int strips = (width + kStrip - 1) / kStrip;
  pool.parallel_for(static_cast<std::size_t>(strips), [&](std::size_t s) {
    const std::size_t x0 = s * kStrip * 4;
    const std::size_t x1 = std::min(row, x0 + kStrip * 4);
    double sum[kStrip * 4];
    box_line<BoxClamp, BoxScale, double>(in + x0, row, out + x0, row, rows, b.left, b.right, sum,
                                         static_cast<int>(x1 - x0));
  });
}

inline float sample16(const std::uint8_t *h, const std::uint8_t *l, int c) {
  return static_cast<float>((static_cast<unsigned>(h[c]) << 8) | l[c]) * (1.0f / 65535.0f);
}

void premultiply_row(const std::uint8_t *hi, const std::uint8_t *lo, int n, float *out) {
  for (int x = 0; x < n; ++x) {
    const std::uint8_t *h = hi + static_cast<std::size_t>(x) * 4;
    const std::uint8_t *l = lo + static_cast<std::size_t>(x) * 4;
    const float a = sample16(h, l, 3);
    float *o = out + static_cast<std::size_t>(x) * 4;
    o[0] = sample16(h, l, 0) * a;
    o[1] = sample16(h, l, 1) * a;
    o[2] = sample16(h, l, 2) * a;
    o[3] = a;
  }
}

void mix_straight_deep(const std::uint8_t *oh, const std::uint8_t *ol, const float *filtered, float k, std::uint8_t *dh,
                       std::uint8_t *dl) {
  if (k <= 0.0f) {
    std::memcpy(dh, oh, 4);
    std::memcpy(dl, ol, 4);
    return;
  }
  const float a0 = sample16(oh, ol, 3);
  const float a1 = filtered[3];
  const float a = a0 + (a1 - a0) * k;
  if (a * 65535.0f + 0.5f < 1.0f) {
    std::memset(dh, 0, 4);
    std::memset(dl, 0, 4);
    return;
  }
  for (int c = 0; c < 3; ++c) {
    store16(dh, dl, c, (sample16(oh, ol, c) * a0 * (1.0f - k) + filtered[c] * a1 * k) / a);
  }
  store16(dh, dl, 3, a);
}

IRect apply_separable_deep(Raster &raster, Raster &low, const FilterParams &params, ThreadPool &pool,
                           const Mask *selection) {
  const IRect canvas = raster.canvas();
  const double radius = params.as<RadiusParams>().radius;
  const bool box_kind = params.kind == FilterKind::BoxBlur;
  const int box_r = static_cast<int>(std::lround(radius));
  const int r = box_kind ? box_r : blur_taps(radius);
  const std::vector<float> w = blur_weights(radius);
  IRect region = intersect(expand(unite(raster.bounds(), low.bounds()), r), canvas);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  share_missing_low(raster, low, intersect({region.x - r, region.y - r, region.w + 2 * r, region.h + 2 * r}, canvas));
  const Raster source = raster;
  const Raster source_low = low;
  const IRect src_cols = intersect({region.x - r, region.y, region.w + 2 * r, region.h}, canvas);
  const int sw = src_cols.w;
  const std::size_t out_stride = static_cast<std::size_t>(region.w) * 4;
  const bool boxes = box_kind || radius >= kBoxSigma;
  const std::vector<Box> plan = box_kind ? std::vector<Box>{Box{box_r, box_r}} : boxes ? box_plan(radius) : std::vector<Box>{};
  for (int y0 = region.y; y0 < region.bottom(); y0 += kBandRows) {
    const int rows = std::min(kBandRows, region.bottom() - y0);
    const IRect src = intersect({src_cols.x, y0 - r, sw, rows + 2 * r}, canvas);
    const std::size_t in_stride = static_cast<std::size_t>(src.w) * 4;
    std::vector<std::uint8_t> in_hi(in_stride * static_cast<std::size_t>(src.h));
    std::vector<std::uint8_t> in_lo(in_hi.size());
    read_pixels(source, src, in_hi.data(), in_stride, pool);
    read_pixels(source_low, src, in_lo.data(), in_stride, pool);
    std::vector<float> h(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(src.h) * 4);
    pool.parallel_for(static_cast<std::size_t>(src.h), [&](std::size_t sy) {
      std::vector<float> a(in_stride);
      premultiply_row(in_hi.data() + sy * in_stride, in_lo.data() + sy * in_stride, src.w, a.data());
      float *out = h.data() + sy * static_cast<std::size_t>(region.w) * 4;
      if (boxes) {
        std::vector<float> b(a.size());
        for (const Box &box : plan) {
          box_row_deep(a.data(), b.data(), src.w, box);
          a.swap(b);
        }
        std::copy(a.begin() + static_cast<std::ptrdiff_t>(region.x - src.x) * 4,
                  a.begin() + static_cast<std::ptrdiff_t>(region.x - src.x + region.w) * 4, out);
        return;
      }
      for (int x = 0; x < region.w; ++x) {
        double acc[4] = {0, 0, 0, 0};
        const int cx = region.x + x - src.x;
        for (int i = -r; i <= r; ++i) {
          const float *p = a.data() + static_cast<std::size_t>(std::min(std::max(cx + i, 0), src.w - 1)) * 4;
          const double wt = w[static_cast<std::size_t>(i + r)];
          for (int c = 0; c < 4; ++c) {
            acc[c] += wt * p[c];
          }
        }
        for (int c = 0; c < 4; ++c) {
          out[static_cast<std::size_t>(x) * 4 + static_cast<std::size_t>(c)] = static_cast<float>(acc[c]);
        }
      }
    });
    if (boxes) {
      std::vector<float> t(h.size());
      for (const Box &box : plan) {
        box_columns_deep(h.data(), t.data(), region.w, src.h, box, pool);
        h.swap(t);
      }
    }
    std::vector<std::uint8_t> out_hi(out_stride * static_cast<std::size_t>(rows));
    std::vector<std::uint8_t> out_lo(out_hi.size());
    std::vector<std::uint8_t> sel;
    if (selection) {
      sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(rows), 0);
      read_selection(*selection, {region.x, y0, region.w, rows}, sel.data(), static_cast<std::size_t>(region.w), pool);
    }
    pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t ry) {
      const int cy = y0 + static_cast<int>(ry) - src.y;
      for (int x = 0; x < region.w; ++x) {
        double acc[4] = {0, 0, 0, 0};
        if (boxes) {
          const float *p = h.data() + (static_cast<std::size_t>(cy) * region.w + x) * 4;
          for (int c = 0; c < 4; ++c) {
            acc[c] = p[c];
          }
        } else {
          for (int i = -r; i <= r; ++i) {
            const int sy = std::min(std::max(cy + i, 0), src.h - 1);
            const float *p = h.data() + (static_cast<std::size_t>(sy) * region.w + x) * 4;
            const double wt = w[static_cast<std::size_t>(i + r)];
            for (int c = 0; c < 4; ++c) {
              acc[c] += wt * p[c];
            }
          }
        }
        float filtered[4] = {0.0f, 0.0f, 0.0f, static_cast<float>(acc[3])};
        if (acc[3] > 0.0) {
          for (int c = 0; c < 3; ++c) {
            filtered[c] = static_cast<float>(std::min(1.0, acc[c] / acc[3]));
          }
        }
        const std::size_t at = static_cast<std::size_t>(cy) * in_stride + static_cast<std::size_t>(region.x + x - src.x) * 4;
        const float k = selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x)]) : 1.0f;
        const std::size_t o = ry * out_stride + static_cast<std::size_t>(x) * 4;
        mix_straight_deep(in_hi.data() + at, in_lo.data() + at, filtered, k, out_hi.data() + o, out_lo.data() + o);
      }
    });
    write_pixels(raster, region.x, y0, out_hi.data(), region.w, rows, out_stride, pool);
    write_plane(low, region.x, y0, out_lo.data(), region.w, rows, out_stride, pool);
  }
  return region;
}

}

bool filter_runs_deep(const FilterParams &params) {
  return params.kind == FilterKind::GaussianBlur || params.kind == FilterKind::BoxBlur;
}

IRect apply_filter_deep(Raster &raster, Raster &low, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  return apply_separable_deep(raster, low, params, pool, selection);
}

}
