#include "op_context.hpp"

#include "editor/adjust.hpp"
#include "editor/adjust_args.hpp"
#include "editor/args.hpp"
#include "editor/brush.hpp"
#include "editor/filter.hpp"
#include "editor/flood.hpp"
#include "editor/gradient.hpp"
#include "editor/layer_mask.hpp"
#include "editor/mask_lut.hpp"
#include "editor/move_pixels.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/selection_modify.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace editor {

namespace ops {

namespace {

float unit_float(const Json &args, const char *key, double fallback, bool required) {
  return static_cast<float>(get_unit(args, key, fallback, required));
}

bool parse_clip(const Json &args, const IRect &canvas, IRect &out) {
  if (!has_field(args, "clip")) {
    return false;
  }
  const Json &clip = args["clip"];
  if (!clip.is_object()) {
    fail(StatusCode::InvalidArgument, "clip must be an object or null");
  }
  double x = get_number(clip, "x");
  double y = get_number(clip, "y");
  double w = get_number(clip, "w");
  double h = get_number(clip, "h");
  if (w < 0.0 || h < 0.0) {
    fail(StatusCode::InvalidArgument, "clip: w and h must be >= 0");
  }
  double lim = static_cast<double>(kMaxCanvas) * 4.0;
  auto edge = [&](double v) { return std::clamp(std::ceil(v - 0.5), -lim, lim); };
  double x0 = edge(x);
  double y0 = edge(y);
  double x1 = edge(x + w);
  double y1 = edge(y + h);
  out = clip_rect64(static_cast<std::int64_t>(x0), static_cast<std::int64_t>(y0), static_cast<std::int64_t>(x1 - x0),
                    static_cast<std::int64_t>(y1 - y0), canvas);
  return true;
}

StrokeParams parse_stroke(const Json &args, const IRect &canvas) {
  StrokeParams p;
  std::string tool = get_string(args, "tool");
  if (tool == "eraser") {
    p.eraser = true;
  } else if (tool == "clone" || tool == "heal") {
    // Clone Stamp (protocol §5.2): `source` is the offset from the painted pixel back
    // to the pixel it copies.
    const Json &source = require_object(args, "source");
    p.clone = true;
    p.heal = tool == "heal";
    p.clone_dx = static_cast<int>(get_int_in(source, "dx", -kMaxCanvas, kMaxCanvas));
    p.clone_dy = static_cast<int>(get_int_in(source, "dy", -kMaxCanvas, kMaxCanvas));
  } else if (tool == "spot_heal") {
    // Spot Healing Brush: the worker picks the source (protocol §5).
    p.clone = true;
    p.heal = true;
    p.spot = true;
  } else if (tool == "dodge" || tool == "burn") {
    // Dodge / Burn (protocol §5): `opacity` is the exposure, `range` the tones it hits.
    p.tone = tool == "dodge" ? ToneTool::Dodge : ToneTool::Burn;
    const std::string range = get_string_or(args, "range", "midtones");
    if (range == "shadows") {
      p.range = ToneRange::Shadows;
    } else if (range == "highlights") {
      p.range = ToneRange::Highlights;
    } else if (range != "midtones") {
      fail(StatusCode::InvalidArgument, "range must be \"shadows\", \"midtones\" or \"highlights\"");
    }
  } else if (tool == "sponge") {
    const std::string mode = get_string_or(args, "mode", "desaturate");
    if (mode != "saturate" && mode != "desaturate") {
      fail(StatusCode::InvalidArgument, "mode must be \"saturate\" or \"desaturate\"");
    }
    p.tone = mode == "saturate" ? ToneTool::Saturate : ToneTool::Desaturate;
  } else if (tool == "history") {
    // History Brush (protocol §5): the source is resolved by the op.
    p.clone = true;
  } else if (tool == "smudge") {
    // Smudge (protocol §5): `opacity` is the strength; `finger` paints `color` first.
    p.smudge = true;
    p.finger = get_bool_or(args, "finger", false);
  } else if (tool == "blur" || tool == "sharpen") {
    // Blur / Sharpen (protocol §5): `opacity` is the strength.
    p.focus = tool == "blur" ? FocusTool::Blur : FocusTool::Sharpen;
  } else if (tool != "brush") {
    fail(StatusCode::InvalidArgument,
         "tool must be \"brush\", \"eraser\", \"clone\", \"heal\", \"spot_heal\", "
         "\"dodge\", \"burn\", \"sponge\", \"blur\", \"sharpen\", \"smudge\" or \"history\"");
  }
  if ((!p.eraser && !p.clone && p.tone == ToneTool::None && p.focus == FocusTool::None && !p.smudge) || p.finger ||
      has_field(args, "color")) {
    Rgba8 color = parse_color(require_field(args, "color"), 3, "color");
    p.color = {{color[0], color[1], color[2]}};
  }
  double size = get_number(args, "size");
  if (size <= 0.0 || size > 65536.0) {
    fail(StatusCode::InvalidArgument, "size must be in (0, 65536]");
  }
  p.size = static_cast<float>(size);
  p.hardness = unit_float(args, "hardness", 1.0, false);
  if (has_field(args, "angle")) {
    const double a = get_number(args, "angle");
    if (!(a >= -360.0 && a <= 360.0)) {
      fail(StatusCode::InvalidArgument, "angle must be between -360 and 360");
    }
    p.angle = static_cast<float>(a);
  }
  if (has_field(args, "roundness")) {
    const double r = get_number(args, "roundness");
    if (!(r >= 0.01 && r <= 1.0)) {
      fail(StatusCode::InvalidArgument, "roundness must be between 0.01 and 1");
    }
    p.roundness = static_cast<float>(r);
  }
  p.opacity = unit_float(args, "opacity", 1.0, false);
  p.flow = unit_float(args, "flow", 1.0, false);
  p.has_clip = parse_clip(args, canvas, p.clip);
  const Json &dabs = require_field(args, "dabs");
  if (!dabs.is_array() || dabs.size() % 2 != 0) {
    fail(StatusCode::InvalidArgument, "dabs must be a flat array [x0, y0, x1, y1, ...]");
  }
  p.dabs.resize(dabs.size());
  for (std::size_t i = 0; i < dabs.size(); ++i) {
    const Json &v = dabs[i];
    if (!v.is_number()) {
      fail(StatusCode::InvalidArgument, "dabs must contain numbers");
    }
    double d = v.get<double>();
    if (!std::isfinite(d) || std::fabs(d) > 1.0e7) {
      fail(StatusCode::InvalidArgument, "dab coordinates must be finite and within +-1e7");
    }
    p.dabs[i] = static_cast<float>(d);
  }
  return p;
}

void op_stroke_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  AlphaChannel *alpha = alpha_target(c, args);
  bool on_mask = !alpha && mask_channel(args);
  StrokeParams params = parse_stroke(args, canvas_of(c.state));
  Layer &layer = c.state.layers[idx];
  if (get_string(args, "tool") == "history") {
    const DocState &then = history_state(c.doc, get_int(args, "source_step"));
    const int at = find_layer(then, layer.id);
    if (at < 0) {
      fail(StatusCode::InvalidArgument,
           "Could not use the history brush because the history state does not contain a corresponding layer.");
    }
    if (canvas_changed(then, c.state)) {
      fail(StatusCode::InvalidArgument,
           "Could not use the history brush because the canvas size of the history state is different.");
    }
    params.source = &then.layers[static_cast<std::size_t>(at)].raster;
  }
  if ((params.clone || params.tone != ToneTool::None || params.focus != FocusTool::None || params.smudge) &&
      (alpha || on_mask)) {
    fail(StatusCode::Unsupported, "this tool paints layer pixels only");
  }
  if (alpha) {
    if (params.eraser && !has_field(args, "color")) {
      fail(StatusCode::InvalidArgument, "color is required for the eraser on a channel");
    }
    add_channel_rect(c, alpha->id, apply_stroke_mask(alpha->mask, params, c.pool, selection_of(c.state)));
    return;
  }
  if (on_mask) {
    LayerMask &mask = mask_for(c, idx);
    if (params.eraser && !has_field(args, "color")) {
      fail(StatusCode::InvalidArgument, "color is required for the eraser on the mask");
    }
    add_mask_rect(c, layer.id, apply_stroke_mask(mask, params, c.pool, selection_of(c.state)));
    return;
  }
  require_paintable(c, idx);
  if (params.eraser && layer_locked(c, idx, kLockTransparent)) {
    fail(StatusCode::InvalidArgument, "the layer's transparent pixels are locked");
  }
  const IRect rect = with_alpha_lock(c, idx, AlphaLock::Mode::Paint,
                                     [&] { return apply_stroke(layer.raster, params, c.pool, selection_of(c.state)); });
  add_rect(c, layer.id, rect);
}

void op_fill_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  AlphaChannel *alpha = alpha_target(c, args);
  bool on_mask = !alpha && mask_channel(args);
  Rgba8 color = parse_color(require_field(args, "color"), 4, "color");
  IRect rect = has_field(args, "rect") ? parse_rect(args["rect"], canvas_of(c.state), "rect") : canvas_of(c.state);
  Layer &layer = c.state.layers[idx];
  if (alpha) {
    if (color[3] == 0) {
      add_channel_rect(c, alpha->id, {});
      return;
    }
    const Mask *selection = selection_of(c.state);
    bool whole = !selection && rect == canvas_of(c.state);
    add_channel_rect(c, alpha->id, apply_mask_lut(alpha->mask, rect, fill_mask_lut(color), selection, whole, c.pool));
    return;
  }
  if (on_mask) {
    LayerMask &mask = mask_for(c, idx);
    if (color[3] == 0) {
      add_mask_rect(c, layer.id, {});
      return;
    }
    const Mask *selection = selection_of(c.state);
    bool whole = !selection && rect == canvas_of(c.state);
    add_mask_rect(c, layer.id, apply_mask_lut(mask, rect, fill_mask_lut(color), selection, whole, c.pool));
    return;
  }
  require_paintable(c, idx);
  const IRect filled = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    return fill_over(layer.raster, rect, color, c.pool, selection_of(c.state));
  });
  add_rect(c, layer.id, filled);
}

