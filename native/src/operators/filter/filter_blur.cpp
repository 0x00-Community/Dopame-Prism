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

namespace {

void extreme_line(const float *in, float *out, int n, int step, int r, bool maximum, float *scratch) {
  const int m = n + 2 * r;
  const int k = 2 * r + 1;
  float *pad = scratch;
  float *g = scratch + m;
  float *h = scratch + 2 * m;
  for (int i = 0; i < m; ++i) {
    pad[i] = in[static_cast<std::ptrdiff_t>(std::min(std::max(i - r, 0), n - 1)) * step];
  }
  auto pick = [maximum](float a, float b) { return maximum ? std::max(a, b) : std::min(a, b); };
  for (int i = 0; i < m; ++i) {
    g[i] = i % k == 0 ? pad[i] : pick(g[i - 1], pad[i]);
  }
  for (int i = m - 1; i >= 0; --i) {
    h[i] = (i % k == k - 1 || i == m - 1) ? pad[i] : pick(h[i + 1], pad[i]);
  }
  for (int i = 0; i < n; ++i) {
    out[static_cast<std::ptrdiff_t>(i) * step] = pick(h[i], g[i + 2 * r]);
  }
}

}

namespace filter_internal {

IRect apply_motion(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const MotionBlurParams &motion = params.as<MotionBlurParams>();
  const std::vector<std::pair<int, int>> offs = motion_offsets(motion.angle, motion.distance);
  int reach = 0;
  for (const auto &o : offs) {
    reach = std::max({reach, std::abs(o.first), std::abs(o.second)});
  }
  const IRect canvas = raster.canvas();
  IRect region = intersect(expand(raster.bounds(), reach), canvas);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const IRect src = intersect(expand(region, reach), canvas);
  const std::size_t sstride = static_cast<std::size_t>(src.w) * 4;
  std::vector<std::uint8_t> in(sstride * static_cast<std::size_t>(src.h));
  read_pixels(raster, src, in.data(), sstride, pool);
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  const float inv = 1.0f / static_cast<float>(offs.size());
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      float acc[4] = {0, 0, 0, 0};
      for (const auto &o : offs) {
        const int sx = std::min(std::max(x + o.first, 0), canvas.w - 1) - src.x;
        const int sy = std::min(std::max(y + o.second, 0), canvas.h - 1) - src.y;
        const std::uint8_t *p = in.data() + static_cast<std::size_t>(sy) * sstride + static_cast<std::size_t>(sx) * 4;
        const float a = unorm8(p[3]);
        acc[0] += unorm8(p[0]) * a;
        acc[1] += unorm8(p[1]) * a;
        acc[2] += unorm8(p[2]) * a;
        acc[3] += a;
      }
      float filtered[4];
      for (float &v : acc) {
        v *= inv;
      }
      if (acc[3] > 0.0f) {
        filtered[0] = std::min(1.0f, acc[0] / acc[3]);
        filtered[1] = std::min(1.0f, acc[1] / acc[3]);
        filtered[2] = std::min(1.0f, acc[2] / acc[3]);
      } else {
        filtered[0] = filtered[1] = filtered[2] = 0.0f;
      }
      filtered[3] = acc[3];
      const std::uint8_t *orig =
          in.data() + static_cast<std::size_t>(y - src.y) * sstride + static_cast<std::size_t>(x - src.x) * 4;
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig, filtered, k, out.data() + ry * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

IRect apply_extreme(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const int r = std::max(1, static_cast<int>(std::lround(params.as<RadiusParams>().radius)));
  const bool maximum = params.kind == FilterKind::Maximum;
  const float neutral = maximum ? -1.0f : 2.0f;
  const IRect canvas = raster.canvas();
  IRect region = intersect(maximum ? expand(raster.bounds(), r) : raster.bounds(), canvas);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  const IRect cols = intersect({region.x - r, region.y, region.w + 2 * r, region.h}, canvas);
  const std::size_t out_stride = static_cast<std::size_t>(region.w) * 4;
  for (int y0 = region.y; y0 < region.bottom(); y0 += kBandRows) {
    const int rows = std::min(kBandRows, region.bottom() - y0);
    const IRect src = intersect({cols.x, y0 - r, cols.w, rows + 2 * r}, canvas);
    std::vector<std::uint8_t> in(static_cast<std::size_t>(src.w) * static_cast<std::size_t>(src.h) * 4);
    read_pixels(source, src, in.data(), static_cast<std::size_t>(src.w) * 4, pool);
    std::vector<float> hpass(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(src.h) * 4);
    pool.parallel_for(static_cast<std::size_t>(src.h), [&](std::size_t sy) {
      const int span = region.w + 2 * r;
      std::vector<float> line(static_cast<std::size_t>(span) * 4);
      std::vector<float> res(line.size());
      std::vector<float> scratch(static_cast<std::size_t>(span + 2 * r) * 3);
      for (int i = 0; i < span; ++i) {
        const int cx = std::min(std::max(region.x - r + i, 0), canvas.w - 1) - src.x;
        const std::uint8_t *p = in.data() + (sy * static_cast<std::size_t>(src.w) + static_cast<std::size_t>(cx)) * 4;
        float *d = line.data() + static_cast<std::size_t>(i) * 4;
        for (int c = 0; c < 3; ++c) {
          d[c] = p[3] > 0 ? unorm8(p[c]) : neutral;
        }
        d[3] = unorm8(p[3]);
      }
      for (int c = 0; c < 4; ++c) {
        extreme_line(line.data() + c, res.data() + c, span, 4, r, maximum, scratch.data());
      }
      std::copy(res.begin() + static_cast<std::ptrdiff_t>(r) * 4,
                res.begin() + static_cast<std::ptrdiff_t>(r + region.w) * 4,
                hpass.begin() + static_cast<std::ptrdiff_t>(sy * static_cast<std::size_t>(region.w) * 4));
    });
    std::vector<std::uint8_t> sel;
    if (selection) {
      sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(rows), 0);
      read_selection(*selection, {region.x, y0, region.w, rows}, sel.data(), static_cast<std::size_t>(region.w), pool);
    }
    std::vector<std::uint8_t> out(out_stride * static_cast<std::size_t>(rows));
    pool.parallel_for(static_cast<std::size_t>(region.w), [&](std::size_t x) {
      const int span = rows + 2 * r;
      std::vector<float> line(static_cast<std::size_t>(span) * 4);
      std::vector<float> res(line.size());
      std::vector<float> scratch(static_cast<std::size_t>(span + 2 * r) * 3);
      for (int i = 0; i < span; ++i) {
        const int sy = std::min(std::max(y0 - r + i, 0), canvas.h - 1) - src.y;
        const float *p = hpass.data() + (static_cast<std::size_t>(sy) * region.w + x) * 4;
        std::copy(p, p + 4, line.data() + static_cast<std::size_t>(i) * 4);
      }
      for (int c = 0; c < 4; ++c) {
        extreme_line(line.data() + c, res.data() + c, span, 4, r, maximum, scratch.data());
      }
      for (int ry = 0; ry < rows; ++ry) {
        const float *e = res.data() + static_cast<std::size_t>(ry + r) * 4;
        float filtered[4];
        for (int c = 0; c < 3; ++c) {
          filtered[c] = e[c] < 0.0f || e[c] > 1.0f ? 0.0f : e[c];
        }
        filtered[3] = e[3];
        const int y = y0 + ry;
        const std::uint8_t *orig =
            in.data() +
            (static_cast<std::size_t>(y - src.y) * src.w + static_cast<std::size_t>(region.x - src.x) + x) * 4;
        const float k = selection ? unorm8(sel[static_cast<std::size_t>(ry) * region.w + x]) : 1.0f;
        mix_straight(orig, filtered, k, out.data() + static_cast<std::size_t>(ry) * out_stride + x * 4);
      }
    });
    write_pixels(raster, region.x, y0, out.data(), region.w, rows, out_stride, pool);
  }
  return region;
}

IRect apply_small_kernel(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  const bool more = params.kind == FilterKind::BlurMore;
  const bool sharpen = params.kind == FilterKind::Sharpen || params.kind == FilterKind::SharpenMore;
  const bool despeckle = params.kind == FilterKind::Despeckle;
  const int reach = more ? 2 : 1;
  IRect region = sharpen ? raster.bounds() : intersect(expand(raster.bounds(), reach), canvas);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  static constexpr float k3[3] = {1.0f, 2.0f, 1.0f};
  static constexpr float k5[5] = {1.0f, 4.0f, 6.0f, 4.0f, 1.0f};
  const float a = params.kind == FilterKind::SharpenMore ? 3.0f : 1.0f;
  return run_window_filter(
      raster, region, reach, pool, selection,
      [&](int x, int y, const std::uint8_t *orig, const PixelWindow &window, float *filtered) {
        float acc[4] = {};
        for (int j = -reach; j <= reach; ++j) {
          for (int i = -reach; i <= reach; ++i) {
            const float w = more ? k5[i + 2] * k5[j + 2] / 256.0f : k3[i + 1] * k3[j + 1] / 16.0f;
            const std::uint8_t *p = window.at(x + i, y + j);
            const float pa = unorm8(p[3]);
            acc[0] += w * unorm8(p[0]) * pa;
            acc[1] += w * unorm8(p[1]) * pa;
            acc[2] += w * unorm8(p[2]) * pa;
            acc[3] += w * pa;
          }
        }
        if (despeckle) {
          auto luma = [&](int i, int j) {
            const std::uint8_t *p = window.at(x + i, y + j);
            return luma601(p[0], p[1], p[2]);
          };
          const float gx =
              (luma(1, -1) + 2.0f * luma(1, 0) + luma(1, 1)) - (luma(-1, -1) + 2.0f * luma(-1, 0) + luma(-1, 1));
          const float gy =
              (luma(-1, 1) + 2.0f * luma(0, 1) + luma(1, 1)) - (luma(-1, -1) + 2.0f * luma(0, -1) + luma(1, -1));
          if (std::sqrt(gx * gx + gy * gy) * 0.25f >= 16.0f) {
            const float oa = unorm8(orig[3]);
            acc[0] = unorm8(orig[0]) * oa;
            acc[1] = unorm8(orig[1]) * oa;
            acc[2] = unorm8(orig[2]) * oa;
            acc[3] = oa;
          }
        }
        if (sharpen) {
          const float oa = unorm8(orig[3]);
          const float op[4] = {unorm8(orig[0]) * oa, unorm8(orig[1]) * oa, unorm8(orig[2]) * oa, oa};
          for (int c = 0; c < 4; ++c) {
            acc[c] = op[c] + a * (op[c] - acc[c]);
          }
          acc[3] = std::clamp(acc[3], 0.0f, 1.0f);
          for (int c = 0; c < 3; ++c) {
            acc[c] = std::clamp(acc[c], 0.0f, acc[3]);
          }
        }
        for (int c = 0; c < 3; ++c) {
          filtered[c] = acc[3] > 0.0f ? std::min(1.0f, acc[c] / acc[3]) : 0.0f;
        }
        filtered[3] = acc[3];
      });
}

IRect apply_median(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const MedianParams &median = params.as<MedianParams>();
  const IRect canvas = raster.canvas();
  const int r = std::max(1, static_cast<int>(std::lround(median.radius)));
  IRect region = intersect(expand(raster.bounds(), r), canvas);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const IRect src = intersect(expand(region, r), canvas);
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
  const int n = (2 * r + 1) * (2 * r + 1);
  const int want = (n - 1) / 2 + 1;
  const bool dust = params.kind == FilterKind::DustScratches;
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  const int span = 2 * r + 1;
  auto column_offset = [&](int x) {
    return static_cast<std::size_t>(std::min(std::max(x, 0), canvas.w - 1) - src.x) * 4;
  };
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    std::vector<const std::uint8_t *> rows(static_cast<std::size_t>(span));
    for (int j = 0; j < span; ++j) {
      rows[static_cast<std::size_t>(j)] = at(src.x, y - r + j);
    }
    std::array<std::array<int, 256>, 4> hist{};
    std::array<int, 4> med{};
    std::array<int, 4> below{};
    std::array<bool, 4> flat{};
    const std::uint8_t *corner = rows[0] + column_offset(region.x - r);
    for (std::size_t c = 0; c < 4; ++c) {
      flat[c] = true;
      med[c] = corner[c];
    }
    for (int j = 0; j < span && (flat[0] || flat[1] || flat[2] || flat[3]); ++j) {
      for (int x = region.x - r; x < region.right() + r; ++x) {
        const std::uint8_t *p = rows[static_cast<std::size_t>(j)] + column_offset(x);
        for (std::size_t c = 0; c < 4; ++c) {
          flat[c] = flat[c] && p[c] == med[c];
        }
      }
    }
    std::array<std::size_t, 4> active{};
    std::size_t count = 0;
    for (std::size_t c = 0; c < 4; ++c) {
      if (!flat[c]) {
        med[c] = 0;
        active[count++] = c;
      }
    }
    for (int i = -r; i <= r; ++i) {
      const std::size_t o = column_offset(region.x + i);
      for (const std::uint8_t *row : rows) {
        for (std::size_t k = 0; k < count; ++k) {
          ++hist[active[k]][row[o + active[k]]];
        }
      }
    }
    for (int x = region.x; x < region.right(); ++x) {
      if (x > region.x) {
        const std::size_t gone = column_offset(x - r - 1);
        const std::size_t come = column_offset(x + r);
        if (gone != come) {
          for (const std::uint8_t *row : rows) {
            for (std::size_t k = 0; k < count; ++k) {
              const std::size_t c = active[k];
              const std::uint8_t v_out = row[gone + c];
              const std::uint8_t v_in = row[come + c];
              --hist[c][v_out];
              ++hist[c][v_in];
              below[c] += static_cast<int>(v_in < med[c]) - static_cast<int>(v_out < med[c]);
            }
          }
        }
      }
      std::uint8_t pick[4];
      const std::uint8_t *self = at(x, y);
      for (std::size_t c = 0; c < 4; ++c) {
        int &m = med[c];
        if (!flat[c]) {
          const auto &h = hist[c];
          int &b = below[c];
          while (b + h[static_cast<std::size_t>(m)] < want) {
            b += h[static_cast<std::size_t>(m)];
            ++m;
          }
          while (b >= want) {
            --m;
            b -= h[static_cast<std::size_t>(m)];
          }
        }
        pick[c] = dust && std::abs(m - static_cast<int>(self[c])) <= median.threshold ? self[c]
                                                                                     : static_cast<std::uint8_t>(m);
      }
      const float filtered[4] = {unorm8(pick[0]), unorm8(pick[1]), unorm8(pick[2]), unorm8(pick[3])};
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(at(x, y), filtered, k, out.data() + ry * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

IRect apply_surface_blur(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  const bool smart = params.kind == FilterKind::SmartBlur;
  const SmartBlurParams smart_args = smart ? params.as<SmartBlurParams>() : SmartBlurParams{};
  const double radius = smart ? smart_args.radius : params.as<SurfaceBlurParams>().radius;
  const int threshold = smart ? 0 : params.as<SurfaceBlurParams>().threshold;
  const int r = std::max(1, static_cast<int>(std::lround(radius)));
  IRect region = intersect(expand(raster.bounds(), r), canvas);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const IRect src = intersect(expand(region, r), canvas);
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
  const double limit = smart_args.threshold;
  const int quality = smart_args.quality;
  const int mode = smart ? smart_args.mode : 0;
  const int row_step = smart ? 3 - quality : 1;
  const double reach = smart ? limit : 2.5 * threshold;
  const int span = std::min(255, static_cast<int>(smart ? std::floor(reach) : std::ceil(reach)));
  std::array<double, 256> weight{};
  for (int d = 0; d <= span; ++d) {
    weight[static_cast<std::size_t>(d)] = smart ? 1.0 : 1.0 - d / reach;
  }
  auto luma = [](const std::uint8_t *p) { return luma601_double(p[0], p[1], p[2]); };
  auto edge_at = [&](int x, int y) {
    const double l = luma(at(x, y));
    return std::abs(l - luma(at(x - 1, y))) > limit || std::abs(l - luma(at(x + 1, y))) > limit ||
           std::abs(l - luma(at(x, y - 1))) > limit || std::abs(l - luma(at(x, y + 1))) > limit;
  };
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    std::array<std::array<std::int64_t, 256>, 3> hist{};
    auto column = [&](int x, int delta) {
      if (mode == 1) {
        return;
      }
      for (int j = -r; j <= r; j += row_step) {
        const std::uint8_t *p = at(x, y + j);
        const std::int64_t a = static_cast<std::int64_t>(p[3]) * delta;
        for (int c = 0; c < 3; ++c) {
          hist[static_cast<std::size_t>(c)][p[c]] += a;
        }
      }
    };
    for (int i = -r; i <= r; ++i) {
      column(region.x + i, 1);
    }
    for (int x = region.x; x < region.right(); ++x) {
      if (x > region.x) {
        column(x - r - 1, -1);
        column(x + r, 1);
      }
      const std::uint8_t *self = at(x, y);
      float filtered[4] = {unorm8(self[0]), unorm8(self[1]), unorm8(self[2]), unorm8(self[3])};
      if (self[3] > 0 && mode != 1) {
        for (int c = 0; c < 3; ++c) {
          const auto &h = hist[static_cast<std::size_t>(c)];
          const int v0 = self[c];
          double num = 0.0;
          double den = 0.0;
          for (int v = std::max(0, v0 - span); v <= std::min(255, v0 + span); ++v) {
            const double w = weight[static_cast<std::size_t>(std::abs(v - v0))];
            if (w <= 0.0 || h[static_cast<std::size_t>(v)] == 0) {
              continue;
            }
            num += w * static_cast<double>(h[static_cast<std::size_t>(v)]) * v;
            den += w * static_cast<double>(h[static_cast<std::size_t>(v)]);
          }
          filtered[c] = den > 0.0 ? static_cast<float>(std::round(num / den) / 255.0) : filtered[c];
        }
      }
      if (mode != 0) {
        const bool edge = edge_at(x, y);
        if (mode == 1 || edge) {
          filtered[0] = filtered[1] = filtered[2] = edge ? 1.0f : 0.0f;
        }
      }
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(self, filtered, k, out.data() + ry * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

}

std::vector<std::pair<int, int>> motion_offsets(double angle, int distance) {
  const double a = angle * 3.14159265358979323846 / 180.0;
  const int ex = static_cast<int>(std::lround(distance / 2.0 * std::cos(a)));
  const int ey = static_cast<int>(std::lround(-distance / 2.0 * std::sin(a)));
  std::vector<std::pair<int, int>> out;
  int x = -ex;
  int y = -ey;
  const int dx = std::abs(2 * ex);
  const int dy = -std::abs(2 * ey);
  const int sx = ex > 0 ? 1 : -1;
  const int sy = ey > 0 ? 1 : -1;
  int err = dx + dy;
  while (true) {
    out.emplace_back(x, y);
    if (x == ex && y == ey) {
      break;
    }
    const int e2 = 2 * err;
    if (e2 >= dy) {
      err += dy;
      x += sx;
    }
    if (e2 <= dx) {
      err += dx;
      y += sy;
    }
  }
  return out;
}

}
