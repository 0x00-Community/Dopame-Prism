#include "editor/brush.hpp"

#include "editor/blend.hpp"
#include "editor/layer_mask.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace editor {

namespace {

IRect stroke_region(const StrokeParams &params, const IRect &canvas) {
  return params.has_clip ? intersect(canvas, params.clip) : canvas;
}

IRect dab_box(double cx, double cy, double r, const IRect &region) {
  double lo = -2.0;
  double hi_x = static_cast<double>(region.right()) + 2.0;
  double hi_y = static_cast<double>(region.bottom()) + 2.0;
  double x0 = std::clamp(std::floor(cx - r - 0.5), lo, hi_x);
  double y0 = std::clamp(std::floor(cy - r - 0.5), lo, hi_y);
  double x1 = std::clamp(std::ceil(cx + r - 0.5) + 1.0, lo, hi_x);
  double y1 = std::clamp(std::ceil(cy + r - 0.5) + 1.0, lo, hi_y);
  IRect box{static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(x1 - x0), static_cast<int>(y1 - y0)};
  return intersect(box, region);
}

// The tip's frame: u along the long axis, v along the short one scaled by 1 / roundness.
struct TipShape {
  bool round = true;
  float cs = 1.0f;
  float sn = 0.0f;
  float inv_round = 1.0f;
};

TipShape tip_of(const StrokeParams &p) {
  TipShape t;
  t.round = !(p.roundness < 1.0f);
  const float a = p.angle * 3.14159265358979323846f / 180.0f;
  t.cs = std::cos(a);
  t.sn = std::sin(a);
  t.inv_round = 1.0f / p.roundness;
  return t;
}

void dab_row(float *__restrict row, int x0, int n, float cx, float dy, float r, float inner, float den, float flow,
             const TipShape &tip) {
  if (tip.round) {
    const float dy2 = dy * dy;
    for (int k = 0; k < n; ++k) {
      float dx = (static_cast<float>(x0 + k) + 0.5f) - cx;
      float d = std::sqrt(dx * dx + dy2) / r;
      float t = (d - inner) / den;
      float a = d >= 1.0f ? 0.0f : (d <= inner ? 1.0f : 1.0f - t * t * (3.0f - 2.0f * t));
      row[k] = row[k] * (1.0f - flow * a);
    }
    return;
  }
  for (int k = 0; k < n; ++k) {
    float dx = (static_cast<float>(x0 + k) + 0.5f) - cx;
    float u = dx * tip.cs - dy * tip.sn;
    float v = (dx * tip.sn + dy * tip.cs) * tip.inv_round;
    float d = std::sqrt(u * u + v * v) / r;
    float t = (d - inner) / den;
    float a = d >= 1.0f ? 0.0f : (d <= inner ? 1.0f : 1.0f - t * t * (3.0f - 2.0f * t));
    row[k] = row[k] * (1.0f - flow * a);
  }
}

struct StrokeJob {
  const StrokeParams *params = nullptr;
  Raster *raster = nullptr;
  const Raster *source = nullptr; // Clone Stamp: the layer before the stroke
  const Mask *target_src = nullptr;
  Mask *target_out = nullptr;
  std::uint8_t target_value = 255;
  float grey = 0.0f;
  int tiles_x = 0;
  IRect canvas;
  const Mask *mask = nullptr;
  IRect region;
  float r = 0.5f;
  float inner = 0.0f;
  float den = 1.0f;
  float color[3] = {0, 0, 0};
  std::vector<IRect> boxes;
  std::vector<std::vector<std::uint32_t>> bins;
  std::vector<std::uint32_t> touched;
};

void blend_brush_row(std::uint8_t *px, const float *p, const std::uint8_t *k, int n, float opacity,
                     const float *color) {
  for (int i = 0; i < n; ++i, px += 4) {
    float m = 1.0f - p[i];
    float s = m * opacity;
    if (k) {
      s = s * unorm8(k[i]);
    }
    if (s == 0.0f) {
      continue;
    }
    float al = unorm8(px[3]);
    float a = s + al * (1.0f - s);
    for (int c = 0; c < 3; ++c) {
      float cl = unorm8(px[c]);
      float v = a > 0.0f ? (color[c] * s + cl * al * (1.0f - s)) / a : 0.0f;
      px[c] = quantize8(v);
    }
    px[3] = quantize8(a);
  }
}

// Clone Stamp: the source pixel composited over at the brush coverage times its alpha.
void blend_clone_row(std::uint8_t *px, const float *p, const std::uint8_t *k, int n, float opacity,
                     const std::uint8_t *src) {
  for (int i = 0; i < n; ++i, px += 4, src += 4) {
    float m = 1.0f - p[i];
    float s = m * opacity;
    if (k) {
      s = s * unorm8(k[i]);
    }
    s = s * unorm8(src[3]);
    if (s == 0.0f) {
      continue;
    }
    float al = unorm8(px[3]);
    float a = s + al * (1.0f - s);
    for (int c = 0; c < 3; ++c) {
      float cl = unorm8(px[c]);
      float v = a > 0.0f ? (unorm8(src[c]) * s + cl * al * (1.0f - s)) / a : 0.0f;
      px[c] = quantize8(v);
    }
    px[3] = quantize8(a);
  }
}

// Dodge / Burn / Sponge on straight colour, alpha unchanged (the WGSL toneStroke).
void blend_tone_row(std::uint8_t *px, const float *p, const std::uint8_t *k, int n, float opacity, ToneTool tool,
                    ToneRange range) {
  for (int i = 0; i < n; ++i, px += 4) {
    float m = 1.0f - p[i];
    float s = m * opacity;
    if (k) {
      s = s * unorm8(k[i]);
    }
    if (s <= 0.0f || px[3] == 0) {
      continue;
    }
    float c[3] = {unorm8(px[0]), unorm8(px[1]), unorm8(px[2])};
    const float l = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
    if (tool == ToneTool::Dodge || tool == ToneTool::Burn) {
      float w = 4.0f * l * (1.0f - l);
      if (range == ToneRange::Shadows) {
        w = (1.0f - l) * (1.0f - l);
      } else if (range == ToneRange::Highlights) {
        w = l * l;
      }
      const float t = s * w;
      for (int ch = 0; ch < 3; ++ch) {
        c[ch] = tool == ToneTool::Dodge ? c[ch] + (1.0f - c[ch]) * t : c[ch] - c[ch] * t;
      }
    } else {
      const float g = tool == ToneTool::Saturate ? 1.0f + s : 1.0f - s;
      for (int ch = 0; ch < 3; ++ch) {
        c[ch] = std::clamp(l + (c[ch] - l) * g, 0.0f, 1.0f);
      }
    }
    for (int ch = 0; ch < 3; ++ch) {
      px[ch] = quantize8(c[ch]);
    }
  }
}

// One row of `source` from (x, y), transparent outside it.
void source_row(const Raster &source, int x, int y, int n, std::uint8_t *dst) {
  std::memset(dst, 0, static_cast<std::size_t>(n) * 4);
  if (y < 0 || y >= source.height()) {
    return;
  }
  for (int i = 0; i < n;) {
    const int sx = x + i;
    if (sx < 0) {
      const int skip = std::min(n - i, -sx);
      i += skip;
      continue;
    }
    if (sx >= source.width()) {
      break;
    }
    const int tx = sx / kTileSize;
    const int run = std::min(n - i, (tx + 1) * kTileSize - sx);
    if (const Tile *t = source.tile(tx, y / kTileSize)) {
      std::memcpy(dst + static_cast<std::size_t>(i) * 4,
                  t->px + static_cast<std::size_t>(y % kTileSize) * kTileStride +
                      static_cast<std::size_t>(sx - tx * kTileSize) * 4,
                  static_cast<std::size_t>(run) * 4);
    }
    i += run;
  }
}

// Blur / Sharpen source: the 5x5 binomial blur ((1 4 6 4 1) / 16 each way) of the
// layer before the stroke on premultiplied colour, edge pixels repeated, for the n
// pixels from (x, y); `out` gets n premultiplied RGBA floats in 0..1.
void focus_row(const Raster &source, int x, int y, int n, float *out) {
  static constexpr float kTaps[5] = {1.0f / 16.0f, 4.0f / 16.0f, 6.0f / 16.0f, 4.0f / 16.0f, 1.0f / 16.0f};
  const int w = source.width();
  const int h = source.height();
  const int lo = std::max(0, x - 2);
  const int hi = std::min(w, x + n + 2);
  const int span = n + 4;
  thread_local std::vector<std::uint8_t> raw;
  thread_local std::vector<float> pre;
  raw.resize(static_cast<std::size_t>(w > 0 ? hi - lo : 0) * 4 + 4);
  pre.resize(static_cast<std::size_t>(span) * 4);
  std::fill(out, out + static_cast<std::size_t>(n) * 4, 0.0f);
  for (int k = 0; k < 5; ++k) {
    const int yy = std::min(std::max(y + k - 2, 0), h - 1);
    source_row(source, lo, yy, hi - lo, raw.data());
    for (int i = 0; i < span; ++i) {
      const int sx = std::min(std::max(x - 2 + i, 0), w - 1) - lo;
      const std::uint8_t *s = raw.data() + static_cast<std::size_t>(sx) * 4;
      const float a = unorm8(s[3]);
      float *d = pre.data() + static_cast<std::size_t>(i) * 4;
      d[0] = unorm8(s[0]) * a;
      d[1] = unorm8(s[1]) * a;
      d[2] = unorm8(s[2]) * a;
      d[3] = a;
    }
    const float wy = kTaps[k];
    for (int i = 0; i < n; ++i) {
      const float *p = pre.data() + static_cast<std::size_t>(i) * 4;
      for (int c = 0; c < 4; ++c) {
        float v =
            p[c] * kTaps[0] + p[4 + c] * kTaps[1] + p[8 + c] * kTaps[2] + p[12 + c] * kTaps[3] + p[16 + c] * kTaps[4];
        out[static_cast<std::size_t>(i) * 4 + c] += v * wy;
      }
    }
  }
}

// Blur mixes the blurred colour in by the coverage; Sharpen mixes in o + (o - blur),
// clamped to a valid premultiplied colour.
void blend_focus_row(std::uint8_t *px, const float *p, const std::uint8_t *k, int n, float opacity, FocusTool tool,
                     const float *blurred) {
  for (int i = 0; i < n; ++i, px += 4) {
    float s = (1.0f - p[i]) * opacity;
    if (k) {
      s = s * unorm8(k[i]);
    }
    if (s == 0.0f) {
      continue;
    }
    const float a0 = unorm8(px[3]);
    const float o[4] = {unorm8(px[0]) * a0, unorm8(px[1]) * a0, unorm8(px[2]) * a0, a0};
    const float *b = blurred + static_cast<std::size_t>(i) * 4;
    float t[4];
    if (tool == FocusTool::Blur) {
      for (int c = 0; c < 4; ++c) {
        t[c] = b[c];
      }
    } else {
      t[3] = std::min(std::max(2.0f * o[3] - b[3], 0.0f), 1.0f);
      for (int c = 0; c < 3; ++c) {
        t[c] = std::min(std::max(2.0f * o[c] - b[c], 0.0f), t[3]);
      }
    }
    float r[4];
    for (int c = 0; c < 4; ++c) {
      r[c] = o[c] + (t[c] - o[c]) * s;
    }
    for (int c = 0; c < 3; ++c) {
      px[c] = quantize8(r[3] > 0.0f ? std::min(r[c] / r[3], 1.0f) : 0.0f);
    }
    px[3] = quantize8(r[3]);
  }
}

void blend_eraser_row(std::uint8_t *px, const float *p, const std::uint8_t *k, int n, float opacity) {
  for (int i = 0; i < n; ++i, px += 4) {
    float m = 1.0f - p[i];
    float s = m * opacity;
    if (k) {
      s = s * unorm8(k[i]);
    }
    if (s == 0.0f) {
      continue;
    }
    float al = unorm8(px[3]);
    px[3] = quantize8(al * (1.0f - s));
  }
}

void blend_mask_row(std::uint8_t *px, const float *p, const std::uint8_t *k, int n, float opacity, float grey) {
  for (int i = 0; i < n; ++i) {
    float m = 1.0f - p[i];
    float s = m * opacity;
    if (k) {
      s = s * unorm8(k[i]);
    }
    if (s == 0.0f) {
      continue;
    }
    px[i] = quantize8(mask_paint(unorm8(px[i]), grey, s));
  }
}

IRect tile_rect_of(const StrokeJob &job, int tx, int ty) {
  return intersect({tx * kTileSize, ty * kTileSize, kTileSize, kTileSize}, job.canvas);
}

void process_tile(StrokeJob &job, std::uint32_t tile_index) {
  const StrokeParams &params = *job.params;
  int tx = static_cast<int>(tile_index % static_cast<std::uint32_t>(job.tiles_x));
  int ty = static_cast<int>(tile_index / static_cast<std::uint32_t>(job.tiles_x));
  const MaskTile *mask = nullptr;
  if (job.mask) {
    mask = job.mask->tile(tx, ty);
    if (!mask) {
      return;
    }
    if (mask->uniform == 255) {
      mask = nullptr;
    }
  }
  const auto &list = job.bins[tile_index];
  IRect trect = intersect(tile_rect_of(job, tx, ty), job.region);
  IRect cover;
  for (std::uint32_t i : list) {
    cover = unite(cover, intersect(job.boxes[i], trect));
  }
  if (cover.empty()) {
    return;
  }
  thread_local std::vector<float> buffer(static_cast<std::size_t>(kTileSize) * kTileSize);
  const int ox = tx * kTileSize;
  const int oy = ty * kTileSize;
  float *base = buffer.data();
  for (int y = cover.y; y < cover.bottom(); ++y) {
    float *row = base + static_cast<std::size_t>(y - oy) * kTileSize + (cover.x - ox);
    std::fill(row, row + cover.w, 1.0f);
  }
  for (std::uint32_t i : list) {
    IRect b = intersect(job.boxes[i], trect);
    if (b.empty()) {
      continue;
    }
    float cx = params.dabs[static_cast<std::size_t>(i) * 2];
    float cy = params.dabs[static_cast<std::size_t>(i) * 2 + 1];
    const TipShape tip = tip_of(params);
    for (int y = b.y; y < b.bottom(); ++y) {
      float dy = (static_cast<float>(y) + 0.5f) - cy;
      float *row = base + static_cast<std::size_t>(y - oy) * kTileSize + (b.x - ox);
      dab_row(row, b.x, b.w, cx, dy, job.r, job.inner, job.den, params.flow, tip);
    }
  }
  bool any = false;
  for (int y = cover.y; y < cover.bottom() && !any; ++y) {
    const float *row = base + static_cast<std::size_t>(y - oy) * kTileSize + (cover.x - ox);
    const std::uint8_t *k = mask ? mask_row(*mask, cover.x - ox, y - oy) : nullptr;
    for (int x = 0; x < cover.w; ++x) {
      float s = (1.0f - row[x]) * params.opacity;
      if (k) {
        s = s * unorm8(k[x]);
      }
      if (s != 0.0f) {
        any = true;
        break;
      }
    }
  }
  if (!any) {
    return;
  }
  if (job.target_out) {
    auto tile = editable_mask_tile(*job.target_src, job.target_value, tx, ty);
    for (int y = cover.y; y < cover.bottom(); ++y) {
      const float *row = base + static_cast<std::size_t>(y - oy) * kTileSize + (cover.x - ox);
      std::uint8_t *px =
          tile->px + static_cast<std::size_t>(y - oy) * kTileSize + static_cast<std::size_t>(cover.x - ox);
      const std::uint8_t *k = mask ? mask_row(*mask, cover.x - ox, y - oy) : nullptr;
      blend_mask_row(px, row, k, cover.w, params.opacity, job.grey);
    }
    IRect r = tile_rect_of(job, tx, ty);
    job.target_out->set_tile(tx, ty,
                             finish_mask_tile(std::move(tile), {r.x - ox, r.y - oy, r.w, r.h}, job.target_value));
    return;
  }
  Raster &raster = *job.raster;
  Tile &tile = raster.writable(tx, ty);
  for (int y = cover.y; y < cover.bottom(); ++y) {
    const float *row = base + static_cast<std::size_t>(y - oy) * kTileSize + (cover.x - ox);
    std::uint8_t *px =
        tile.px + static_cast<std::size_t>(y - oy) * kTileStride + static_cast<std::size_t>(cover.x - ox) * 4;
    const std::uint8_t *k = mask ? mask_row(*mask, cover.x - ox, y - oy) : nullptr;
    if (params.eraser) {
      blend_eraser_row(px, row, k, cover.w, params.opacity);
    } else if (params.tone != ToneTool::None) {
      blend_tone_row(px, row, k, cover.w, params.opacity, params.tone, params.range);
    } else if (params.focus != FocusTool::None) {
      thread_local std::vector<float> blurred(static_cast<std::size_t>(kTileSize) * 4);
      focus_row(*job.source, cover.x, y, cover.w, blurred.data());
      blend_focus_row(px, row, k, cover.w, params.opacity, params.focus, blurred.data());
    } else if (job.source) {
      thread_local std::vector<std::uint8_t> src(static_cast<std::size_t>(kTileSize) * 4);
      source_row(*job.source, cover.x - params.clone_dx, y - params.clone_dy, cover.w, src.data());
      blend_clone_row(px, row, k, cover.w, params.opacity, src.data());
    } else {
      blend_brush_row(px, row, k, cover.w, params.opacity, job.color);
    }
  }
  raster.finish(tx, ty);
}

}