void op_fill_flood(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_paintable(c, idx);
  const IRect canvas = canvas_of(c.state);
  FloodParams p;
  std::int64_t x = get_int(args, "x");
  std::int64_t y = get_int(args, "y");
  if (x < 0 || y < 0 || x >= canvas.w || y >= canvas.h) {
    fail(StatusCode::InvalidArgument, "seed (x, y) lies outside the canvas");
  }
  p.x = static_cast<int>(x);
  p.y = static_cast<int>(y);
  p.color = parse_color(require_field(args, "color"), 4, "color");
  p.tolerance = static_cast<int>(has_field(args, "tolerance") ? get_int_in(args, "tolerance", 0, 255) : 0);
  p.contiguous = get_bool_or(args, "contiguous", true);
  std::string sample = get_string_or(args, "sample", "layer");
  if (sample != "layer" && sample != "composite") {
    fail(StatusCode::InvalidArgument, "sample must be \"layer\" or \"composite\"");
  }
  p.has_clip = parse_clip(args, canvas, p.clip);
  Layer &layer = c.state.layers[idx];
  const IRect rect = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    if (sample == "composite") {
      std::vector<CompositeLayer> layers = composite_layers(c.state);
      return flood_fill(layer.raster, p, &layers, c.pool, selection_of(c.state));
    }
    return flood_fill(layer.raster, p, nullptr, c.pool, selection_of(c.state));
  });
  add_rect(c, layer.id, rect);
}

