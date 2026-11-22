#include "editor/layer_style.hpp"

#include "editor/filter.hpp"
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

// Separable Gaussian (sigma) of a w*h plane, zero outside.
void blur_plane(std::vector<float> &p, int w, int h, double sigma, ThreadPool &pool) {
  const std::vector<float> weights = blur_weights(sigma);
  const int r = static_cast<int>(weights.size() / 2);
  std::vector<float> tmp(p.size(), 0.0f);
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t y) {
    const float *row = p.data() + y * static_cast<std::size_t>(w);
    float *out = tmp.data() + y * static_cast<std::size_t>(w);
    for (int x = 0; x < w; ++x) {
      float acc = 0.0f;
      const int lo = std::max(-r, -x);
      const int hi = std::min(r, w - 1 - x);
      for (int i = lo; i <= hi; ++i) {
        acc += row[x + i] * weights[static_cast<std::size_t>(i + r)];
      }
      out[x] = acc;
    }
  });
  pool.parallel_for(static_cast<std::size_t>(w), [&](std::size_t x) {
    for (int y = 0; y < h; ++y) {
      float acc = 0.0f;
      const int lo = std::max(-r, -y);
      const int hi = std::min(r, h - 1 - y);
      for (int i = lo; i <= hi; ++i) {
        acc += tmp[static_cast<std::size_t>(y + i) * static_cast<std::size_t>(w) + x] *
               weights[static_cast<std::size_t>(i + r)];
      }
      p[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x] = acc;
    }
  });
}

// Distances (not squared) from every pixel to the nearest pixel where `feature` is true.
std::vector<float> distances(const std::vector<float> &alpha, int w, int h, bool to_inside, ThreadPool &pool) {
  std::vector<float> g(alpha.size());
  for (std::size_t i = 0; i < alpha.size(); ++i) {
    const bool inside = alpha[i] >= 0.5f;
    g[i] = inside == to_inside ? 0.0f : kFar;
  }
  squared_distance_transform(g, w, h, pool);
  for (float &v : g) {
    v = std::sqrt(v);
  }
  return g;
}

Raster coverage_raster(const std::vector<float> &cov, const IRect &at, int width, int height,
                       const std::array<std::uint8_t, 3> &color, ThreadPool &pool) {
  std::vector<std::uint8_t> rgba(cov.size() * 4, 0);
  for (std::size_t i = 0; i < cov.size(); ++i) {
    const std::uint8_t a = quantize8(cov[i]);
    if (a == 0) {
      continue;
    }
    rgba[i * 4] = color[0];
    rgba[i * 4 + 1] = color[1];
    rgba[i * 4 + 2] = color[2];
    rgba[i * 4 + 3] = a;
  }
  Raster out(width, height);
  write_pixels(out, at.x, at.y, rgba.data(), at.w, at.h, static_cast<std::size_t>(at.w) * 4, pool);
  return out;
}