float brush_radius(float size) {
  float half = size / 2.0f;
  return half > 0.5f ? half : 0.5f;
}

float brush_inner(float radius, float hardness) {
  float edge = 1.0f - 1.0f / radius;
  float lo = edge > 0.0f ? edge : 0.0f;
  return hardness < lo ? hardness : lo;
}

float brush_falloff(float d, float inner) {
  if (d >= 1.0f) {
    return 0.0f;
  }
  if (d <= inner) {
    return 1.0f;
  }
  float t = (d - inner) / (1.0f - inner);
  return 1.0f - t * t * (3.0f - 2.0f * t);
}

IRect stroke_bounds(const StrokeParams &params, const IRect &canvas) {
  if (params.opacity == 0.0f || params.flow == 0.0f) {
    return {};
  }
  IRect region = stroke_region(params, canvas);
  double r = brush_radius(params.size);
  IRect out;
  for (std::size_t i = 0; i + 1 < params.dabs.size(); i += 2) {
    out = unite(out, dab_box(params.dabs[i], params.dabs[i + 1], r, region));
  }
  return out;
}

namespace {

IRect run_stroke(StrokeJob &job, const StrokeParams &params, std::size_t tile_count, ThreadPool &pool,
                 const Mask *mask) {
  if (params.opacity == 0.0f || params.flow == 0.0f || params.dabs.size() < 2) {
    return {};
  }
  job.params = &params;
  job.mask = mask;
  job.region = stroke_region(params, job.canvas);
  if (mask) {
    job.region = intersect(job.region, mask->bounds());
  }
  if (job.region.empty()) {
    return {};
  }
  job.r = brush_radius(params.size);
  job.inner = brush_inner(job.r, params.hardness);
  job.den = 1.0f - job.inner;
  for (int c = 0; c < 3; ++c) {
    job.color[c] = unorm8(params.color[static_cast<std::size_t>(c)]);
  }
  std::size_t dab_count = params.dabs.size() / 2;
  job.boxes.resize(dab_count);
  job.bins.resize(tile_count);
  IRect affected;
  for (std::size_t i = 0; i < dab_count; ++i) {
    IRect box = dab_box(params.dabs[i * 2], params.dabs[i * 2 + 1], job.r, job.region);
    job.boxes[i] = box;
    if (box.empty()) {
      continue;
    }
    affected = unite(affected, box);
    int tx0 = box.x / kTileSize;
    int ty0 = box.y / kTileSize;
    int tx1 = (box.right() - 1) / kTileSize;
    int ty1 = (box.bottom() - 1) / kTileSize;
    for (int ty = ty0; ty <= ty1; ++ty) {
      for (int tx = tx0; tx <= tx1; ++tx) {
        std::size_t t =
            static_cast<std::size_t>(ty) * static_cast<std::size_t>(job.tiles_x) + static_cast<std::size_t>(tx);
        if (job.bins[t].empty()) {
          job.touched.push_back(static_cast<std::uint32_t>(t));
        }
        job.bins[t].push_back(static_cast<std::uint32_t>(i));
      }
    }
  }
  std::vector<std::pair<std::int64_t, std::uint32_t>> order;
  for (std::uint32_t t : job.touched) {
    int tx = static_cast<int>(t % static_cast<std::uint32_t>(job.tiles_x));
    int ty = static_cast<int>(t / static_cast<std::uint32_t>(job.tiles_x));
    IRect trect = intersect(tile_rect_of(job, tx, ty), job.region);
    std::int64_t cost = 0;
    for (std::uint32_t i : job.bins[t]) {
      IRect bb = intersect(job.boxes[i], trect);
      cost += static_cast<std::int64_t>(bb.w) * bb.h;
    }
    order.emplace_back(-cost, t);
  }
  std::sort(order.begin(), order.end());
  pool.parallel_for(order.size(), [&](std::size_t k) { process_tile(job, order[k].second); });
  return affected;
}

}

