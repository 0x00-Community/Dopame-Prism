#include "op_context.hpp"

#include "editor/adjust.hpp"
#include "editor/args.hpp"
#include "editor/brush.hpp"
#include "editor/filter.hpp"
#include "editor/flood.hpp"
#include "editor/gradient.hpp"
#include "editor/layer_mask.hpp"
#include "editor/move_pixels.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"

#include <algorithm>
#include <cmath>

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
  } else if (tool != "brush") {
    fail(StatusCode::InvalidArgument, "tool must be \"brush\" or \"eraser\"");
  }
  if (!p.eraser || has_field(args, "color")) {
    Rgba8 color = parse_color(require_field(args, "color"), 3, "color");
    p.color = {{color[0], color[1], color[2]}};
  }
  double size = get_number(args, "size");
  if (size <= 0.0 || size > 65536.0) {
    fail(StatusCode::InvalidArgument, "size must be in (0, 65536]");
  }
  p.size = static_cast<float>(size);
  p.hardness = unit_float(args, "hardness", 1.0, false);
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
  bool on_mask = mask_channel(args);
  StrokeParams params = parse_stroke(args, canvas_of(c.state));
  Layer &layer = c.state.layers[idx];
  if (on_mask) {
    LayerMask &mask = mask_for(c, idx);
    if (params.eraser && !has_field(args, "color")) {
      fail(StatusCode::InvalidArgument, "color is required for the eraser on the mask");
    }
    add_mask_rect(c, layer.id, apply_stroke_mask(mask, params, c.pool, selection_of(c.state)));
    return;
  }
  require_raster(c, idx);
  IRect rect = apply_stroke(layer.raster, params, c.pool, selection_of(c.state));
  add_rect(c, layer.id, rect);
}

void op_fill_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  bool on_mask = mask_channel(args);
  Rgba8 color = parse_color(require_field(args, "color"), 4, "color");
  IRect rect = has_field(args, "rect") ? parse_rect(args["rect"], canvas_of(c.state), "rect") : canvas_of(c.state);
  Layer &layer = c.state.layers[idx];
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
  require_raster(c, idx);
  add_rect(c, layer.id, fill_over(layer.raster, rect, color, c.pool, selection_of(c.state)));
}

