#include "editor/operators/style/layer_style.hpp"

#include "effects_internal.hpp"

#include "editor/base/color_math.hpp"
#include "editor/base/scratch.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/kernels/box_blur.hpp"
#include "editor/operators/kernels/edt.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/style/fill_layer.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace editor {

namespace {

constexpr float kFar = 1e20f;

struct Scratch {
  std::vector<float> f, d;
  std::vector<double> z;
  std::vector<int> v;
  void size(int n) {
    f.resize(static_cast<std::size_t>(n));
    d.resize(static_cast<std::size_t>(n));
    z.resize(static_cast<std::size_t>(n) + 1);
    v.resize(static_cast<std::size_t>(n));
  }
};

std::array<int, 3> box_radii(double sigma) {
  const double ideal = std::sqrt(12.0 * sigma * sigma / 3.0 + 1.0);
  int wl = static_cast<int>(std::floor(ideal));
  if (wl % 2 == 0) {
    --wl;
  }
  const int wu = wl + 2;
  const double m = std::round((12.0 * sigma * sigma - 3.0 * wl * wl - 12.0 * wl - 9.0) / (-4.0 * wl - 4.0));
  std::array<int, 3> r{};
  for (int i = 0; i < 3; ++i) {
    r[static_cast<std::size_t>(i)] = ((i < m ? wl : wu) - 1) / 2;
  }
  return r;
}

template <typename F> void each(ThreadPool &pool, std::size_t n, std::size_t grain, F fn) {
  const std::size_t chunks = (n + grain - 1) / grain;
  pool.parallel_for(chunks, [&](std::size_t c) {
    const std::size_t end = std::min(n, (c + 1) * grain);
    for (std::size_t i = c * grain; i < end; ++i) {
      fn(i);
    }
  });
}

void box_rows(const float *src, float *dst, int w, int h, int r, ThreadPool &pool) {
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t y) {
    const std::size_t at = y * static_cast<std::size_t>(w);
    box_line<BoxZero, BoxScale, double, 1>(src + at, 1, dst + at, 1, w, r, r, nullptr);
  });
}

void box_cols(const float *src, float *dst, int w, int h, int r, ThreadPool &pool) {
  constexpr int kBlock = 64;
  const std::size_t blocks = static_cast<std::size_t>((w + kBlock - 1) / kBlock);
  const std::size_t stride = static_cast<std::size_t>(w);
  pool.parallel_for(blocks, [&](std::size_t b) {
    const int x0 = static_cast<int>(b) * kBlock;
    double acc[kBlock];
    box_line<BoxZero, BoxScale, double>(src + x0, stride, dst + x0, stride, h, r, r, acc, std::min(kBlock, w - x0));
  });
}

}

void gaussian_like_blur(std::vector<float> &p, int w, int h, double sigma, ThreadPool &pool) {
  std::vector<float> tmp(p.size());
  for (int r : box_radii(sigma)) {
    if (r <= 0) {
      continue;
    }
    box_rows(p.data(), tmp.data(), w, h, r, pool);
    box_cols(tmp.data(), p.data(), w, h, r, pool);
  }
}