// Edit > Fill, Contents: Pattern (protocol §5.1): the pattern tile (binary RGBA,
// w x h) repeated from the canvas origin, composited Normal at `opacity` over the
// layer, through the selection when there is one.
void op_fill_pattern(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_paintable(c, idx);
  const int w = static_cast<int>(get_int_in(args, "w", 1, 4096));
  const int h = static_cast<int>(get_int_in(args, "h", 1, 4096));
  const float opacity = unit_float(args, "opacity", 1.0, false);
  const std::int64_t bi = get_int_or(args, "binary_index", 0);
  if (bi < 0 || static_cast<std::size_t>(bi) >= c.binaries.size()) {
    fail(StatusCode::InvalidArgument, "binary_index " + std::to_string(bi) + " has no binary in the request");
  }
  const BinarySlice &tile = c.binaries[static_cast<std::size_t>(bi)];
  if (tile.size != static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4) {
    fail(StatusCode::InvalidArgument, "binary must hold w * h * 4 bytes");
  }
  const Mask *selection = selection_of(c.state);
  IRect region = canvas_of(c.state);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  Layer &layer = c.state.layers[idx];
  if (region.empty() || opacity == 0.0f) {
    add_rect(c, layer.id, {});
    return;
  }
  Raster src(c.state.width, c.state.height);
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::vector<std::uint8_t> row(stride * 64);
  for (int y0 = region.y; y0 < region.bottom(); y0 += 64) {
    const int rows = std::min(64, region.bottom() - y0);
    for (int r = 0; r < rows; ++r) {
      const int ty = (y0 + r) % h;
      std::uint8_t *d = row.data() + static_cast<std::size_t>(r) * stride;
      for (int x = 0; x < region.w; ++x) {
        const int tx = (region.x + x) % w;
        std::memcpy(d + static_cast<std::size_t>(x) * 4, tile.data + (static_cast<std::size_t>(ty) * w + tx) * 4, 4);
      }
    }
    write_pixels(src, region.x, y0, row.data(), region.w, rows, stride, c.pool);
  }
  const IRect painted = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    return merge_onto(layer.raster, src, opacity, BlendMode::Normal, c.pool, selection, 0);
  });
  add_rect(c, layer.id, painted);
}

