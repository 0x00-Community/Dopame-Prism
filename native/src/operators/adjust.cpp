#include "editor/adjust.hpp"

#include "editor/blend.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <vector>

#if defined(__clang__)
#define EDITOR_VECTORIZE_LOOP _Pragma("clang loop vectorize(enable) interleave(enable)")
#else
#define EDITOR_VECTORIZE_LOOP
#endif

namespace editor {

namespace {

constexpr std::size_t kLutRow = 256;
constexpr std::size_t kLutPlane = kLutRow * 256;

struct Consts {
  float ib = 0.0f;
  float iw = 1.0f;
  float ob = 0.0f;
  float ow = 1.0f;
  float inv_gamma = 1.0f;
  float hue = 0.0f;
  float sat = 0.0f;
  float light = 0.0f;
  int threshold = 128000;
  float brightness = 0.0f;
  float contrast = 1.0f;
  int levels_minus_one = 254;
  const std::uint8_t *lut = nullptr;
};

Consts consts_of(const AdjustParams &p) {
  Consts c;
  c.ib = unorm8(static_cast<std::uint8_t>(p.in_black));
  c.iw = unorm8(static_cast<std::uint8_t>(p.in_white));
  c.ob = unorm8(static_cast<std::uint8_t>(p.out_black));
  c.ow = unorm8(static_cast<std::uint8_t>(p.out_white));
  c.inv_gamma = 1.0f / p.gamma;
  c.hue = static_cast<float>(p.hue);
  c.sat = static_cast<float>(p.saturation) / 100.0f;
  c.light = static_cast<float>(p.lightness) / 100.0f;
  c.threshold = 1000 * p.level;
  c.brightness = static_cast<float>(p.brightness) / 255.0f;
  float ct = static_cast<float>(p.contrast);
  c.contrast = p.contrast >= 0 ? 1.0f / (1.0f - ct / 101.0f) : 1.0f + ct / 100.0f;
  c.levels_minus_one = p.posterize - 1;
  c.lut = p.lut.data();
  return c;
}

inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

inline float fmin2(float a, float b) { return b < a ? b : a; }

inline float fmax2(float a, float b) { return a < b ? b : a; }

inline float store_value(float c, float t, float k) { return c + (t - c) * k; }

inline float levels_channel(const Consts &k, float c) {
  float t = clamp01((c - k.ib) / (k.iw - k.ib));
  t = t > 0.0f ? std::pow(t, k.inv_gamma) : 0.0f;
  return k.ob + (k.ow - k.ob) * t;
}

inline float desaturate_l(float r, float g, float b) {
  float mx = fmax2(fmax2(r, g), b);
  float mn = fmin2(fmin2(r, g), b);
  return (mx + mn) / 2.0f;
}

inline float hsl_channel(float n, float q, float l, float a) {
  float k = n + q;
  k = k >= 12.0f ? k - 12.0f : k;
  float f = fmax2(fmin2(fmin2(k - 3.0f, 9.0f - k), 1.0f), -1.0f);
  return l - a * f;
}

inline float lighten(float c, float lightness) {
  return lightness >= 0.0f ? c * (1.0f - lightness) + lightness : c * (1.0f + lightness);
}

[[gnu::always_inline]] inline void hue_saturation(const Consts &k, float r, float g, float b, float &out_r,
                                                  float &out_g, float &out_b) {
  float mx = fmax2(fmax2(r, g), b);
  float mn = fmin2(fmin2(r, g), b);
  float l = (mx + mn) / 2.0f;
  float d = mx - mn;
  bool grey = d == 0.0f;
  float safe_d = grey ? 1.0f : d;
  bool rmax = mx == r;
  bool gmax = mx == g;
  float num = rmax ? g - b : (gmax ? b - r : r - g);
  float off = rmax ? 0.0f : (gmax ? 2.0f : 4.0f);
  float h = 60.0f * (num / safe_d + off);
  h = h < 0.0f ? h + 360.0f : h;
  h = grey ? 0.0f : h;
  float denom = 1.0f - std::fabs(2.0f * l - 1.0f);
  float s = grey ? 0.0f : d / (grey ? 1.0f : denom);
  float h2 = h + k.hue;
  h2 = h2 < 0.0f ? h2 + 360.0f : h2;
  h2 = h2 >= 360.0f ? h2 - 360.0f : h2;
  float s2 = clamp01(s * (1.0f + k.sat));
  float a = s2 * fmin2(l, 1.0f - l);
  float q = h2 / 30.0f;
  out_r = lighten(hsl_channel(0.0f, q, l, a), k.light);
  out_g = lighten(hsl_channel(8.0f, q, l, a), k.light);
  out_b = lighten(hsl_channel(4.0f, q, l, a), k.light);
}

inline float brightness_contrast(const Consts &k, float c) {
  float t = (c - 0.5f) * k.contrast + 0.5f + k.brightness;
  return clamp01(t);
}

inline float posterize(const Consts &k, std::uint8_t v) {
  int l1 = k.levels_minus_one;
  int t = (2 * v * l1 + 255) / 510;
  int q = (2 * t * 255 + l1) / (2 * l1);
  return unorm8(static_cast<std::uint8_t>(q));
}

float channel_target(AdjustKind kind, const Consts &k, std::uint8_t v) {
  float c = unorm8(v);
  switch (kind) {
  case AdjustKind::Invert:
    return 1.0f - c;
  case AdjustKind::Levels:
    return levels_channel(k, c);
  case AdjustKind::Curves:
    return unorm8(k.lut[v]);
  case AdjustKind::BrightnessContrast:
    return brightness_contrast(k, c);
  case AdjustKind::Posterize:
    return posterize(k, v);
  default:
    return c;
  }
}

void target_of(const AdjustParams &p, const Consts &k, const std::uint8_t *rgb, float *out) {
  float r = unorm8(rgb[0]);
  float g = unorm8(rgb[1]);
  float b = unorm8(rgb[2]);
  switch (p.kind) {
  case AdjustKind::Invert:
  case AdjustKind::Levels:
  case AdjustKind::Curves:
  case AdjustKind::BrightnessContrast:
  case AdjustKind::Posterize:
    out[0] = channel_target(p.kind, k, rgb[0]);
    out[1] = channel_target(p.kind, k, rgb[1]);
    out[2] = channel_target(p.kind, k, rgb[2]);
    break;
  case AdjustKind::Desaturate: {
    float l = desaturate_l(r, g, b);
    out[0] = l;
    out[1] = l;
    out[2] = l;
    break;
  }
  case AdjustKind::Threshold: {
    int y = 299 * rgb[0] + 587 * rgb[1] + 114 * rgb[2];
    float v = y >= k.threshold ? 1.0f : 0.0f;
    out[0] = v;
    out[1] = v;
    out[2] = v;
    break;
  }
  case AdjustKind::HueSaturation:
    hue_saturation(k, r, g, b, out[0], out[1], out[2]);
    break;
  }
}

struct Job {
  AdjustParams params;
  Consts k;
  std::vector<std::uint8_t> lut;
};

bool uses_lut(AdjustKind kind) { return kind != AdjustKind::Desaturate && kind != AdjustKind::HueSaturation; }

void build_lut(Job &job, bool all_rows, ThreadPool &pool) {
  AdjustKind kind = job.params.kind;
  std::size_t planes = kind == AdjustKind::Threshold ? 2 : 1;
  job.lut.assign(planes * kLutPlane, 0);
  float targets[2][256];
  for (int c = 0; c < 256; ++c) {
    targets[0][c] = kind == AdjustKind::Threshold ? 0.0f : channel_target(kind, job.k, static_cast<std::uint8_t>(c));
    targets[1][c] = 1.0f;
  }
  auto row = [&](std::size_t k) {
    for (std::size_t plane = 0; plane < planes; ++plane) {
      std::uint8_t *dst = job.lut.data() + plane * kLutPlane + k * kLutRow;
      for (int c = 0; c < 256; ++c) {
        dst[c] = adjust_store(static_cast<std::uint8_t>(c), targets[plane][c], static_cast<std::uint8_t>(k));
      }
    }
  };
  if (all_rows) {
    pool.parallel_for(256, [&](std::size_t k) { row(k); });
  } else {
    row(255);
  }
}

void lut_row(const Job &job, std::uint8_t *px, const std::uint8_t *km, int n) {
  const std::uint8_t *lut = job.lut.data();
  for (int i = 0; i < n; ++i, px += 4) {
    std::size_t k = km ? km[i] : 255;
    if (px[3] == 0 || k == 0) {
      continue;
    }
    const std::uint8_t *row = lut + k * kLutRow;
    px[0] = row[px[0]];
    px[1] = row[px[1]];
    px[2] = row[px[2]];
  }
}

void threshold_row(const Job &job, std::uint8_t *px, const std::uint8_t *km, int n) {
  const std::uint8_t *lut = job.lut.data();
  const int threshold = job.k.threshold;
  for (int i = 0; i < n; ++i, px += 4) {
    std::size_t k = km ? km[i] : 255;
    if (px[3] == 0 || k == 0) {
      continue;
    }
    int y = 299 * px[0] + 587 * px[1] + 114 * px[2];
    const std::uint8_t *row = lut + (y >= threshold ? kLutPlane : 0) + k * kLutRow;
    px[0] = row[px[0]];
    px[1] = row[px[1]];
    px[2] = row[px[2]];
  }
}

template <AdjustKind Kind, bool Masked>
void float_row(const Consts &cs, std::uint8_t *__restrict px, const std::uint8_t *__restrict km, int n) {
  float r[kTileSize];
  float g[kTileSize];
  float b[kTileSize];
  float kf[kTileSize];
  EDITOR_VECTORIZE_LOOP
  for (int i = 0; i < n; ++i) {
    r[i] = static_cast<float>(px[i * 4]) / 255.0f;
    g[i] = static_cast<float>(px[i * 4 + 1]) / 255.0f;
    b[i] = static_cast<float>(px[i * 4 + 2]) / 255.0f;
    kf[i] = Masked ? static_cast<float>(km[i]) / 255.0f : 1.0f;
  }
  const Consts k = cs;
  for (int i = 0; i < n; ++i) {
    float tr;
    float tg;
    float tb;
    if constexpr (Kind == AdjustKind::Desaturate) {
      float l = desaturate_l(r[i], g[i], b[i]);
      tr = l;
      tg = l;
      tb = l;
    } else {
      hue_saturation(k, r[i], g[i], b[i], tr, tg, tb);
    }
    float ki = kf[i];
    r[i] = store_value(r[i], tr, ki);
    g[i] = store_value(g[i], tg, ki);
    b[i] = store_value(b[i], tb, ki);
  }
  std::uint8_t q[3][kTileSize];
  for (int i = 0; i < n; ++i) {
    q[0][i] = quantize8(r[i]);
  }
  for (int i = 0; i < n; ++i) {
    q[1][i] = quantize8(g[i]);
  }
  for (int i = 0; i < n; ++i) {
    q[2][i] = quantize8(b[i]);
  }
  for (int i = 0; i < n; ++i) {
    bool keep = px[i * 4 + 3] == 0 || (Masked && km[i] == 0);
    if (!keep) {
      px[i * 4] = q[0][i];
      px[i * 4 + 1] = q[1][i];
      px[i * 4 + 2] = q[2][i];
    }
  }
}

template <AdjustKind Kind> void float_row_any(const Consts &k, std::uint8_t *px, const std::uint8_t *km, int n) {
  if (km) {
    float_row<Kind, true>(k, px, km, n);
  } else {
    float_row<Kind, false>(k, px, km, n);
  }
}

void process_row(const Job &job, std::uint8_t *px, const std::uint8_t *km, int n) {
  switch (job.params.kind) {
  case AdjustKind::Invert:
  case AdjustKind::Levels:
  case AdjustKind::Curves:
  case AdjustKind::BrightnessContrast:
  case AdjustKind::Posterize:
    lut_row(job, px, km, n);
    break;
  case AdjustKind::Threshold:
    threshold_row(job, px, km, n);
    break;
  case AdjustKind::Desaturate:
    float_row_any<AdjustKind::Desaturate>(job.k, px, km, n);
    break;
  case AdjustKind::HueSaturation:
    float_row_any<AdjustKind::HueSaturation>(job.k, px, km, n);
    break;
  }
}

inline std::uint8_t *tile_px(Tile &tile, int lx, int ly) {
  return tile.px + static_cast<std::size_t>(ly) * kTileStride + static_cast<std::size_t>(lx) * 4;
}

void process_tile(const Job &job, Tile &tile, const IRect &local, const MaskTile *m, int from_row) {
  for (int y = from_row; y < local.bottom(); ++y) {
    const std::uint8_t *km = m ? mask_row(*m, local.x, y) : nullptr;
    process_row(job, tile_px(tile, local.x, y), km, local.w);
  }
}

int first_eligible_row(const Tile &tile, const IRect &local, const MaskTile &m) {
  for (int y = local.y; y < local.bottom(); ++y) {
    const std::uint8_t *px =
        tile.px + static_cast<std::size_t>(y) * kTileStride + static_cast<std::size_t>(local.x) * 4;
    const std::uint8_t *km = mask_row(m, local.x, y);
    for (int x = 0; x < local.w; ++x) {
      if (px[x * 4 + 3] != 0 && km[x] != 0) {
        return y;
      }
    }
  }
  return -1;
}

IRect local_of(const IRect &abs, int tx, int ty) {
  return {abs.x - tx * kTileSize, abs.y - ty * kTileSize, abs.w, abs.h};
}

struct Group {
  IRect local;
  std::vector<std::pair<int, int>> slots;
};

struct Partial {
  int tx = 0;
  int ty = 0;
  IRect local;
  const MaskTile *mask = nullptr;
};

}

namespace {

constexpr std::pair<AdjustKind, const char *> kKindNames[] = {
    {AdjustKind::Invert, "invert"},
    {AdjustKind::Desaturate, "desaturate"},
    {AdjustKind::Threshold, "threshold"},
    {AdjustKind::Levels, "levels"},
    {AdjustKind::HueSaturation, "hue_saturation"},
    {AdjustKind::Curves, "curves"},
    {AdjustKind::BrightnessContrast, "brightness_contrast"},
    {AdjustKind::Posterize, "posterize"},
};

}

bool parse_adjust_kind(const std::string &name, AdjustKind &kind) {
  for (const auto &entry : kKindNames) {
    if (name == entry.second) {
      kind = entry.first;
      return true;
    }
  }
  return false;
}

const char *adjust_kind_name(AdjustKind kind) {
  for (const auto &entry : kKindNames) {
    if (kind == entry.first) {
      return entry.second;
    }
  }
  return "invert";
}

AdjustMap::AdjustMap(const AdjustParams &params)
    : params_(params), table_(uses_lut(params.kind) && params.kind != AdjustKind::Threshold) {
  if (table_) {
    const Consts k = consts_of(params_);
    for (int v = 0; v < 256; ++v) {
      values_[static_cast<std::size_t>(v)] = channel_target(params_.kind, k, static_cast<std::uint8_t>(v));
    }
  }
}

void AdjustMap::apply(const std::uint8_t *rgb, float *out) const {
  if (table_) {
    out[0] = values_[rgb[0]];
    out[1] = values_[rgb[1]];
    out[2] = values_[rgb[2]];
    return;
  }
  adjust_target(params_, rgb, out);
}

void adjust_target(const AdjustParams &params, const std::uint8_t *rgb, float *out) {
  target_of(params, consts_of(params), rgb, out);
}

std::uint8_t adjust_store(std::uint8_t c, float target, std::uint8_t k) {
  return quantize8(store_value(unorm8(c), target, unorm8(k)));
}

IRect apply_adjustment(Raster &raster, const AdjustParams &params, ThreadPool &pool, const Mask *mask) {
  IRect region = intersect(raster.bounds(), raster.canvas());
  if (mask) {
    region = intersect(region, mask->bounds());
  }
  if (region.empty()) {
    return {};
  }
  std::map<std::tuple<const Tile *, int, int, int, int>, std::size_t> group_index;
  std::vector<Group> groups;
  std::vector<Partial> partials;
  bool any_partial_mask = false;
  int tx0 = region.x / kTileSize;
  int ty0 = region.y / kTileSize;
  int tx1 = (region.right() - 1) / kTileSize;
  int ty1 = (region.bottom() - 1) / kTileSize;
  for (int ty = ty0; ty <= ty1; ++ty) {
    for (int tx = tx0; tx <= tx1; ++tx) {
      const Tile *t = raster.tile(tx, ty);
      if (!t || t->bounds.empty()) {
        continue;
      }
      IRect tb = t->bounds;
      tb.x += tx * kTileSize;
      tb.y += ty * kTileSize;
      IRect sub = intersect(intersect(raster.tile_rect(tx, ty), region), tb);
      const MaskTile *m = nullptr;
      if (mask && !sub.empty()) {
        m = mask->tile(tx, ty);
        sub = m ? intersect(sub, mask_tile_bounds(*m, tx, ty)) : IRect{};
        if (m && m->uniform == 255) {
          m = nullptr;
        }
      }
      if (sub.empty()) {
        continue;
      }
      IRect local = local_of(sub, tx, ty);
      if (m) {
        partials.push_back({tx, ty, local, m});
        any_partial_mask = true;
        continue;
      }
      auto key = std::make_tuple(t, local.x, local.y, local.w, local.h);
      auto it = group_index.find(key);
      if (it == group_index.end()) {
        group_index.emplace(key, groups.size());
        groups.push_back({local, {{tx, ty}}});
      } else {
        groups[it->second].slots.emplace_back(tx, ty);
      }
    }
  }
  if (groups.empty() && partials.empty()) {
    return {};
  }
  Job job;
  job.params = params;
  job.k = consts_of(job.params);
  if (uses_lut(params.kind)) {
    build_lut(job, any_partial_mask, pool);
  }
  std::vector<std::uint8_t> touched(groups.size() + partials.size(), 0);
  pool.parallel_for(groups.size() + partials.size(), [&](std::size_t i) {
    if (i < groups.size()) {
      const Group &g = groups[i];
      if (g.slots.size() == 1) {
        Tile &tile = raster.writable(g.slots[0].first, g.slots[0].second);
        process_tile(job, tile, g.local, nullptr, g.local.y);
      } else {
        TilePtr src = raster.tile_ptr(g.slots[0].first, g.slots[0].second);
        TilePtr out = clone_tile(*src);
        process_tile(job, *out, g.local, nullptr, g.local.y);
        for (const auto &slot : g.slots) {
          raster.set_tile(slot.first, slot.second, out);
        }
      }
      touched[i] = 1;
      return;
    }
    const Partial &p = partials[i - groups.size()];
    int from = first_eligible_row(*raster.tile(p.tx, p.ty), p.local, *p.mask);
    if (from < 0) {
      return;
    }
    Tile &tile = raster.writable(p.tx, p.ty);
    process_tile(job, tile, p.local, p.mask, from);
    touched[i] = 1;
  });
  for (std::uint8_t t : touched) {
    if (t) {
      return region;
    }
  }
  return {};
}

}