namespace {

std::vector<float> distances(const std::vector<float> &alpha, int w, int h, bool to_inside, ThreadPool &pool) {
  std::vector<float> g(alpha.size());
  each(pool, alpha.size(), 65536, [&](std::size_t i) {
    const bool inside = alpha[i] >= 0.5f;
    g[i] = inside == to_inside ? 0.0f : kFar;
  });
  squared_distance_transform(g, w, h, pool);
  each(pool, g.size(), 65536, [&](std::size_t i) {
    float &v = g[i];
    v = std::sqrt(v);
  });
  return g;
}

Raster coverage_raster(const std::vector<float> &cov, const IRect &at, int width, int height,
                       const std::array<std::uint8_t, 3> &color, ThreadPool &pool) {
  std::vector<std::uint8_t> rgba(cov.size() * 4, 0);
  each(pool, cov.size(), 65536, [&](std::size_t i) {
    const std::uint8_t a = quantize8(cov[i]);
    if (a == 0) {
      return;
    }
    rgba[i * 4] = color[0];
    rgba[i * 4 + 1] = color[1];
    rgba[i * 4 + 2] = color[2];
    rgba[i * 4 + 3] = a;
  });
  Raster out(width, height);
  write_pixels(out, at.x, at.y, rgba.data(), at.w, at.h, static_cast<std::size_t>(at.w) * 4, pool);
  return out;
}

Raster gradient_raster(const std::vector<float> &cov, const IRect &at, int width, int height,
                       const GradientOverlay &g, const IRect &bounds, ThreadPool &pool) {
  const GradientLine line = gradient_line(g, bounds);
  const std::vector<float> table = overlay_table(g);
  std::vector<std::uint8_t> rgba(cov.size() * 4, 0);
  each(pool, cov.size(), 65536, [&](std::size_t i) {
    if (quantize8(cov[i]) == 0) {
      return;
    }
    const int x = at.x + static_cast<int>(i % static_cast<std::size_t>(at.w));
    const int y = at.y + static_cast<int>(i / static_cast<std::size_t>(at.w));
    const float t = static_cast<float>(gradient_at(line, x + 0.5, y + 0.5));
    std::uint8_t *o = rgba.data() + i * 4;
    if (!table.empty()) {
      const float *e = table.data() + static_cast<std::size_t>(t * (kGradientLut - 1) + 0.5f) * 4;
      for (int c = 0; c < 3; ++c) {
        o[c] = quantize8(e[c]);
      }
      o[3] = quantize8(cov[i] * e[3]);
    } else {
      for (int c = 0; c < 3; ++c) {
        const float a = unorm8(g.from[static_cast<std::size_t>(c)]);
        const float b = unorm8(g.to[static_cast<std::size_t>(c)]);
        o[c] = quantize8(a + (b - a) * t);
      }
      o[3] = quantize8(cov[i] * static_cast<float>(g.from_alpha + (g.to_alpha - g.from_alpha) * t));
    }
  });
  Raster out(width, height);
  write_pixels(out, at.x, at.y, rgba.data(), at.w, at.h, static_cast<std::size_t>(at.w) * 4, pool);
  return out;
}

Raster pattern_raster(const std::vector<float> &cov, const IRect &at, int width, int height, const PatternOverlay &p,
                      ThreadPool &pool) {
  const Raster sized(width, height);
  const int tx0 = at.x / kTileSize;
  const int ty0 = at.y / kTileSize;
  const IRect range = intersect(IRect{tx0, ty0, (at.right() - 1) / kTileSize - tx0 + 1, (at.bottom() - 1) / kTileSize - ty0 + 1},
                                IRect{0, 0, sized.tiles_x(), sized.tiles_y()});
  const Raster tiled = render_pattern(*p.pattern, p.scale, width, height, range, pool);
  std::vector<std::uint8_t> rgba(cov.size() * 4, 0);
  read_pixels(tiled, at, rgba.data(), static_cast<std::size_t>(at.w) * 4, pool);
  each(pool, cov.size(), 65536, [&](std::size_t i) {
    std::uint8_t *o = rgba.data() + i * 4;
    o[3] = quantize8(cov[i] * unorm8(o[3]));
  });
  Raster out(width, height);
  write_pixels(out, at.x, at.y, rgba.data(), at.w, at.h, static_cast<std::size_t>(at.w) * 4, pool);
  return out;
}

void shape_coverage(std::vector<float> &cov, const IRect &at, const Contour &contour, bool anti_aliased, double noise,
                    unsigned salt, ThreadPool &pool) {
  const ContourTable table = contour_table(contour, anti_aliased);
  const float amount = static_cast<float>(noise);
  if (table.identity && amount <= 0.0f) {
    return;
  }
  each(pool, cov.size(), 65536, [&](std::size_t i) {
    float v = table.identity ? cov[i] : table(cov[i]);
    if (amount > 0.0f && v > 0.0f) {
      const int x = at.x + static_cast<int>(i % static_cast<std::size_t>(at.w));
      const int y = at.y + static_cast<int>(i / static_cast<std::size_t>(at.w));
      v = std::clamp(v * (1.0f + amount * (2.0f * style_noise(x, y, salt) - 1.0f)), 0.0f, 1.0f);
    }
    cov[i] = v;
  });
}

void glow_coverage(std::vector<float> &cov, const IRect &at, const Contour &contour, bool anti_aliased, double noise,
                   int range, unsigned salt, ThreadPool &pool) {
  if (range != 50) {
    each(pool, cov.size(), 65536, [&](std::size_t i) { cov[i] = glow_range(cov[i], range); });
  }
  shape_coverage(cov, at, contour, anti_aliased, noise, salt, pool);
}

template <class G>
Raster glow_gradient_raster(const std::vector<float> &cov, const std::vector<float> *alpha, const IRect &at, int width,
                            int height, const G &glow, unsigned salt, ThreadPool &pool) {
  const GradientOverlay &g = glow.gradient;
  const std::vector<float> table = overlay_table(g);
  const float jitter = static_cast<float>(glow.jitter);
  std::vector<std::uint8_t> rgba(cov.size() * 4, 0);
  each(pool, cov.size(), 65536, [&](std::size_t i) {
    const float v = cov[i];
    const float region = alpha ? (*alpha)[i] : 1.0f;
    if (quantize8(v) == 0 || region <= 0.0f) {
      return;
    }
    float t = 1.0f - v;
    if (jitter > 0.0f) {
      const int x = at.x + static_cast<int>(i % static_cast<std::size_t>(at.w));
      const int y = at.y + static_cast<int>(i / static_cast<std::size_t>(at.w));
      t = std::clamp(t + jitter * (style_noise(x, y, salt + 8u) - 0.5f), 0.0f, 1.0f);
    }
    if (g.reverse) {
      t = 1.0f - t;
    }
    std::uint8_t *o = rgba.data() + i * 4;
    if (!table.empty()) {
      const float *e = table.data() + static_cast<std::size_t>(t * (kGradientLut - 1) + 0.5f) * 4;
      for (int c = 0; c < 3; ++c) {
        o[c] = quantize8(e[c]);
      }
      o[3] = quantize8(e[3] * region);
    } else {
      for (int c = 0; c < 3; ++c) {
        const float a = unorm8(g.from[static_cast<std::size_t>(c)]);
        const float b = unorm8(g.to[static_cast<std::size_t>(c)]);
        o[c] = quantize8(a + (b - a) * t);
      }
      o[3] = quantize8(static_cast<float>(g.from_alpha + (g.to_alpha - g.from_alpha) * t) * region);
    }
  });
  Raster out(width, height);
  write_pixels(out, at.x, at.y, rgba.data(), at.w, at.h, static_cast<std::size_t>(at.w) * 4, pool);
  return out;
}

void add_bevel_texture(std::vector<float> &h, const std::vector<float> &alpha, const std::vector<float> &dout,
                       const IRect &r, const BevelEmboss &b, const IRect &bounds, ThreadPool &pool) {
  const Raster &pat = *b.texture.pattern;
  const int pw = pat.width();
  const int ph = pat.height();
  std::vector<std::uint8_t> rgba(static_cast<std::size_t>(pw) * static_cast<std::size_t>(ph) * 4);
  read_pixels(pat, IRect{0, 0, pw, ph}, rgba.data(), static_cast<std::size_t>(pw) * 4, pool);
  std::vector<float> lum(static_cast<std::size_t>(pw) * static_cast<std::size_t>(ph));
  for (std::size_t i = 0; i < lum.size(); ++i) {
    const std::uint8_t *q = rgba.data() + i * 4;
    lum[i] = (0.299f * q[0] + 0.587f * q[1] + 0.114f * q[2]) / 255.0f * unorm8(q[3]);
  }
  const double ox = b.texture_link ? bounds.x : 0.0;
  const double oy = b.texture_link ? bounds.y : 0.0;
  const double k = 100.0 / static_cast<double>(std::max(b.texture.scale, 1));
  const float amp = static_cast<float>(b.texture_depth) / 100.0f * (b.texture_invert ? -1.0f : 1.0f) * (b.up ? 1.0f : -1.0f);
  const float size = static_cast<float>(std::max(b.size, 1));
  auto at = [&](int x, int y) {
    x %= pw;
    y %= ph;
    x += x < 0 ? pw : 0;
    y += y < 0 ? ph : 0;
    return lum[static_cast<std::size_t>(y) * static_cast<std::size_t>(pw) + static_cast<std::size_t>(x)];
  };
  pool.parallel_for(static_cast<std::size_t>(r.h), [&](std::size_t row) {
    const int y = static_cast<int>(row);
    for (int x = 0; x < r.w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(r.w) + static_cast<std::size_t>(x);
      const float weight = b.style == BevelStyle::Outer
                               ? (1.0f - alpha[i]) * std::clamp(size - dout[i] + 1.0f, 0.0f, 1.0f)
                               : alpha[i];
      if (weight <= 0.0f) {
        continue;
      }
      const double u = (r.x + x + 0.5 - ox) * k - 0.5;
      const double v = (r.y + y + 0.5 - oy) * k - 0.5;
      const int u0 = static_cast<int>(std::floor(u));
      const int v0 = static_cast<int>(std::floor(v));
      const float fu = static_cast<float>(u - u0);
      const float fv = static_cast<float>(v - v0);
      const float top = at(u0, v0) + (at(u0 + 1, v0) - at(u0, v0)) * fu;
      const float bottom = at(u0, v0 + 1) + (at(u0 + 1, v0 + 1) - at(u0, v0 + 1)) * fu;
      h[i] += amp * (top + (bottom - top) * fv) * weight;
    }
  });
}

}

