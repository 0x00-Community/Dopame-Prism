#include "editor/operators/brush.hpp"

#include "editor/operators/blend.hpp"
#include "editor/operators/content_aware.hpp"
#include "editor/operators/layer_mask.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/operators/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "brush_internal.hpp"

namespace editor {

using namespace brush_internal;

namespace brush_internal {

namespace {

void relax(std::vector<float> &d, const std::vector<std::uint8_t> &free, int w, int h, ThreadPool &pool) {
  const float omega = 1.9f;
  for (int iter = 0; iter < 4000; ++iter) {
    std::vector<float> worst(static_cast<std::size_t>(h), 0.0f);
    for (int colour = 0; colour < 2; ++colour) {
      pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t yy) {
        const int y = static_cast<int>(yy);
        for (int x = (y + colour) % 2; x < w; x += 2) {
          const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
          if (!free[i]) {
            continue;
          }
          for (int c = 0; c < 3; ++c) {
            const float avg =
                0.25f * (d[(i - 1) * 3 + c] + d[(i + 1) * 3 + c] + d[(i - static_cast<std::size_t>(w)) * 3 + c] +
                         d[(i + static_cast<std::size_t>(w)) * 3 + c]);
            const float delta = omega * (avg - d[i * 3 + c]);
            d[i * 3 + c] += delta;
            worst[yy] = std::max(worst[yy], std::fabs(delta));
          }
        }
      });
    }
    if (*std::max_element(worst.begin(), worst.end()) < 0.2f / 255.0f) {
      break;
    }
  }
}

void harmonic(std::vector<float> &d, const std::vector<std::uint8_t> &free, int w, int h, ThreadPool &pool) {
  if (w > 24 && h > 24) {
    const int cw = (w + 1) / 2;
    const int ch = (h + 1) / 2;
    std::vector<float> cd(static_cast<std::size_t>(cw) * static_cast<std::size_t>(ch) * 3, 0.0f);
    std::vector<std::uint8_t> cf(static_cast<std::size_t>(cw) * static_cast<std::size_t>(ch), 0);
    for (int cy = 0; cy < ch; ++cy) {
      for (int cx = 0; cx < cw; ++cx) {
        float fixed_sum[3] = {0, 0, 0};
        float all_sum[3] = {0, 0, 0};
        int fixed = 0;
        int all = 0;
        for (int oy = 0; oy < 2; ++oy) {
          for (int ox = 0; ox < 2; ++ox) {
            const int x = cx * 2 + ox;
            const int y = cy * 2 + oy;
            if (x >= w || y >= h) {
              continue;
            }
            const std::size_t i =
                static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
            for (int c = 0; c < 3; ++c) {
              all_sum[c] += d[i * 3 + c];
              fixed_sum[c] += free[i] ? 0.0f : d[i * 3 + c];
            }
            fixed += free[i] ? 0 : 1;
            ++all;
          }
        }
        const std::size_t k =
            static_cast<std::size_t>(cy) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(cx);
        const bool edge = cx == 0 || cy == 0 || cx == cw - 1 || cy == ch - 1;
        cf[k] = fixed == 0 && !edge ? 1 : 0;
        for (int c = 0; c < 3; ++c) {
          cd[k * 3 + c] = fixed > 0 ? fixed_sum[c] / static_cast<float>(fixed) : all_sum[c] / static_cast<float>(all);
        }
      }
    }
    harmonic(cd, cf, cw, ch, pool);
    for (int y = 0; y < h; ++y) {
      const float fy = std::clamp((static_cast<float>(y) + 0.5f) * 0.5f - 0.5f, 0.0f, static_cast<float>(ch - 1));
      const int y0 = std::min(static_cast<int>(fy), ch - 1);
      const int y1 = std::min(y0 + 1, ch - 1);
      const float ty = fy - static_cast<float>(y0);
      for (int x = 0; x < w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
        if (!free[i]) {
          continue;
        }
        const float fx = std::clamp((static_cast<float>(x) + 0.5f) * 0.5f - 0.5f, 0.0f, static_cast<float>(cw - 1));
        const int x0 = std::min(static_cast<int>(fx), cw - 1);
        const int x1 = std::min(x0 + 1, cw - 1);
        const float tx = fx - static_cast<float>(x0);
        const auto at = [&](int xx, int yy, int c) {
          return cd[(static_cast<std::size_t>(yy) * static_cast<std::size_t>(cw) + static_cast<std::size_t>(xx)) * 3 +
                    static_cast<std::size_t>(c)];
        };
        for (int c = 0; c < 3; ++c) {
          const float top = at(x0, y0, c) + (at(x1, y0, c) - at(x0, y0, c)) * tx;
          const float bottom = at(x0, y1, c) + (at(x1, y1, c) - at(x0, y1, c)) * tx;
          d[i * 3 + c] = top + (bottom - top) * ty;
        }
      }
    }
  }
  relax(d, free, w, h, pool);
}

}

