#include "editor/operators/filter.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/operators/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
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

int wrap_index(int v, int n) {
  const int m = v % n;
  return m < 0 ? m + n : m;
}

IRect displace(Raster &raster, const FilterParams &p, ThreadPool &pool, const Mask *selection) {
  const IRect region = filter_region(raster, selection);
  if (region.empty() || !p.displace_map || p.map_w <= 0 || p.map_h <= 0) {
    return {};
  }
  const Raster source = raster;
  const IRect canvas = raster.canvas();
  const std::vector<std::uint8_t> &map = *p.displace_map;
  const int mw = p.map_w;
  const int mh = p.map_h;
  auto map_value = [&](int x, int y, int c) {
    const int mx = p.tile ? wrap_index(x, mw) : std::min(mw - 1, static_cast<int>(static_cast<long long>(x) * mw / canvas.w));
    const int my = p.tile ? wrap_index(y, mh) : std::min(mh - 1, static_cast<int>(static_cast<long long>(y) * mh / canvas.h));
    const std::uint8_t *m = map.data() + (static_cast<std::size_t>(my) * static_cast<std::size_t>(mw) + static_cast<std::size_t>(mx)) * 4;
    return 128.0f + (static_cast<float>(m[c]) - 128.0f) * unorm8(m[3]);
  };
  auto texel = [&](int x, int y, float *out) {
    const int tx = p.wrap ? wrap_index(x, canvas.w) : std::clamp(x, 0, canvas.w - 1);
    const int ty = p.wrap ? wrap_index(y, canvas.h) : std::clamp(y, 0, canvas.h - 1);
    const std::uint8_t *s = source.pixel(tx, ty);
    if (!s) {
      out[0] = out[1] = out[2] = out[3] = 0.0f;
      return;
    }
    const float a = unorm8(s[3]);
    out[0] = unorm8(s[0]) * a;
    out[1] = unorm8(s[1]) * a;
    out[2] = unorm8(s[2]) * a;
    out[3] = a;
  };
  return run_pixel_filter(raster, source, region, pool, selection, [&](int x, int y, const std::uint8_t *, float *filtered) {
    const float dx = (map_value(x, y, 0) - 128.0f) * static_cast<float>(p.displace[0]) / 100.0f;
    const float dy = (map_value(x, y, 1) - 128.0f) * static_cast<float>(p.displace[1]) / 100.0f;
    const float fx = static_cast<float>(x) + dx;
    const float fy = static_cast<float>(y) + dy;
    const float x0 = std::floor(fx);
    const float y0 = std::floor(fy);
    const float ax = fx - x0;
    const float ay = fy - y0;
    float t00[4];
    float t10[4];
    float t01[4];
    float t11[4];
    texel(static_cast<int>(x0), static_cast<int>(y0), t00);
    texel(static_cast<int>(x0) + 1, static_cast<int>(y0), t10);
    texel(static_cast<int>(x0), static_cast<int>(y0) + 1, t01);
    texel(static_cast<int>(x0) + 1, static_cast<int>(y0) + 1, t11);
    float acc[4];
    for (int c = 0; c < 4; ++c) {
      const float top = t00[c] + (t10[c] - t00[c]) * ax;
      const float bottom = t01[c] + (t11[c] - t01[c]) * ax;
      acc[c] = top + (bottom - top) * ay;
    }
    for (int c = 0; c < 3; ++c) {
      filtered[c] = acc[3] > 0.0f ? std::min(1.0f, acc[c] / acc[3]) : 0.0f;
    }
    filtered[3] = acc[3];
  });
}