namespace effects_detail {

void render_overlays(const Raster &pixels, const LayerMask *mask, const LayerStyle &style, unsigned want,
                     const IRect &tiles, LayerEffects &fx, ThreadPool &pool) {
  const GradientOverlay &grad = style.gradient;
  const ColorOverlay &overlay = style.overlay;
  const bool grad_on = grad.enabled && (want & kGradient);
  const bool overlay_on = overlay.enabled && (want & kColor);
  const bool patterned = style.pattern_overlay.enabled && style.pattern_overlay.pattern && (want & kPattern);
  if (!grad_on && !overlay_on && !patterned) {
    return;
  }
  const Raster pattern = patterned ? render_pattern(*style.pattern_overlay.pattern, style.pattern_overlay.scale,
                                                    pixels.width(), pixels.height(), tiles, pool)
                                   : Raster(0, 0);
  const GradientLine line = gradient_line(grad, pixels.bounds());
  const std::vector<float> table = overlay_table(grad);
  const float ga0 = static_cast<float>(grad.from_alpha);
  const float ga1 = static_cast<float>(grad.to_alpha);
  float g0[3];
  float g1[3];
  for (int c = 0; c < 3; ++c) {
    g0[c] = unorm8(grad.from[static_cast<std::size_t>(c)]);
    g1[c] = unorm8(grad.to[static_cast<std::size_t>(c)]);
  }
  const std::size_t count = static_cast<std::size_t>(tiles.w) * static_cast<std::size_t>(tiles.h);
  std::vector<TilePtr> gtiles(count);
  std::vector<TilePtr> ctiles(count);
  std::vector<TilePtr> ptiles(count);
  const bool masked = mask && mask->enabled;
  pool.parallel_for(count, [&](std::size_t i) {
    const int tx = tiles.x + static_cast<int>(i % static_cast<std::size_t>(tiles.w));
    const int ty = tiles.y + static_cast<int>(i / static_cast<std::size_t>(tiles.w));
    const Tile *src = pixels.tile(tx, ty);
    if (!src || src->bounds.empty()) {
      return;
    }
    std::vector<std::uint8_t> m;
    if (masked) {
      m.assign(static_cast<std::size_t>(kTileSize) * kTileSize, 0);
      const IRect tr = pixels.tile_rect(tx, ty);
      read_layer_mask(*mask, tr, m.data(), static_cast<std::size_t>(kTileSize), pool);
    }
    TilePtr gt = grad_on ? make_zero_tile() : nullptr;
    TilePtr ct = overlay_on ? make_zero_tile() : nullptr;
    const Tile *pat = patterned ? pattern.tile(tx, ty) : nullptr;
    TilePtr pt = pat ? make_zero_tile() : nullptr;
    for (std::size_t p = 0; p < static_cast<std::size_t>(kTileSize) * kTileSize; ++p) {
      const std::uint8_t *px = src->px + p * 4;
      if (px[3] == 0) {
        continue;
      }
      float a = unorm8(px[3]);
      if (masked) {
        a *= unorm8(m[p]);
      }
      if (gt) {
        const int x = tx * kTileSize + static_cast<int>(p % kTileSize);
        const int y = ty * kTileSize + static_cast<int>(p / kTileSize);
        const float t = static_cast<float>(gradient_at(line, x + 0.5, y + 0.5));
        std::uint8_t *o = gt->px + p * 4;
        if (!table.empty()) {
          const float *e = table.data() + static_cast<std::size_t>(t * (kGradientLut - 1) + 0.5f) * 4;
          for (int c = 0; c < 3; ++c) {
            o[c] = quantize8(e[c]);
          }
          o[3] = quantize8(a * e[3]);
        } else {
          for (int c = 0; c < 3; ++c) {
            o[c] = quantize8(g0[c] + (g1[c] - g0[c]) * t);
          }
          o[3] = quantize8(a * (ga0 + (ga1 - ga0) * t));
        }
      }
      if (ct) {
        std::uint8_t *o = ct->px + p * 4;
        o[0] = overlay.color[0];
        o[1] = overlay.color[1];
        o[2] = overlay.color[2];
        o[3] = quantize8(a);
      }
      if (pt) {
        const std::uint8_t *q = pat->px + p * 4;
        std::uint8_t *o = pt->px + p * 4;
        o[0] = q[0];
        o[1] = q[1];
        o[2] = q[2];
        o[3] = quantize8(a * unorm8(q[3]));
      }
    }
    if (gt) {
      update_tile_bounds(*gt);
      gtiles[i] = std::move(gt);
    }
    if (ct) {
      update_tile_bounds(*ct);
      ctiles[i] = std::move(ct);
    }
    if (pt) {
      update_tile_bounds(*pt);
      ptiles[i] = std::move(pt);
    }
  });
  if (grad_on && !fx.has_gradient_fill) {
    fx.gradient_fill = Raster(pixels.width(), pixels.height());
    fx.has_gradient_fill = true;
  }
  if (overlay_on && !fx.has_color_fill) {
    fx.color_fill = Raster(pixels.width(), pixels.height());
    fx.has_color_fill = true;
  }
  if (patterned && !fx.has_pattern_fill) {
    fx.pattern_fill = Raster(pixels.width(), pixels.height());
    fx.has_pattern_fill = true;
  }
  for (std::size_t i = 0; i < count; ++i) {
    const int tx = tiles.x + static_cast<int>(i % static_cast<std::size_t>(tiles.w));
    const int ty = tiles.y + static_cast<int>(i / static_cast<std::size_t>(tiles.w));
    if (grad_on) {
      fx.gradient_fill.set_tile(tx, ty, std::move(gtiles[i]));
    }
    if (overlay_on) {
      fx.color_fill.set_tile(tx, ty, std::move(ctiles[i]));
    }
    if (patterned) {
      fx.pattern_fill.set_tile(tx, ty, std::move(ptiles[i]));
    }
  }
}

}

void squared_distance_transform(std::vector<float> &g, int w, int h, ThreadPool &pool) {
  constexpr int kStrip = 16;
  const int strips = (w + kStrip - 1) / kStrip;
  pool.parallel_for(static_cast<std::size_t>(strips), [&](std::size_t sidx) {
    thread_local Scratch s;
    thread_local ScratchBuffer<float> block_buffer;
    ScratchLease<float> block(block_buffer);
    const int x0 = static_cast<int>(sidx) * kStrip;
    const int n = std::min(kStrip, w - x0);
    s.size(h);
    block.resize(static_cast<std::size_t>(kStrip) * static_cast<std::size_t>(h));
    for (int y = 0; y < h; ++y) {
      const float *row = g.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x0;
      for (int k = 0; k < n; ++k) {
        block[static_cast<std::size_t>(k) * static_cast<std::size_t>(h) + static_cast<std::size_t>(y)] = row[k];
      }
    }
    for (int k = 0; k < n; ++k) {
      float *col = block.data() + static_cast<std::size_t>(k) * static_cast<std::size_t>(h);
      std::copy(col, col + h, s.f.begin());
      edt_1d<true>(s.f.data(), col, h, s.v.data(), s.z.data(), 1e300);
    }
    for (int y = 0; y < h; ++y) {
      float *row = g.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x0;
      for (int k = 0; k < n; ++k) {
        row[k] = block[static_cast<std::size_t>(k) * static_cast<std::size_t>(h) + static_cast<std::size_t>(y)];
      }
    }
  });
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t y) {
    thread_local Scratch s;
    s.size(w);
    float *row = g.data() + y * static_cast<std::size_t>(w);
    std::copy(row, row + w, s.f.begin());
    edt_1d<true>(s.f.data(), s.d.data(), w, s.v.data(), s.z.data(), 1e300);
    std::copy(s.d.begin(), s.d.begin() + w, row);
  });
}

bool Contour::identity() const {
  return points.size() == 2 && points[0].x == 0.0 && points[0].y == 0.0 && points[1].x == 255.0 &&
         points[1].y == 255.0;
}

double contour_eval(const Contour &c, double x) {
  const std::vector<ContourPoint> &p = c.points;
  const std::size_t n = p.size();
  if (n == 0) {
    return x;
  }
  if (n == 1 || x <= p.front().x) {
    return std::clamp(p.front().y, 0.0, 255.0);
  }
  if (x >= p.back().x) {
    return std::clamp(p.back().y, 0.0, 255.0);
  }
  std::size_t k = 0;
  while (k + 2 < n && x > p[k + 1].x) {
    ++k;
  }
  const ContourPoint &a = p[k];
  const ContourPoint &b = p[k + 1];
  const double h = b.x - a.x;
  if (h <= 0.0) {
    return std::clamp(b.y, 0.0, 255.0);
  }
  const double secant = (b.y - a.y) / h;
  auto tangent = [&](std::size_t i, bool outgoing) {
    const ContourPoint &q = p[i];
    if (q.corner || i == 0 || i + 1 == n) {
      return outgoing ? (i + 1 < n ? (p[i + 1].y - q.y) / std::max(p[i + 1].x - q.x, 1e-9) : secant)
                      : (i > 0 ? (q.y - p[i - 1].y) / std::max(q.x - p[i - 1].x, 1e-9) : secant);
    }
    return (p[i + 1].y - p[i - 1].y) / std::max(p[i + 1].x - p[i - 1].x, 1e-9);
  };
  const double m0 = tangent(k, true) * h;
  const double m1 = tangent(k + 1, false) * h;
  const double t = (x - a.x) / h;
  const double t2 = t * t;
  const double t3 = t2 * t;
  const double y = (2 * t3 - 3 * t2 + 1) * a.y + (t3 - 2 * t2 + t) * m0 + (-2 * t3 + 3 * t2) * b.y + (t3 - t2) * m1;
  return std::clamp(y, 0.0, 255.0);
}

