#include "editor/operators/selection/selection.hpp"

#include "editor/base/scratch.hpp"
#include "editor/operators/composite/raster_ops.hpp"

#include "editor/base/sha256.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>

#include "selection_internal.hpp"

namespace editor {

using namespace selection_internal;

namespace {

void blur_tile(const Mask &grid, const float *lut, int scale, const std::vector<float> &w, float s1, float s2, int tx,
               int ty, float *out) {
  const int r = static_cast<int>(w.size() / 2);
  const int win = 2 * r + 1;
  const IRect tr = grid.tile_rect(tx, ty);
  const int tw = tr.w;
  const int th = tr.h;
  const int hrows = th + 2 * r;
  const int span = tw + 2 * r;
  thread_local ScratchBuffer<float> hbuf_buffer;
  ScratchLease<float> hbuf(hbuf_buffer);
  thread_local ScratchBuffer<std::uint8_t> hkind_buffer;
  ScratchLease<std::uint8_t> hkind(hkind_buffer);
  thread_local ScratchBuffer<std::uint8_t> bytes_buffer;
  ScratchLease<std::uint8_t> bytes(bytes_buffer);
  thread_local ScratchBuffer<float> in_buffer;
  ScratchLease<float> in(in_buffer);
  thread_local ScratchBuffer<int> zp_buffer;
  ScratchLease<int> zp(zp_buffer);
  thread_local ScratchBuffer<int> op_buffer;
  ScratchLease<int> op(op_buffer);
  thread_local ScratchBuffer<std::uint8_t> need_buffer;
  ScratchLease<std::uint8_t> need(need_buffer);
  hbuf.resize(static_cast<std::size_t>(hrows) * kTileSize);
  hkind.resize(static_cast<std::size_t>(hrows));
  bytes.resize(static_cast<std::size_t>(span));
  in.resize(static_cast<std::size_t>(span));
  zp.resize(static_cast<std::size_t>(span) + 1);
  op.resize(static_cast<std::size_t>(span) + 1);
  need.resize(kTileSize);
  const int x_first = tr.x - r;
  for (int hr = 0; hr < hrows; ++hr) {
    float *h = hbuf.data() + static_cast<std::size_t>(hr) * kTileSize;
    int yy = tr.y - r + hr;
    if (yy < 0 || yy >= grid.height()) {
      std::fill(h, h + tw, 0.0f);
      hkind[static_cast<std::size_t>(hr)] = 0;
      continue;
    }
    std::fill(bytes.begin(), bytes.end(), 0);
    int lo = std::max(x_first, 0);
    int hi = std::min(x_first + span, grid.width());
    for (int x = lo; x < hi;) {
      int gtx = x / kTileSize;
      int end = std::min(hi, (gtx + 1) * kTileSize);
      const MaskTile *t = grid.tile(gtx, yy / kTileSize);
      if (t) {
        std::memcpy(bytes.data() + (x - x_first), mask_row(*t, x - gtx * kTileSize, yy % kTileSize),
                    static_cast<std::size_t>(end - x));
      }
      x = end;
    }
    zp[0] = 0;
    op[0] = 0;
    for (int i = 0; i < span; ++i) {
      std::uint8_t b = bytes[static_cast<std::size_t>(i)];
      in[static_cast<std::size_t>(i)] = lut[b];
      zp[static_cast<std::size_t>(i) + 1] = zp[static_cast<std::size_t>(i)] + (b == 0 ? 1 : 0);
      op[static_cast<std::size_t>(i) + 1] = op[static_cast<std::size_t>(i)] + (b == scale ? 1 : 0);
    }
    if (zp[static_cast<std::size_t>(span)] == span) {
      std::fill(h, h + tw, 0.0f);
      hkind[static_cast<std::size_t>(hr)] = 0;
      continue;
    }
    if (op[static_cast<std::size_t>(span)] == span) {
      std::fill(h, h + tw, s1);
      hkind[static_cast<std::size_t>(hr)] = 1;
      continue;
    }
    hkind[static_cast<std::size_t>(hr)] = 2;
    for (int x = 0; x < tw; ++x) {
      int zc = zp[static_cast<std::size_t>(x + win)] - zp[static_cast<std::size_t>(x)];
      int oc = op[static_cast<std::size_t>(x + win)] - op[static_cast<std::size_t>(x)];
      need[static_cast<std::size_t>(x)] = 0;
      if (zc == win) {
        h[x] = 0.0f;
      } else if (oc == win) {
        h[x] = s1;
      } else {
        need[static_cast<std::size_t>(x)] = 1;
      }
    }
    for (int x = 0; x < tw;) {
      if (!need[static_cast<std::size_t>(x)]) {
        ++x;
        continue;
      }
      int x1 = x;
      while (x1 < tw && need[static_cast<std::size_t>(x1)]) {
        ++x1;
      }
      float *acc = h + x;
      const int n = x1 - x;
      std::fill(acc, acc + n, 0.0f);
      for (int j = 0; j < win; ++j) {
        const float wj = w[static_cast<std::size_t>(j)];
        const float *src = in.data() + x + j;
        for (int i = 0; i < n; ++i) {
          acc[i] = acc[i] + wj * src[i];
        }
      }
      x = x1;
    }
  }
  thread_local ScratchBuffer<int> zc_buffer;
  ScratchLease<int> zc(zc_buffer);
  thread_local ScratchBuffer<int> sc_buffer;
  ScratchLease<int> sc(sc_buffer);
  zc.assign(static_cast<std::size_t>(tw), 0);
  sc.assign(static_cast<std::size_t>(tw), 0);
  int zrows = 0;
  int srows = 0;
  auto add_row = [&](int hr, int delta) {
    std::uint8_t kind = hkind[static_cast<std::size_t>(hr)];
    if (kind == 0) {
      zrows += delta;
      return;
    }
    if (kind == 1) {
      srows += delta;
      return;
    }
    const float *h = hbuf.data() + static_cast<std::size_t>(hr) * kTileSize;
    for (int x = 0; x < tw; ++x) {
      zc[static_cast<std::size_t>(x)] += h[x] == 0.0f ? delta : 0;
      sc[static_cast<std::size_t>(x)] += h[x] == s1 ? delta : 0;
    }
  };
  for (int hr = 0; hr < win - 1; ++hr) {
    add_row(hr, 1);
  }
  for (int y = 0; y < th; ++y) {
    add_row(y + win - 1, 1);
    float *o = out + static_cast<std::size_t>(y) * kTileSize;
    if (zrows == win) {
      std::fill(o, o + tw, 0.0f);
    } else if (srows == win) {
      std::fill(o, o + tw, s2);
    } else {
      for (int x = 0; x < tw; ++x) {
        int z = zrows + zc[static_cast<std::size_t>(x)];
        int s = srows + sc[static_cast<std::size_t>(x)];
        need[static_cast<std::size_t>(x)] = 0;
        if (z == win) {
          o[x] = 0.0f;
        } else if (s == win) {
          o[x] = s2;
        } else {
          need[static_cast<std::size_t>(x)] = 1;
        }
      }
      for (int x = 0; x < tw;) {
        if (!need[static_cast<std::size_t>(x)]) {
          ++x;
          continue;
        }
        int x1 = x;
        while (x1 < tw && need[static_cast<std::size_t>(x1)]) {
          ++x1;
        }
        float *acc = o + x;
        const int n = x1 - x;
        std::fill(acc, acc + n, 0.0f);
        for (int j = 0; j < win; ++j) {
          int hr = y + j;
          std::uint8_t kind = hkind[static_cast<std::size_t>(hr)];
          if (kind == 0) {
            continue;
          }
          const float wj = w[static_cast<std::size_t>(j)];
          if (kind == 1) {
            const float v = wj * s1;
            for (int i = 0; i < n; ++i) {
              acc[i] = acc[i] + v;
            }
            continue;
          }
          const float *src = hbuf.data() + static_cast<std::size_t>(hr) * kTileSize + x;
          for (int i = 0; i < n; ++i) {
            acc[i] = acc[i] + wj * src[i];
          }
        }
        x = x1;
      }
    }
    add_row(y, -1);
  }
}

inline float combine(SelectMode mode, float e, float c) {
  switch (mode) {
  case SelectMode::Replace:
    return c;
  case SelectMode::Add:
    return e > c ? e : c;
  case SelectMode::Subtract: {
    float inv = 1.0f - c;
    return e < inv ? e : inv;
  }
  case SelectMode::Intersect:
    return e < c ? e : c;
  }
  return c;
}

MaskTilePtr combine_tile(const MaskTilePtr &existing, Field field, const float *c, SelectMode mode,
                         const IRect &local) {
  if (field == Field::Zero) {
    return mode == SelectMode::Add || mode == SelectMode::Subtract ? existing : nullptr;
  }
  if (field == Field::One) {
    if (mode == SelectMode::Subtract) {
      return nullptr;
    }
    return mode == SelectMode::Intersect ? existing : uniform_tile(255, local);
  }
  if (!existing && (mode == SelectMode::Subtract || mode == SelectMode::Intersect)) {
    return nullptr;
  }
  auto tile = new_mask_tile();
  for (int y = local.y; y < local.bottom(); ++y) {
    const std::size_t row = static_cast<std::size_t>(y) * kTileSize;
    const float *cr = c + row;
    std::uint8_t *dst = tile->px + row;
    if (existing) {
      const std::uint8_t *er = existing->px + row;
      for (int x = local.x; x < local.right(); ++x) {
        dst[x] = quantize8(combine(mode, unorm8(er[x]), cr[x]));
      }
    } else {
      for (int x = local.x; x < local.right(); ++x) {
        dst[x] = quantize8(combine(mode, 0.0f, cr[x]));
      }
    }
  }
  return finish_mask_tile(std::move(tile), local);
}

SelectionPtr apply_grid(const Mask *existing, const Mask &grid, int scale, double feather, SelectMode mode,
                        ThreadPool &pool) {
  const int width = grid.width();
  const int height = grid.height();
  if (existing && (existing->width() != width || existing->height() != height)) {
    existing = nullptr;
  }
  float lut[256];
  for (int v = 0; v < 256; ++v) {
    lut[v] = static_cast<float>(v) / static_cast<float>(scale);
  }
  std::vector<float> weights;
  float s1 = 0.0f;
  float s2 = 0.0f;
  IRect influence;
  if (feather > 0.0) {
    weights = gaussian_weights(feather);
    int r = static_cast<int>(weights.size() / 2);
    for (float wj : weights) {
      s1 = s1 + wj * 1.0f;
    }
    for (float wj : weights) {
      s2 = s2 + wj * s1;
    }
    IRect b = grid.bounds();
    if (!b.empty()) {
      influence = intersect({b.x - r, b.y - r, b.w + 2 * r, b.h + 2 * r}, grid.canvas());
    }
  }
  Mask out(width, height);
  pool.parallel_for(out.tile_count(), [&](std::size_t i) {
    int tx = static_cast<int>(i % static_cast<std::size_t>(out.tiles_x()));
    int ty = static_cast<int>(i / static_cast<std::size_t>(out.tiles_x()));
    const IRect tr = out.tile_rect(tx, ty);
    const IRect local = local_of(tr, tx, ty);
    static const MaskTilePtr kNone;
    const MaskTilePtr &e = existing ? existing->tile_ptr(tx, ty) : kNone;
    thread_local ScratchBuffer<float> field_buf_buffer;
    ScratchLease<float> field_buf(field_buf_buffer, kMaskTilePixels);
    Field field = Field::Values;
    if (feather > 0.0) {
      if (intersect(tr, influence).empty()) {
        field = Field::Zero;
      } else {
        blur_tile(grid, lut, scale, weights, s1, s2, tx, ty, field_buf.data() + local.y * kTileSize + local.x);
      }
    } else {
      const MaskTile *t = grid.tile(tx, ty);
      if (!t) {
        field = Field::Zero;
      } else if (t->uniform == scale) {
        field = Field::One;
      } else {
        for (int y = local.y; y < local.bottom(); ++y) {
          const std::size_t row = static_cast<std::size_t>(y) * kTileSize;
          for (int x = local.x; x < local.right(); ++x) {
            field_buf[row + static_cast<std::size_t>(x)] = lut[t->px[row + static_cast<std::size_t>(x)]];
          }
        }
      }
    }
    out.set_tile(tx, ty, combine_tile(e, field, field_buf.data(), mode, local));
  });
  return finish_selection(std::move(out));
}

}

std::vector<float> gaussian_weights(double radius) {
  const double sigma = radius / 2.0;
  const int r = static_cast<int>(std::ceil(3.0 * sigma));
  std::vector<double> w(static_cast<std::size_t>(2 * r + 1));
  double sum = 0.0;
  for (int j = -r; j <= r; ++j) {
    double v = std::exp(-static_cast<double>(j) * j / (2.0 * sigma * sigma));
    w[static_cast<std::size_t>(j + r)] = v;
    sum += v;
  }
  std::vector<float> out(w.size());
  for (std::size_t i = 0; i < w.size(); ++i) {
    out[i] = static_cast<float>(w[i] / sum);
  }
  return out;
}

SelectionPtr apply_coverage(const Mask *existing, const Coverage &coverage, double feather, SelectMode mode,
                            ThreadPool &pool) {
  return apply_grid(existing, coverage.grid, coverage.scale, feather, mode, pool);
}

SelectionPtr feather_selection(const Mask &existing, double radius, ThreadPool &pool) {
  return apply_grid(nullptr, existing, 255, radius, SelectMode::Replace, pool);
}

}