IRect heal_region(Raster &raster, const IRect &box, const IRect &work, const std::vector<float> &s, int clone_dx,
                  int clone_dy, ThreadPool &pool, const StrokeParams *xf) {
  const int w = work.w;
  const int h = work.h;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  const Raster before = raster;
  std::vector<std::uint8_t> tgt(n * 4);
  std::vector<std::uint8_t> src(n * 4);
  for (int y = 0; y < h; ++y) {
    source_row(before, work.x, work.y + y, w,
               tgt.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4);
    std::uint8_t *row = src.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4;
    if (xf && xf->clone_xf) {
      clone_row(before, *xf, work.x, work.y + y, w, row);
    } else {
      source_row(before, work.x - clone_dx, work.y + y - clone_dy, w, row);
    }
  }
  return heal_from_source(raster, box, work, s, tgt, src, pool);
}

IRect heal_from_source(Raster &raster, const IRect &box, const IRect &work, const std::vector<float> &s,
                       const std::vector<std::uint8_t> &tgt, const std::vector<std::uint8_t> &src, ThreadPool &pool) {
  const int w = work.w;
  const int h = work.h;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  std::vector<float> d(n * 3);
  for (std::size_t i = 0; i < n; ++i) {
    for (int c = 0; c < 3; ++c) {
      d[i * 3 + c] = s[i] > 0.0f ? 0.0f : unorm8(tgt[i * 4 + c]) - unorm8(src[i * 4 + c]);
    }
  }
  {
    double sum[3] = {0, 0, 0};
    std::size_t count = 0;
    for (std::size_t i = 0; i < n; ++i) {
      if (s[i] <= 0.0f) {
        for (int c = 0; c < 3; ++c) {
          sum[c] += d[i * 3 + c];
        }
        ++count;
      }
    }
    for (std::size_t i = 0; i < n && count > 0; ++i) {
      if (s[i] > 0.0f) {
        for (int c = 0; c < 3; ++c) {
          d[i * 3 + c] = static_cast<float>(sum[c] / static_cast<double>(count));
        }
      }
    }
  }
  std::vector<std::uint8_t> free(n, 0);
  for (int y = 1; y + 1 < h; ++y) {
    for (int x = 1; x + 1 < w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
      free[i] = s[i] > 0.0f ? 1 : 0;
    }
  }
  harmonic(d, free, w, h, pool);
  std::vector<std::uint8_t> out(static_cast<std::size_t>(box.w) * static_cast<std::size_t>(box.h) * 4);
  for (int y = box.y; y < box.bottom(); ++y) {
    for (int x = box.x; x < box.right(); ++x) {
      const std::size_t i =
          static_cast<std::size_t>(y - work.y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x - work.x);
      std::uint8_t *o = out.data() + (static_cast<std::size_t>(y - box.y) * static_cast<std::size_t>(box.w) +
                                      static_cast<std::size_t>(x - box.x)) *
                                         4;
      const float k = s[i];
      for (int c = 0; c < 3; ++c) {
        const float t = unorm8(tgt[i * 4 + c]);
        const float f = std::clamp(unorm8(src[i * 4 + c]) + d[i * 3 + c], 0.0f, 1.0f);
        o[c] = quantize8(t + (f - t) * k);
      }
      const float ta = unorm8(tgt[i * 4 + 3]);
      o[3] = quantize8(ta + (unorm8(src[i * 4 + 3]) - ta) * k);
    }
  }
  write_pixels(raster, box.x, box.y, out.data(), box.w, box.h, static_cast<std::size_t>(box.w) * 4, pool);
  return box;
}

std::vector<float> heal_coverage(const StrokeParams &params, const IRect &canvas, const Mask *mask, IRect &box,
                                 IRect &work) {
  box = stroke_bounds(params, canvas);
  if (box.empty()) {
    work = {};
    return {};
  }
  work = intersect({box.x - 1, box.y - 1, box.w + 2, box.h + 2}, canvas);
  const int w = work.w;
  const int h = work.h;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  std::vector<float> keep(n, 1.0f);
  const float r = brush_radius(params.size);
  const float inner = brush_inner(r, params.hardness);
  const float den = 1.0f - inner;
  const IRect region = stroke_region(params, canvas);
  for (std::size_t i = 0; i + 1 < params.dabs.size(); i += 2) {
    const float cx = params.dabs[i];
    const float cy = params.dabs[i + 1];
    const IRect b = intersect(dab_box(cx, cy, r, region), work);
    for (int y = b.y; y < b.bottom(); ++y) {
      const float dy = (static_cast<float>(y) + 0.5f) - cy;
      dab_row(keep.data() + static_cast<std::size_t>(y - work.y) * static_cast<std::size_t>(w) + (b.x - work.x), b.x,
              b.w, cx, dy, r, inner, den, params.flow, tip_of(params));
    }
  }
  std::vector<float> s(n, 0.0f);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
      float v = (1.0f - keep[i]) * params.opacity;
      if (mask && v > 0.0f) {
        v *= unorm8(mask->at(work.x + x, work.y + y));
      }
      s[i] = v;
    }
  }
  return s;
}