void op_fill_flood(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_raster(c, idx);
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
  p.contiguous = has_field(args, "contiguous") ? get_bool(args, "contiguous") : true;
  std::string sample = get_string_or(args, "sample", "layer");
  if (sample != "layer" && sample != "composite") {
    fail(StatusCode::InvalidArgument, "sample must be \"layer\" or \"composite\"");
  }
  p.has_clip = parse_clip(args, canvas, p.clip);
  Layer &layer = c.state.layers[idx];
  IRect rect;
  if (sample == "composite") {
    std::vector<CompositeLayer> layers = composite_layers(c.state);
    rect = flood_fill(layer.raster, p, &layers, c.pool, selection_of(c.state));
  } else {
    rect = flood_fill(layer.raster, p, nullptr, c.pool, selection_of(c.state));
  }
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
  bool on_mask = mask_channel(args);
  GradientParams p;
  std::string kind = get_string(args, "kind");
  if (kind == "radial") {
    p.radial = true;
  } else if (kind != "linear") {
    fail(StatusCode::InvalidArgument, "kind must be \"linear\" or \"radial\"");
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
  if (on_mask) {
    LayerMask &mask = mask_for(c, idx);
    add_mask_rect(c, layer.id, apply_gradient_mask(mask, p, c.pool, selection_of(c.state)));
    return;
  }
  require_raster(c, idx);
  add_rect(c, layer.id, apply_gradient(layer.raster, p, c.pool, selection_of(c.state)));
}

void op_pixels_clear(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_raster(c, idx);
  IRect rect = has_field(args, "rect") ? parse_rect(args["rect"], canvas_of(c.state), "rect") : canvas_of(c.state);
  Layer &layer = c.state.layers[idx];
  add_rect(c, layer.id, clear_pixels(layer.raster, rect, c.pool, selection_of(c.state)));
}

void op_pixels_move(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_raster(c, idx);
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

int adjust_int(const Json &args, const char *key, std::int64_t lo, std::int64_t hi, int fallback) {
  return static_cast<int>(has_field(args, key) ? get_int_in(args, key, lo, hi) : fallback);
}

AdjustParams parse_adjust(const Json &args) {
  AdjustParams p;
  std::string kind = get_string(args, "kind");
  if (!parse_adjust_kind(kind, p.kind)) {
    fail(StatusCode::InvalidArgument, "kind: unknown adjustment " + kind);
  }
  if (p.kind == AdjustKind::Threshold) {
    p.level = static_cast<int>(get_int_in(args, "level", 1, 255));
  } else if (p.kind == AdjustKind::Levels) {
    p.in_black = adjust_int(args, "in_black", 0, 253, 0);
    p.in_white = adjust_int(args, "in_white", 2, 255, 255);
    if (p.in_white <= p.in_black + 1) {
      fail(StatusCode::InvalidArgument, "in_white: must be greater than in_black + 1");
    }
    double gamma = get_number_or(args, "gamma", 1.0);
    if (gamma < 0.1 || gamma > 9.99) {
      fail(StatusCode::InvalidArgument, "gamma: must be in [0.1, 9.99]");
    }
    p.gamma = static_cast<float>(gamma);
    p.out_black = adjust_int(args, "out_black", 0, 255, 0);
    p.out_white = adjust_int(args, "out_white", 0, 255, 255);
  } else if (p.kind == AdjustKind::HueSaturation) {
    p.hue = adjust_int(args, "hue", -180, 180, 0);
    p.saturation = adjust_int(args, "saturation", -100, 100, 0);
    p.lightness = adjust_int(args, "lightness", -100, 100, 0);
  } else if (p.kind == AdjustKind::Curves) {
    const Json &lut = require_field(args, "lut");
    if (!lut.is_array() || lut.size() != 256) {
      fail(StatusCode::InvalidArgument, "lut: must be an array of 256 integers 0..255");
    }
    for (std::size_t i = 0; i < 256; ++i) {
      std::int64_t v = as_int(lut[i], "lut");
      if (v < 0 || v > 255) {
        fail(StatusCode::InvalidArgument, "lut: must be an array of 256 integers 0..255");
      }
      p.lut[i] = static_cast<std::uint8_t>(v);
    }
  } else if (p.kind == AdjustKind::BrightnessContrast) {
    p.brightness = adjust_int(args, "brightness", -150, 150, 0);
    p.contrast = adjust_int(args, "contrast", -50, 100, 0);
  } else if (p.kind == AdjustKind::Posterize) {
    p.posterize = static_cast<int>(get_int_in(args, "levels", 2, 255));
  }
  return p;
}

void op_adjust_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  bool on_mask = mask_channel(args);
  AdjustParams p = parse_adjust(args);
  Layer &layer = c.state.layers[idx];
  if (on_mask) {
    LayerMask &mask = mask_for(c, idx);
    const Mask *selection = selection_of(c.state);
    add_mask_rect(c, layer.id,
                  apply_mask_lut(mask, canvas_of(c.state), adjust_mask_lut(p, c.pool), selection, !selection, c.pool));
    return;
  }
  require_raster(c, idx);
  add_rect(c, layer.id, apply_adjustment(layer.raster, p, c.pool, selection_of(c.state)));
}

void op_filter_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  if (mask_channel(args)) {
    fail(StatusCode::Unsupported, "filters on a layer mask are not supported yet");
  }
  FilterParams p;
  if (!parse_filter_kind(get_string(args, "kind"), p.kind)) {
    fail(StatusCode::InvalidArgument, "kind must be gaussian_blur or unsharp_mask");
  }
  p.radius = get_number(args, "radius");
  if (!(p.radius >= 0.1 && p.radius <= kMaxFilterRadius)) {
    fail(StatusCode::InvalidArgument, "radius must be between 0.1 and 250");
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
  require_raster(c, idx);
  Layer &layer = c.state.layers[idx];
  add_rect(c, layer.id, apply_filter(layer.raster, p, c.pool, selection_of(c.state)));
}

}

void add_paint_ops(OpTable &table) {
  table.insert(
      table.end(),
      {
          {"stroke.apply", [](OpContext &c, const Json &op, const Json &args) { op_stroke_apply(c, op, args); }, false},
          {"fill.apply", [](OpContext &c, const Json &op, const Json &args) { op_fill_apply(c, op, args); }, false},
          {"pixels.clear", [](OpContext &c, const Json &op, const Json &args) { op_pixels_clear(c, op, args); }, false},
          {"filter.apply", [](OpContext &c, const Json &op, const Json &args) { op_filter_apply(c, op, args); }, false},
          {"fill.flood", [](OpContext &c, const Json &op, const Json &args) { op_fill_flood(c, op, args); }, false},
          {"gradient.apply", [](OpContext &c, const Json &op, const Json &args) { op_gradient_apply(c, op, args); },
           false},
          {"adjust.apply", [](OpContext &c, const Json &op, const Json &args) { op_adjust_apply(c, op, args); }, false},
          {"pixels.move", [](OpContext &c, const Json &op, const Json &args) { op_pixels_move(c, op, args); }, false},
      });
}

}

}
