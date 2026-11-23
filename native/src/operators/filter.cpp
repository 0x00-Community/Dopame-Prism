#include "editor/filter.hpp"

#include "editor/blend.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>

namespace editor {

namespace {

constexpr int kBandRows = 128;
constexpr double kBoxSigma = 2.0;

IRect expand(const IRect &r, int by) {
  if (r.empty()) {
    return {};
  }
  return {r.x - by, r.y - by, r.w + 2 * by, r.h + 2 * by};
}

struct Box {
  int left;
  int right;
};

std::vector<Box> box_plan(double sigma) {
  const int d = static_cast<int>(std::floor(sigma * 3.0 * std::sqrt(2.0 * 3.14159265358979323846) / 4.0 + 0.5));
  if (d % 2 == 1) {
    return {{(d - 1) / 2, (d - 1) / 2}, {(d - 1) / 2, (d - 1) / 2}, {(d - 1) / 2, (d - 1) / 2}};
  }
  return {{d / 2, d / 2 - 1}, {d / 2 - 1, d / 2}, {d / 2, d / 2}};
}

void box_row(const float *in, float *out, int n, const Box &b) {
  const float inv = 1.0f / static_cast<float>(b.left + b.right + 1);
  float sum[4] = {0, 0, 0, 0};
  for (int j = -b.left; j <= b.right; ++j) {
    const float *p = in + static_cast<std::size_t>(std::min(std::max(j, 0), n - 1)) * 4;
    for (int c = 0; c < 4; ++c) {
      sum[c] += p[c];
    }
  }
  for (int i = 0; i < n; ++i) {
    for (int c = 0; c < 4; ++c) {
      out[static_cast<std::size_t>(i) * 4 + c] = sum[c] * inv;
    }
    const float *add = in + static_cast<std::size_t>(std::min(i + b.right + 1, n - 1)) * 4;
    const float *sub = in + static_cast<std::size_t>(std::max(i - b.left, 0)) * 4;
    for (int c = 0; c < 4; ++c) {
      sum[c] += add[c] - sub[c];
    }
  }
}

void box_columns(const float *in, float *out, int width, int rows, const Box &b, ThreadPool &pool) {
  const std::size_t row = static_cast<std::size_t>(width) * 4;
  const float inv = 1.0f / static_cast<float>(b.left + b.right + 1);
  constexpr int kStrip = 256;
  const int strips = (width + kStrip - 1) / kStrip;
  pool.parallel_for(static_cast<std::size_t>(strips), [&](std::size_t s) {
    const std::size_t x0 = s * kStrip * 4;
    const std::size_t x1 = std::min(row, x0 + kStrip * 4);
    std::vector<float> sum(x1 - x0, 0.0f);
    for (int j = -b.left; j <= b.right; ++j) {
      const float *p = in + static_cast<std::size_t>(std::min(std::max(j, 0), rows - 1)) * row;
      for (std::size_t k = x0; k < x1; ++k) {
        sum[k - x0] += p[k];
      }
    }
    for (int i = 0; i < rows; ++i) {
      float *o = out + static_cast<std::size_t>(i) * row;
      const float *add = in + static_cast<std::size_t>(std::min(i + b.right + 1, rows - 1)) * row;
      const float *sub = in + static_cast<std::size_t>(std::max(i - b.left, 0)) * row;
      for (std::size_t k = x0; k < x1; ++k) {
        o[k] = sum[k - x0] * inv;
        sum[k - x0] += add[k] - sub[k];
      }
    }
  });
}

std::uint8_t to8(float v) { return quantize8(v); }

void mix_straight(const std::uint8_t *orig, const float *filtered, float k, std::uint8_t *out) {
  if (k <= 0.0f) {
    std::copy(orig, orig + 4, out);
    return;
  }
  const float a0 = unorm8(orig[3]);
  const float a1 = filtered[3];
  const float a = a0 + (a1 - a0) * k;
  if (to8(a) == 0) {
    out[0] = out[1] = out[2] = out[3] = 0;
    return;
  }
  for (int c = 0; c < 3; ++c) {
    out[c] = to8((unorm8(orig[c]) * a0 * (1.0f - k) + filtered[c] * a1 * k) / a);
  }
  out[3] = to8(a);
}

}

bool parse_filter_kind(const std::string &name, FilterKind &kind) {
  if (name == "gaussian_blur") {
    kind = FilterKind::GaussianBlur;
  } else if (name == "unsharp_mask") {
    kind = FilterKind::UnsharpMask;
  } else if (name == "add_noise") {
    kind = FilterKind::AddNoise;
  } else if (name == "box_blur") {
    kind = FilterKind::BoxBlur;
  } else if (name == "motion_blur") {
    kind = FilterKind::MotionBlur;
  } else if (name == "high_pass") {
    kind = FilterKind::HighPass;
  } else if (name == "minimum") {
    kind = FilterKind::Minimum;
  } else if (name == "maximum") {
    kind = FilterKind::Maximum;
  } else if (name == "emboss") {
    kind = FilterKind::Emboss;
  } else if (name == "find_edges") {
    kind = FilterKind::FindEdges;
  } else if (name == "twirl") {
    kind = FilterKind::Twirl;
  } else if (name == "pinch") {
    kind = FilterKind::Pinch;
  } else if (name == "spherize") {
    kind = FilterKind::Spherize;
  } else if (name == "polar") {
    kind = FilterKind::Polar;
  } else if (name == "ripple") {
    kind = FilterKind::Ripple;
  } else if (name == "clouds") {
    kind = FilterKind::Clouds;
  } else if (name == "difference_clouds") {
    kind = FilterKind::DifferenceClouds;
  } else if (name == "mosaic") {
    kind = FilterKind::Mosaic;
  } else if (name == "solarize") {
    kind = FilterKind::Solarize;
  } else if (name == "wave") {
    kind = FilterKind::Wave;
  } else if (name == "zigzag") {
    kind = FilterKind::ZigZag;
  } else if (name == "crystallize") {
    kind = FilterKind::Crystallize;
  } else if (name == "pointillize") {
    kind = FilterKind::Pointillize;
  } else if (name == "blur") {
    kind = FilterKind::Blur;
  } else if (name == "blur_more") {
    kind = FilterKind::BlurMore;
  } else if (name == "sharpen") {
    kind = FilterKind::Sharpen;
  } else if (name == "sharpen_more") {
    kind = FilterKind::SharpenMore;
  } else if (name == "average") {
    kind = FilterKind::Average;
  } else if (name == "median") {
    kind = FilterKind::Median;
  } else if (name == "diffuse") {
    kind = FilterKind::Diffuse;
  } else if (name == "wind") {
    kind = FilterKind::Wind;
  } else if (name == "offset") {
    kind = FilterKind::Offset;
  } else if (name == "dust_scratches") {
    kind = FilterKind::DustScratches;
  } else if (name == "trace_contour") {
    kind = FilterKind::TraceContour;
  } else if (name == "tiles") {
    kind = FilterKind::Tiles;
  } else if (name == "custom") {
    kind = FilterKind::Custom;
  } else if (name == "fibers") {
    kind = FilterKind::Fibers;
  } else if (name == "despeckle") {
    kind = FilterKind::Despeckle;
  } else if (name == "hsb_hsl") {
    kind = FilterKind::HsbHsl;
  } else {
    return false;
  }
  return true;
}

namespace {

inline std::uint32_t pcg_hash(std::uint32_t v) {
  const std::uint32_t state = v * 747796405u + 2891336453u;
  const std::uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
  return (word >> 22u) ^ word;
}

inline float unit_hash(std::uint32_t seed, int x, int y, int c, std::uint32_t k) {
  const std::uint32_t h =
      pcg_hash(static_cast<std::uint32_t>(x) +
               pcg_hash(static_cast<std::uint32_t>(y) + pcg_hash(seed * 16u + static_cast<std::uint32_t>(c) * 4u + k)));
  return static_cast<float>(h >> 8u) / 16777216.0f; // 24 bits: exact in float, as in WGSL
}

}

float noise_offset(const FilterParams &params, int x, int y, int c) {
  const float a = static_cast<float>(params.amount);
  if (!params.gaussian) {
    return (2.0f * unit_hash(params.seed, x, y, c, 0) - 1.0f) * a * 128.0f;
  }
  // Irwin-Hall: four uniforms make a near-Gaussian with only adds and multiplies, so
  // the WGSL preview computes the same value.
  const float s = unit_hash(params.seed, x, y, c, 0) + unit_hash(params.seed, x, y, c, 1) +
                  unit_hash(params.seed, x, y, c, 2) + unit_hash(params.seed, x, y, c, 3);
  return (s - 2.0f) * 1.7320508f * a * 64.0f;
}

namespace {

IRect apply_noise(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> in(stride * static_cast<std::size_t>(region.h));
  read_pixels(raster, region, in.data(), stride, pool);
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  std::vector<std::uint8_t> out(in.size());
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    for (int x = 0; x < region.w; ++x) {
      const std::size_t i = ry * stride + static_cast<std::size_t>(x) * 4;
      const std::uint8_t *orig = in.data() + i;
      float noisy[4];
      for (int c = 0; c < 3; ++c) {
        const float n =
            noise_offset(params, region.x + x, region.y + static_cast<int>(ry), params.monochromatic ? 0 : c);
        noisy[c] = std::min(255.0f, std::max(0.0f, std::floor(static_cast<float>(orig[c]) + n + 0.5f))) / 255.0f;
      }
      noisy[3] = unorm8(orig[3]);
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x)]) : 1.0f;
      if (orig[3] == 0) {
        std::copy(orig, orig + 4, out.data() + i);
      } else {
        mix_straight(orig, noisy, k, out.data() + i);
      }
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

namespace {

// Motion Blur: the premultiplied mean of the samples along the line (edges clamp),
// un-premultiplied and stored like the Gaussian blur.
IRect apply_motion(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const std::vector<std::pair<int, int>> offs = motion_offsets(params.angle, params.distance);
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

}

std::pair<int, int> emboss_offset(double angle, int height) {
  const double a = angle * 3.14159265358979323846 / 180.0;
  return {static_cast<int>(std::lround(height * std::cos(a))), static_cast<int>(std::lround(-height * std::sin(a)))};
}

namespace {

// Emboss / Find Edges (protocol §5.11): small neighbourhoods of the straight 8-bit
// colours (edges clamp); alpha is kept.
IRect apply_local(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const std::pair<int, int> off = emboss_offset(params.angle, params.distance);
  const int reach = params.kind == FilterKind::Emboss ? std::max(std::abs(off.first), std::abs(off.second)) : 1;
  const IRect canvas = raster.canvas();
  IRect region = raster.bounds();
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
  auto at = [&](int x, int y) {
    const int sx = std::min(std::max(x, 0), canvas.w - 1) - src.x;
    const int sy = std::min(std::max(y, 0), canvas.h - 1) - src.y;
    return in.data() + static_cast<std::size_t>(sy) * sstride + static_cast<std::size_t>(sx) * 4;
  };
  auto luma = [](const std::uint8_t *p) { return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]; };
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  const float amount = static_cast<float>(params.amount);
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      const std::uint8_t *orig = at(x, y);
      float filtered[4];
      if (params.kind == FilterKind::Emboss) {
        // Lit from `angle`: brighter where the image rises toward the light.
        const float d = luma(at(x - off.first, y - off.second)) - luma(at(x + off.first, y + off.second));
        const float v = std::min(255.0f, std::max(0.0f, std::floor(128.0f + amount * d + 0.5f))) / 255.0f;
        filtered[0] = filtered[1] = filtered[2] = v;
      } else {
        const std::uint8_t *tl = at(x - 1, y - 1);
        const std::uint8_t *t = at(x, y - 1);
        const std::uint8_t *tr = at(x + 1, y - 1);
        const std::uint8_t *l = at(x - 1, y);
        const std::uint8_t *r = at(x + 1, y);
        const std::uint8_t *bl = at(x - 1, y + 1);
        const std::uint8_t *b = at(x, y + 1);
        const std::uint8_t *br = at(x + 1, y + 1);
        for (int c = 0; c < 3; ++c) {
          const float gx = (tr[c] + 2.0f * r[c] + br[c]) - (tl[c] + 2.0f * l[c] + bl[c]);
          const float gy = (bl[c] + 2.0f * b[c] + br[c]) - (tl[c] + 2.0f * t[c] + tr[c]);
          const float g = std::sqrt(gx * gx + gy * gy) * 0.25f;
          filtered[c] = std::min(255.0f, std::max(0.0f, std::floor(255.0f - g + 0.5f))) / 255.0f;
        }
      }
      filtered[3] = unorm8(orig[3]);
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig, filtered, k, out.data() + ry * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// The running minimum or maximum over a window of 2r + 1 (van Herk / Gil-Werman: per
// block prefix and suffix extremes), edges replicated. `in` and `out` hold n floats at
// `step`; `scratch` has room for 3 (n + 2r) floats.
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

// Minimum / Maximum (Other menu; square): each channel's extreme over the
// (2r + 1)^2 window, colours over the samples with alpha > 0 only (straight), alpha
// over all of them.
IRect apply_extreme(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const int r = std::max(1, static_cast<int>(std::lround(params.radius)));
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
    // Rows first (over the canvas-clamped source, as the edges replicate), then columns.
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
      // Column x over the band's rows y0 - r .. y0 + rows + r (replicated at the canvas).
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

}

void distort_source(const FilterParams &params, float px, float py, float &sx, float &sy) {
  constexpr float kPi = 3.14159265358979323846f;
  const IRect &b = params.box;
  const float hw = static_cast<float>(b.w) * 0.5f;
  const float hh = static_cast<float>(b.h) * 0.5f;
  const float cx = static_cast<float>(b.x) + hw;
  const float cy = static_cast<float>(b.y) + hh;
  const float u = (px - cx) / hw;
  const float v = (py - cy) / hh;
  const float d = std::sqrt(u * u + v * v);
  sx = px;
  sy = py;
  switch (params.kind) {
  case FilterKind::Twirl: {
    if (d < 1.0f) {
      const float t = static_cast<float>(params.angle) * kPi / 180.0f * (1.0f - d) * (1.0f - d);
      const float su = u * std::cos(t) - v * std::sin(t);
      const float sv = u * std::sin(t) + v * std::cos(t);
      sx = cx + su * hw;
      sy = cy + sv * hh;
    }
    break;
  }
  case FilterKind::Pinch: {
    if (d < 1.0f && d > 0.0f) {
      const float f = std::pow(std::sin(kPi * 0.5f * d), -static_cast<float>(params.amount));
      sx = cx + u * f * hw;
      sy = cy + v * f * hh;
    }
    break;
  }
  case FilterKind::Spherize: {
    if (d < 1.0f && d > 0.0f) {
      const float a = static_cast<float>(params.amount);
      const float e = a >= 0.0f ? 1.0f + a : 1.0f / (1.0f - a);
      const float f = std::pow(d, e) / d;
      sx = cx + u * f * hw;
      sy = cy + v * f * hh;
    }
    break;
  }
  case FilterKind::Polar: {
    if (params.distance == 0) {
      // Rectangular to Polar: the source's top row becomes the centre, its width the circle.
      float t = std::atan2(u, -v) / (2.0f * kPi);
      t = t < 0.0f ? t + 1.0f : t;
      sx = static_cast<float>(b.x) + t * static_cast<float>(b.w);
      sy = static_cast<float>(b.y) + d * static_cast<float>(b.h);
    } else {
      const float t = (px - static_cast<float>(b.x)) / static_cast<float>(b.w);
      const float r = (py - static_cast<float>(b.y)) / static_cast<float>(b.h);
      const float a = t * 2.0f * kPi;
      sx = cx + r * std::sin(a) * hw;
      sy = cy - r * std::cos(a) * hh;
    }
    break;
  }
  case FilterKind::Ripple: {
    const float lambda = static_cast<float>(std::max(1, params.distance));
    const float amp = static_cast<float>(params.amount) * lambda * 0.25f;
    sx = px + amp * std::sin(2.0f * kPi * py / lambda);
    sy = py + amp * std::sin(2.0f * kPi * px / lambda);
    break;
  }
  case FilterKind::Wave: {
    const float lambda = static_cast<float>(std::max(1, params.distance));
    const float amp = static_cast<float>(params.amount);
    const int type = static_cast<int>(params.angle);
    auto wave = [&](float t) {
      if (type == 1) {
        const float f = t + 0.25f - std::floor(t + 0.25f);
        return 1.0f - 4.0f * std::fabs(f - 0.5f);
      }
      const float s = std::sin(2.0f * kPi * t);
      return type == 2 ? (s >= 0.0f ? 1.0f : -1.0f) : s;
    };
    sx = px + amp * wave(py / lambda);
    sy = py + amp * wave(px / lambda);
    break;
  }
  case FilterKind::ZigZag: {
    if (d < 1.0f && d > 0.0f) {
      const float a = static_cast<float>(params.amount);
      const float w = std::sin(2.0f * kPi * static_cast<float>(params.distance) * d) * (1.0f - d);
      const int style = static_cast<int>(params.angle);
      float su = u;
      float sv = v;
      if (style != 0) {
        const float f = (d + a * 0.1f * w) / d;
        su *= f;
        sv *= f;
      }
      if (style != 1) {
        const float t = a * kPi * 0.25f * w;
        const float ru = su * std::cos(t) - sv * std::sin(t);
        const float rv = su * std::sin(t) + sv * std::cos(t);
        su = ru;
        sv = rv;
      }
      sx = cx + su * hw;
      sy = cy + sv * hh;
    }
    break;
  }
  default:
    break;
  }
}

namespace {

// Distort: each pixel of the box takes the bilinear (premultiplied) sample at its
// distort_source point, edges repeated; the selection mixes it in.
// Mosaic: each cell of the grid from the canvas origin becomes the premultiplied mean of
// the whole cell (within the canvas); written where the layer has pixels in its cells,
// mixed through the selection. Solarize: each channel above 127 is inverted.
IRect apply_mosaic_solarize(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  const bool mosaic = params.kind == FilterKind::Mosaic;
  const int cell = std::max(1, params.distance);
  IRect region = raster.bounds();
  if (mosaic && !region.empty()) {
    const int x0 = region.x / cell * cell;
    const int y0 = region.y / cell * cell;
    const int x1 = (region.right() + cell - 1) / cell * cell;
    const int y1 = (region.bottom() + cell - 1) / cell * cell;
    region = intersect({x0, y0, x1 - x0, y1 - y0}, canvas);
  }
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  // The cells' source covers whole cells around the region.
  IRect src = region;
  if (mosaic) {
    const int x0 = src.x / cell * cell;
    const int y0 = src.y / cell * cell;
    const int x1 = (src.right() + cell - 1) / cell * cell;
    const int y1 = (src.bottom() + cell - 1) / cell * cell;
    src = intersect({x0, y0, x1 - x0, y1 - y0}, canvas);
  }
  const std::size_t sstride = static_cast<std::size_t>(src.w) * 4;
  std::vector<std::uint8_t> source(sstride * static_cast<std::size_t>(src.h));
  read_pixels(raster, src, source.data(), sstride, pool);
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  auto at = [&](int x, int y) {
    return source.data() + static_cast<std::size_t>(y - src.y) * sstride + static_cast<std::size_t>(x - src.x) * 4;
  };
  // Mosaic: the mean of every cell row by row (cells cached per row of cells).
  const int cols = mosaic ? (src.w + cell - 1) / cell : 0;
  const int rows = mosaic ? (src.h + cell - 1) / cell : 0;
  std::vector<std::array<float, 4>> means(static_cast<std::size_t>(cols) * static_cast<std::size_t>(rows));
  if (mosaic) {
    pool.parallel_for(means.size(), [&](std::size_t i) {
      const int cx = src.x + static_cast<int>(i % static_cast<std::size_t>(cols)) * cell;
      const int cy = src.y + static_cast<int>(i / static_cast<std::size_t>(cols)) * cell;
      double acc[4] = {};
      int n = 0;
      for (int y = cy; y < std::min(cy + cell, src.bottom()); ++y) {
        for (int x = cx; x < std::min(cx + cell, src.right()); ++x) {
          const std::uint8_t *p = at(x, y);
          const double a = p[3] / 255.0;
          acc[0] += p[0] / 255.0 * a;
          acc[1] += p[1] / 255.0 * a;
          acc[2] += p[2] / 255.0 * a;
          acc[3] += a;
          ++n;
        }
      }
      std::array<float, 4> m{};
      const double a = n > 0 ? acc[3] / n : 0.0;
      for (int c = 0; c < 3; ++c) {
        m[static_cast<std::size_t>(c)] = a > 0.0 ? static_cast<float>(std::min(1.0, acc[c] / acc[3])) : 0.0f;
      }
      m[3] = static_cast<float>(a);
      means[i] = m;
    });
  }
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      const std::uint8_t *orig = at(x, y);
      float filtered[4];
      if (mosaic) {
        const std::size_t ci = static_cast<std::size_t>((y - src.y) / cell) * static_cast<std::size_t>(cols) +
                               static_cast<std::size_t>((x - src.x) / cell);
        for (int c = 0; c < 4; ++c) {
          filtered[c] = means[ci][static_cast<std::size_t>(c)];
        }
      } else {
        for (int c = 0; c < 3; ++c) {
          const int v = orig[c];
          filtered[c] = static_cast<float>(v > 127 ? 255 - v : v) / 255.0f;
        }
        filtered[3] = unorm8(orig[3]);
      }
      const std::size_t o = ry * stride + static_cast<std::size_t>(x - region.x) * 4;
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig, filtered, k, out.data() + o);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Crystallize: each pixel takes the colour at its nearest seed (Voronoi cells).
// Pointillize: within 0.45 cell of the nearest seed the seed's colour, elsewhere the
// background colour (opaque). Over the canvas within the selection.
IRect apply_crystallize(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  const bool dots = params.kind == FilterKind::Pointillize;
  IRect region = dots ? canvas : intersect(expand(raster.bounds(), 2 * params.distance), canvas);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(source, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> out(orig.size());
  const float radius = 0.45f * static_cast<float>(params.distance);
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      float sx = 0.0f;
      float sy = 0.0f;
      float d2 = 0.0f;
      crystal_seed(params.distance, x, y, sx, sy, d2);
      float filtered[4];
      if (dots && d2 > radius * radius) {
        for (int c = 0; c < 3; ++c) {
          filtered[c] = unorm8(params.background[static_cast<std::size_t>(c)]);
        }
        filtered[3] = 1.0f;
      } else {
        const int qx = std::clamp(static_cast<int>(std::floor(sx)), 0, canvas.w - 1);
        const int qy = std::clamp(static_cast<int>(std::floor(sy)), 0, canvas.h - 1);
        const std::uint8_t *p = source.pixel(qx, qy);
        for (int c = 0; c < 4; ++c) {
          filtered[c] = p ? unorm8(p[c]) : 0.0f;
        }
        if (dots && filtered[3] < 1.0f) {
          // over the background, so the dots sit on an opaque ground
          for (int c = 0; c < 3; ++c) {
            filtered[c] = filtered[c] * filtered[3] +
                          unorm8(params.background[static_cast<std::size_t>(c)]) * (1.0f - filtered[3]);
          }
          filtered[3] = 1.0f;
        }
      }
      const std::size_t o = ry * stride + static_cast<std::size_t>(x - region.x) * 4;
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig.data() + o, filtered, k, out.data() + o);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Blur / Blur More: binomial 3x3 / 5x5 on premultiplied pixels, edges repeated, region
// grown by the reach. Sharpen / Sharpen More: p + a (p - blur3x3), a = 1 / 3, clamped.
IRect apply_small_kernel(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  const bool more = params.kind == FilterKind::BlurMore;
  const bool sharpen = params.kind == FilterKind::Sharpen || params.kind == FilterKind::SharpenMore;
  // Despeckle: the 3x3 blur except on edges (luma Sobel magnitude / 4 of 16 or more).
  const bool despeckle = params.kind == FilterKind::Despeckle;
  const int reach = more ? 2 : 1;
  IRect region = sharpen ? raster.bounds() : intersect(expand(raster.bounds(), reach), canvas);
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
  auto at = [&](int x, int y) {
    const int sx = std::min(std::max(x, 0), canvas.w - 1) - src.x;
    const int sy = std::min(std::max(y, 0), canvas.h - 1) - src.y;
    return in.data() + static_cast<std::size_t>(sy) * sstride + static_cast<std::size_t>(sx) * 4;
  };
  static constexpr float k3[3] = {1.0f, 2.0f, 1.0f};
  static constexpr float k5[5] = {1.0f, 4.0f, 6.0f, 4.0f, 1.0f};
  const float a = params.kind == FilterKind::SharpenMore ? 3.0f : 1.0f;
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      const std::uint8_t *orig = at(x, y);
      float acc[4] = {};
      for (int j = -reach; j <= reach; ++j) {
        for (int i = -reach; i <= reach; ++i) {
          const float w = more ? k5[i + 2] * k5[j + 2] / 256.0f : k3[i + 1] * k3[j + 1] / 16.0f;
          const std::uint8_t *p = at(x + i, y + j);
          const float pa = unorm8(p[3]);
          acc[0] += w * unorm8(p[0]) * pa;
          acc[1] += w * unorm8(p[1]) * pa;
          acc[2] += w * unorm8(p[2]) * pa;
          acc[3] += w * pa;
        }
      }
      if (despeckle) {
        auto luma = [&](int i, int j) {
          const std::uint8_t *p = at(x + i, y + j);
          return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2];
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
      float filtered[4];
      for (int c = 0; c < 3; ++c) {
        filtered[c] = acc[3] > 0.0f ? std::min(1.0f, acc[c] / acc[3]) : 0.0f;
      }
      filtered[3] = acc[3];
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig, filtered, k, out.data() + ry * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Median: per channel (straight colour and alpha) the median of the (2r+1)^2 square
// around the pixel, edges repeated; sliding 256-bin histograms along each row. Dust &
// Scratches: the median only where it differs from the pixel by more than `threshold`.
IRect apply_median(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  const int r = std::max(1, static_cast<int>(std::lround(params.radius)));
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
  const int want = (n - 1) / 2 + 1; // the median is the want-th smallest
  const bool dust = params.kind == FilterKind::DustScratches;
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    std::array<std::array<int, 256>, 4> hist{};
    auto column = [&](int x, int delta) {
      for (int j = -r; j <= r; ++j) {
        const std::uint8_t *p = at(x, y + j);
        for (int c = 0; c < 4; ++c) {
          hist[static_cast<std::size_t>(c)][p[c]] += delta;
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
      std::uint8_t med[4];
      const std::uint8_t *self = at(x, y);
      for (int c = 0; c < 4; ++c) {
        int acc = 0;
        int v = 0;
        const auto &h = hist[static_cast<std::size_t>(c)];
        while (v < 255 && acc + h[static_cast<std::size_t>(v)] < want) {
          acc += h[static_cast<std::size_t>(v)];
          ++v;
        }
        med[c] = dust && std::abs(v - static_cast<int>(self[c])) <= params.threshold ? self[c]
                                                                                     : static_cast<std::uint8_t>(v);
      }
      const float filtered[4] = {unorm8(med[0]), unorm8(med[1]), unorm8(med[2]), unorm8(med[3])};
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(at(x, y), filtered, k, out.data() + ry * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Diffuse (Normal): each pixel takes the pixel at a hashed offset in -1..1 on each axis
// (edges repeated). Wind: per channel the brightest of the pixel and the pixels up to
// L upwind, each dimmed by k * 255 / (L + 1), with L = round(distance * (0.5 + u / 2))
// per row (u a row hash); alpha follows the same rule.
IRect apply_diffuse_wind(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  const bool wind = params.kind == FilterKind::Wind;
  const int reach = wind ? params.distance : 1;
  const int dir = params.angle < 0.0 ? -1 : 1;
  IRect region = raster.bounds();
  if (wind) {
    region = intersect(dir > 0 ? IRect{region.x, region.y, region.w + reach, region.h}
                               : IRect{region.x - reach, region.y, region.w + reach, region.h},
                       canvas);
  } else {
    region = intersect(expand(region, 1), canvas);
  }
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
  auto at = [&](int x, int y) {
    const int sx = std::min(std::max(x, 0), canvas.w - 1) - src.x;
    const int sy = std::min(std::max(y, 0), canvas.h - 1) - src.y;
    return in.data() + static_cast<std::size_t>(sy) * sstride + static_cast<std::size_t>(sx) * 4;
  };
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    const float u = static_cast<float>(pcg_hash(static_cast<std::uint32_t>(y) + 0x51ed270bu) >> 8u) / 16777216.0f;
    const int len = static_cast<int>(std::lround(static_cast<float>(params.distance) * (0.5f + u * 0.5f)));
    for (int x = region.x; x < region.right(); ++x) {
      float filtered[4];
      if (wind) {
        float best[4];
        const std::uint8_t *o = at(x, y);
        for (int c = 0; c < 4; ++c) {
          best[c] = static_cast<float>(o[c]);
        }
        for (int k = 1; k <= len; ++k) {
          const std::uint8_t *p = at(x - dir * k, y);
          const float fall = static_cast<float>(k) * 255.0f / static_cast<float>(len + 1);
          for (int c = 0; c < 4; ++c) {
            best[c] = std::max(best[c], static_cast<float>(p[c]) - fall);
          }
        }
        for (int c = 0; c < 4; ++c) {
          filtered[c] = std::floor(best[c] + 0.5f) / 255.0f;
        }
      } else {
        const std::uint32_t h =
            pcg_hash(static_cast<std::uint32_t>(x) + pcg_hash(static_cast<std::uint32_t>(y) + 0x2545f491u));
        const int dx = static_cast<int>(h % 3u) - 1;
        const int dy = static_cast<int>((h / 3u) % 3u) - 1;
        const std::uint8_t *p = at(x + dx, y + dy);
        for (int c = 0; c < 4; ++c) {
          filtered[c] = unorm8(p[c]);
        }
      }
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(at(x, y), filtered, k, out.data() + ry * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// HSB/HSL: each pixel's hue (0..360 -> 0..255), saturation and brightness (HSB) or
// lightness (HSL) written into R, G and B; alpha unchanged.
IRect apply_hsb_hsl(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(raster, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> out(orig.size());
  const bool hsl = params.angle != 0.0;
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    for (int x = 0; x < region.w; ++x) {
      const std::size_t o = ry * stride + static_cast<std::size_t>(x) * 4;
      const float r = static_cast<float>(orig[o]);
      const float g = static_cast<float>(orig[o + 1]);
      const float b = static_cast<float>(orig[o + 2]);
      const float mx = std::max({r, g, b});
      const float mn = std::min({r, g, b});
      const float d = mx - mn;
      float h = 0.0f;
      if (d > 0.0f) {
        h = mx == r ? (g - b) / d : mx == g ? (b - r) / d + 2.0f : (r - g) / d + 4.0f;
        h = h < 0.0f ? h + 6.0f : h;
      }
      float s = 0.0f;
      float v = 0.0f;
      if (hsl) {
        v = (mx + mn) * 0.5f;
        const float denom = 255.0f - std::fabs(mx + mn - 255.0f);
        s = denom > 0.0f ? d / denom * 255.0f : 0.0f;
      } else {
        v = mx;
        s = mx > 0.0f ? d / mx * 255.0f : 0.0f;
      }
      const float filtered[4] = {std::floor(h / 6.0f * 255.0f + 0.5f) / 255.0f, std::floor(s + 0.5f) / 255.0f,
                                 std::floor(v + 0.5f) / 255.0f, unorm8(orig[o + 3])};
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x)]) : 1.0f;
      mix_straight(orig.data() + o, filtered, k, out.data() + o);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Trace Contour: per channel 0 where the value crosses `level` against the right or the
// lower neighbour (Lower: the pixel is below the level and a neighbour at or above it;
// Upper: the reverse), 255 elsewhere; alpha unchanged, edges repeated.
IRect apply_trace_contour(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const IRect src = intersect(expand(region, 1), canvas);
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
  const int level = params.threshold;
  const bool upper = params.angle != 0.0;
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      const std::uint8_t *o = at(x, y);
      const std::uint8_t *r = at(x + 1, y);
      const std::uint8_t *b = at(x, y + 1);
      float filtered[4];
      for (int c = 0; c < 3; ++c) {
        const bool self_above = o[c] >= level;
        const bool edge =
            upper ? (self_above && (r[c] < level || b[c] < level)) : (!self_above && (r[c] >= level || b[c] >= level));
        filtered[c] = edge ? 0.0f : 1.0f;
      }
      filtered[3] = unorm8(o[3]);
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(o, filtered, k, out.data() + ry * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Tiles: square tiles of `distance` px from the canvas origin, tile (i, j) moved by a
// hashed offset of up to `amount` of a tile on each axis; later tiles (by row, then
// column) cover earlier ones; where no tile lands, the opaque background colour.
IRect apply_tiles(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  IRect region = canvas;
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(source, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> out(orig.size());
  const int size = std::max(1, params.distance);
  const float reach = static_cast<float>(params.amount) * static_cast<float>(size);
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      const int ti = x / size;
      const int tj = y / size;
      bool hit = false;
      int sx = 0;
      int sy = 0;
      for (int j = tj - 1; j <= tj + 1; ++j) {
        for (int i = ti - 1; i <= ti + 1; ++i) {
          if (i < 0 || j < 0) {
            continue;
          }
          const std::uint32_t h =
              pcg_hash(static_cast<std::uint32_t>(i) + pcg_hash(static_cast<std::uint32_t>(j) + 0x7f4a7c15u));
          const float ux = static_cast<float>(h >> 8u) / 16777216.0f;
          const float uy = static_cast<float>(pcg_hash(h) >> 8u) / 16777216.0f;
          const int ox = static_cast<int>(std::lround((ux * 2.0f - 1.0f) * reach));
          const int oy = static_cast<int>(std::lround((uy * 2.0f - 1.0f) * reach));
          const int lx = x - (i * size + ox);
          const int ly = y - (j * size + oy);
          if (lx >= 0 && ly >= 0 && lx < size && ly < size) {
            const int qx = i * size + lx;
            const int qy = j * size + ly;
            if (qx < canvas.w && qy < canvas.h) {
              hit = true; // the last covering tile in this order wins
              sx = qx;
              sy = qy;
            }
          }
        }
      }
      float filtered[4];
      if (hit) {
        const std::uint8_t *p = source.pixel(sx, sy);
        for (int c = 0; c < 4; ++c) {
          filtered[c] = p ? unorm8(p[c]) : 0.0f;
        }
      } else {
        for (int c = 0; c < 3; ++c) {
          filtered[c] = unorm8(params.background[static_cast<std::size_t>(c)]);
        }
        filtered[3] = 1.0f;
      }
      const std::size_t o = ry * stride + static_cast<std::size_t>(x - region.x) * 4;
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig.data() + o, filtered, k, out.data() + o);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Custom: per colour channel floor(sum(k * v) / scale + offset + 0.5) over the 5x5
// neighbourhood of straight bytes (edges repeated), clamped; alpha unchanged.
IRect apply_custom(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const IRect src = intersect(expand(region, 2), canvas);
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
  const float scale = static_cast<float>(params.scale);
  const float offset = static_cast<float>(params.offset);
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> out(stride * static_cast<std::size_t>(region.h));
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      float sum[3] = {};
      for (int j = -2; j <= 2; ++j) {
        for (int i = -2; i <= 2; ++i) {
          const int k = params.kernel[static_cast<std::size_t>((j + 2) * 5 + i + 2)];
          if (k == 0) {
            continue;
          }
          const std::uint8_t *p = at(x + i, y + j);
          for (int c = 0; c < 3; ++c) {
            sum[c] += static_cast<float>(k) * static_cast<float>(p[c]);
          }
        }
      }
      const std::uint8_t *o = at(x, y);
      float filtered[4];
      for (int c = 0; c < 3; ++c) {
        filtered[c] = std::clamp(std::floor(sum[c] / scale + offset + 0.5f), 0.0f, 255.0f) / 255.0f;
      }
      filtered[3] = unorm8(o[3]);
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(o, filtered, k, out.data() + ry * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Offset: each pixel of the canvas (within the selection) takes the pixel (dx, dy)
// behind it; outside the canvas it is transparent, the nearest edge pixel, or wrapped.
IRect apply_offset(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  IRect region = canvas;
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(source, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> out(orig.size());
  const int dx = params.distance;
  const int dy = params.threshold;
  const int mode = static_cast<int>(params.angle);
  auto wrap = [](int v, int n) { return ((v % n) + n) % n; };
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      int sx = x - dx;
      int sy = y - dy;
      float filtered[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      const bool inside = sx >= 0 && sy >= 0 && sx < canvas.w && sy < canvas.h;
      if (!inside && mode == 1) {
        sx = std::clamp(sx, 0, canvas.w - 1);
        sy = std::clamp(sy, 0, canvas.h - 1);
      } else if (!inside && mode == 2) {
        sx = wrap(sx, canvas.w);
        sy = wrap(sy, canvas.h);
      }
      if (inside || mode != 0) {
        const std::uint8_t *p = source.pixel(sx, sy);
        for (int c = 0; c < 4; ++c) {
          filtered[c] = p ? unorm8(p[c]) : 0.0f;
        }
      }
      const std::size_t o = ry * stride + static_cast<std::size_t>(x - region.x) * 4;
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig.data() + o, filtered, k, out.data() + o);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Average: the premultiplied mean over the selection (weighted by its coverage) or the
// canvas, written over it through the selection.
IRect apply_average(Raster &raster, ThreadPool &pool, const Mask *selection) {
  IRect region = raster.canvas();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(raster, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  double acc[4] = {};
  double total = 0.0;
  for (std::size_t i = 0; i < static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h); ++i) {
    const double w = selection ? sel[i] / 255.0 : 1.0;
    const double pa = orig[i * 4 + 3] / 255.0;
    for (int c = 0; c < 3; ++c) {
      acc[c] += w * orig[i * 4 + c] / 255.0 * pa;
    }
    acc[3] += w * pa;
    total += w;
  }
  float mean[4] = {};
  for (int c = 0; c < 3; ++c) {
    mean[c] = acc[3] > 0.0 ? static_cast<float>(std::min(1.0, acc[c] / acc[3])) : 0.0f;
  }
  mean[3] = total > 0.0 ? static_cast<float>(acc[3] / total) : 0.0f;
  std::vector<std::uint8_t> out(orig.size());
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    for (int x = 0; x < region.w; ++x) {
      const std::size_t i = ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x);
      mix_straight(orig.data() + i * 4, mean, selection ? unorm8(sel[i]) : 1.0f, out.data() + i * 4);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

// Clouds: the whole canvas (Difference Clouds: the layer's pixels) within the selection.
IRect apply_clouds(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const bool difference = params.kind == FilterKind::DifferenceClouds;
  IRect region = difference ? raster.bounds() : raster.canvas();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(raster, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> out(orig.size());
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      const float t = params.kind == FilterKind::Fibers
                          ? fibers_value(params.seed, params.distance, params.threshold, x, y)
                          : clouds_value(params.seed, x, y);
      const std::size_t o = ry * stride + static_cast<std::size_t>(x - region.x) * 4;
      float filtered[4];
      for (int c = 0; c < 3; ++c) {
        const float bg = static_cast<float>(params.background[c]);
        const float v = std::floor(bg + (static_cast<float>(params.foreground[c]) - bg) * t + 0.5f);
        filtered[c] = (difference ? std::fabs(static_cast<float>(orig[o + c]) - v) : v) / 255.0f;
      }
      filtered[3] = difference ? unorm8(orig[o + 3]) : 1.0f;
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig.data() + o, filtered, k, out.data() + o);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

IRect apply_distort(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  IRect region = intersect(params.box, canvas);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  auto texel = [&](int x, int y, float *out) {
    const std::uint8_t *p = source.pixel(std::clamp(x, 0, canvas.w - 1), std::clamp(y, 0, canvas.h - 1));
    if (!p) {
      out[0] = out[1] = out[2] = out[3] = 0.0f;
      return;
    }
    const float a = unorm8(p[3]);
    out[0] = unorm8(p[0]) * a;
    out[1] = unorm8(p[1]) * a;
    out[2] = unorm8(p[2]) * a;
    out[3] = a;
  };
  std::vector<std::uint8_t> sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> orig(stride * static_cast<std::size_t>(region.h));
  read_pixels(source, region, orig.data(), stride, pool);
  std::vector<std::uint8_t> out(orig.size());
  pool.parallel_for(static_cast<std::size_t>(region.h), [&](std::size_t ry) {
    const int y = region.y + static_cast<int>(ry);
    for (int x = region.x; x < region.right(); ++x) {
      float sx;
      float sy;
      distort_source(params, static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, sx, sy);
      const float fx = sx - 0.5f;
      const float fy = sy - 0.5f;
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
      float filtered[4];
      if (acc[3] > 0.0f) {
        filtered[0] = std::min(1.0f, acc[0] / acc[3]);
        filtered[1] = std::min(1.0f, acc[1] / acc[3]);
        filtered[2] = std::min(1.0f, acc[2] / acc[3]);
      } else {
        filtered[0] = filtered[1] = filtered[2] = 0.0f;
      }
      filtered[3] = acc[3];
      const std::size_t o = ry * stride + static_cast<std::size_t>(x - region.x) * 4;
      const float k =
          selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x - region.x)])
                    : 1.0f;
      mix_straight(orig.data() + o, filtered, k, out.data() + o);
    }
  });
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
  return region;
}

}

float clouds_value(std::uint32_t seed, int x, int y) {
  const float v = fbm_value(seed, static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
  // fBm sits near 0.5; stretch it so the clouds reach both colours.
  return std::clamp((v - 0.5f) * 2.0f + 0.5f, 0.0f, 1.0f);
}

float fibers_value(std::uint32_t seed, int variance, int strength, int x, int y) {
  const float v = fbm_value(seed, (static_cast<float>(x) + 0.5f) * 8.0f,
                            (static_cast<float>(y) + 0.5f) * 2.0f / static_cast<float>(strength));
  return std::clamp((v - 0.5f) * static_cast<float>(variance) / 6.0f + 0.5f, 0.0f, 1.0f);
}

float fbm_value(std::uint32_t seed, float px, float py) {
  // Eight octaves of value noise on a hashed lattice, cells 256 px down to 2 px, each
  // half the weight of the last; smoothstep between lattice values.
  float total = 0.0f;
  float amp = 1.0f;
  float norm = 0.0f;
  float cell = 256.0f;
  for (std::uint32_t o = 0; o < 8; ++o) {
    const float fx = px / cell;
    const float fy = py / cell;
    const float x0 = std::floor(fx);
    const float y0 = std::floor(fy);
    float u = fx - x0;
    float v = fy - y0;
    u = u * u * (3.0f - 2.0f * u);
    v = v * v * (3.0f - 2.0f * v);
    const std::uint32_t ix = static_cast<std::uint32_t>(static_cast<int>(x0));
    const std::uint32_t iy = static_cast<std::uint32_t>(static_cast<int>(y0));
    const std::uint32_t k = pcg_hash(seed * 8u + o);
    auto at = [&](std::uint32_t a, std::uint32_t b) {
      return static_cast<float>(pcg_hash(a + pcg_hash(b + k)) >> 8u) / 16777216.0f;
    };
    const float a00 = at(ix, iy);
    const float a10 = at(ix + 1u, iy);
    const float a01 = at(ix, iy + 1u);
    const float a11 = at(ix + 1u, iy + 1u);
    const float top = a00 + (a10 - a00) * u;
    const float bottom = a01 + (a11 - a01) * u;
    total += (top + (bottom - top) * v) * amp;
    norm += amp;
    amp *= 0.5f;
    cell *= 0.5f;
  }
  return total / norm;
}

void crystal_seed(int cell, int x, int y, float &sx, float &sy, float &d2) {
  const float c = static_cast<float>(cell);
  const float px = static_cast<float>(x) + 0.5f;
  const float py = static_cast<float>(y) + 0.5f;
  const int gx = static_cast<int>(std::floor(px / c));
  const int gy = static_cast<int>(std::floor(py / c));
  d2 = 1e30f;
  for (int j = gy - 1; j <= gy + 1; ++j) {
    for (int i = gx - 1; i <= gx + 1; ++i) {
      const std::uint32_t h =
          pcg_hash(static_cast<std::uint32_t>(i) + pcg_hash(static_cast<std::uint32_t>(j) + 0x9e3779b9u));
      const float jx = static_cast<float>(h >> 8u) / 16777216.0f;
      const float jy = static_cast<float>(pcg_hash(h) >> 8u) / 16777216.0f;
      const float qx = (static_cast<float>(i) + jx) * c;
      const float qy = (static_cast<float>(j) + jy) * c;
      const float dx = qx - px;
      const float dy = qy - py;
      const float dd = dx * dx + dy * dy;
      if (dd < d2) {
        d2 = dd;
        sx = qx;
        sy = qy;
      }
    }
  }
}

int blur_taps(double radius) { return std::max(1, static_cast<int>(std::ceil(3.0 * radius))); }

std::vector<float> blur_weights(double radius) {
  const int r = blur_taps(radius);
  std::vector<float> w(static_cast<std::size_t>(2 * r + 1));
  const double s2 = 2.0 * radius * radius;
  double sum = 0.0;
  for (int i = -r; i <= r; ++i) {
    const double v = std::exp(-static_cast<double>(i) * i / s2);
    w[static_cast<std::size_t>(i + r)] = static_cast<float>(v);
    sum += v;
  }
  for (float &v : w) {
    v = static_cast<float>(v / sum);
  }
  return w;
}

IRect apply_filter(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  if (params.kind == FilterKind::AddNoise) {
    return apply_noise(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::MotionBlur) {
    return apply_motion(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Emboss || params.kind == FilterKind::FindEdges) {
    return apply_local(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Minimum || params.kind == FilterKind::Maximum) {
    return apply_extreme(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Twirl || params.kind == FilterKind::Pinch || params.kind == FilterKind::Spherize ||
      params.kind == FilterKind::Polar || params.kind == FilterKind::Ripple || params.kind == FilterKind::Wave ||
      params.kind == FilterKind::ZigZag) {
    return apply_distort(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Clouds || params.kind == FilterKind::DifferenceClouds ||
      params.kind == FilterKind::Fibers) {
    return apply_clouds(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Mosaic || params.kind == FilterKind::Solarize) {
    return apply_mosaic_solarize(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Crystallize || params.kind == FilterKind::Pointillize) {
    return apply_crystallize(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Blur || params.kind == FilterKind::BlurMore || params.kind == FilterKind::Sharpen ||
      params.kind == FilterKind::SharpenMore || params.kind == FilterKind::Despeckle) {
    return apply_small_kernel(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Average) {
    return apply_average(raster, pool, selection);
  }
  if (params.kind == FilterKind::Median || params.kind == FilterKind::DustScratches) {
    return apply_median(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Diffuse || params.kind == FilterKind::Wind) {
    return apply_diffuse_wind(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Offset) {
    return apply_offset(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::TraceContour) {
    return apply_trace_contour(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Tiles) {
    return apply_tiles(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Custom) {
    return apply_custom(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::HsbHsl) {
    return apply_hsb_hsl(raster, params, pool, selection);
  }
  const IRect canvas = raster.canvas();
  const bool box_kind = params.kind == FilterKind::BoxBlur;
  const int box_r = static_cast<int>(std::lround(params.radius));
  const int r = box_kind ? box_r : blur_taps(params.radius);
  const std::vector<float> w = blur_weights(params.radius);
  const bool blur = params.kind == FilterKind::GaussianBlur || box_kind;
  IRect region = intersect(blur ? expand(raster.bounds(), r) : raster.bounds(), canvas);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  const IRect src_cols = intersect({region.x - r, region.y, region.w + 2 * r, region.h}, canvas);
  const int sw = src_cols.w;
  const std::size_t out_stride = static_cast<std::size_t>(region.w) * 4;
  for (int y0 = region.y; y0 < region.bottom(); y0 += kBandRows) {
    const int rows = std::min(kBandRows, region.bottom() - y0);
    const IRect src = intersect({src_cols.x, y0 - r, sw, rows + 2 * r}, canvas);
    std::vector<std::uint8_t> in(static_cast<std::size_t>(src.w) * static_cast<std::size_t>(src.h) * 4);
    read_pixels(source, src, in.data(), static_cast<std::size_t>(src.w) * 4, pool);
    std::vector<float> h(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(src.h) * 4);
    // Box Blur: one box of radius r per direction; Gaussian from sigma 2: three boxes.
    const bool boxes = box_kind || params.radius >= kBoxSigma;
    const std::vector<Box> plan = box_kind ? std::vector<Box>{Box{box_r, box_r}}
                                  : boxes  ? box_plan(params.radius)
                                           : std::vector<Box>{};
    pool.parallel_for(static_cast<std::size_t>(src.h), [&](std::size_t sy) {
      const std::uint8_t *row = in.data() + sy * static_cast<std::size_t>(src.w) * 4;
      float *out = h.data() + sy * static_cast<std::size_t>(region.w) * 4;
      if (boxes) {
        std::vector<float> a(static_cast<std::size_t>(src.w) * 4);
        std::vector<float> b(a.size());
        for (int x = 0; x < src.w; ++x) {
          const std::uint8_t *p = row + static_cast<std::size_t>(x) * 4;
          const float al = unorm8(p[3]);
          a[static_cast<std::size_t>(x) * 4] = unorm8(p[0]) * al;
          a[static_cast<std::size_t>(x) * 4 + 1] = unorm8(p[1]) * al;
          a[static_cast<std::size_t>(x) * 4 + 2] = unorm8(p[2]) * al;
          a[static_cast<std::size_t>(x) * 4 + 3] = al;
        }
        for (const Box &box : plan) {
          box_row(a.data(), b.data(), src.w, box);
          a.swap(b);
        }
        std::copy(a.begin() + static_cast<std::ptrdiff_t>(region.x - src.x) * 4,
                  a.begin() + static_cast<std::ptrdiff_t>(region.x - src.x + region.w) * 4, out);
        return;
      }
      for (int x = 0; x < region.w; ++x) {
        float acc[4] = {0, 0, 0, 0};
        const int cx = region.x + x - src.x;
        for (int i = -r; i <= r; ++i) {
          const int sx = std::min(std::max(cx + i, 0), src.w - 1);
          const std::uint8_t *p = row + static_cast<std::size_t>(sx) * 4;
          const float a = unorm8(p[3]);
          const float wt = w[static_cast<std::size_t>(i + r)];
          acc[0] += wt * unorm8(p[0]) * a;
          acc[1] += wt * unorm8(p[1]) * a;
          acc[2] += wt * unorm8(p[2]) * a;
          acc[3] += wt * a;
        }
        std::copy(acc, acc + 4, out + static_cast<std::size_t>(x) * 4);
      }
    });
    if (boxes) {
      std::vector<float> t(h.size());
      for (const Box &box : plan) {
        box_columns(h.data(), t.data(), region.w, src.h, box, pool);
        h.swap(t);
      }
    }
    std::vector<std::uint8_t> out(out_stride * static_cast<std::size_t>(rows));
    std::vector<std::uint8_t> sel;
    if (selection) {
      sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(rows), 0);
      read_selection(*selection, {region.x, y0, region.w, rows}, sel.data(), static_cast<std::size_t>(region.w), pool);
    }
    pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t ry) {
      const int y = y0 + static_cast<int>(ry);
      const int cy = y - src.y;
      for (int x = 0; x < region.w; ++x) {
        float acc[4] = {0, 0, 0, 0};
        if (boxes) {
          const float *p = h.data() + (static_cast<std::size_t>(cy) * region.w + x) * 4;
          std::copy(p, p + 4, acc);
        } else {
          for (int i = -r; i <= r; ++i) {
            const int sy = std::min(std::max(cy + i, 0), src.h - 1);
            const float *p = h.data() + (static_cast<std::size_t>(sy) * region.w + x) * 4;
            const float wt = w[static_cast<std::size_t>(i + r)];
            acc[0] += wt * p[0];
            acc[1] += wt * p[1];
            acc[2] += wt * p[2];
            acc[3] += wt * p[3];
          }
        }
        const std::uint8_t *orig =
            in.data() + (static_cast<std::size_t>(cy) * src.w + static_cast<std::size_t>(region.x + x - src.x)) * 4;
        float filtered[4];
        if (acc[3] > 0.0f) {
          filtered[0] = std::min(1.0f, acc[0] / acc[3]);
          filtered[1] = std::min(1.0f, acc[1] / acc[3]);
          filtered[2] = std::min(1.0f, acc[2] / acc[3]);
        } else {
          filtered[0] = filtered[1] = filtered[2] = 0.0f;
        }
        filtered[3] = acc[3];
        if (!blur) {
          for (int c = 0; c < 3; ++c) {
            const float o = unorm8(orig[c]) * 255.0f;
            const float b = std::floor(filtered[c] * 255.0f + 0.5f);
            const float d = o - b;
            // High Pass: mid grey plus the detail the blur removed.
            const float v = params.kind == FilterKind::HighPass ? 128.0f + d
                            : std::fabs(d) >= static_cast<float>(params.threshold)
                                ? o + static_cast<float>(params.amount) * d
                                : o;
            filtered[c] = std::min(255.0f, std::max(0.0f, v)) / 255.0f;
          }
          filtered[3] = unorm8(orig[3]);
        }
        const float k = selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + x]) : 1.0f;
        mix_straight(orig, filtered, k, out.data() + ry * out_stride + static_cast<std::size_t>(x) * 4);
      }
    });
    write_pixels(raster, region.x, y0, out.data(), region.w, rows, out_stride, pool);
  }
  return region;
}

}
