#include "editor/layer_style.hpp"

#include "editor/layer_mask.hpp"
#include "editor/raster_ops.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>

namespace editor {

namespace {

constexpr float kFar = 1e20f;
constexpr double kPi = 3.14159265358979323846;

// One row or column of the squared distance transform (Felzenszwalb & Huttenlocher):
// d[q] = min_p (q - p)^2 + f[p], via the lower envelope of parabolas. Double
// precision so "far" values (1e20) do not cancel.
void edt_1d(const float *f, float *d, int n, int *v, double *z) {
  constexpr double inf = 1e300;
  int k = 0;
  v[0] = 0;
  z[0] = -inf;
  z[1] = inf;
  auto meet = [&](int q, int p) {
    return ((static_cast<double>(f[q]) + static_cast<double>(q) * q) -
            (static_cast<double>(f[p]) + static_cast<double>(p) * p)) /
           (2.0 * (q - p));
  };
  for (int q = 1; q < n; ++q) {
    double s = meet(q, v[k]);
    while (k > 0 && s <= z[k]) {
      --k;
      s = meet(q, v[k]);
    }
    ++k;
    v[k] = q;
    z[k] = s;
    z[k + 1] = inf;
  }
  k = 0;
  for (int q = 0; q < n; ++q) {
    while (z[k + 1] < q) {
      ++k;
    }
    const double dq = static_cast<double>(q - v[k]);
    d[q] = static_cast<float>(std::min(1e20, dq * dq + f[v[k]]));
  }
}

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

// Radii of three box blurs whose succession approximates a Gaussian of `sigma`
// (Kutskir's "boxes for Gauss": widths w and w + 2 so the variances add up).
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

// One horizontal box blur of radius r (zero outside), O(1) per pixel.
// Runs fn(i) for i in [0, n) on the pool in chunks of `grain`, so per-pixel loops
// over an effect region use every core.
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
  const float scale = 1.0f / static_cast<float>(2 * r + 1);
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t y) {
    const float *in = src + y * static_cast<std::size_t>(w);
    float *out = dst + y * static_cast<std::size_t>(w);
    double acc = 0.0;
    for (int x = 0; x <= std::min(r, w - 1); ++x) {
      acc += in[x];
    }
    for (int x = 0; x < w; ++x) {
      out[x] = static_cast<float>(acc) * scale;
      const int add = x + r + 1;
      const int sub = x - r;
      if (add < w) {
        acc += in[add];
      }
      if (sub >= 0) {
        acc -= in[sub];
      }
    }
  });
}

// One vertical box blur of radius r, 64 columns at a time so every step reads a
// contiguous run of a row instead of striding down a column.
void box_cols(const float *src, float *dst, int w, int h, int r, ThreadPool &pool) {
  constexpr int kBlock = 64;
  const float scale = 1.0f / static_cast<float>(2 * r + 1);
  const std::size_t blocks = static_cast<std::size_t>((w + kBlock - 1) / kBlock);
  const std::size_t stride = static_cast<std::size_t>(w);
  pool.parallel_for(blocks, [&](std::size_t b) {
    const int x0 = static_cast<int>(b) * kBlock;
    const int n = std::min(kBlock, w - x0);
    double acc[kBlock] = {};
    for (int y = 0; y <= std::min(r, h - 1); ++y) {
      const float *row = src + static_cast<std::size_t>(y) * stride + x0;
      for (int i = 0; i < n; ++i) {
        acc[i] += row[i];
      }
    }
    for (int y = 0; y < h; ++y) {
      float *out = dst + static_cast<std::size_t>(y) * stride + x0;
      for (int i = 0; i < n; ++i) {
        out[i] = static_cast<float>(acc[i]) * scale;
      }
      const int add = y + r + 1;
      const int sub = y - r;
      if (add < h) {
        const float *row = src + static_cast<std::size_t>(add) * stride + x0;
        for (int i = 0; i < n; ++i) {
          acc[i] += row[i];
        }
      }
      if (sub >= 0) {
        const float *row = src + static_cast<std::size_t>(sub) * stride + x0;
        for (int i = 0; i < n; ++i) {
          acc[i] -= row[i];
        }
      }
    }
  });
}

// Gaussian-like blur (sigma) of a w*h plane, zero outside: three box blurs per
// direction, so the cost does not grow with the shadow size.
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