IRect shape_blur(Raster &raster, const FilterParams &p, ThreadPool &pool, const Mask *selection) {
  const IRect region = filter_region(raster, selection);
  if (region.empty() || p.kernel_runs.empty() || p.kernel_area <= 0) {
    return {};
  }
  const Raster source = raster;
  const IRect canvas = raster.canvas();
  const int r = static_cast<int>(std::lround(p.radius));
  const int y_lo = std::max(0, region.y - r);
  const int y_hi = std::min(canvas.h, region.bottom() + r);
  const int padded = canvas.w + 2 * r + 1;
  const std::size_t row_len = static_cast<std::size_t>(padded) * 4;
  std::vector<std::uint32_t> prefix(row_len * static_cast<std::size_t>(y_hi - y_lo));
  const std::size_t src_stride = static_cast<std::size_t>(canvas.w) * 4;
  std::vector<std::uint8_t> rows(src_stride * static_cast<std::size_t>(y_hi - y_lo));
  read_pixels(source, IRect{0, y_lo, canvas.w, y_hi - y_lo}, rows.data(), src_stride, pool);
  pool.parallel_for(static_cast<std::size_t>(y_hi - y_lo), [&](std::size_t ry) {
    const std::uint8_t *row = rows.data() + ry * src_stride;
    std::uint32_t *out = prefix.data() + ry * row_len;
    std::uint32_t sum[4] = {0, 0, 0, 0};
    out[0] = out[1] = out[2] = out[3] = 0;
    for (int i = 0; i + 1 < padded; ++i) {
      const std::uint8_t *px = row + static_cast<std::size_t>(std::clamp(i - r, 0, canvas.w - 1)) * 4;
      sum[0] += static_cast<std::uint32_t>(px[0]) * px[3];
      sum[1] += static_cast<std::uint32_t>(px[1]) * px[3];
      sum[2] += static_cast<std::uint32_t>(px[2]) * px[3];
      sum[3] += px[3];
      std::copy(sum, sum + 4, out + static_cast<std::size_t>(i + 1) * 4);
    }
  });
  const float area = static_cast<float>(p.kernel_area);
  return run_pixel_filter(raster, source, region, pool, selection, [&](int x, int y, const std::uint8_t *, float *filtered) {
    double acc[4] = {0, 0, 0, 0};
    for (const std::array<int, 3> &run : p.kernel_runs) {
      const int yy = std::clamp(y + run[0] - r, y_lo, y_hi - 1);
      const std::uint32_t *row = prefix.data() + static_cast<std::size_t>(yy - y_lo) * row_len;
      const std::uint32_t *hi = row + static_cast<std::size_t>(x + run[2] + 1) * 4;
      const std::uint32_t *lo = row + static_cast<std::size_t>(x + run[1]) * 4;
      for (int c = 0; c < 4; ++c) {
        acc[c] += static_cast<double>(hi[c] - lo[c]);
      }
    }
    for (int c = 0; c < 3; ++c) {
      filtered[c] = acc[3] > 0.0 ? static_cast<float>(std::min(1.0, acc[c] / acc[3] / 255.0)) : 0.0f;
    }
    filtered[3] = static_cast<float>(acc[3] / 255.0) / area;
  });
}

struct Block {
  IRect rect;
  std::array<float, 4> color{};
  float depth = 0;
  double far = 0;
};

struct Pt {
  double x = 0;
  double y = 0;
};

template <typename Shade> void fill_convex(const Pt *pts, int n, int w, int h, Shade &&shade) {
  double top = pts[0].y;
  double bottom = pts[0].y;
  for (int i = 1; i < n; ++i) {
    top = std::min(top, pts[i].y);
    bottom = std::max(bottom, pts[i].y);
  }
  const int y0 = std::max(0, static_cast<int>(std::ceil(top - 0.5)));
  const int y1 = std::min(h - 1, static_cast<int>(std::floor(bottom - 0.5)));
  for (int y = y0; y <= y1; ++y) {
    const double cy = y + 0.5;
    double left = 1e30;
    double right = -1e30;
    for (int i = 0; i < n; ++i) {
      const Pt a = pts[i];
      const Pt b = pts[(i + 1) % n];
      if ((a.y <= cy && b.y > cy) || (b.y <= cy && a.y > cy)) {
        const double t = (cy - a.y) / (b.y - a.y);
        const double xi = a.x + (b.x - a.x) * t;
        left = std::min(left, xi);
        right = std::max(right, xi);
      }
    }
    if (left > right) {
      continue;
    }
    const int x0 = std::max(0, static_cast<int>(std::ceil(left - 0.5)));
    const int x1 = std::min(w - 1, static_cast<int>(std::floor(right - 0.5)));
    for (int x = x0; x <= x1; ++x) {
      shade(x, y);
    }
  }
}