ContourTable contour_table(const Contour &c, bool anti_aliased) {
  ContourTable t;
  t.identity = c.identity();
  t.smooth = anti_aliased;
  if (t.identity) {
    return t;
  }
  constexpr int kSub = 8;
  for (int i = 0; i <= kContourLut; ++i) {
    double y = 0.0;
    if (anti_aliased) {
      for (int k = 0; k < kSub; ++k) {
        const double x = (i + (k + 0.5) / kSub - 0.5) * 255.0 / kContourLut;
        y += contour_eval(c, std::clamp(x, 0.0, 255.0));
      }
      y /= kSub;
    } else {
      y = contour_eval(c, i * 255.0 / kContourLut);
    }
    t.v[static_cast<std::size_t>(i)] = static_cast<float>(y / 255.0);
  }
  return t;
}

float ContourTable::operator()(float x) const {
  const float f = std::clamp(x, 0.0f, 1.0f) * static_cast<float>(kContourLut);
  if (!smooth) {
    return v[static_cast<std::size_t>(f + 0.5f)];
  }
  const int i = std::min(static_cast<int>(f), kContourLut - 1);
  const float w = f - static_cast<float>(i);
  return v[static_cast<std::size_t>(i)] + (v[static_cast<std::size_t>(i) + 1] - v[static_cast<std::size_t>(i)]) * w;
}

float glow_range(float v, int range) {
  return std::min(1.0f, v * 50.0f / static_cast<float>(std::max(range, 1)));
}

double bevel_sigma(const BevelEmboss &b) {
  const double size = static_cast<double>(std::max(b.size, 1));
  const double soften = static_cast<double>(b.soften);
  switch (b.technique) {
  case BevelTechnique::ChiselHard:
    return soften;
  case BevelTechnique::ChiselSoft:
    return std::sqrt(std::pow(std::max(2.0, size / 8.0), 2.0) + soften * soften);
  default:
    return std::sqrt(std::pow(size / 4.0, 2.0) + soften * soften);
  }
}

double bevel_direction_sigma(const BevelEmboss &b) {
  return b.technique == BevelTechnique::Smooth ? 0.0 : std::max(1.5, std::max(b.size, 1) / 8.0);
}

GradientLine gradient_line(const GradientOverlay &g, const IRect &b) {
  GradientLine l;
  l.style = g.style;
  l.reverse = g.reverse;
  l.cx = b.x + b.w / 2.0;
  l.cy = b.y + b.h / 2.0;
  const double scale = std::max(g.scale, 1) / 100.0;
  const double a = g.angle * kPi / 180.0;
  l.ux = std::cos(a);
  l.uy = -std::sin(a);
  const double half = (std::fabs(b.w * l.ux) + std::fabs(b.h * l.uy)) / 2.0 * scale;
  if (g.style == GradientStyle::Linear) {
    if (half > 0.0) {
      l.dx = l.ux / (2.0 * half);
      l.dy = l.uy / (2.0 * half);
    }
  } else if (g.style == GradientStyle::Reflected) {
    l.inv_radius = half > 0.0 ? 1.0 / half : 0.0;
  } else {
    const double radius = std::max(b.w, b.h) / 2.0 * scale;
    l.inv_radius = radius > 0.0 ? 1.0 / radius : 0.0;
  }
  return l;
}

double gradient_at(const GradientLine &l, double px, double py) {
  const double vx = px - l.cx;
  const double vy = py - l.cy;
  double t = 0.0;
  switch (l.style) {
  case GradientStyle::Linear:
    t = 0.5 + vx * l.dx + vy * l.dy;
    break;
  case GradientStyle::Radial:
    t = std::hypot(vx, vy) * l.inv_radius;
    break;
  case GradientStyle::Angle: {
    const double along = vx * l.ux + vy * l.uy;
    const double side = vx * l.uy - vy * l.ux;
    t = std::atan2(side, along) / (2.0 * kPi);
    if (t < 0.0) {
      t += 1.0;
    }
    break;
  }
  case GradientStyle::Reflected:
    t = std::fabs(vx * l.ux + vy * l.uy) * l.inv_radius;
    break;
  case GradientStyle::Diamond:
    t = (std::fabs(vx * l.ux + vy * l.uy) + std::fabs(vx * l.uy - vy * l.ux)) * l.inv_radius;
    break;
  }
  t = std::clamp(t, 0.0, 1.0);
  return l.reverse ? 1.0 - t : t;
}

void sync_gradient_ends(GradientOverlay &g) {
  if (g.stops.empty()) {
    return;
  }
  g.from = {g.stops.front().color[0], g.stops.front().color[1], g.stops.front().color[2]};
  g.to = {g.stops.back().color[0], g.stops.back().color[1], g.stops.back().color[2]};
  if (!g.alpha_stops.empty()) {
    g.from_alpha = g.alpha_stops.front().opacity;
    g.to_alpha = g.alpha_stops.back().opacity;
  }
}

std::vector<float> overlay_table(const GradientOverlay &g) {
  if (!g.stops.empty()) {
    return gradient_lut(g.stops, g.alpha_stops, g.interpolation);
  }
  if (g.interpolation == GradientInterpolation::Classic) {
    return {};
  }
  return gradient_lut(two_color_stops({{g.from[0], g.from[1], g.from[2], 255}}, {{g.to[0], g.to[1], g.to[2], 255}}),
                      two_alpha_stops(static_cast<float>(g.from_alpha), static_cast<float>(g.to_alpha)),
                      g.interpolation);
}

double gradient_position(const GradientOverlay &g, const IRect &b, double px, double py) {
  return gradient_at(gradient_line(g, b), px, py);
}

namespace effects_detail {

bool has_plane_effects(const LayerStyle &style) {
  return style.shadow.enabled || style.stroke.enabled || style.glow.enabled || style.inner.enabled ||
         style.inner_glow.enabled || style.bevel.enabled || style.satin.enabled;
}

int blur_reach(double sigma) {
  int reach = 0;
  for (int r : box_radii(sigma)) {
    reach += std::max(r, 0);
  }
  return reach;
}

static int choke_of(int size, int percent) { return static_cast<int>(std::lround(size * percent / 100.0)); }

EffectShape effect_shape(unsigned bit, const LayerStyle &s) {
  switch (bit) {
  case kShadow:
    return {s.shadow.distance, choke_of(s.shadow.size, s.shadow.spread), s.shadow.size, true};
  case kGlow:
    return {0, choke_of(s.glow.size, s.glow.spread), s.glow.size, true};
  case kInner:
    return {s.inner.distance, choke_of(s.inner.size, s.inner.choke), s.inner.size, false};
  case kInnerGlow:
    return {0, choke_of(s.inner_glow.size, s.inner_glow.choke), s.inner_glow.size, false};
  case kSatin:
    return {s.satin.distance, 0, s.satin.size, false};
  default:
    return {};
  }
}

IRect effect_region(const IRect &bounds, const LayerStyle &style, int width, int height) {
  int margin = 2;
  if (style.glow.enabled) {
    margin = std::max(margin, style.glow.size + 2);
  }
  if (style.shadow.enabled) {
    margin = std::max(margin, style.shadow.size + style.shadow.distance + 2);
  }
  if (style.stroke.enabled) {
    margin = std::max(margin, style.stroke.size + 2);
  }
  if (style.bevel.enabled && style.bevel.style != BevelStyle::Inner) {
    margin = std::max(margin, style.bevel.size + style.bevel.soften + 4);
  }
  const IRect canvas{0, 0, width, height};
  return intersect(IRect{bounds.x - margin, bounds.y - margin, bounds.w + 2 * margin, bounds.h + 2 * margin}, canvas);
}

namespace {

struct Planes {
  Planes(const Raster &source, const IRect &rect, ThreadPool &threads)
      : pixels(source), r(rect), width(source.width()), height(source.height()),
        n(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h)), pool(threads) {}

