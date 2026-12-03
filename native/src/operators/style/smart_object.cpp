#include "editor/operators/style/smart_object.hpp"

#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/geometry/transform.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace editor {

Projective compose(const Projective &outer, const Projective &inner) {
  Projective out;
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) {
      double s = 0.0;
      for (int k = 0; k < 3; ++k) {
        s += outer.m[i * 3 + k] * inner.m[k * 3 + j];
      }
      out.m[i * 3 + j] = s;
    }
  }
  if (out.m[8] != 0.0 && out.m[8] != 1.0) {
    for (double &v : out.m) {
      v /= out.m[8];
    }
  }
  return out;
}

Projective from_affine(const Affine &m) {
  Projective h;
  h.m[0] = m.a;
  h.m[1] = m.c;
  h.m[2] = m.e;
  h.m[3] = m.b;
  h.m[4] = m.d;
  h.m[5] = m.f;
  return h;
}

bool is_affine(const Projective &h) { return h.m[6] == 0.0 && h.m[7] == 0.0 && h.m[8] == 1.0; }

bool is_identity(const Projective &h) {
  static const double kId[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
  for (int i = 0; i < 9; ++i) {
    if (std::fabs(h.m[i] - kId[i]) > 1e-12) {
      return false;
    }
  }
  return true;
}

Raster render_smart(const SmartObject &smart, int width, int height, ThreadPool &pool) {
  const Projective &h = smart.matrix;
  if (is_identity(h) && smart.source.width() == width && smart.source.height() == height) {
    return smart.source;
  }
  if (is_affine(h)) {
    Affine a;
    a.a = h.m[0];
    a.c = h.m[1];
    a.e = h.m[2];
    a.b = h.m[3];
    a.d = h.m[4];
    a.f = h.m[5];
    return transform_raster(smart.source, a, Resample::Bicubic, pool, width, height);
  }
  return transform_raster_projective(smart.source, h, Resample::Bicubic, pool, width, height);
}

void mix_filter_mask(Raster &filtered, const Raster &base, const LayerMask &mask, int x0, int y0, ThreadPool &pool) {
  const Mask &grid = *mask.grid;
  bool painted = false;
  for (int ty = 0; ty < grid.tiles_y() && !painted; ++ty) {
    for (int tx = 0; tx < grid.tiles_x() && !painted; ++tx) {
      painted = grid.tile(tx, ty) != nullptr;
    }
  }
  const int w = filtered.width();
  const int h = filtered.height();
  if (!painted && mask.value == 255) {
    return;
  }
  if (!painted && mask.value == 0) {
    filtered = base;
    return;
  }
  const int band = 64;
  const std::size_t stride = static_cast<std::size_t>(w) * 4;
  std::vector<std::uint8_t> f(stride * band);
  std::vector<std::uint8_t> b(stride * band);
  auto weight = [&](int x, int y) -> std::uint8_t {
    if (x < 0 || y < 0 || x >= grid.width() || y >= grid.height()) {
      return mask.value;
    }
    const MaskTile *t = grid.tile(x / kTileSize, y / kTileSize);
    return t ? mask_row(*t, x % kTileSize, y % kTileSize)[0] : mask.value;
  };
  for (int y = 0; y < h; y += band) {
    const int rows = std::min(band, h - y);
    const IRect rect{0, y, w, rows};
    read_pixels(filtered, rect, f.data(), stride, pool);
    read_pixels(base, rect, b.data(), stride, pool);
    pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
      const int dy = y + static_cast<int>(r);
      for (int x = 0; x < w; ++x) {
        const float m = unorm8(weight(x0 + x, y0 + dy));
        if (m >= 1.0f) {
          continue;
        }
        std::uint8_t *p = f.data() + r * stride + static_cast<std::size_t>(x) * 4;
        const std::uint8_t *q = b.data() + r * stride + static_cast<std::size_t>(x) * 4;
        const float af = unorm8(p[3]);
        const float ab = unorm8(q[3]);
        const float am = ab + (af - ab) * m;
        for (int k = 0; k < 3; ++k) {
          const float v = unorm8(q[k]) * ab + (unorm8(p[k]) * af - unorm8(q[k]) * ab) * m;
          p[k] = am > 0.0f ? quantize8(std::min(v / am, 1.0f)) : 0;
        }
        p[3] = quantize8(am);
        if (p[3] == 0) {
          p[0] = p[1] = p[2] = 0;
        }
      }
    });
    write_pixels(filtered, 0, y, f.data(), w, rows, stride, pool);
  }
}

}
