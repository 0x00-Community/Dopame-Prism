#include "editor/operators/paint/brush.hpp"

#include "editor/base/color_math.hpp"
#include "editor/base/scratch.hpp"
#include "editor/base/tile_grid.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "brush_internal.hpp"

namespace editor {

using namespace brush_internal;

namespace {

bool painted_normally(const StrokeParams &params) {
  return params.blend == BlendMode::Normal && !params.behind && !params.clear;
}

void paint_pixel(std::uint8_t *px, float s, const float *color, const StrokeParams &params, int x, int y) {
  const float ab = unorm8(px[3]);
  if (params.clear) {
    px[3] = quantize8(ab * (1.0f - s));
    return;
  }
  if (params.behind) {
    const float a = ab + s * (1.0f - ab);
    for (int c = 0; c < 3; ++c) {
      const float v = a > 0.0f ? (unorm8(px[c]) * ab + color[c] * s * (1.0f - ab)) / a : 0.0f;
      px[c] = quantize8(v);
    }
    px[3] = quantize8(a);
    return;
  }
  float rgb[3] = {unorm8(px[0]), unorm8(px[1]), unorm8(px[2])};
  float a = ab;
  composite_pixel(params.blend, rgb, a, color, s, 1.0f, x, y);
  px[0] = quantize8(rgb[0]);
  px[1] = quantize8(rgb[1]);
  px[2] = quantize8(rgb[2]);
  px[3] = quantize8(a);
}

void blend_brush_row(std::uint8_t *px, const float *p, const std::uint8_t *k, int n, float opacity,
                     const float *color, const StrokeParams &params, int x0, int y) {
  if (!painted_normally(params)) {
    for (int i = 0; i < n; ++i, px += 4) {
      const float s = (1.0f - p[i]) * opacity * (k ? unorm8(k[i]) : 1.0f);
      if (s != 0.0f) {
        paint_pixel(px, s, color, params, x0 + i, y);
      }
    }
    return;
  }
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

void blend_tip_color_row(std::uint8_t *px, const float *p, const std::uint8_t *k, int n, float opacity,
                         const float *colors, const StrokeParams &params, int x0, int y) {
  if (!painted_normally(params)) {
    for (int i = 0; i < n; ++i, px += 4) {
      const float s = (1.0f - p[i]) * opacity * (k ? unorm8(k[i]) : 1.0f);
      if (s != 0.0f) {
        paint_pixel(px, s, colors + static_cast<std::size_t>(i) * 3, params, x0 + i, y);
      }
    }
    return;
  }
  for (int i = 0; i < n; ++i, px += 4) {
    float s = (1.0f - p[i]) * opacity;
    if (k) {
      s = s * unorm8(k[i]);
    }
    if (s == 0.0f) {
      continue;
    }
    const float *color = colors + static_cast<std::size_t>(i) * 3;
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
    const float l = luma601(c[0], c[1], c[2]);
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

void focus_row(const Raster &source, int x, int y, int n, float *out) {
  static constexpr float kTaps[5] = {1.0f / 16.0f, 4.0f / 16.0f, 6.0f / 16.0f, 4.0f / 16.0f, 1.0f / 16.0f};
  const int w = source.width();
  const int h = source.height();
  const int lo = std::max(0, x - 2);
  const int hi = std::min(w, x + n + 2);
  const int span = n + 4;
  thread_local ScratchBuffer<std::uint8_t> raw_buffer;
  ScratchLease<std::uint8_t> raw(raw_buffer);
  thread_local ScratchBuffer<float> pre_buffer;
  ScratchLease<float> pre(pre_buffer);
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

void blend_focus_row(std::uint8_t *px, const float *p, const std::uint8_t *k, int n, float opacity, FocusTool tool,
                     const float *blurred, bool protect) {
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
        float hp = o[c] - b[c];
        if (protect) {
          hp = hp / (1.0f + 4.0f * std::fabs(hp));
        }
        t[c] = std::min(std::max(o[c] + hp, 0.0f), t[3]);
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
  thread_local ScratchBuffer<float> buffer_buffer;
  ScratchLease<float> buffer(buffer_buffer, static_cast<std::size_t>(kTileSize) * kTileSize);
  const int ox = tx * kTileSize;
  const int oy = ty * kTileSize;
  float *base = buffer.data();
  for (int y = cover.y; y < cover.bottom(); ++y) {
    float *row = base + static_cast<std::size_t>(y - oy) * kTileSize + (cover.x - ox);
    std::fill(row, row + cover.w, 1.0f);
  }
  const bool tinted = !params.dab_colors.empty();
  thread_local ScratchBuffer<float> colors_buffer;
  ScratchLease<float> colors(colors_buffer, static_cast<std::size_t>(kTileSize) * kTileSize * 3);
  thread_local ScratchBuffer<float> before_buffer;
  ScratchLease<float> before(before_buffer, static_cast<std::size_t>(kTileSize));
  for (std::uint32_t i : list) {
    IRect b = intersect(job.boxes[i], trect);
    if (b.empty()) {
      continue;
    }
    float cx = params.dabs[static_cast<std::size_t>(i) * 2];
    float cy = params.dabs[static_cast<std::size_t>(i) * 2 + 1];
    float r = job.r;
    float inner = job.inner;
    float den = job.den;
    float flow = params.flow;
    TipShape tip = tip_of(params);
    const float lo = params.opacities.empty() ? 0.0f : 1.0f - params.opacities[i];
    if (!params.shapes.empty()) {
      const float *s = params.shapes.data() + static_cast<std::size_t>(i) * 4;
      r = std::max(job.r * s[0], 0.5f);
      inner = params.aliased ? 1.0f : brush_inner(r, params.hardness);
      den = params.aliased ? 1.0f : 1.0f - inner;
      flow = params.flow * s[1];
      tip = tip_with(params.angle + s[2], params.roundness * s[3]);
    }
    for (int y = b.y; y < b.bottom(); ++y) {
      float dy = (static_cast<float>(y) + 0.5f) - cy;
      float *row = base + static_cast<std::size_t>(y - oy) * kTileSize + (b.x - ox);
      if (tinted) {
        std::copy(row, row + b.w, before.begin());
      }
      if (params.tip.empty()) {
        const bool shaped = !params.texture.empty() || params.noise;
        dab_row(row, b.x, b.w, cx, dy, r, inner, den, flow, tip, lo, shaped ? &params : nullptr, y);
      } else {
        dab_row_tip(row, b.x, b.w, cx, dy, r, flow, tip, params, lo, y);
      }
      if (tinted) {
        const float *col = params.dab_colors.data() + static_cast<std::size_t>(i) * 3;
        float *crow = colors.data() + (static_cast<std::size_t>(y - oy) * kTileSize + (b.x - ox)) * 3;
        for (int x = 0; x < b.w; ++x) {
          const float k0 = before[static_cast<std::size_t>(x)];
          const float k1 = row[x];
          if (!(k1 < k0)) {
            continue;
          }
          const float te = (k0 - k1) / k0;
          const float co = 1.0f - k0;
          const float cn = 1.0f - k1;
          float *c = crow + static_cast<std::size_t>(x) * 3;
          for (int ch = 0; ch < 3; ++ch) {
            c[ch] = (col[ch] * te + c[ch] * co * (1.0f - te)) / cn;
          }
        }
      }
    }
  }
  if (params.has_dual) {
    thread_local ScratchBuffer<float> dual_buffer_buffer;
    ScratchLease<float> dual_buffer(dual_buffer_buffer, static_cast<std::size_t>(kTileSize) * kTileSize);
    float *dbase = dual_buffer.data();
    for (int y = cover.y; y < cover.bottom(); ++y) {
      float *row = dbase + static_cast<std::size_t>(y - oy) * kTileSize + (cover.x - ox);
      std::fill(row, row + cover.w, 1.0f);
    }
    const TipShape round = tip_with(0.0f, 1.0f);
    for (std::size_t j = 0; j < job.dual_boxes.size(); ++j) {
      IRect b = intersect(job.dual_boxes[j], cover);
      if (b.empty()) {
        continue;
      }
      const float cx = params.dual.dabs[j * 2];
      const float cy = params.dual.dabs[j * 2 + 1];
      for (int y = b.y; y < b.bottom(); ++y) {
        const float dy = (static_cast<float>(y) + 0.5f) - cy;
        float *row = dbase + static_cast<std::size_t>(y - oy) * kTileSize + (b.x - ox);
        if (params.dual.tip.empty()) {
          dab_row(row, b.x, b.w, cx, dy, job.dual_r, job.dual_inner, job.dual_den, 1.0f, round, 0.0f, nullptr, y);
        } else {
          dab_row_tip(row, b.x, b.w, cx, dy, job.dual_r, 1.0f, round, job.dual_tip, 0.0f, y);
        }
      }
    }
    for (int y = cover.y; y < cover.bottom(); ++y) {
      float *row = base + static_cast<std::size_t>(y - oy) * kTileSize + (cover.x - ox);
      const float *drow = dbase + static_cast<std::size_t>(y - oy) * kTileSize + (cover.x - ox);
      for (int x = 0; x < cover.w; ++x) {
        row[x] = 1.0f - dual_combine(params.dual.mode, 1.0f - row[x], 1.0f - drow[x]);
      }
    }
  }
  if (!params.texture.empty() && !params.tex_each) {
    for (int y = cover.y; y < cover.bottom(); ++y) {
      float *row = base + static_cast<std::size_t>(y - oy) * kTileSize + (cover.x - ox);
      for (int x = 0; x < cover.w; ++x) {
        row[x] = 1.0f - texture_at(params, 1.0f - row[x], cover.x + x, y);
      }
    }
  }
  if (params.wet_edges) {
    for (int y = cover.y; y < cover.bottom(); ++y) {
      float *row = base + static_cast<std::size_t>(y - oy) * kTileSize + (cover.x - ox);
      for (int x = 0; x < cover.w; ++x) {
        row[x] = 1.0f - wet_edge(1.0f - row[x]);
      }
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
      thread_local ScratchBuffer<float> blurred_buffer;
      ScratchLease<float> blurred(blurred_buffer, static_cast<std::size_t>(kTileSize) * 4);
      focus_row(*job.source, cover.x, y, cover.w, blurred.data());
      blend_focus_row(px, row, k, cover.w, params.opacity, params.focus, blurred.data(), params.protect_detail);
    } else if (job.source) {
      thread_local ScratchBuffer<std::uint8_t> src_buffer;
      ScratchLease<std::uint8_t> src(src_buffer, static_cast<std::size_t>(kTileSize) * 4);
      clone_row(*job.source, params, cover.x, y, cover.w, src.data());
      blend_clone_row(px, row, k, cover.w, params.opacity, src.data());
    } else if (tinted) {
      blend_tip_color_row(px, row, k, cover.w, params.opacity,
                          colors.data() + (static_cast<std::size_t>(y - oy) * kTileSize + (cover.x - ox)) * 3, params,
                          cover.x, y);
    } else {
      blend_brush_row(px, row, k, cover.w, params.opacity, job.color, params, cover.x, y);
    }
  }
  raster.finish(tx, ty);
}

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
  job.inner = params.aliased ? 1.0f : brush_inner(job.r, params.hardness);
  job.den = params.aliased ? 1.0f : 1.0f - job.inner;
  for (int c = 0; c < 3; ++c) {
    job.color[c] = unorm8(params.color[static_cast<std::size_t>(c)]);
  }
  if (params.has_dual) {
    job.dual_r = brush_radius(params.dual.size);
    job.dual_inner = brush_inner(job.dual_r, params.dual.hardness);
    job.dual_den = 1.0f - job.dual_inner;
    job.dual_tip.tip = params.dual.tip;
    job.dual_tip.tip_w = params.dual.tip_w;
    job.dual_tip.tip_h = params.dual.tip_h;
    const double reach = params.dual.tip.empty() ? job.dual_r : job.dual_r * kTipReach;
    job.dual_boxes.resize(params.dual.dabs.size() / 2);
    for (std::size_t j = 0; j < job.dual_boxes.size(); ++j) {
      job.dual_boxes[j] = dab_box(params.dual.dabs[j * 2], params.dual.dabs[j * 2 + 1], reach, job.region);
    }
  }
  std::size_t dab_count = params.dabs.size() / 2;
  job.boxes.resize(dab_count);
  job.bins.resize(tile_count);
  IRect affected;
  for (std::size_t i = 0; i < dab_count; ++i) {
    IRect box = dab_box(params.dabs[i * 2], params.dabs[i * 2 + 1], params.tip.empty() ? job.r : job.r * kTipReach,
                        job.region);
    job.boxes[i] = box;
    if (box.empty()) {
      continue;
    }
    affected = unite(affected, box);
    for_each_tile(tile_range(box), [&](int tx, int ty) {
      std::size_t t =
          static_cast<std::size_t>(ty) * static_cast<std::size_t>(job.tiles_x) + static_cast<std::size_t>(tx);
      if (job.bins[t].empty()) {
        job.touched.push_back(static_cast<std::uint32_t>(t));
      }
      job.bins[t].push_back(static_cast<std::uint32_t>(i));
    });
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

float wet_edge(float coverage) {
  const float m = std::clamp(coverage, 0.0f, 1.0f);
  return m * (2.0f - 1.5f * m);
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
  double r = brush_radius(params.size) * (params.tip.empty() ? 1.0f : kTipReach);
  IRect out;
  for (std::size_t i = 0; i + 1 < params.dabs.size(); i += 2) {
    out = unite(out, dab_box(params.dabs[i], params.dabs[i + 1], r, region));
  }
  return out;
}

IRect apply_stroke(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask) {
  if (params.smudge) {
    return apply_smudge(raster, params, pool, mask);
  }
  if (params.spot) {
    return apply_spot(raster, params, pool, mask);
  }
  if (params.heal) {
    return apply_heal(raster, params, pool, mask);
  }
  if (params.replace) {
    return apply_color_replace(raster, params, pool, mask);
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