  const std::vector<float> &dist_in() {
    if (to_outside.empty()) {
      to_outside = distances(alpha, r.w, r.h, false, pool);
    }
    return to_outside;
  }

  const std::vector<float> &dist_out() {
    if (to_inside.empty()) {
      to_inside = distances(alpha, r.w, r.h, true, pool);
    }
    return to_inside;
  }

  const Raster &pixels;
  const IRect &r;
  int width;
  int height;
  std::size_t n;
  ThreadPool &pool;
  std::vector<float> alpha;
  std::vector<float> cast;
  std::vector<float> to_inside;
  std::vector<float> to_outside;
};

std::vector<float> plane_alpha(const Raster &pixels, const LayerMask *mask, const IRect &r, std::size_t n,
                               ThreadPool &pool) {
  std::vector<std::uint8_t> rgba(n * 4);
  read_pixels(pixels, r, rgba.data(), static_cast<std::size_t>(r.w) * 4, pool);
  std::vector<float> alpha(n);
  each(pool, n, 65536, [&](std::size_t i) { alpha[i] = unorm8(rgba[i * 4 + 3]); });
  if (mask && mask->enabled) {
    std::vector<std::uint8_t> m(n);
    read_layer_mask(*mask, r, m.data(), static_cast<std::size_t>(r.w), pool);
    each(pool, n, 65536, [&](std::size_t i) { alpha[i] *= unorm8(m[i]); });
  }
  rgba.clear();
  rgba.shrink_to_fit();
  return alpha;
}

void render_stroke(Planes &p, const LayerStyle &style, unsigned want, LayerEffects *fx) {
  const Raster &pixels = p.pixels;
  const IRect &r = p.r;
  const int width = p.width;
  const int height = p.height;
  const std::size_t n = p.n;
  ThreadPool &pool = p.pool;
  const std::vector<float> &alpha = p.alpha;
  std::vector<float> &cast = p.cast;
  const StrokeEffect &s = style.stroke;
  const std::vector<float> &out = p.dist_out();
  const std::vector<float> &in = p.dist_in();
  const float outer = s.position == StrokePosition::Inside   ? 0.0f
                      : s.position == StrokePosition::Center ? s.size / 2.0f
                                                             : static_cast<float>(s.size);
  const float inner = s.position == StrokePosition::Outside  ? 0.0f
                      : s.position == StrokePosition::Center ? s.size / 2.0f
                                                             : static_cast<float>(s.size);
  std::vector<float> cov(n, 0.0f);
  each(pool, n, 65536, [&](std::size_t i) {
    const float a = alpha[i];
    float c = 0.0f;
    if (outer > 0.0f) {
      c = a >= 0.5f ? 1.0f - a : std::clamp(outer - out[i] + 1.0f, 0.0f, 1.0f) * (1.0f - a);
    }
    if (inner > 0.0f && a >= 0.5f) {
      c = std::max(c, std::clamp(inner - in[i] + 1.0f, 0.0f, 1.0f) * a);
    }
    cov[i] = c;
  });
  if (want & kStroke) {
    fx->stroke = s.fill == StrokeFill::Gradient ? gradient_raster(cov, r, width, height, s.gradient, pixels.bounds(), pool)
                 : s.fill == StrokeFill::Pattern && s.pattern.pattern
                     ? pattern_raster(cov, r, width, height, s.pattern, pool)
                     : coverage_raster(cov, r, width, height, s.color, pool);
    fx->has_stroke = true;
  }
  each(pool, n, 65536, [&](std::size_t i) { cast[i] = alpha[i] + cov[i] * (1.0f - alpha[i]); });
}

std::vector<float> choke_blur(const Planes &p, const EffectShape &e) {
  const IRect &r = p.r;
  const std::size_t n = p.n;
  ThreadPool &pool = p.pool;
  const std::vector<float> &cast = p.cast;
  std::vector<float> d = cast;
  if (e.choke > 0) {
    const std::vector<float> out = distances(cast, r.w, r.h, true, pool);
    each(pool, n, 65536, [&](std::size_t i) {
      d[i] = std::max(d[i], std::clamp(static_cast<float>(e.choke) - out[i] + 1.0f, 0.0f, 1.0f));
    });
  }
  if (e.blurs()) {
    gaussian_like_blur(d, r.w, r.h, e.sigma(), pool);
  }
  return d;
}

void render_shadow(const Planes &p, const LayerStyle &style, LayerEffects *fx) {
  const IRect &r = p.r;
  const int width = p.width;
  const int height = p.height;
  ThreadPool &pool = p.pool;
  const std::vector<float> &cast = p.cast;
  const DropShadow &s = style.shadow;
  std::vector<float> d = choke_blur(p, effect_shape(kShadow, style));
  shape_coverage(d, r, s.contour, s.anti_aliased, 0.0, 0, pool);
  const double a = s.angle * kPi / 180.0;
  const int dx = static_cast<int>(std::lround(-std::cos(a) * s.distance));
  const int dy = static_cast<int>(std::lround(std::sin(a) * s.distance));
  each(pool, static_cast<std::size_t>(r.h), 8, [&](std::size_t yy) {
    const int y = static_cast<int>(yy);
    const int sy = y + dy;
    for (int x = 0; x < r.w; ++x) {
      const int sx = x + dx;
      if (sx >= 0 && sy >= 0 && sx < r.w && sy < r.h) {
        d[static_cast<std::size_t>(y) * static_cast<std::size_t>(r.w) + static_cast<std::size_t>(x)] *=
            1.0f - cast[static_cast<std::size_t>(sy) * static_cast<std::size_t>(r.w) + static_cast<std::size_t>(sx)];
      }
    }
  });
  shape_coverage(d, IRect{r.x + dx, r.y + dy, r.w, r.h}, Contour{}, false, s.noise, 1, pool);
  fx->shadow = coverage_raster(d, IRect{r.x + dx, r.y + dy, r.w, r.h}, width, height, s.color, pool);
  fx->has_shadow = true;
}

void render_glow(const Planes &p, const LayerStyle &style, LayerEffects *fx) {
  const IRect &r = p.r;
  const int width = p.width;
  const int height = p.height;
  ThreadPool &pool = p.pool;
  const OuterGlow &g = style.glow;
  std::vector<float> d = choke_blur(p, effect_shape(kGlow, style));
  glow_coverage(d, r, g.contour, g.anti_aliased, g.noise, g.range, 3, pool);
  fx->glow = g.gradient_fill ? glow_gradient_raster(d, nullptr, r, width, height, g, 3, pool)
                             : coverage_raster(d, r, width, height, g.color, pool);
  fx->has_glow = true;
}

std::vector<float> edge_light(Planes &planes, const EffectShape &e, int dx, int dy) {
  const IRect &r = planes.r;
  const std::size_t n = planes.n;
  ThreadPool &pool = planes.pool;
  const std::vector<float> &alpha = planes.alpha;
  const int size = e.size;
  const int choke_px = e.choke;
  std::vector<float> d(n);
  each(pool, n, 65536, [&](std::size_t i) { d[i] = 1.0f - alpha[i]; });
  if (choke_px > 0) {
    const std::vector<float> &in = planes.dist_in();
    each(pool, n, 65536, [&](std::size_t i) {
      d[i] = std::max(d[i], std::clamp(static_cast<float>(choke_px) - in[i] + 1.0f, 0.0f, 1.0f));
    });
  }
  const int pad = size + std::max(std::abs(dx), std::abs(dy)) + 2;
  const int pw = r.w + 2 * pad;
  const int ph = r.h + 2 * pad;
  std::vector<float> p(static_cast<std::size_t>(pw) * static_cast<std::size_t>(ph), 1.0f);
  each(pool, static_cast<std::size_t>(r.h), 8, [&](std::size_t yy) {
    const int y = static_cast<int>(yy);
    std::copy_n(d.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(r.w), r.w,
                p.data() + static_cast<std::size_t>(y + pad) * static_cast<std::size_t>(pw) + pad);
  });
  if (e.blurs()) {
    gaussian_like_blur(p, pw, ph, e.sigma(), pool);
  }
  std::vector<float> out(n, 0.0f);
  each(pool, static_cast<std::size_t>(r.h), 8, [&](std::size_t yy) {
    const int y = static_cast<int>(yy);
    for (int x = 0; x < r.w; ++x) {
      out[static_cast<std::size_t>(y) * static_cast<std::size_t>(r.w) + static_cast<std::size_t>(x)] =
          p[static_cast<std::size_t>(y + pad - dy) * static_cast<std::size_t>(pw) +
            static_cast<std::size_t>(x + pad - dx)];
    }
  });
  return out;
}

void render_inner(Planes &p, const LayerStyle &style, LayerEffects *fx) {
  const IRect &r = p.r;
  const int width = p.width;
  const int height = p.height;
  const std::size_t n = p.n;
  ThreadPool &pool = p.pool;
  const std::vector<float> &alpha = p.alpha;
  const InnerShadow &s = style.inner;
  const double a = s.angle * kPi / 180.0;
  const int dx = static_cast<int>(std::lround(-std::cos(a) * s.distance));
  const int dy = static_cast<int>(std::lround(std::sin(a) * s.distance));
  std::vector<float> cov = edge_light(p, effect_shape(kInner, style), dx, dy);
  shape_coverage(cov, r, s.contour, s.anti_aliased, s.noise, 2, pool);
  each(pool, n, 65536, [&](std::size_t i) { cov[i] = alpha[i] > 0.0f ? cov[i] * alpha[i] : 0.0f; });
  fx->inner = coverage_raster(cov, r, width, height, s.color, pool);
  fx->has_inner = true;
}

void render_satin(Planes &p, const LayerStyle &style, LayerEffects *fx) {
  const IRect &r = p.r;
  const int width = p.width;
  const int height = p.height;
  const std::size_t n = p.n;
  ThreadPool &pool = p.pool;
  const std::vector<float> &alpha = p.alpha;
  const Satin &s = style.satin;
  const double a = s.angle * kPi / 180.0;
  const int dx = static_cast<int>(std::lround(std::cos(a) * s.distance));
  const int dy = static_cast<int>(std::lround(-std::sin(a) * s.distance));
  const EffectShape e = effect_shape(kSatin, style);
  std::vector<float> c1 = edge_light(p, e, dx, dy);
  const std::vector<float> c2 = edge_light(p, e, -dx, -dy);
  const ContourTable table = contour_table(s.contour, s.anti_aliased);
  each(pool, n, 65536, [&](std::size_t i) {
    const float d = table.identity ? std::fabs(c1[i] - c2[i]) : table(std::fabs(c1[i] - c2[i]));
    const float v = s.invert ? 1.0f - d : d;
    c1[i] = alpha[i] > 0.0f ? v * alpha[i] : 0.0f;
  });
  fx->satin = coverage_raster(c1, r, width, height, s.color, pool);
  fx->has_satin = true;
}

void render_inner_glow(Planes &p, const LayerStyle &style, LayerEffects *fx) {
  const IRect &r = p.r;
  const int width = p.width;
  const int height = p.height;
  const std::size_t n = p.n;
  ThreadPool &pool = p.pool;
  const std::vector<float> &alpha = p.alpha;
  const InnerGlow &g = style.inner_glow;
  std::vector<float> cov = edge_light(p, effect_shape(kInnerGlow, style), 0, 0);
  if (g.source == GlowSource::Center) {
    each(pool, n, 65536, [&](std::size_t i) { cov[i] = 1.0f - cov[i]; });
  }
  glow_coverage(cov, r, g.contour, g.anti_aliased, g.noise, g.range, 4, pool);
  if (g.gradient_fill) {
    fx->inner_glow = glow_gradient_raster(cov, &alpha, r, width, height, g, 4, pool);
  } else {
    each(pool, n, 65536, [&](std::size_t i) { cov[i] = alpha[i] > 0.0f ? cov[i] * alpha[i] : 0.0f; });
    fx->inner_glow = coverage_raster(cov, r, width, height, g.color, pool);
  }
  fx->has_inner_glow = true;
}

float sample_plane(const IRect &r, const std::vector<float> &v, int x, int y) {
  x = std::clamp(x, 0, r.w - 1);
  y = std::clamp(y, 0, r.h - 1);
  return v[static_cast<std::size_t>(y) * static_cast<std::size_t>(r.w) + static_cast<std::size_t>(x)];
}

std::vector<float> bevel_height(Planes &p, const BevelEmboss &b) {
  const IRect &r = p.r;
  const std::size_t n = p.n;
  ThreadPool &pool = p.pool;
  const std::vector<float> &alpha = p.alpha;
  const float size = static_cast<float>(std::max(b.size, 1));
  const std::vector<float> &din = p.dist_in();
  const std::vector<float> &dout = p.dist_out();
  std::vector<float> h(n);
  const ContourTable profile =
      b.contour_enabled ? contour_table(b.contour, b.contour_anti_aliased) : contour_table(Contour{}, false);
  pool.parallel_for(static_cast<std::size_t>(r.h), [&](std::size_t row) {
    const std::size_t end = (row + 1) * static_cast<std::size_t>(r.w);
    for (std::size_t i = row * static_cast<std::size_t>(r.w); i < end; ++i) {
      const float s = alpha[i] >= 0.5f ? din[i] - 0.5f : 0.5f - dout[i];
      float v = 0.0f;
      switch (b.style) {
      case BevelStyle::Inner:
        v = std::clamp(s / size, 0.0f, 1.0f);
        break;
      case BevelStyle::Outer:
        v = std::clamp(1.0f + s / size, 0.0f, 1.0f);
        break;
      case BevelStyle::Emboss:
        v = std::clamp(0.5f + s / size, 0.0f, 1.0f);
        break;
      case BevelStyle::Pillow:
        v = std::min(std::fabs(s), size / 2.0f) / (size / 2.0f) - 1.0f;
        break;
      }
      if (!profile.identity) {
        v = b.style == BevelStyle::Pillow ? profile(v + 1.0f) - 1.0f : profile(v);
      }
      h[i] = v * size * static_cast<float>(b.depth) / 100.0f * (b.up ? 1.0f : -1.0f);
    }
  });
  const double sigma = bevel_sigma(b);
  if (sigma >= 0.5) {
    gaussian_like_blur(h, r.w, r.h, sigma, pool);
  }
  return h;
}

void bevel_directions(const Planes &p, const BevelEmboss &b, const std::vector<float> &h, std::vector<float> &dir_x,
                      std::vector<float> &dir_y) {
  const IRect &r = p.r;
  const std::size_t n = p.n;
  ThreadPool &pool = p.pool;
  const double dir_sigma = bevel_direction_sigma(b);
  if (dir_sigma > 0.0) {
    dir_x.resize(n);
    dir_y.resize(n);
    pool.parallel_for(static_cast<std::size_t>(r.h), [&](std::size_t row) {
      const int y = static_cast<int>(row);
      for (int x = 0; x < r.w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(r.w) + static_cast<std::size_t>(x);
        dir_x[i] = (sample_plane(r, h, x + 1, y) - sample_plane(r, h, x - 1, y)) * 0.5f;
        dir_y[i] = (sample_plane(r, h, x, y + 1) - sample_plane(r, h, x, y - 1)) * 0.5f;
      }
    });
    gaussian_like_blur(dir_x, r.w, r.h, dir_sigma, pool);
    gaussian_like_blur(dir_y, r.w, r.h, dir_sigma, pool);
  }
}

void bevel_shade(const Planes &p, const BevelEmboss &b, const std::vector<float> &h, const std::vector<float> &tex,
                 const std::vector<float> &dir_x, const std::vector<float> &dir_y, std::vector<float> &hi,
                 std::vector<float> &lo) {
  const IRect &r = p.r;
  ThreadPool &pool = p.pool;
  const std::vector<float> &alpha = p.alpha;
  const ContourTable gloss = contour_table(b.gloss, b.gloss_anti_aliased);
  const double th = b.angle * kPi / 180.0;
  const double ph = b.altitude * kPi / 180.0;
  const float lx = static_cast<float>(std::cos(ph) * std::cos(th));
  const float ly = static_cast<float>(-std::cos(ph) * std::sin(th));
  const float lz = static_cast<float>(std::sin(ph));
  auto at = [&](int x, int y) { return sample_plane(r, h, x, y); };
  pool.parallel_for(static_cast<std::size_t>(r.h), [&](std::size_t row) {
    const int y = static_cast<int>(row);
    for (int x = 0; x < r.w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(r.w) + static_cast<std::size_t>(x);
      const float region = b.style == BevelStyle::Inner   ? alpha[i]
                           : b.style == BevelStyle::Outer ? 1.0f - alpha[i]
                                                          : 1.0f;
      if (region <= 0.0f) {
        continue;
      }
      float gx = (at(x + 1, y) - at(x - 1, y)) * 0.5f;
      float gy = (at(x, y + 1) - at(x, y - 1)) * 0.5f;
      if (!dir_x.empty()) {
        const float m = std::sqrt(gx * gx + gy * gy);
        const float l = std::sqrt(dir_x[i] * dir_x[i] + dir_y[i] * dir_y[i]);
        if (l > 1e-6f) {
          gx = dir_x[i] / l * m;
          gy = dir_y[i] / l * m;
        }
      }
      if (!tex.empty()) {
        gx += (sample_plane(r, tex, x + 1, y) - sample_plane(r, tex, x - 1, y)) * 0.5f;
        gy += (sample_plane(r, tex, x, y + 1) - sample_plane(r, tex, x, y - 1)) * 0.5f;
      }
      const float len = std::sqrt(gx * gx + gy * gy + 1.0f);
      const float shade = (-gx * lx - gy * ly + lz) / len;
      float light = shade > lz ? std::clamp((shade - lz) / std::max(1.0f - lz, 1e-3f), 0.0f, 1.0f)
                               : -std::clamp((lz - shade) / std::max(lz, 1e-3f), 0.0f, 1.0f);
      if (!gloss.identity) {
        light = gloss((light + 1.0f) * 0.5f) * 2.0f - 1.0f;
      }
      if (light > 0.0f) {
        hi[i] = light * region;
      } else {
        lo[i] = -light * region;
      }
    }
  });
}

void render_bevel(Planes &p, const LayerStyle &style, LayerEffects *fx) {
  const Raster &pixels = p.pixels;
  const IRect &r = p.r;
  const int width = p.width;
  const int height = p.height;
  const std::size_t n = p.n;
  ThreadPool &pool = p.pool;
  const std::vector<float> &alpha = p.alpha;
  const BevelEmboss &b = style.bevel;
  const std::vector<float> h = bevel_height(p, b);
  std::vector<float> tex;
  if (b.texture_enabled && b.texture.pattern && b.texture_depth != 0) {
    tex.assign(n, 0.0f);
    add_bevel_texture(tex, alpha, p.dist_out(), r, b, pixels.bounds(), pool);
  }
  std::vector<float> dir_x;
  std::vector<float> dir_y;
  bevel_directions(p, b, h, dir_x, dir_y);
  std::vector<float> hi(n, 0.0f);
  std::vector<float> lo(n, 0.0f);
  bevel_shade(p, b, h, tex, dir_x, dir_y, hi, lo);
  fx->bevel_highlight = coverage_raster(hi, r, width, height, b.highlight_color, pool);
  fx->bevel_shadow = coverage_raster(lo, r, width, height, b.shadow_color, pool);
  fx->has_bevel = true;
}

}