namespace {

// Healing Brush (protocol §5): over the stroke's box plus a one-pixel ring, d = target -
// source is kept outside the stroke and made harmonic inside it (red-black SOR), so the
// source's texture takes the target's colours at the stroke's edge; f = source + d is
// mixed in by the brush coverage.
IRect apply_heal(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask) {
  const IRect canvas = raster.canvas();
  const IRect box = stroke_bounds(params, canvas);
  if (box.empty()) {
    return {};
  }
  const IRect work = intersect({box.x - 1, box.y - 1, box.w + 2, box.h + 2}, canvas);
  const int w = work.w;
  const int h = work.h;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  // Coverage, as the brush computes it.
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
  // Target and source (the layer before the stroke, at the offset; transparent outside).
  const Raster before = raster;
  std::vector<std::uint8_t> tgt(n * 4);
  std::vector<std::uint8_t> src(n * 4);
  for (int y = 0; y < h; ++y) {
    source_row(before, work.x, work.y + y, w,
               tgt.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4);
    source_row(before, work.x - params.clone_dx, work.y + y - params.clone_dy, w,
               src.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4);
  }
  std::vector<float> d(n * 3);
  for (std::size_t i = 0; i < n; ++i) {
    for (int c = 0; c < 3; ++c) {
      d[i * 3 + c] = s[i] > 0.0f ? 0.0f : unorm8(tgt[i * 4 + c]) - unorm8(src[i * 4 + c]);
    }
  }
  // Inside pixels start from the mean of the boundary differences, then relax.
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
  const float omega = 1.9f;
  for (int iter = 0; iter < 4000; ++iter) {
    std::vector<float> worst(static_cast<std::size_t>(h), 0.0f);
    for (int colour = 0; colour < 2; ++colour) {
      pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t yy) {
        const int y = static_cast<int>(yy);
        for (int x = (y + colour) % 2; x < w; x += 2) {
          const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
          if (s[i] <= 0.0f || x == 0 || y == 0 || x == w - 1 || y == h - 1) {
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
  // Mix the healed colours in by coverage; alpha follows the source like the clone.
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

}

namespace {

// Spot Healing (Photoshop's Proximity Match): of the 8 directions at 1.5 x the brush
// size from the stroke, the offset whose shifted ring (the box's one-pixel border)
// best matches the target's ring, with the shifted box inside the canvas.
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

}

namespace {

// Smudge (protocol §5). Each dab owns the pixels of its box from (floor(cx) - R,
// floor(cy) - R), R = ceil(r) + 1; a buffer of the same size (premultiplied floats)
// is indexed by the offset in the box. Per dab and pixel inside the canvas and the
// stroke's clip: accum = accum * S + c * (1 - S) with c the current pixel, then the
// pixel becomes c + (accum - c) * coverage, quantized to 8-bit straight alpha. The
// buffer starts as the first dab's pixels inside that region (zero elsewhere), or as
// `color` with Finger Painting.
IRect apply_smudge(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask) {
  const std::size_t count = params.dabs.size() / 2;
  if (count == 0 || params.flow == 0.0f) {
    return {};
  }
  const IRect canvas = raster.canvas();
  IRect region = stroke_region(params, canvas);
  if (mask) {
    region = intersect(region, mask->bounds());
  }
  const float r = brush_radius(params.size);
  const float inner = brush_inner(r, params.hardness);
  const int R = static_cast<int>(std::ceil(r)) + 1;
  const int D = 2 * R + 1;
  const float strength = params.opacity;
  std::vector<float> accum(static_cast<std::size_t>(D) * D * 4, 0.0f);
  auto origin = [&](std::size_t i) {
    return std::make_pair(static_cast<int>(std::floor(params.dabs[i * 2])) - R,
                          static_cast<int>(std::floor(params.dabs[i * 2 + 1])) - R);
  };
  auto pixel = [&](int x, int y) -> const std::uint8_t * {
    const Tile *t = raster.tile(x / kTileSize, y / kTileSize);
    return t ? t->px + static_cast<std::size_t>(y % kTileSize) * kTileStride +
                   static_cast<std::size_t>(x % kTileSize) * 4
             : nullptr;
  };
  {
    const auto [ox, oy] = origin(0);
    for (int v = 0; v < D; ++v) {
      for (int u = 0; u < D; ++u) {
        float *a = accum.data() + (static_cast<std::size_t>(v) * D + u) * 4;
        if (params.finger) {
          a[0] = unorm8(params.color[0]);
          a[1] = unorm8(params.color[1]);
          a[2] = unorm8(params.color[2]);
          a[3] = 1.0f;
          continue;
        }
        const int x = ox + u;
        const int y = oy + v;
        const bool inside = x >= region.x && y >= region.y && x < region.right() && y < region.bottom();
        const std::uint8_t *p = inside ? pixel(x, y) : nullptr;
        if (p) {
          const float al = unorm8(p[3]);
          a[0] = unorm8(p[0]) * al;
          a[1] = unorm8(p[1]) * al;
          a[2] = unorm8(p[2]) * al;
          a[3] = al;
        }
      }
    }
  }
  IRect affected;
  std::vector<std::uint8_t> touched(static_cast<std::size_t>(raster.tile_count()), 0);
  std::vector<Tile *> tiles;
  for (std::size_t i = 0; i < count; ++i) {
    const float cx = params.dabs[i * 2];
    const float cy = params.dabs[i * 2 + 1];
    const std::pair<int, int> o0 = origin(i);
    const int ox = o0.first;
    const int oy = o0.second;
    const IRect box = intersect({ox, oy, D, D}, region);
    if (box.empty()) {
      continue;
    }
    affected = unite(affected, box);
    // Claim the box's tiles first; rows then run in parallel (each pixel owns its own
    // buffer entry), and tiles are finished once at the end.
    const int tx0 = box.x / kTileSize;
    const int ty0 = box.y / kTileSize;
    const int tw = (box.right() - 1) / kTileSize - tx0 + 1;
    const int th = (box.bottom() - 1) / kTileSize - ty0 + 1;
    tiles.assign(static_cast<std::size_t>(tw) * th, nullptr);
    for (int ty = 0; ty < th; ++ty) {
      for (int tx = 0; tx < tw; ++tx) {
        tiles[static_cast<std::size_t>(ty) * tw + tx] = &raster.writable(tx0 + tx, ty0 + ty);
        touched[static_cast<std::size_t>(ty0 + ty) * raster.tiles_x() + (tx0 + tx)] = 1;
      }
    }
    auto run_row = [&](int y) {
      const float dy = (static_cast<float>(y) + 0.5f) - cy;
      const int ty = y / kTileSize;
      for (int x = box.x; x < box.right();) {
        const int tx = x / kTileSize;
        const int end = std::min(box.right(), (tx + 1) * kTileSize);
        Tile &tile = *tiles[static_cast<std::size_t>(ty - ty0) * tw + (tx - tx0)];
        std::uint8_t *px = tile.px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride +
                           static_cast<std::size_t>(x - tx * kTileSize) * 4;
        for (; x < end; ++x, px += 4) {
          float *a = accum.data() + (static_cast<std::size_t>(y - oy) * D + (x - ox)) * 4;
          const float al = unorm8(px[3]);
          const float c[4] = {unorm8(px[0]) * al, unorm8(px[1]) * al, unorm8(px[2]) * al, al};
          for (int k = 0; k < 4; ++k) {
            a[k] = a[k] * strength + c[k] * (1.0f - strength);
          }
          const float dx = (static_cast<float>(x) + 0.5f) - cx;
          float cov = brush_falloff(std::sqrt(dx * dx + dy * dy) / r, inner) * params.flow;
          if (mask) {
            cov = cov * unorm8(mask->at(x, y));
          }
          if (cov <= 0.0f) {
            continue;
          }
          float o[4];
          for (int k = 0; k < 4; ++k) {
            o[k] = c[k] + (a[k] - c[k]) * cov;
          }
          for (int k = 0; k < 3; ++k) {
            px[k] = quantize8(o[3] > 0.0f ? std::min(o[k] / o[3], 1.0f) : 0.0f);
          }
          px[3] = quantize8(o[3]);
        }
      }
    };
    constexpr int kRows = 4;
    if (static_cast<std::int64_t>(box.w) * box.h >= 4096) {
      const int chunks = (box.h + kRows - 1) / kRows;
      pool.parallel_for(static_cast<std::size_t>(chunks), [&](std::size_t c) {
        const int y0 = box.y + static_cast<int>(c) * kRows;
        for (int y = y0; y < std::min(box.bottom(), y0 + kRows); ++y) {
          run_row(y);
        }
      });
    } else {
      for (int y = box.y; y < box.bottom(); ++y) {
        run_row(y);
      }
    }
  }
  for (int ty = 0; ty < raster.tiles_y(); ++ty) {
    for (int tx = 0; tx < raster.tiles_x(); ++tx) {
      if (touched[static_cast<std::size_t>(ty) * raster.tiles_x() + tx]) {
        raster.finish(tx, ty);
      }
    }
  }
  return affected;
}

}

IRect apply_stroke(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask) {
  if (params.smudge) {
    return apply_smudge(raster, params, pool, mask);
  }
  if (params.spot) {
    StrokeParams p = params;
    const std::pair<int, int> off = spot_source(raster, params);
    p.clone_dx = off.first;
    p.clone_dy = off.second;
    return apply_heal(raster, p, pool, mask);
  }
  if (params.heal) {
    return apply_heal(raster, params, pool, mask);
  }
  StrokeJob job;
  job.raster = &raster;
  const bool needs_source = (params.clone || params.focus != FocusTool::None) && !params.source;
  const Raster before = needs_source ? raster : Raster();
  if (needs_source) {
    job.source = &before;
  }
  if (params.source) {
    job.source = params.source;
  }
  job.tiles_x = raster.tiles_x();
  job.canvas = raster.canvas();
  return run_stroke(job, params, raster.tile_count(), pool, mask);
}

IRect apply_stroke_mask(LayerMask &target, const StrokeParams &params, ThreadPool &pool, const Mask *mask) {
  const Mask &src = *target.grid;
  Mask next = src;
  StrokeJob job;
  job.target_src = &src;
  job.target_out = &next;
  job.target_value = target.value;
  job.grey = mask_grey(params.color[0], params.color[1], params.color[2]);
  job.tiles_x = src.tiles_x();
  job.canvas = src.canvas();
  IRect out = run_stroke(job, params, src.tile_count(), pool, mask);
  target.grid = std::make_shared<const Mask>(std::move(next));
  return out;
}

}