// Background Eraser (protocol §5): dabs in order; each samples the colour under its
// centre from the layer as it was before the stroke (every dab, or the first one with
// `sampling: "once"`), and erases the pixels in the brush whose colour lies within
// `tolerance` (per channel) of it — those connected to the centre through matching
// pixels (`limits: "contiguous"`) or any (`"discontiguous"`) — by the brush coverage:
// alpha *= 1 - coverage. `protect` (a colour) keeps pixels within tolerance of it.
void op_pixels_background_erase(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_paintable(c, idx);
  if (layer_locked(c, idx, kLockTransparent)) {
    fail(StatusCode::InvalidArgument, "the layer's transparent pixels are locked");
  }
  const double size = get_number(args, "size");
  if (!(size > 0.0 && size <= 5000.0)) {
    fail(StatusCode::InvalidArgument, "size must be in (0, 5000]");
  }
  const float hardness = unit_float(args, "hardness", 1.0, false);
  const int tol = static_cast<int>(has_field(args, "tolerance") ? get_int_in(args, "tolerance", 0, 255) : 128);
  const bool once = get_string_or(args, "sampling", "continuous") == "once";
  const std::string limits = get_string_or(args, "limits", "contiguous");
  if (limits != "contiguous" && limits != "discontiguous") {
    fail(StatusCode::InvalidArgument, "limits must be contiguous or discontiguous");
  }
  const bool contiguous = limits == "contiguous";
  const bool protect = has_field(args, "protect");
  const Rgba8 keep = protect ? parse_color(args["protect"], 3, "protect") : Rgba8{};
  const Json &dabs = require_field(args, "dabs");
  if (!dabs.is_array() || dabs.empty() || dabs.size() % 2 != 0) {
    fail(StatusCode::InvalidArgument, "dabs must be a flat array [x0, y0, x1, y1, ...]");
  }
  Layer &layer = c.state.layers[idx];
  const Raster before = layer.raster;
  const IRect canvas = canvas_of(c.state);
  const Mask *selection = selection_of(c.state);
  const float r = brush_radius(static_cast<float>(size));
  const float inner = brush_inner(r, hardness);
  auto sample = [&](int x, int y) -> Rgba8 {
    const std::uint8_t *p = before.pixel(std::clamp(x, 0, canvas.w - 1), std::clamp(y, 0, canvas.h - 1));
    return p ? Rgba8{{p[0], p[1], p[2], p[3]}} : Rgba8{{0, 0, 0, 0}};
  };
  auto near = [&](const std::uint8_t *p, const Rgba8 &ref) {
    return std::abs(p[0] - ref[0]) <= tol && std::abs(p[1] - ref[1]) <= tol && std::abs(p[2] - ref[2]) <= tol;
  };
  Rgba8 ref = sample(static_cast<int>(dabs[0].get<double>()), static_cast<int>(dabs[1].get<double>()));
  IRect affected;
  for (std::size_t k = 0; k + 1 < dabs.size(); k += 2) {
    const float cx = static_cast<float>(dabs[k].get<double>());
    const float cy = static_cast<float>(dabs[k + 1].get<double>());
    if (!once) {
      ref = sample(static_cast<int>(std::floor(cx)), static_cast<int>(std::floor(cy)));
    }
    const IRect box = intersect({static_cast<int>(std::floor(cx - r)), static_cast<int>(std::floor(cy - r)),
                                 static_cast<int>(std::ceil(2 * r)) + 2, static_cast<int>(std::ceil(2 * r)) + 2},
                                canvas);
    if (box.empty() || ref[3] == 0) {
      continue;
    }
    const std::size_t stride = static_cast<std::size_t>(box.w) * 4;
    std::vector<std::uint8_t> src(stride * static_cast<std::size_t>(box.h));
    std::vector<std::uint8_t> px(src.size());
    read_pixels(before, box, src.data(), stride, c.pool);
    read_pixels(layer.raster, box, px.data(), stride, c.pool);
    const std::size_t n = static_cast<std::size_t>(box.w) * static_cast<std::size_t>(box.h);
    std::vector<float> cov(n, 0.0f);
    std::vector<std::uint8_t> match(n, 0);
    for (int y = 0; y < box.h; ++y) {
      for (int x = 0; x < box.w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * box.w + x;
        const float dx = (box.x + x + 0.5f) - cx;
        const float dy = (box.y + y + 0.5f) - cy;
        cov[i] = brush_falloff(std::sqrt(dx * dx + dy * dy) / r, inner);
        const std::uint8_t *p = src.data() + i * 4;
        match[i] = cov[i] > 0.0f && p[3] > 0 && near(p, ref) && !(protect && near(p, keep)) ? 1 : 0;
      }
    }
    if (contiguous) {
      // Only the matching pixels joined to the centre.
      std::vector<std::uint8_t> reach(n, 0);
      std::vector<std::uint32_t> queue;
      const int sx = std::clamp(static_cast<int>(std::floor(cx)) - box.x, 0, box.w - 1);
      const int sy = std::clamp(static_cast<int>(std::floor(cy)) - box.y, 0, box.h - 1);
      const std::size_t s0 = static_cast<std::size_t>(sy) * box.w + sx;
      if (match[s0]) {
        reach[s0] = 1;
        queue.push_back(static_cast<std::uint32_t>(s0));
      }
      while (!queue.empty()) {
        const std::uint32_t i = queue.back();
        queue.pop_back();
        const int x = static_cast<int>(i % static_cast<std::uint32_t>(box.w));
        const int y = static_cast<int>(i / static_cast<std::uint32_t>(box.w));
        const int nx[4] = {x - 1, x + 1, x, x};
        const int ny[4] = {y, y, y - 1, y + 1};
        for (int q = 0; q < 4; ++q) {
          if (nx[q] < 0 || ny[q] < 0 || nx[q] >= box.w || ny[q] >= box.h) {
            continue;
          }
          const std::size_t j = static_cast<std::size_t>(ny[q]) * box.w + nx[q];
          if (match[j] && !reach[j]) {
            reach[j] = 1;
            queue.push_back(static_cast<std::uint32_t>(j));
          }
        }
      }
      match.swap(reach);
    }
    bool any = false;
    for (std::size_t i = 0; i < n; ++i) {
      if (!match[i]) {
        continue;
      }
      float k = cov[i];
      if (selection) {
        k *= unorm8(selection->at(box.x + static_cast<int>(i % box.w), box.y + static_cast<int>(i / box.w)));
      }
      if (k <= 0.0f) {
        continue;
      }
      std::uint8_t *p = px.data() + i * 4;
      p[3] = quantize8(unorm8(p[3]) * (1.0f - k));
      any = true;
    }
    if (any) {
      write_pixels(layer.raster, box.x, box.y, px.data(), box.w, box.h, stride, c.pool);
      affected = unite(affected, box);
    }
  }
  add_rect(c, layer.id, affected);
}

// Magic Eraser (protocol §5.1): the region fill.flood would fill from (x, y), erased at
// `opacity` (alpha * (1 - k), colours kept); anti-alias softens its edge with a 3x3
// mean of the region's coverage. The selection limits it.
void op_pixels_magic_erase(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_paintable(c, idx);
  if (layer_locked(c, idx, kLockTransparent)) {
    fail(StatusCode::InvalidArgument, "the layer's transparent pixels are locked");
  }
  const IRect canvas = canvas_of(c.state);
  FloodParams p;
  std::int64_t x = get_int(args, "x");
  std::int64_t y = get_int(args, "y");
  if (x < 0 || y < 0 || x >= canvas.w || y >= canvas.h) {
    fail(StatusCode::InvalidArgument, "seed (x, y) lies outside the canvas");
  }
  p.x = static_cast<int>(x);
  p.y = static_cast<int>(y);
  p.tolerance = static_cast<int>(has_field(args, "tolerance") ? get_int_in(args, "tolerance", 0, 255) : 32);
  p.contiguous = get_bool_or(args, "contiguous", true);
  const bool antialias = get_bool_or(args, "antialias", true);
  const float opacity = unit_float(args, "opacity", 1.0, false);
  std::string sample = get_string_or(args, "sample", "layer");
  if (sample != "layer" && sample != "composite") {
    fail(StatusCode::InvalidArgument, "sample must be \"layer\" or \"composite\"");
  }
  Layer &layer = c.state.layers[idx];
  Mask region;
  if (sample == "composite") {
    std::vector<CompositeLayer> layers = composite_layers(c.state);
    region = flood_select(layer.raster, p, &layers, c.pool);
  } else {
    region = flood_select(layer.raster, p, nullptr, c.pool);
  }
  const Mask *selection = selection_of(c.state);
  IRect rect = intersect(region.bounds(), layer.raster.bounds());
  if (antialias && !rect.empty()) {
    rect = intersect({rect.x - 1, rect.y - 1, rect.w + 2, rect.h + 2}, canvas);
  }
  if (selection) {
    rect = intersect(rect, selection->bounds());
  }
  if (rect.empty() || opacity == 0.0f) {
    add_rect(c, layer.id, {});
    return;
  }
  const std::size_t stride = static_cast<std::size_t>(rect.w) * 4;
  std::vector<std::uint8_t> px(stride * static_cast<std::size_t>(rect.h));
  read_pixels(layer.raster, rect, px.data(), stride, c.pool);
  auto cover = [&](int qx, int qy) -> float {
    if (!antialias) {
      return unorm8(region.at(qx, qy));
    }
    int sum = 0;
    for (int j = -1; j <= 1; ++j) {
      for (int i = -1; i <= 1; ++i) {
        const int sx = std::min(std::max(qx + i, 0), canvas.w - 1);
        const int sy = std::min(std::max(qy + j, 0), canvas.h - 1);
        sum += region.at(sx, sy);
      }
    }
    return static_cast<float>(sum) / (9.0f * 255.0f);
  };
  c.pool.parallel_for(static_cast<std::size_t>(rect.h), [&](std::size_t r) {
    const int qy = rect.y + static_cast<int>(r);
    std::uint8_t *row = px.data() + r * stride;
    for (int i = 0; i < rect.w; ++i) {
      const int qx = rect.x + i;
      float k = cover(qx, qy) * opacity;
      if (selection) {
        k *= unorm8(selection->at(qx, qy));
      }
      if (k > 0.0f) {
        row[i * 4 + 3] = quantize8(unorm8(row[i * 4 + 3]) * (1.0f - k));
      }
    }
  });
  write_pixels(layer.raster, rect.x, rect.y, px.data(), rect.w, rect.h, stride, c.pool);
  add_rect(c, layer.id, rect);
}

