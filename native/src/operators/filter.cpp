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
  const IRect canvas = raster.canvas();
  const int r = blur_taps(params.radius);
  const std::vector<float> w = blur_weights(params.radius);
  const bool blur = params.kind == FilterKind::GaussianBlur;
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
    const bool boxes = params.radius >= kBoxSigma;
    const std::vector<Box> plan = boxes ? box_plan(params.radius) : std::vector<Box>{};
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
        box_row(a.data(), b.data(), src.w, plan[0]);
        box_row(b.data(), a.data(), src.w, plan[1]);
        box_row(a.data(), b.data(), src.w, plan[2]);
        std::copy(b.begin() + static_cast<std::ptrdiff_t>(region.x - src.x) * 4,
                  b.begin() + static_cast<std::ptrdiff_t>(region.x - src.x + region.w) * 4, out);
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
      box_columns(h.data(), t.data(), region.w, src.h, plan[0], pool);
      box_columns(t.data(), h.data(), region.w, src.h, plan[1], pool);
      box_columns(h.data(), t.data(), region.w, src.h, plan[2], pool);
      h.swap(t);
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
            const float v =
                std::fabs(d) >= static_cast<float>(params.threshold) ? o + static_cast<float>(params.amount) * d : o;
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