IRect extrude(Raster &raster, const FilterParams &p, ThreadPool &pool, const Mask *selection) {
  const IRect region = filter_region(raster, selection);
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  const IRect canvas = raster.canvas();
  const int w = canvas.w;
  const int h = canvas.h;
  const std::size_t stride = static_cast<std::size_t>(w) * 4;
  std::vector<std::uint8_t> src(stride * static_cast<std::size_t>(h));
  read_pixels(source, canvas, src.data(), stride, pool);
  std::vector<std::uint8_t> out = src;
  const ExtrudeParams &e = p.extrude;
  const double cx = w / 2.0;
  const double cy = h / 2.0;
  const double focal = std::max(w, h);
  std::vector<Block> blocks;
  for (int by = 0; by < h; by += e.size) {
    for (int bx = 0; bx < w; bx += e.size) {
      const IRect rect = intersect(IRect{bx, by, e.size, e.size}, canvas);
      if (e.mask_incomplete && (rect.w < e.size || rect.h < e.size)) {
        continue;
      }
      double sum[4] = {0, 0, 0, 0};
      for (int y = rect.y; y < rect.bottom(); ++y) {
        for (int x = rect.x; x < rect.right(); ++x) {
          const std::uint8_t *px = src.data() + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4;
          const double a = px[3];
          sum[0] += px[0] * a;
          sum[1] += px[1] * a;
          sum[2] += px[2] * a;
          sum[3] += a;
        }
      }
      Block b;
      b.rect = rect;
      const double n = static_cast<double>(rect.w) * rect.h;
      for (int c = 0; c < 3; ++c) {
        b.color[c] = sum[3] > 0 ? static_cast<float>(sum[c] / sum[3] / 255.0) : 0.0f;
      }
      b.color[3] = static_cast<float>(sum[3] / n / 255.0);
      const float lum = luma601(b.color[0], b.color[1], b.color[2]);
      const float level = e.level ? lum : unit_hash(p.seed, bx, by, 0, 0x45787472u);
      b.depth = static_cast<float>(e.depth) * level;
      const double mx = rect.x + rect.w / 2.0 - cx;
      const double my = rect.y + rect.h / 2.0 - cy;
      b.far = mx * mx + my * my;
      blocks.push_back(b);
    }
  }
  std::stable_sort(blocks.begin(), blocks.end(), [](const Block &a, const Block &b) {
    return a.depth != b.depth ? a.depth < b.depth : a.far > b.far;
  });
  auto put = [&](int x, int y, const float *rgba) {
    std::uint8_t *o = out.data() + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4;
    for (int c = 0; c < 4; ++c) {
      o[c] = to8(rgba[c]);
    }
  };
  auto shaded = [](const Block &b, float k) {
    return std::array<float, 4>{std::min(1.0f, b.color[0] * k), std::min(1.0f, b.color[1] * k),
                                std::min(1.0f, b.color[2] * k), b.color[3]};
  };
  constexpr float kTop = 1.0f;
  constexpr float kLeft = 0.8f;
  constexpr float kRight = 0.55f;
  constexpr float kBottom = 0.4f;
  for (const Block &b : blocks) {
    const double s = 1.0 + b.depth / focal;
    auto lift = [&](double x, double y) { return Pt{cx + (x - cx) * s, cy + (y - cy) * s}; };
    const Pt base[4] = {{static_cast<double>(b.rect.x), static_cast<double>(b.rect.y)},
                        {static_cast<double>(b.rect.right()), static_cast<double>(b.rect.y)},
                        {static_cast<double>(b.rect.right()), static_cast<double>(b.rect.bottom())},
                        {static_cast<double>(b.rect.x), static_cast<double>(b.rect.bottom())}};
    const float factors[4] = {kTop, kRight, kBottom, kLeft};
    if (e.pyramids) {
      const Pt apex = lift(b.rect.x + b.rect.w / 2.0, b.rect.y + b.rect.h / 2.0);
      for (int i = 0; i < 4; ++i) {
        const Pt tri[3] = {base[i], base[(i + 1) % 4], apex};
        const std::array<float, 4> c = shaded(b, factors[i]);
        fill_convex(tri, 3, w, h, [&](int x, int y) { put(x, y, c.data()); });
      }
      continue;
    }
    Pt front[4];
    for (int i = 0; i < 4; ++i) {
      front[i] = lift(base[i].x, base[i].y);
    }
    for (int i = 0; i < 4; ++i) {
      const Pt quad[4] = {base[i], base[(i + 1) % 4], front[(i + 1) % 4], front[i]};
      const std::array<float, 4> c = shaded(b, factors[i]);
      fill_convex(quad, 4, w, h, [&](int x, int y) { put(x, y, c.data()); });
    }
    fill_convex(front, 4, w, h, [&](int x, int y) {
      if (e.solid) {
        put(x, y, b.color.data());
        return;
      }
      const int sx = std::clamp(static_cast<int>(std::floor(cx + (x + 0.5 - cx) / s)), b.rect.x, b.rect.right() - 1);
      const int sy = std::clamp(static_cast<int>(std::floor(cy + (y + 0.5 - cy) / s)), b.rect.y, b.rect.bottom() - 1);
      const std::uint8_t *px = src.data() + static_cast<std::size_t>(sy) * stride + static_cast<std::size_t>(sx) * 4;
      std::uint8_t *o = out.data() + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4;
      std::copy(px, px + 4, o);
    });
  }
  return run_pixel_filter(raster, source, region, pool, selection, [&](int x, int y, const std::uint8_t *, float *filtered) {
    const std::uint8_t *o = out.data() + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4;
    for (int c = 0; c < 4; ++c) {
      filtered[c] = unorm8(o[c]);
    }
  });
}

}

namespace filter_internal {

IRect apply_extra(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  if (params.kind == FilterKind::Displace) {
    return displace(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::ShapeBlur) {
    return shape_blur(raster, params, pool, selection);
  }
  return extrude(raster, params, pool, selection);
}

}

}