float coordinate(const Json &args, const char *key) {
  double v = get_number(args, key);
  if (std::fabs(v) > 1.0e7) {
    fail(StatusCode::InvalidArgument, std::string(key) + ": must be within +-1e7");
  }
  return static_cast<float>(v);
}

void op_gradient_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  AlphaChannel *alpha = alpha_target(c, args);
  bool on_mask = !alpha && mask_channel(args);
  GradientParams p;
  if (!parse_gradient_kind(get_string(args, "kind"), p.kind)) {
    fail(StatusCode::InvalidArgument, "kind must be linear, radial, angle, reflected or diamond");
  }
  p.x0 = coordinate(args, "x0");
  p.y0 = coordinate(args, "y0");
  p.x1 = coordinate(args, "x1");
  p.y1 = coordinate(args, "y1");
  if (gradient_degenerate(p)) {
    fail(StatusCode::InvalidArgument, "gradient has zero length (|b - a| = 0)");
  }
  p.from = parse_color(require_field(args, "from"), 4, "from");
  p.to = parse_color(require_field(args, "to"), 4, "to");
  p.opacity = unit_float(args, "opacity", 1.0, false);
  p.has_clip = parse_clip(args, canvas_of(c.state), p.clip);
  Layer &layer = c.state.layers[idx];
  if (alpha) {
    add_channel_rect(c, alpha->id, apply_gradient_mask(alpha->mask, p, c.pool, selection_of(c.state)));
    return;
  }
  if (on_mask) {
    LayerMask &mask = mask_for(c, idx);
    add_mask_rect(c, layer.id, apply_gradient_mask(mask, p, c.pool, selection_of(c.state)));
    return;
  }
  require_paintable(c, idx);
  const IRect painted = with_alpha_lock(c, idx, AlphaLock::Mode::Paint,
                                        [&] { return apply_gradient(layer.raster, p, c.pool, selection_of(c.state)); });
  add_rect(c, layer.id, painted);
}

// Edit > Stroke: a band along the selection edge in the colour, on the layer.
void op_stroke_selection(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  const int width = static_cast<int>(get_int_in(args, "width", 1, 250));
  const Rgba8 color = parse_color(require_field(args, "color"), 3, "color");
  const std::string where = get_string_or(args, "location", "center");
  const int location = where == "inside" ? 0 : where == "center" ? 1 : where == "outside" ? 2 : -1;
  if (location < 0) {
    fail(StatusCode::InvalidArgument, "location must be \"inside\", \"center\" or \"outside\"");
  }
  const double opacity = get_unit(args, "opacity", 1.0, false);
  const Mask *selection = selection_of(c.state);
  if (!selection) {
    fail(StatusCode::InvalidArgument, "there is no selection to stroke");
  }
  require_paintable(c, idx);
  MaskPtr band = selection_stroke(*selection, width, location, opacity, c.pool);
  if (!band) {
    c.warnings.push_back(c.prefix + "the stroke covers no pixels");
    return;
  }
  Layer &layer = c.state.layers[idx];
  const IRect painted = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    return fill_over(layer.raster, band->bounds(), Rgba8{color[0], color[1], color[2], 255}, c.pool, band.get());
  });
  add_rect(c, layer.id, painted);
}

void op_pixels_clear(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_paintable(c, idx);
  if (layer_locked(c, idx, kLockTransparent)) {
    fail(StatusCode::InvalidArgument, "the layer's transparent pixels are locked");
  }
  IRect rect = has_field(args, "rect") ? parse_rect(args["rect"], canvas_of(c.state), "rect") : canvas_of(c.state);
  Layer &layer = c.state.layers[idx];
  add_rect(c, layer.id, clear_pixels(layer.raster, rect, c.pool, selection_of(c.state)));
}