// Distances (not squared) from every pixel to the nearest pixel where `feature` is true.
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

// The layer's pixels recoloured by Gradient Overlay, then Color Overlay (Photoshop's
// order), each as over an opaque backdrop so alpha stays.
Raster overlay_raster(const Raster &pixels, const LayerStyle &style, ThreadPool &pool) {
  Raster out(pixels.width(), pixels.height());
  const ColorOverlay &overlay = style.overlay;
  const GradientOverlay &grad = style.gradient;
  const IRect lb = pixels.bounds();
  const GradientLine line = gradient_line(grad, lb);
  const float oc[3] = {unorm8(overlay.color[0]), unorm8(overlay.color[1]), unorm8(overlay.color[2])};
  const float k = static_cast<float>(overlay.opacity);
  const float gk = static_cast<float>(grad.opacity);
  float g0[3];
  float g1[3];
  for (int c = 0; c < 3; ++c) {
    g0[c] = unorm8(grad.from[static_cast<std::size_t>(c)]);
    g1[c] = unorm8(grad.to[static_cast<std::size_t>(c)]);
  }
  const std::size_t count = static_cast<std::size_t>(pixels.tiles_x()) * static_cast<std::size_t>(pixels.tiles_y());
  pool.parallel_for(count, [&](std::size_t i) {
    const int tx = static_cast<int>(i % static_cast<std::size_t>(pixels.tiles_x()));
    const int ty = static_cast<int>(i / static_cast<std::size_t>(pixels.tiles_x()));
    const Tile *src = pixels.tile(tx, ty);
    if (!src || src->bounds.empty()) {
      return;
    }
    TilePtr tile = clone_tile(*src);
    for (std::size_t p = 0; p < static_cast<std::size_t>(kTileSize) * kTileSize; ++p) {
      std::uint8_t *px = tile->px + p * 4;
      if (px[3] == 0) {
        continue;
      }
      float rgb[3] = {unorm8(px[0]), unorm8(px[1]), unorm8(px[2])};
      float opaque = 1.0f;
      if (grad.enabled) {
        const int x = tx * kTileSize + static_cast<int>(p % kTileSize);
        const int y = ty * kTileSize + static_cast<int>(p / kTileSize);
        const float t = static_cast<float>(gradient_at(line, x + 0.5, y + 0.5));
        const float gc[3] = {g0[0] + (g1[0] - g0[0]) * t, g0[1] + (g1[1] - g0[1]) * t, g0[2] + (g1[2] - g0[2]) * t};
        composite_pixel(grad.mode, rgb, opaque, gc, gk);
        opaque = 1.0f;
      }
      if (overlay.enabled) {
        composite_pixel(overlay.mode, rgb, opaque, oc, k);
      }
      px[0] = quantize8(rgb[0]);
      px[1] = quantize8(rgb[1]);
      px[2] = quantize8(rgb[2]);
    }
    out.set_tile(tx, ty, std::move(tile));
  });
  return out;
}

}

void squared_distance_transform(std::vector<float> &g, int w, int h, ThreadPool &pool) {
  // Columns in strips of kStrip, so each row read fetches whole cache lines instead
  // of one float per row (the strided pass dominated large effect renders).
  constexpr int kStrip = 16;
  const int strips = (w + kStrip - 1) / kStrip;
  pool.parallel_for(static_cast<std::size_t>(strips), [&](std::size_t sidx) {
    thread_local Scratch s;
    thread_local std::vector<float> block;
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
      edt_1d(s.f.data(), col, h, s.v.data(), s.z.data());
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
    edt_1d(s.f.data(), s.d.data(), w, s.v.data(), s.z.data());
    std::copy(s.d.begin(), s.d.begin() + w, row);
  });
}

GradientLine gradient_line(const GradientOverlay &g, const IRect &b) {
  GradientLine l;
  l.radial = g.style == GradientStyle::Radial;
  l.reverse = g.reverse;
  l.cx = b.x + b.w / 2.0;
  l.cy = b.y + b.h / 2.0;
  const double scale = std::max(g.scale, 1) / 100.0;
  if (l.radial) {
    const double radius = std::max(b.w, b.h) / 2.0 * scale;
    l.inv_radius = radius > 0.0 ? 1.0 / radius : 0.0;
  } else {
    const double a = g.angle * kPi / 180.0;
    const double dx = std::cos(a);
    const double dy = -std::sin(a);
    const double half = (std::fabs(b.w * dx) + std::fabs(b.h * dy)) / 2.0 * scale;
    if (half > 0.0) {
      l.dx = dx / (2.0 * half);
      l.dy = dy / (2.0 * half);
    }
  }
  return l;
}