IRect apply_heal(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask) {
  IRect box;
  IRect work;
  const std::vector<float> s = heal_coverage(params, raster.canvas(), mask, box, work);
  if (box.empty()) {
    return {};
  }
  return heal_region(raster, box, work, s, params.clone_dx, params.clone_dy, pool, &params);
}

std::pair<int, int> spot_source(const Raster &raster, const StrokeParams &params) {
  const IRect canvas = raster.canvas();
  const IRect box = stroke_bounds(params, canvas);
  const IRect ring = intersect({box.x - 1, box.y - 1, box.w + 2, box.h + 2}, canvas);
  const int dist = std::max(2, static_cast<int>(std::lround(params.size * 1.5f)));
  std::vector<std::uint8_t> row(static_cast<std::size_t>(ring.w) * 4);
  std::vector<std::uint8_t> other(row.size());
  auto edge = [&](int y) { return y == ring.y || y == ring.bottom() - 1; };
  double best = -1.0;
  std::pair<int, int> pick{dist, 0};
  for (int k = 0; k < 8; ++k) {
    const double a = k * 3.14159265358979323846 / 4.0;
    const int dx = static_cast<int>(std::lround(std::cos(a) * dist));
    const int dy = static_cast<int>(std::lround(std::sin(a) * dist));
    const IRect shifted{ring.x - dx, ring.y - dy, ring.w, ring.h};
    if (intersect(shifted, canvas) != shifted) {
      continue;
    }
    double sum = 0.0;
    for (int y = ring.y; y < ring.bottom(); ++y) {
      source_row(raster, ring.x, y, ring.w, row.data());
      source_row(raster, ring.x - dx, y - dy, ring.w, other.data());
      for (int x = 0; x < ring.w; ++x) {
        if (!edge(y) && x != 0 && x != ring.w - 1) {
          continue;
        }
        for (int c = 0; c < 4; ++c) {
          const double e = static_cast<double>(row[static_cast<std::size_t>(x) * 4 + c]) -
                           other[static_cast<std::size_t>(x) * 4 + c];
          sum += e * e;
        }
      }
    }
    if (best < 0.0 || sum < best) {
      best = sum;
      pick = {dx, dy};
    }
  }
  return pick;
}