void op_pixels_move(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_paintable(c, idx);
  require_movable(c, idx);
  if (layer_locked(c, idx, kLockTransparent)) {
    fail(StatusCode::InvalidArgument, "the layer's transparent pixels are locked");
  }
  std::int64_t dx = get_int(args, "dx");
  std::int64_t dy = get_int(args, "dy");
  bool has_fill = has_field(args, "fill") && !args["fill"].is_null();
  Rgba8 fill{};
  if (has_fill) {
    fill = parse_color(args["fill"], 4, "fill");
  }
  MaskPtr selection = selection_of(c.state) ? c.state.selection : nullptr;
  if (!selection) {
    fail(StatusCode::InvalidArgument, "pixels.move needs a selection (use layer.translate without one)");
  }
  Layer &layer = c.state.layers[idx];
  if (dx == 0 && dy == 0) {
    add_rect(c, layer.id, {});
    return;
  }
  dx = std::clamp<std::int64_t>(dx, -static_cast<std::int64_t>(c.state.width), c.state.width);
  dy = std::clamp<std::int64_t>(dy, -static_cast<std::int64_t>(c.state.height), c.state.height);
  IRect rect = move_pixels(layer.raster, *selection, static_cast<int>(dx), static_cast<int>(dy),
                           has_fill ? &fill : nullptr, c.pool);
  add_rect(c, layer.id, rect);
  c.state.selection = translate_selection(*selection, static_cast<int>(dx), static_cast<int>(dy), c.pool);
}

// Image > Auto Tone / Auto Contrast / Auto Color, Adjustments > Equalize (protocol §5.7).
void op_adjust_auto(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  AutoMode mode;
  if (!parse_auto_mode(get_string(args, "mode"), mode)) {
    fail(StatusCode::InvalidArgument, "mode must be tone, contrast, color or equalize");
  }
  require_paintable(c, idx);
  Layer &layer = c.state.layers[idx];
  add_rect(c, layer.id, apply_auto(layer.raster, mode, c.pool, selection_of(c.state)));
}

void op_adjust_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  AlphaChannel *alpha = alpha_target(c, args);
  bool on_mask = !alpha && mask_channel(args);
  AdjustParams p = parse_adjust(args);
  Layer &layer = c.state.layers[idx];
  if (alpha) {
    const Mask *selection = selection_of(c.state);
    add_channel_rect(
        c, alpha->id,
        apply_mask_lut(alpha->mask, canvas_of(c.state), adjust_mask_lut(p, c.pool), selection, !selection, c.pool));
    return;
  }
  if (on_mask) {
    LayerMask &mask = mask_for(c, idx);
    const Mask *selection = selection_of(c.state);
    add_mask_rect(c, layer.id,
                  apply_mask_lut(mask, canvas_of(c.state), adjust_mask_lut(p, c.pool), selection, !selection, c.pool));
    return;
  }
  require_paintable(c, idx);
  add_rect(c, layer.id, apply_adjustment(layer.raster, p, c.pool, selection_of(c.state)));
}