Raster overlay_raster(const Raster &pixels, const ColorOverlay &overlay, ThreadPool &pool) {
  Raster out(pixels.width(), pixels.height());
  const float oc[3] = {unorm8(overlay.color[0]), unorm8(overlay.color[1]), unorm8(overlay.color[2])};
  const float k = static_cast<float>(overlay.opacity);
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
      composite_pixel(overlay.mode, rgb, opaque, oc, k);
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
  pool.parallel_for(static_cast<std::size_t>(w), [&](std::size_t x) {
    thread_local Scratch s;
    s.size(h);
    for (int y = 0; y < h; ++y) {
      s.f[static_cast<std::size_t>(y)] = g[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x];
    }
    edt_1d(s.f.data(), s.d.data(), h, s.v.data(), s.z.data());
    for (int y = 0; y < h; ++y) {
      g[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x] = s.d[static_cast<std::size_t>(y)];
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

std::shared_ptr<const LayerEffects> render_effects(const Raster &pixels, const LayerMask *mask, const LayerStyle &style,
                                                   LayerEffects::Source source, ThreadPool &pool) {
  auto fx = std::make_shared<LayerEffects>();
  fx->source = std::move(source);
  const int width = pixels.width();
  const int height = pixels.height();
  if (style.overlay.enabled) {
    fx->fill = overlay_raster(pixels, style.overlay, pool);
    fx->has_fill = true;
  }
  const IRect bounds = pixels.bounds();
  if (bounds.empty() || (!style.shadow.enabled && !style.stroke.enabled)) {
    return fx;
  }
  int margin = 2;
  if (style.shadow.enabled) {
    margin = std::max(margin, style.shadow.size + style.shadow.distance + 2);
  }
  if (style.stroke.enabled) {
    margin = std::max(margin, style.stroke.size + 2);
  }
  const IRect canvas{0, 0, width, height};
  const IRect r =
      intersect(IRect{bounds.x - margin, bounds.y - margin, bounds.w + 2 * margin, bounds.h + 2 * margin}, canvas);
  const std::size_t n = static_cast<std::size_t>(r.w) * static_cast<std::size_t>(r.h);
  std::vector<std::uint8_t> rgba(n * 4);
  read_pixels(pixels, r, rgba.data(), static_cast<std::size_t>(r.w) * 4, pool);
  std::vector<float> alpha(n);
  for (std::size_t i = 0; i < n; ++i) {
    alpha[i] = unorm8(rgba[i * 4 + 3]);
  }
  if (mask && mask->enabled) {
    std::vector<std::uint8_t> m(n);
    read_layer_mask(*mask, r, m.data(), static_cast<std::size_t>(r.w), pool);
    for (std::size_t i = 0; i < n; ++i) {
      alpha[i] *= unorm8(m[i]);
    }
  }
  rgba.clear();
  rgba.shrink_to_fit();

  std::vector<float> cast = alpha; // what casts the shadow: the layer, plus its stroke
  if (style.stroke.enabled) {
    const StrokeEffect &s = style.stroke;
    const std::vector<float> out = distances(alpha, r.w, r.h, true, pool);
    const std::vector<float> in = distances(alpha, r.w, r.h, false, pool);
    const float outer = s.position == StrokePosition::Inside   ? 0.0f
                        : s.position == StrokePosition::Center ? s.size / 2.0f
                                                               : static_cast<float>(s.size);
    const float inner = s.position == StrokePosition::Outside  ? 0.0f
                        : s.position == StrokePosition::Center ? s.size / 2.0f
                                                               : static_cast<float>(s.size);
    std::vector<float> cov(n, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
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
    }
    fx->stroke = coverage_raster(cov, r, width, height, s.color, pool);
    fx->has_stroke = true;
    // Like Photoshop, the stroke casts the drop shadow too.
    for (std::size_t i = 0; i < n; ++i) {
      cast[i] = alpha[i] + cov[i] * (1.0f - alpha[i]);
    }
  }
  if (style.shadow.enabled) {
    const DropShadow &s = style.shadow;
    std::vector<float> d = cast;
    const int choke = static_cast<int>(std::lround(s.size * s.spread / 100.0));
    if (choke > 0) {
      const std::vector<float> out = distances(cast, r.w, r.h, true, pool);
      for (std::size_t i = 0; i < n; ++i) {
        d[i] = std::max(d[i], std::clamp(static_cast<float>(choke) - out[i] + 1.0f, 0.0f, 1.0f));
      }
    }
    if (s.size - choke >= 1) {
      blur_plane(d, r.w, r.h, (s.size - choke) / 3.0, pool);
    }
    const double a = s.angle * kPi / 180.0;
    const int dx = static_cast<int>(std::lround(-std::cos(a) * s.distance));
    const int dy = static_cast<int>(std::lround(std::sin(a) * s.distance));
    // Photoshop's default "Layer Knocks Out Drop Shadow": no shadow under the layer's
    // own shape, so it does not show through a low Fill or soft edges. Shadow pixel
    // (x, y) lands at (x + dx, y + dy), where the shape's coverage is cast[x+dx, y+dy].
    for (int y = 0; y < r.h; ++y) {
      const int sy = y + dy;
      for (int x = 0; x < r.w; ++x) {
        const int sx = x + dx;
        if (sx >= 0 && sy >= 0 && sx < r.w && sy < r.h) {
          d[static_cast<std::size_t>(y) * static_cast<std::size_t>(r.w) + static_cast<std::size_t>(x)] *=
              1.0f - cast[static_cast<std::size_t>(sy) * static_cast<std::size_t>(r.w) + static_cast<std::size_t>(sx)];
        }
      }
    }
    fx->shadow = coverage_raster(d, IRect{r.x + dx, r.y + dy, r.w, r.h}, width, height, s.color, pool);
    fx->has_shadow = true;
  }

  return fx;
}

}