namespace {

IRect spot_proximity(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask) {
  StrokeParams p = params;
  const std::pair<int, int> off = spot_source(raster, params);
  p.clone_dx = off.first;
  p.clone_dy = off.second;
  return apply_heal(raster, p, pool, mask);
}

std::uint32_t cell_hash(int x, int y) {
  std::uint32_t h = static_cast<std::uint32_t>(x) * 0x9E3779B1u ^ static_cast<std::uint32_t>(y) * 0x85EBCA77u;
  h ^= h >> 15;
  h *= 0x2C1B3C6Du;
  h ^= h >> 12;
  return h;
}

IRect spot_texture(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask) {
  const IRect canvas = raster.canvas();
  IRect box;
  IRect work;
  const std::vector<float> s = heal_coverage(params, canvas, mask, box, work);
  if (box.empty()) {
    return {};
  }
  const int dist = std::max(2, static_cast<int>(std::lround(params.size * 1.5f)));
  std::vector<std::pair<int, int>> offsets;
  for (int k = 0; k < 8; ++k) {
    const double a = k * 3.14159265358979323846 / 4.0;
    const int dx = static_cast<int>(std::lround(std::cos(a) * dist));
    const int dy = static_cast<int>(std::lround(std::sin(a) * dist));
    const IRect shifted{work.x - dx, work.y - dy, work.w, work.h};
    if (intersect(shifted, canvas) == shifted) {
      offsets.push_back({dx, dy});
    }
  }
  if (offsets.empty()) {
    return spot_proximity(raster, params, pool, mask);
  }
  const int w = work.w;
  const int h = work.h;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  const Raster before = raster;
  std::vector<std::uint8_t> tgt(n * 4);
  std::vector<std::vector<std::uint8_t>> shifted(offsets.size(), std::vector<std::uint8_t>(n * 4));
  for (int y = 0; y < h; ++y) {
    const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4;
    source_row(before, work.x, work.y + y, w, tgt.data() + row);
    for (std::size_t k = 0; k < offsets.size(); ++k) {
      source_row(before, work.x - offsets[k].first, work.y + y - offsets[k].second, w, shifted[k].data() + row);
    }
  }
  std::vector<std::pair<double, std::size_t>> ranked;
  for (std::size_t k = 0; k < offsets.size(); ++k) {
    double sum = 0;
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        if (y != 0 && y != h - 1 && x != 0 && x != w - 1) {
          continue;
        }
        const std::size_t i =
            (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
        for (int c = 0; c < 4; ++c) {
          const double e = static_cast<double>(tgt[i + static_cast<std::size_t>(c)]) -
                           shifted[k][i + static_cast<std::size_t>(c)];
          sum += e * e;
        }
      }
    }
    ranked.push_back({sum, k});
  }
  std::sort(ranked.begin(), ranked.end());
  const std::size_t keep = std::min<std::size_t>(2, ranked.size());
  const int cell = std::max(4, static_cast<int>(std::lround(params.size / 4.0f)));
  const auto pick = [&](int cx, int cy) {
    return static_cast<std::uint32_t>(ranked[cell_hash(cx, cy) % keep].second);
  };
  const auto ramp = [&](int at) {
    return std::clamp((static_cast<float>(at) + 0.5f) / static_cast<float>(cell) * 3.0f - 1.0f, 0.0f, 1.0f);
  };
  std::vector<std::uint8_t> src(n * 4);
  for (int y = 0; y < h; ++y) {
    const int gy = work.y + y;
    const int cy = gy / cell;
    const float ty = ramp(gy - cy * cell);
    for (int x = 0; x < w; ++x) {
      const int gx = work.x + x;
      const int cx = gx / cell;
      const float tx = ramp(gx - cx * cell);
      const std::uint32_t corner[4] = {pick(cx, cy), pick(cx + 1, cy), pick(cx, cy + 1), pick(cx + 1, cy + 1)};
      const float weight[4] = {(1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty};
      const std::size_t i =
          (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
      for (int c = 0; c < 4; ++c) {
        float v = 0;
        for (int k = 0; k < 4; ++k) {
          v += weight[k] * shifted[corner[k]][i + static_cast<std::size_t>(c)];
        }
        src[i + static_cast<std::size_t>(c)] = static_cast<std::uint8_t>(std::clamp(std::lround(v), 0L, 255L));
      }
    }
  }
  return heal_from_source(raster, box, work, s, tgt, src, pool);
}

IRect spot_content_aware(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask) {
  const IRect canvas = raster.canvas();
  IRect box;
  IRect work;
  const std::vector<float> s = heal_coverage(params, canvas, mask, box, work);
  if (box.empty()) {
    return {};
  }
  std::vector<std::uint8_t> bytes(s.size());
  bool any = false;
  for (std::size_t i = 0; i < s.size(); ++i) {
    bytes[i] = quantize8(s[i]);
    any = any || bytes[i] > 0;
  }
  if (!any) {
    return {};
  }
  MaskPtr hole = mask_from_bytes(canvas.w, canvas.h, 0, work, bytes.data(), static_cast<std::size_t>(work.w), pool);
  ContentAwareParams cp;
  cp.patch = kRemovePatch;
  cp.context = std::max(32, static_cast<int>(std::ceil(params.size * 2.0f)));
  std::string error;
  const IRect changed = content_aware_fill(raster, *hole, cp, pool, nullptr, error);
  if (!error.empty()) {
    return spot_proximity(raster, params, pool, mask);
  }
  return changed;
}

}

IRect apply_spot(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask) {
  switch (params.spot_type) {
  case SpotType::ContentAware:
    return spot_content_aware(raster, params, pool, mask);
  case SpotType::Texture:
    return spot_texture(raster, params, pool, mask);
  case SpotType::Proximity:
    break;
  }
  return spot_proximity(raster, params, pool, mask);
}
}

std::vector<std::uint8_t> stroke_footprint(const StrokeParams &params, const IRect &canvas, const Mask *mask, IRect &box) {
  IRect bounds;
  const std::vector<float> s = brush_internal::heal_coverage(params, canvas, mask, bounds, box);
  std::vector<std::uint8_t> out(s.size());
  for (std::size_t i = 0; i < s.size(); ++i) {
    out[i] = s[i] > 0.0f ? 255 : 0;
  }
  return out;
}

}