void op_filter_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  if (mask_channel(args)) {
    fail(StatusCode::Unsupported, "filters on a layer mask are not supported yet");
  }
  FilterParams p;
  if (!parse_filter_kind(get_string(args, "kind"), p.kind)) {
    fail(StatusCode::InvalidArgument, "kind must be gaussian_blur, unsharp_mask, add_noise, box_blur, motion_blur, "
                                      "high_pass, minimum, maximum, emboss, find_edges, twirl, pinch, spherize, "
                                      "polar, ripple, wave, zigzag, clouds, difference_clouds, mosaic, "
                                      "solarize, crystallize, pointillize, blur, blur_more, sharpen, "
                                      "sharpen_more, average, median, dust_scratches, diffuse, wind, offset or "
                                      "trace_contour, tiles, custom, fibers, despeckle or hsb_hsl");
  }
  if (p.kind == FilterKind::Mosaic) {
    p.distance = static_cast<int>(get_int_in(args, "cell", 2, 200));
  }
  if (p.kind == FilterKind::Median || p.kind == FilterKind::DustScratches) {
    p.radius = static_cast<double>(get_int_in(args, "radius", 1, 100));
  }
  if (p.kind == FilterKind::Custom) {
    const Json &kernel = require_field(args, "kernel");
    if (!kernel.is_array() || kernel.size() != 25) {
      fail(StatusCode::InvalidArgument, "kernel must be 25 integers (5x5, row-major)");
    }
    for (std::size_t i = 0; i < 25; ++i) {
      const std::int64_t v = as_int(kernel[i], "kernel");
      if (v < -999 || v > 999) {
        fail(StatusCode::InvalidArgument, "kernel values must be between -999 and 999");
      }
      p.kernel[i] = static_cast<int>(v);
    }
    p.scale = static_cast<int>(get_int_in(args, "scale", 1, 9999));
    p.offset = static_cast<int>(get_int_in(args, "offset", -9999, 9999));
  }
  if (p.kind == FilterKind::HsbHsl) {
    const std::string mode = get_string_or(args, "mode", "hsb");
    if (mode != "hsb" && mode != "hsl") {
      fail(StatusCode::InvalidArgument, "mode must be hsb or hsl");
    }
    p.angle = mode == "hsl" ? 1.0 : 0.0;
  }
  if (p.kind == FilterKind::Tiles) {
    // Number of Tiles across the shorter side, Maximum Offset in %.
    const int count = static_cast<int>(get_int_in(args, "count", 1, 99));
    p.distance = std::max(1, std::min(c.state.width, c.state.height) / count);
    p.amount = static_cast<double>(get_int_in(args, "max_offset", 1, 99)) / 100.0;
    const Rgba8 bg = parse_color(require_field(args, "background"), 3, "background");
    p.background = {bg[0], bg[1], bg[2]};
  }
  if (p.kind == FilterKind::TraceContour) {
    p.threshold = static_cast<int>(get_int_in(args, "level", 0, 255));
    const std::string edge = get_string_or(args, "edge", "lower");
    if (edge != "lower" && edge != "upper") {
      fail(StatusCode::InvalidArgument, "edge must be lower or upper");
    }
    p.angle = edge == "upper" ? 1.0 : 0.0;
  }
  if (p.kind == FilterKind::DustScratches) {
    p.threshold = static_cast<int>(get_int_in(args, "threshold", 0, 255));
  }
  if (p.kind == FilterKind::Offset) {
    p.distance = static_cast<int>(get_int_in(args, "horizontal", -30000, 30000));
    p.threshold = static_cast<int>(get_int_in(args, "vertical", -30000, 30000));
    const std::string undefined = get_string_or(args, "undefined", "wrap");
    if (undefined != "transparent" && undefined != "repeat" && undefined != "wrap") {
      fail(StatusCode::InvalidArgument, "undefined must be transparent, repeat or wrap");
    }
    p.angle = undefined == "transparent" ? 0.0 : undefined == "repeat" ? 1.0 : 2.0;
  }
  if (p.kind == FilterKind::Wind) {
    const std::string method = get_string_or(args, "method", "wind");
    const std::string from = get_string_or(args, "direction", "right");
    if ((method != "wind" && method != "blast") || (from != "left" && from != "right")) {
      fail(StatusCode::InvalidArgument, "method must be wind or blast and direction left or right");
    }
    p.distance = method == "wind" ? 8 : 24;
    p.angle = from == "left" ? 1.0 : -1.0;
  }
  if (p.kind == FilterKind::Crystallize || p.kind == FilterKind::Pointillize) {
    p.distance = static_cast<int>(get_int_in(args, "cell", 3, 300));
    if (p.kind == FilterKind::Pointillize) {
      const Rgba8 bg = parse_color(require_field(args, "background"), 3, "background");
      p.background = {bg[0], bg[1], bg[2]};
    }
  }
  if (p.kind == FilterKind::Mosaic || p.kind == FilterKind::Solarize || p.kind == FilterKind::Crystallize ||
      p.kind == FilterKind::Pointillize || p.kind == FilterKind::Blur || p.kind == FilterKind::BlurMore ||
      p.kind == FilterKind::Sharpen || p.kind == FilterKind::SharpenMore || p.kind == FilterKind::Average ||
      p.kind == FilterKind::Median || p.kind == FilterKind::Diffuse || p.kind == FilterKind::Wind ||
      p.kind == FilterKind::Offset || p.kind == FilterKind::DustScratches || p.kind == FilterKind::TraceContour ||
      p.kind == FilterKind::Tiles || p.kind == FilterKind::Custom || p.kind == FilterKind::Despeckle ||
      p.kind == FilterKind::HsbHsl) {
  } else if (p.kind == FilterKind::Clouds || p.kind == FilterKind::DifferenceClouds || p.kind == FilterKind::Fibers) {
    if (p.kind == FilterKind::Fibers) {
      p.distance = static_cast<int>(get_int_in(args, "variance", 1, 64));
      p.threshold = static_cast<int>(get_int_in(args, "strength", 1, 64));
    }
    p.seed = static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0xffffffffLL));
    const Rgba8 fg = parse_color(require_field(args, "foreground"), 3, "foreground");
    const Rgba8 bg = parse_color(require_field(args, "background"), 3, "background");
    p.foreground = {fg[0], fg[1], fg[2]};
    p.background = {bg[0], bg[1], bg[2]};
  } else if (p.kind == FilterKind::Emboss) {
    p.angle = get_number(args, "angle");
    if (!(p.angle >= -360.0 && p.angle <= 360.0)) {
      fail(StatusCode::InvalidArgument, "angle must be between -360 and 360");
    }
    p.distance = static_cast<int>(get_int_in(args, "height", 1, 10));
    p.amount = get_number(args, "amount");
    if (!(p.amount >= 0.01 && p.amount <= 5.0)) {
      fail(StatusCode::InvalidArgument, "amount must be between 0.01 and 5 (1 % to 500 %)");
    }
  } else if (p.kind == FilterKind::Twirl || p.kind == FilterKind::Pinch || p.kind == FilterKind::Spherize ||
             p.kind == FilterKind::Polar || p.kind == FilterKind::Ripple || p.kind == FilterKind::Wave ||
             p.kind == FilterKind::ZigZag) {
    // The effect's box: the selection's bounds, else the canvas (as Photoshop).
    const Mask *selection = selection_of(c.state);
    p.box = selection ? intersect(selection->bounds(), canvas_of(c.state)) : canvas_of(c.state);
    if (p.kind == FilterKind::Twirl) {
      p.angle = get_number(args, "angle");
      if (!(p.angle >= -999.0 && p.angle <= 999.0)) {
        fail(StatusCode::InvalidArgument, "angle must be between -999 and 999");
      }
    } else if (p.kind == FilterKind::Polar) {
      const std::string mode = get_string_or(args, "mode", "rect_to_polar");
      if (mode != "rect_to_polar" && mode != "polar_to_rect") {
        fail(StatusCode::InvalidArgument, "mode must be rect_to_polar or polar_to_rect");
      }
      p.distance = mode == "rect_to_polar" ? 0 : 1;
    } else if (p.kind == FilterKind::Wave) {
      p.distance = static_cast<int>(get_int_in(args, "wavelength", 1, 999));
      p.amount = static_cast<double>(get_int_in(args, "amplitude", 0, 999));
      const std::string type = get_string_or(args, "type", "sine");
      if (type != "sine" && type != "triangle" && type != "square") {
        fail(StatusCode::InvalidArgument, "type must be sine, triangle or square");
      }
      p.angle = type == "sine" ? 0.0 : type == "triangle" ? 1.0 : 2.0;
    } else if (p.kind == FilterKind::ZigZag) {
      p.amount = get_number(args, "amount");
      if (!(p.amount >= -1.0 && p.amount <= 1.0)) {
        fail(StatusCode::InvalidArgument, "amount must be between -1 and 1");
      }
      p.distance = static_cast<int>(get_int_in(args, "ridges", 0, 20));
      const std::string style = get_string_or(args, "style", "pond_ripples");
      if (style != "around_center" && style != "out_from_center" && style != "pond_ripples") {
        fail(StatusCode::InvalidArgument, "style must be around_center, out_from_center or pond_ripples");
      }
      p.angle = style == "around_center" ? 0.0 : style == "out_from_center" ? 1.0 : 2.0;
    } else if (p.kind == FilterKind::Ripple) {
      p.amount = get_number(args, "amount");
      if (!(p.amount >= -2.0 && p.amount <= 2.0)) {
        fail(StatusCode::InvalidArgument, "amount must be between -2 and 2");
      }
      p.distance = static_cast<int>(get_int_in(args, "wavelength", 2, 1000));
    } else {
      p.amount = get_number(args, "amount");
      if (!(p.amount >= -1.0 && p.amount <= 1.0)) {
        fail(StatusCode::InvalidArgument, "amount must be between -1 and 1");
      }
    }
  } else if (p.kind == FilterKind::FindEdges) {
  } else if (p.kind == FilterKind::Minimum || p.kind == FilterKind::Maximum) {
    p.radius = static_cast<double>(get_int_in(args, "radius", 1, 500));
  } else if (p.kind == FilterKind::MotionBlur) {
    p.angle = get_number(args, "angle");
    if (!(p.angle >= -360.0 && p.angle <= 360.0)) {
      fail(StatusCode::InvalidArgument, "angle must be between -360 and 360");
    }
    p.distance = static_cast<int>(get_int_in(args, "distance", 1, 2000));
  } else if (p.kind == FilterKind::BoxBlur) {
    p.radius = static_cast<double>(get_int_in(args, "radius", 1, 2000));
  } else if (p.kind == FilterKind::AddNoise) {
    p.amount = get_number(args, "amount");
    if (!(p.amount >= 0.001 && p.amount <= 4.0)) {
      fail(StatusCode::InvalidArgument, "amount must be between 0.001 and 4 (0.1 % to 400 %)");
    }
    const std::string distribution = get_string_or(args, "distribution", "uniform");
    if (distribution != "uniform" && distribution != "gaussian") {
      fail(StatusCode::InvalidArgument, "distribution must be uniform or gaussian");
    }
    p.gaussian = distribution == "gaussian";
    p.monochromatic = get_bool_or(args, "monochromatic", false);
    p.seed = static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0xffffffffLL));
  } else {
    p.radius = get_number(args, "radius");
    if (!(p.radius >= 0.1 && p.radius <= kMaxFilterRadius)) {
      fail(StatusCode::InvalidArgument, "radius must be between 0.1 and 250");
    }
  }
  if (p.kind == FilterKind::UnsharpMask) {
    p.amount = get_number(args, "amount");
    if (!(p.amount >= 0.0 && p.amount <= 5.0)) {
      fail(StatusCode::InvalidArgument, "amount must be between 0 and 5");
    }
    std::int64_t threshold = get_int_or(args, "threshold", 0);
    if (threshold < 0 || threshold > 255) {
      fail(StatusCode::InvalidArgument, "threshold must be between 0 and 255");
    }
    p.threshold = static_cast<int>(threshold);
  }
  require_paintable(c, idx);
  Layer &layer = c.state.layers[idx];
  const IRect filtered = with_alpha_lock(c, idx, AlphaLock::Mode::Restore,
                                         [&] { return apply_filter(layer.raster, p, c.pool, selection_of(c.state)); });
  add_rect(c, layer.id, filtered);
}

}