void render_planes(const Raster &pixels, const LayerMask *mask, const LayerStyle &style, const IRect &r, unsigned want,
                   LayerEffects &effects, ThreadPool &pool) {
  LayerEffects *const fx = &effects;
  Planes p(pixels, r, pool);
  p.alpha = plane_alpha(pixels, mask, r, p.n, pool);
  p.cast = p.alpha;
  if (style.stroke.enabled && (want & (kStroke | kShadow | kGlow))) {
    render_stroke(p, style, want, fx);
  }
  if (style.shadow.enabled && (want & kShadow)) {
    render_shadow(p, style, fx);
  }
  if (style.glow.enabled && (want & kGlow)) {
    render_glow(p, style, fx);
  }
  if (style.inner.enabled && (want & kInner)) {
    render_inner(p, style, fx);
  }
  if (style.satin.enabled && (want & kSatin)) {
    render_satin(p, style, fx);
  }
  if (style.inner_glow.enabled && (want & kInnerGlow)) {
    render_inner_glow(p, style, fx);
  }
  if (style.bevel.enabled && (want & kBevel)) {
    render_bevel(p, style, fx);
  }
}

}

std::vector<LayerStyle> instance_styles(const LayerStyle &style) {
  std::vector<LayerStyle> out;
  for (const DropShadow &e : style.more_shadows) {
    out.emplace_back();
    out.back().shadow = e;
  }
  for (const InnerShadow &e : style.more_inner) {
    out.emplace_back();
    out.back().inner = e;
  }
  for (const StrokeEffect &e : style.more_strokes) {
    out.emplace_back();
    out.back().stroke = e;
  }
  for (const ColorOverlay &e : style.more_overlays) {
    out.emplace_back();
    out.back().overlay = e;
  }
  for (const GradientOverlay &e : style.more_gradients) {
    out.emplace_back();
    out.back().gradient = e;
  }
  return out;
}

