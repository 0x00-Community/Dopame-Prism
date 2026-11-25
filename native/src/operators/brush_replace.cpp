#include "editor/operators/brush.hpp"

#include "editor/operators/blend.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/operators/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "brush_internal.hpp"

namespace editor {

namespace brush_internal {

namespace {

struct Rgb {
  float r, g, b;
};

float lum(const Rgb &c) { return 0.3f * c.r + 0.59f * c.g + 0.11f * c.b; }

Rgb clip_color(Rgb c) {
  const float l = lum(c);
  const float n = std::min({c.r, c.g, c.b});
  const float x = std::max({c.r, c.g, c.b});
  if (n < 0.0f) {
    c = {l + (c.r - l) * l / (l - n), l + (c.g - l) * l / (l - n), l + (c.b - l) * l / (l - n)};
  }
  if (x > 1.0f) {
    c = {l + (c.r - l) * (1.0f - l) / (x - l), l + (c.g - l) * (1.0f - l) / (x - l),
         l + (c.b - l) * (1.0f - l) / (x - l)};
  }
  return c;
}

Rgb set_lum(const Rgb &c, float l) {
  const float d = l - lum(c);
  return clip_color({c.r + d, c.g + d, c.b + d});
}

float sat(const Rgb &c) { return std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b}); }

Rgb set_sat(const Rgb &c, float s) {
  float v[3] = {c.r, c.g, c.b};
  int lo = 0;
  int hi = 0;
  for (int i = 1; i < 3; ++i) {
    lo = v[i] < v[lo] ? i : lo;
    hi = v[i] > v[hi] ? i : hi;
  }
  if (lo == hi) {
    return {0.0f, 0.0f, 0.0f};
  }
  const int mid = 3 - lo - hi;
  float out[3] = {0.0f, 0.0f, 0.0f};
  out[mid] = (v[mid] - v[lo]) * s / (v[hi] - v[lo]);
  out[hi] = s;
  return {out[0], out[1], out[2]};
}

Rgb blend(ReplaceMode mode, const Rgb &base, const Rgb &paint) {
  switch (mode) {
  case ReplaceMode::Hue:
    return set_lum(set_sat(paint, sat(base)), lum(base));
  case ReplaceMode::Saturation:
    return set_lum(set_sat(base, sat(paint)), lum(base));
  case ReplaceMode::Luminosity:
    return set_lum(base, lum(paint));
  case ReplaceMode::Color:
    break;
  }
  return set_lum(paint, lum(base));
}

}