void add_paint_ops(OpTable &table) {
  table.insert(
      table.end(),
      {
          {"stroke.apply", [](OpContext &c, const Json &op, const Json &args) { op_stroke_apply(c, op, args); }, false},
          {"fill.apply", [](OpContext &c, const Json &op, const Json &args) { op_fill_apply(c, op, args); }, false},
          {"pixels.clear", [](OpContext &c, const Json &op, const Json &args) { op_pixels_clear(c, op, args); }, false},
          {"stroke.selection", [](OpContext &c, const Json &op, const Json &args) { op_stroke_selection(c, op, args); },
           false},
          {"filter.apply", [](OpContext &c, const Json &op, const Json &args) { op_filter_apply(c, op, args); }, false},
          {"fill.flood", [](OpContext &c, const Json &op, const Json &args) { op_fill_flood(c, op, args); }, false},
          {"fill.pattern", [](OpContext &c, const Json &op, const Json &args) { op_fill_pattern(c, op, args); }, true},
          {"pixels.background_erase",
           [](OpContext &c, const Json &op, const Json &args) { op_pixels_background_erase(c, op, args); }, false},
          {"pixels.magic_erase",
           [](OpContext &c, const Json &op, const Json &args) { op_pixels_magic_erase(c, op, args); }, false},
          {"gradient.apply", [](OpContext &c, const Json &op, const Json &args) { op_gradient_apply(c, op, args); },
           false},
          {"adjust.apply", [](OpContext &c, const Json &op, const Json &args) { op_adjust_apply(c, op, args); }, false},
          {"adjust.auto", [](OpContext &c, const Json &op, const Json &args) { op_adjust_auto(c, op, args); }, false},
          {"pixels.move", [](OpContext &c, const Json &op, const Json &args) { op_pixels_move(c, op, args); }, false},
      });
}

}

}