std::shared_ptr<const LayerEffects> render_effects(const Raster &pixels, const LayerMask *mask, const LayerStyle &style,
                                                   LayerEffects::Source source, ThreadPool &pool) {
  using namespace effects_detail;
  std::shared_ptr<LayerEffects> fx = render_one(pixels, mask, style, source, pool);
  for (const LayerStyle &sub : instance_styles(style)) {
    fx->more.push_back(render_one(pixels, mask, sub, source, pool));
  }
  return fx;
}

std::shared_ptr<LayerEffects> effects_detail::render_one(const Raster &pixels, const LayerMask *mask,
                                                         const LayerStyle &style, LayerEffects::Source source,
                                                         ThreadPool &pool) {
  using namespace effects_detail;
  auto fx = std::make_shared<LayerEffects>();
  fx->source = std::move(source);
  fx->style = style;
  fx->bounds = pixels.bounds();
  render_overlays(pixels, mask, style, kEverything, IRect{0, 0, pixels.tiles_x(), pixels.tiles_y()}, *fx, pool);
  if (fx->bounds.empty() || !has_plane_effects(style)) {
    return fx;
  }
  render_planes(pixels, mask, style, effect_region(fx->bounds, style, pixels.width(), pixels.height()), kEverything,
                *fx, pool);
  return fx;
}