IRect apply_color_replace(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask) {
  const IRect canvas = raster.canvas();
  const IRect box = stroke_bounds(params, canvas);
  if (box.empty()) {
    return {};
  }
  const int w = box.w;
  const int h = box.h;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  std::vector<std::uint8_t> px(n * 4);
  read_pixels(raster, box, px.data(), static_cast<std::size_t>(w) * 4, pool);
  const auto pixel = [&](int x, int y) {
    const int cx = std::clamp(x - box.x, 0, w - 1);
    const int cy = std::clamp(y - box.y, 0, h - 1);
    return px.data() + (static_cast<std::size_t>(cy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(cx)) * 4;
  };
  std::vector<float> keep(n, 1.0f);
  std::vector<float> row(static_cast<std::size_t>(w));
  std::vector<std::uint8_t> match(n);
  std::vector<int> stack;
  const float r = brush_radius(params.size);
  const float inner = brush_inner(r, params.hardness);
  const float den = 1.0f - inner;
  const TipShape tip = tip_of(params);
  const IRect region = stroke_region(params, canvas);
  const float tol = params.tolerance * 255.0f;
  std::array<std::uint8_t, 3> sample = params.sample;
  for (std::size_t d = 0; d + 1 < params.dabs.size(); d += 2) {
    const float cx = params.dabs[d];
    const float cy = params.dabs[d + 1];
    const int ix = static_cast<int>(std::floor(cx));
    const int iy = static_cast<int>(std::floor(cy));
    if (params.sampling == ReplaceSampling::Continuous || (params.sampling == ReplaceSampling::Once && d == 0)) {
      const std::uint8_t *s = pixel(ix, iy);
      sample = {{s[0], s[1], s[2]}};
    }
    const IRect b = intersect(dab_box(cx, cy, r, region), box);
    if (b.empty()) {
      continue;
    }
    for (int y = b.y; y < b.bottom(); ++y) {
      for (int x = b.x; x < b.right(); ++x) {
        const std::uint8_t *p = pixel(x, y);
        const int diff = std::max({std::abs(p[0] - sample[0]), std::abs(p[1] - sample[1]), std::abs(p[2] - sample[2])});
        match[static_cast<std::size_t>(y - box.y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x - box.x)] =
            static_cast<float>(diff) <= tol ? 1 : 0;
      }
    }
    if (params.contiguous) {
      std::vector<std::uint8_t> seen(static_cast<std::size_t>(b.w) * static_cast<std::size_t>(b.h), 0);
      const auto local = [&](int x, int y) {
        return static_cast<std::size_t>(y - b.y) * static_cast<std::size_t>(b.w) + static_cast<std::size_t>(x - b.x);
      };
      const auto global = [&](int x, int y) {
        return static_cast<std::size_t>(y - box.y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x - box.x);
      };
      const int sx = std::clamp(ix, b.x, b.right() - 1);
      const int sy = std::clamp(iy, b.y, b.bottom() - 1);
      stack.clear();
      if (match[global(sx, sy)]) {
        stack.push_back(sx);
        stack.push_back(sy);
        seen[local(sx, sy)] = 1;
      }
      while (!stack.empty()) {
        const int y = stack.back();
        stack.pop_back();
        const int x = stack.back();
        stack.pop_back();
        for (int oy = -1; oy <= 1; ++oy) {
          for (int ox = -1; ox <= 1; ++ox) {
            const int nx = x + ox;
            const int ny = y + oy;
            if (nx < b.x || ny < b.y || nx >= b.right() || ny >= b.bottom() || seen[local(nx, ny)] ||
                !match[global(nx, ny)]) {
              continue;
            }
            seen[local(nx, ny)] = 1;
            stack.push_back(nx);
            stack.push_back(ny);
          }
        }
      }
      for (int y = b.y; y < b.bottom(); ++y) {
        for (int x = b.x; x < b.right(); ++x) {
          match[global(x, y)] = seen[local(x, y)];
        }
      }
    }
    for (int y = b.y; y < b.bottom(); ++y) {
      std::fill(row.begin(), row.begin() + b.w, 1.0f);
      dab_row(row.data(), b.x, b.w, cx, (static_cast<float>(y) + 0.5f) - cy, r, inner, den, params.flow, tip);
      for (int x = b.x; x < b.right(); ++x) {
        const std::size_t i =
            static_cast<std::size_t>(y - box.y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x - box.x);
        if (match[i]) {
          keep[i] *= row[static_cast<std::size_t>(x - b.x)];
        }
      }
    }
  }
  const Rgb paint{unorm8(params.color[0]), unorm8(params.color[1]), unorm8(params.color[2])};
  IRect touched;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
      float k = (1.0f - keep[i]) * params.opacity;
      if (k <= 0.0f) {
        continue;
      }
      if (mask) {
        k *= unorm8(mask->at(box.x + x, box.y + y));
      }
      std::uint8_t *p = px.data() + i * 4;
      const Rgb base{unorm8(p[0]), unorm8(p[1]), unorm8(p[2])};
      const Rgb out = blend(params.replace_mode, base, paint);
      p[0] = quantize8(base.r + (out.r - base.r) * k);
      p[1] = quantize8(base.g + (out.g - base.g) * k);
      p[2] = quantize8(base.b + (out.b - base.b) * k);
      touched = unite(touched, IRect{box.x + x, box.y + y, 1, 1});
    }
  }
  if (!touched.empty()) {
    write_pixels(raster, box.x, box.y, px.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  }
  return touched;
}

}

}