double gradient_at(const GradientLine &l, double px, double py) {
  double t = l.radial ? std::hypot(px - l.cx, py - l.cy) * l.inv_radius : 0.5 + (px - l.cx) * l.dx + (py - l.cy) * l.dy;
  t = std::clamp(t, 0.0, 1.0);
  return l.reverse ? 1.0 - t : t;
}

double gradient_position(const GradientOverlay &g, const IRect &b, double px, double py) {
  return gradient_at(gradient_line(g, b), px, py);
}

std::shared_ptr<const LayerEffects> render_effects(const Raster &pixels, const LayerMask *mask, const LayerStyle &style,
                                                   LayerEffects::Source source, ThreadPool &pool) {
  auto fx = std::make_shared<LayerEffects>();
  fx->source = std::move(source);
  const int width = pixels.width();
  const int height = pixels.height();
  if (style.overlay.enabled || style.gradient.enabled) {
    fx->fill = overlay_raster(pixels, style, pool);
    fx->has_fill = true;
  }
  const IRect bounds = pixels.bounds();
  if (bounds.empty() ||
      (!style.shadow.enabled && !style.stroke.enabled && !style.glow.enabled && !style.inner.enabled &&
       !style.inner_glow.enabled && !style.bevel.enabled && !style.satin.enabled)) {
    return fx;
  }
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
  const IRect r =
      intersect(IRect{bounds.x - margin, bounds.y - margin, bounds.w + 2 * margin, bounds.h + 2 * margin}, canvas);
  const std::size_t n = static_cast<std::size_t>(r.w) * static_cast<std::size_t>(r.h);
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

  // Distances from each pixel to the shape (outside pixels) and to its outside (inside
  // pixels), computed once and shared by the stroke, the chokes and the bevel.
  std::vector<float> to_inside;
  std::vector<float> to_outside;
  auto dist_in = [&]() -> const std::vector<float> & {
    if (to_outside.empty()) {
      to_outside = distances(alpha, r.w, r.h, false, pool);
    }
    return to_outside;
  };
  auto dist_out = [&]() -> const std::vector<float> & {
    if (to_inside.empty()) {
      to_inside = distances(alpha, r.w, r.h, true, pool);
    }
    return to_inside;
  };
  std::vector<float> cast = alpha; // what casts the shadow: the layer, plus its stroke
  if (style.stroke.enabled) {
    const StrokeEffect &s = style.stroke;
    const std::vector<float> &out = dist_out();
    const std::vector<float> &in = dist_in();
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
        // Outside the shape the ring fades over its last pixel; at the shape's soft
        // edge it fills what the layer leaves uncovered.
        c = a >= 0.5f ? 1.0f - a : std::clamp(outer - out[i] + 1.0f, 0.0f, 1.0f) * (1.0f - a);
      }
      if (inner > 0.0f && a >= 0.5f) {
        c = std::max(c, std::clamp(inner - in[i] + 1.0f, 0.0f, 1.0f) * a);
      }
      cov[i] = c;
    });
    fx->stroke = coverage_raster(cov, r, width, height, s.color, pool);
    fx->has_stroke = true;
    // Like Photoshop, the stroke casts the drop shadow too.
    each(pool, n, 65536, [&](std::size_t i) { cast[i] = alpha[i] + cov[i] * (1.0f - alpha[i]); });
  }
  if (style.shadow.enabled) {
    const DropShadow &s = style.shadow;
    std::vector<float> d = cast;
    const int choke = static_cast<int>(std::lround(s.size * s.spread / 100.0));
    if (choke > 0) {
      const std::vector<float> out = distances(cast, r.w, r.h, true, pool);
      each(pool, n, 65536, [&](std::size_t i) {
        d[i] = std::max(d[i], std::clamp(static_cast<float>(choke) - out[i] + 1.0f, 0.0f, 1.0f));
      });
    }
    if (s.size - choke >= 1) {
      gaussian_like_blur(d, r.w, r.h, (s.size - choke) / 3.0, pool);
    }
    const double a = s.angle * kPi / 180.0;
    const int dx = static_cast<int>(std::lround(-std::cos(a) * s.distance));
    const int dy = static_cast<int>(std::lround(std::sin(a) * s.distance));
    // Photoshop's default "Layer Knocks Out Drop Shadow": no shadow under the layer's
    // own shape, so it does not show through a low Fill or soft edges. Shadow pixel
    // (x, y) lands at (x + dx, y + dy), where the shape's coverage is cast[x+dx, y+dy].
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
    fx->shadow = coverage_raster(d, IRect{r.x + dx, r.y + dy, r.w, r.h}, width, height, s.color, pool);
    fx->has_shadow = true;
  }
  if (style.glow.enabled) {
    // Like the drop shadow without the offset or knockout: the layer covers it.
    const OuterGlow &g = style.glow;
    std::vector<float> d = cast;
    const int choke = static_cast<int>(std::lround(g.size * g.spread / 100.0));
    if (choke > 0) {
      const std::vector<float> out = distances(cast, r.w, r.h, true, pool);
      each(pool, n, 65536, [&](std::size_t i) {
        d[i] = std::max(d[i], std::clamp(static_cast<float>(choke) - out[i] + 1.0f, 0.0f, 1.0f));
      });
    }
    if (g.size - choke >= 1) {
      gaussian_like_blur(d, r.w, r.h, (g.size - choke) / 3.0, pool);
    }
    fx->glow = coverage_raster(d, r, width, height, g.color, pool);
    fx->has_glow = true;
  }
  // The outside of the shape (1 - alpha), choked inwards by `choke_px`, blurred and
  // moved by (dx, dy), sampled where the layer is: 1 at the edge, 0 deep inside. Beyond
  // the region the outside counts as 1.
  auto edge_light = [&](int size, int choke_px, int dx, int dy) {
    std::vector<float> d(n);
    each(pool, n, 65536, [&](std::size_t i) { d[i] = 1.0f - alpha[i]; });
    if (choke_px > 0) {
      const std::vector<float> &in = dist_in();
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
    if (size - choke_px >= 1) {
      gaussian_like_blur(p, pw, ph, (size - choke_px) / 3.0, pool);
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
  };
  if (style.inner.enabled) {
    // Inner Shadow: the edge light moved like the drop shadow, times the layer's alpha.
    const InnerShadow &s = style.inner;
    const double a = s.angle * kPi / 180.0;
    const int dx = static_cast<int>(std::lround(-std::cos(a) * s.distance));
    const int dy = static_cast<int>(std::lround(std::sin(a) * s.distance));
    std::vector<float> cov = edge_light(s.size, static_cast<int>(std::lround(s.size * s.choke / 100.0)), dx, dy);
    each(pool, n, 65536, [&](std::size_t i) { cov[i] = alpha[i] > 0.0f ? cov[i] * alpha[i] : 0.0f; });
    fx->inner = coverage_raster(cov, r, width, height, s.color, pool);
    fx->has_inner = true;
  }
  if (style.satin.enabled) {
    // Satin: the blurred outside moved by +o and by -o; where they differ the light
    // bands of the satin run (inverted by default), kept inside the shape.
    const Satin &s = style.satin;
    const double a = s.angle * kPi / 180.0;
    const int dx = static_cast<int>(std::lround(std::cos(a) * s.distance));
    const int dy = static_cast<int>(std::lround(-std::sin(a) * s.distance));
    std::vector<float> c1 = edge_light(s.size, 0, dx, dy);
    const std::vector<float> c2 = edge_light(s.size, 0, -dx, -dy);
    each(pool, n, 65536, [&](std::size_t i) {
      const float d = std::fabs(c1[i] - c2[i]);
      const float v = s.invert ? 1.0f - d : d;
      c1[i] = alpha[i] > 0.0f ? v * alpha[i] : 0.0f;
    });
    fx->satin = coverage_raster(c1, r, width, height, s.color, pool);
    fx->has_satin = true;
  }
  if (style.inner_glow.enabled) {
    // Inner Glow: the edge light in place (source Edge), or its complement (source
    // Center: bright in the middle, fading towards the edges), times the layer's alpha.
    const InnerGlow &g = style.inner_glow;
    std::vector<float> cov = edge_light(g.size, static_cast<int>(std::lround(g.size * g.choke / 100.0)), 0, 0);
    each(pool, n, 65536, [&](std::size_t i) {
      const float v = g.source == GlowSource::Center ? 1.0f - cov[i] : cov[i];
      cov[i] = alpha[i] > 0.0f ? v * alpha[i] : 0.0f;
    });
    fx->inner_glow = coverage_raster(cov, r, width, height, g.color, pool);
    fx->has_inner_glow = true;
  }
  if (style.bevel.enabled) {
    // Height profile from the signed distance to the edge (positive inside).
    const BevelEmboss &b = style.bevel;
    const float size = static_cast<float>(std::max(b.size, 1));
    const std::vector<float> &din = dist_in();
    const std::vector<float> &dout = dist_out();
    std::vector<float> h(n);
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
        h[i] = v * size * static_cast<float>(b.depth) / 100.0f * (b.up ? 1.0f : -1.0f);
      }
    });
    // "Smooth" rounds the profile; Soften blurs it further.
    const double sigma = std::sqrt(std::pow(size / 4.0, 2.0) + std::pow(static_cast<double>(b.soften), 2.0));
    if (sigma >= 0.5) {
      gaussian_like_blur(h, r.w, r.h, sigma, pool);
    }
    const double th = b.angle * kPi / 180.0;
    const double ph = b.altitude * kPi / 180.0;
    const float lx = static_cast<float>(std::cos(ph) * std::cos(th));
    const float ly = static_cast<float>(-std::cos(ph) * std::sin(th));
    const float lz = static_cast<float>(std::sin(ph));
    std::vector<float> hi(n, 0.0f);
    std::vector<float> lo(n, 0.0f);
    auto at = [&](int x, int y) {
      x = std::clamp(x, 0, r.w - 1);
      y = std::clamp(y, 0, r.h - 1);
      return h[static_cast<std::size_t>(y) * static_cast<std::size_t>(r.w) + static_cast<std::size_t>(x)];
    };
    pool.parallel_for(static_cast<std::size_t>(r.h), [&](std::size_t row) {
      const int y = static_cast<int>(row);
      for (int x = 0; x < r.w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(r.w) + static_cast<std::size_t>(x);
        // Where the effect shows: inside for an inner bevel, outside for an outer one.
        const float region = b.style == BevelStyle::Inner   ? alpha[i]
                             : b.style == BevelStyle::Outer ? 1.0f - alpha[i]
                                                            : 1.0f;
        if (region <= 0.0f) {
          continue;
        }
        const float gx = (at(x + 1, y) - at(x - 1, y)) * 0.5f;
        const float gy = (at(x, y + 1) - at(x, y - 1)) * 0.5f;
        const float len = std::sqrt(gx * gx + gy * gy + 1.0f);
        const float shade = (-gx * lx - gy * ly + lz) / len;
        if (shade > lz) {
          hi[i] = std::clamp((shade - lz) / std::max(1.0f - lz, 1e-3f), 0.0f, 1.0f) * region;
        } else {
          lo[i] = std::clamp((lz - shade) / std::max(lz, 1e-3f), 0.0f, 1.0f) * region;
        }
      }
    });
    fx->bevel_highlight = coverage_raster(hi, r, width, height, b.highlight_color, pool);
    fx->bevel_shadow = coverage_raster(lo, r, width, height, b.shadow_color, pool);
    fx->has_bevel = true;
  }

  return fx;
}

const EffectPass kEffectsBelow[2] = {
    {&LayerEffects::has_shadow, &LayerEffects::shadow, [](const LayerStyle &s) { return s.shadow.opacity; },
     [](const LayerStyle &s) { return s.shadow.mode; }},
    {&LayerEffects::has_glow, &LayerEffects::glow, [](const LayerStyle &s) { return s.glow.opacity; },
     [](const LayerStyle &s) { return s.glow.mode; }},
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

const EffectChannel kEffectChannels[9] = {
    {"shadow", &LayerEffects::has_shadow, &LayerEffects::shadow},
    {"stroke", &LayerEffects::has_stroke, &LayerEffects::stroke},
    {"fill", &LayerEffects::has_fill, &LayerEffects::fill},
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

}