const EffectPass kEffectsBelow[2] = {
    {&LayerEffects::has_shadow, &LayerEffects::shadow, [](const LayerStyle &s) { return s.shadow.opacity; },
     [](const LayerStyle &s) { return s.shadow.mode; }},
    {&LayerEffects::has_glow, &LayerEffects::glow, [](const LayerStyle &s) { return s.glow.opacity; },
     [](const LayerStyle &s) { return s.glow.mode; }},
};

const EffectPass kEffectsOverlay[3] = {
    {&LayerEffects::has_gradient_fill, &LayerEffects::gradient_fill,
     [](const LayerStyle &s) { return s.gradient.opacity; }, [](const LayerStyle &s) { return s.gradient.mode; }},
    {&LayerEffects::has_color_fill, &LayerEffects::color_fill, [](const LayerStyle &s) { return s.overlay.opacity; },
     [](const LayerStyle &s) { return s.overlay.mode; }},
    {&LayerEffects::has_pattern_fill, &LayerEffects::pattern_fill,
     [](const LayerStyle &s) { return s.pattern_overlay.opacity; },
     [](const LayerStyle &s) { return s.pattern_overlay.mode; }},
};

const EffectPass kEffectsAbove[6] = {
    {&LayerEffects::has_satin, &LayerEffects::satin, [](const LayerStyle &s) { return s.satin.opacity; },
     [](const LayerStyle &s) { return s.satin.mode; }},
    {&LayerEffects::has_inner_glow, &LayerEffects::inner_glow, [](const LayerStyle &s) { return s.inner_glow.opacity; },
     [](const LayerStyle &s) { return s.inner_glow.mode; }},
    {&LayerEffects::has_inner, &LayerEffects::inner, [](const LayerStyle &s) { return s.inner.opacity; },
     [](const LayerStyle &s) { return s.inner.mode; }},
    {&LayerEffects::has_bevel, &LayerEffects::bevel_shadow, [](const LayerStyle &s) { return s.bevel.shadow_opacity; },
     [](const LayerStyle &s) { return s.bevel.shadow_mode; }},
    {&LayerEffects::has_bevel, &LayerEffects::bevel_highlight,
     [](const LayerStyle &s) { return s.bevel.highlight_opacity; },
     [](const LayerStyle &s) { return s.bevel.highlight_mode; }},
    {&LayerEffects::has_stroke, &LayerEffects::stroke, [](const LayerStyle &s) { return s.stroke.opacity; },
     [](const LayerStyle &s) { return s.stroke.mode; }},
};

const EffectChannel kEffectChannels[11] = {
    {"shadow", &LayerEffects::has_shadow, &LayerEffects::shadow},
    {"stroke", &LayerEffects::has_stroke, &LayerEffects::stroke},
    {"gradient_overlay", &LayerEffects::has_gradient_fill, &LayerEffects::gradient_fill},
    {"color_overlay", &LayerEffects::has_color_fill, &LayerEffects::color_fill},
    {"pattern_overlay", &LayerEffects::has_pattern_fill, &LayerEffects::pattern_fill},
    {"glow", &LayerEffects::has_glow, &LayerEffects::glow},
    {"inner", &LayerEffects::has_inner, &LayerEffects::inner},
    {"inner_glow", &LayerEffects::has_inner_glow, &LayerEffects::inner_glow},
    {"satin", &LayerEffects::has_satin, &LayerEffects::satin},
    {"bevel_highlight", &LayerEffects::has_bevel, &LayerEffects::bevel_highlight},
    {"bevel_shadow", &LayerEffects::has_bevel, &LayerEffects::bevel_shadow},
};

const EffectChannel *find_effect_channel(const std::string &name) {
  for (const EffectChannel &c : kEffectChannels) {
    if (name == c.name) {
      return &c;
    }
  }
  return nullptr;
}

namespace {

bool split_channel(const std::string &name, std::string &base, std::size_t &k) {
  const std::size_t at = name.find('~');
  if (at == std::string::npos) {
    base = name;
    k = 0;
    return true;
  }
  base = name.substr(0, at);
  const std::string digits = name.substr(at + 1);
  if (digits.empty() || digits.size() > 2 || digits.find_first_not_of("0123456789") != std::string::npos) {
    return false;
  }
  k = static_cast<std::size_t>(std::stoi(digits));
  return k >= 1 && k < kMaxEffectInstances * 5;
}

}

bool is_effect_channel(const std::string &name) {
  std::string base;
  std::size_t k = 0;
  return split_channel(name, base, k) && find_effect_channel(base) != nullptr;
}

const Raster *effect_channel_raster(const LayerEffects *fx, const std::string &name) {
  std::string base;
  std::size_t k = 0;
  if (!fx || !split_channel(name, base, k)) {
    return nullptr;
  }
  const EffectChannel *c = find_effect_channel(base);
  if (!c) {
    return nullptr;
  }
  if (k > 0) {
    if (k > fx->more.size() || !fx->more[k - 1]) {
      return nullptr;
    }
    fx = fx->more[k - 1].get();
  }
  return fx->*c->has ? &(fx->*c->raster) : nullptr;
}

std::vector<EffectDraw> effect_draws(const LayerEffects &fx, const LayerStyle &style, EffectStage stage) {
  std::vector<EffectDraw> out;
  auto add = [&](const LayerEffects &e, const LayerStyle &s, const EffectPass &pass) {
    if (e.*pass.has) {
      out.push_back({&(e.*pass.raster), pass.raster, pass.opacity(s), pass.mode(s)});
    }
  };
  auto table = [&](const EffectPass *passes, std::size_t n, bool grouped) {
    if (grouped) {
      for (std::size_t p = 0; p < n; ++p) {
        add(fx, style, passes[p]);
      }
      for (const auto &m : fx.more) {
        for (std::size_t p = 0; p < n; ++p) {
          add(*m, m->style, passes[p]);
        }
      }
      return;
    }
    for (std::size_t p = 0; p < n; ++p) {
      add(fx, style, passes[p]);
      for (const auto &m : fx.more) {
        add(*m, m->style, passes[p]);
      }
    }
  };
  switch (stage) {
  case EffectStage::Below:
    table(kEffectsBelow, std::size(kEffectsBelow), false);
    break;
  case EffectStage::Overlay:
    table(kEffectsOverlay, std::size(kEffectsOverlay), true);
    break;
  case EffectStage::Above:
    table(kEffectsAbove, std::size(kEffectsAbove), false);
    break;
  }
  return out;
}

}
