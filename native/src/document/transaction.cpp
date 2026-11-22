#include "editor/transaction.hpp"

#include "editor/adjust.hpp"
#include "editor/args.hpp"
#include "editor/brush.hpp"
#include "editor/filter.hpp"
#include "editor/flood.hpp"
#include "editor/gradient.hpp"
#include "editor/image_codec.hpp"
#include "editor/layer_mask.hpp"
#include "editor/move_pixels.hpp"
#include "editor/png_codec.hpp"
#include "editor/raster_ops.hpp"
#include "editor/resize.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"
#include "editor/transform.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace editor {

namespace {

const std::vector<std::string> kOps = {"layer.create",      "layer.delete",         "layer.duplicate", "layer.rename",
                                       "layer.opacity.set", "layer.visibility.set", "layer.blend.set", "layer.reorder",
                                       "layer.translate",   "layer.merge_down",     "stroke.apply",    "fill.apply",
                                       "pixels.clear",      "image.place",    "filter.apply",          "fill.flood",      "gradient.apply",
                                       "canvas.resize",     "canvas.crop",          "image.resize",    "layer.transform",
                                       "selection.set",     "selection.wand",       "selection.from_alpha",
                                       "selection.invert",
                                       "selection.feather", "selection.translate",  "selection.clear",
                                       "adjust.apply",      "mask.add",             "mask.delete",
                                       "mask.apply",        "mask.enable",          "pixels.move",
                                       "text.create",       "text.update",          "layer.rasterize"};

constexpr std::int64_t kMaxCropCoord = 1 << 20;

struct OpContext {
  const Document &doc;
  DocState &state;
  PixelRects &rects;
  PixelRects &mask_rects;
  TouchedSet &touched;
  std::vector<std::string> &warnings;
  const std::vector<BinarySlice> &binaries;
  std::uint64_t &next_layer_id;
  ThreadPool &pool;
  std::string prefix;
};

IRect canvas_of(const DocState &state) { return {0, 0, state.width, state.height}; }

const Mask *selection_of(const DocState &state) {
  const Mask *m = state.selection.get();
  return m && m->width() == state.width && m->height() == state.height ? m : nullptr;
}

std::size_t target_index(OpContext &c, const Json &op) {
  if (!has_field(op, "target_id")) {
    fail(StatusCode::InvalidArgument, "target_id is required");
  }
  const Json &t = op["target_id"];
  if (!t.is_string()) {
    fail(StatusCode::InvalidArgument, "target_id must be a string");
  }
  int idx = find_layer(c.state, t.get<std::string>());
  if (idx < 0) {
    fail(StatusCode::NotFound, "layer " + t.get<std::string>() + " not found");
  }
  c.touched.insert(c.state.layers[static_cast<std::size_t>(idx)].id);
  return static_cast<std::size_t>(idx);
}

void add_rect(OpContext &c, const std::string &id, const IRect &rect) {
  if (rect.empty()) {
    c.warnings.push_back(c.prefix + "no pixels affected");
    return;
  }
  IRect &slot = c.rects[id];
  slot = unite(slot, rect);
}

void add_mask_rect(OpContext &c, const std::string &id, const IRect &rect) {
  if (rect.empty()) {
    c.warnings.push_back(c.prefix + "no mask values affected");
    return;
  }
  IRect &slot = c.mask_rects[id];
  slot = unite(slot, rect);
}

bool mask_channel(const Json &args) {
  std::string channel = get_string_or(args, "channel", "pixels");
  if (channel == "pixels") {
    return false;
  }
  if (channel != "mask") {
    fail(StatusCode::InvalidArgument, "channel must be \"pixels\" or \"mask\"");
  }
  return true;
}

void pixels_only(const Json &args) {
  if (mask_channel(args)) {
    fail(StatusCode::InvalidArgument, "channel \"mask\" is not supported by this op");
  }
}

LayerMask &mask_for(OpContext &c, std::size_t idx) {
  Layer &layer = c.state.layers[idx];
  if (!layer.mask) {
    fail(StatusCode::NotFound, "layer " + layer.id + " has no mask");
  }
  return *layer.mask;
}

void require_raster(OpContext &c, std::size_t idx) {
  if (c.state.layers[idx].text) {
    fail(StatusCode::InvalidArgument, "rasterize the type layer first");
  }
}

void shift_anchor(Json &text, std::int64_t dx, std::int64_t dy) {
  auto shift = [](Json &v, std::int64_t d) {
    if (v.is_number_integer()) {
      v = v.get<std::int64_t>() + d;
    } else {
      v = v.get<double>() + static_cast<double>(d);
    }
  };
  shift(text["x"], dx);
  shift(text["y"], dy);
}

void shift_anchors(OpContext &c, int dx, int dy) {
  for (Layer &l : c.state.layers) {
    if (l.text && (dx != 0 || dy != 0)) {
      shift_anchor(*l.text, dx, dy);
    }
  }
}

std::string new_layer_id(OpContext &c) { return "L" + std::to_string(++c.next_layer_id); }

std::size_t insert_index(OpContext &c, const Json &args) {
  std::int64_t n = static_cast<std::int64_t>(c.state.layers.size());
  return static_cast<std::size_t>(has_field(args, "index") ? get_int_in(args, "index", 0, n) : n);
}

void op_layer_create(OpContext &c, const Json &args) {
  Layer layer;
  layer.id = new_layer_id(c);
  layer.name = get_string_or(args, "name", "Layer " + std::to_string(c.state.layers.size() + 1));
  layer.raster = Raster(c.state.width, c.state.height);
  std::size_t index = insert_index(c, args);
  if (has_field(args, "fill")) {
    fill_raw(layer.raster, parse_color(args["fill"], 4, "fill"));
  }
  c.touched.insert(layer.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(index), std::move(layer));
}

void op_layer_delete(OpContext &c, const Json &op) {
  std::size_t idx = target_index(c, op);
  if (c.state.layers.size() <= 1) {
    fail(StatusCode::InvalidArgument, "the last layer cannot be deleted");
  }
  std::string id = c.state.layers[idx].id;
  c.state.layers.erase(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx));
  c.rects.erase(id);
  c.mask_rects.erase(id);
  c.touched.erase(id);
}

void op_layer_duplicate(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  Layer copy = c.state.layers[idx];
  copy.id = new_layer_id(c);
  copy.name = get_string_or(args, "name", c.state.layers[idx].name + " copy");
  c.touched.insert(copy.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx + 1), std::move(copy));
}

void op_layer_reorder(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  std::size_t to =
      static_cast<std::size_t>(get_int_in(args, "index", 0, static_cast<std::int64_t>(c.state.layers.size()) - 1));
  if (to == idx) {
    return;
  }
  Layer moved = std::move(c.state.layers[idx]);
  c.state.layers.erase(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx));
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(to), std::move(moved));
}

void translate_layer(OpContext &c, std::size_t idx, std::int64_t dx, std::int64_t dy) {
  Layer &layer = c.state.layers[idx];
  dx = std::clamp<std::int64_t>(dx, -static_cast<std::int64_t>(c.state.width), c.state.width);
  dy = std::clamp<std::int64_t>(dy, -static_cast<std::int64_t>(c.state.height), c.state.height);
  if (dx == 0 && dy == 0) {
    add_rect(c, layer.id, {});
    return;
  }
  if (layer.text) {
    shift_anchor(*layer.text, dx, dy);
  }
  bool moved_mask = false;
  if (layer.mask) {
    const Mask &grid = *layer.mask->grid;
    IRect stored = stored_bounds(grid);
    if (!stored.empty()) {
      layer.mask->grid = shift_mask(grid, layer.mask->value, c.state.width, c.state.height, static_cast<int>(dx),
                                    static_cast<int>(dy), c.pool);
      IRect shifted = intersect({stored.x + static_cast<int>(dx), stored.y + static_cast<int>(dy), stored.w, stored.h},
                                canvas_of(c.state));
      add_mask_rect(c, layer.id, unite(stored, shifted));
      moved_mask = true;
    }
  }
  IRect before = layer.raster.bounds();
  if (before.empty()) {
    if (!moved_mask) {
      add_rect(c, layer.id, {});
    }
    return;
  }
  layer.raster = translate_raster(layer.raster, static_cast<int>(dx), static_cast<int>(dy), c.pool);
  IRect moved = intersect({before.x + static_cast<int>(dx), before.y + static_cast<int>(dy), before.w, before.h},
                          canvas_of(c.state));
  add_rect(c, layer.id, unite(before, moved));
}

void op_layer_translate(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  translate_layer(c, idx, get_int(args, "dx"), get_int(args, "dy"));
}

void op_layer_merge_down(OpContext &c, const Json &op) {
  std::size_t idx = target_index(c, op);
  if (idx == 0) {
    fail(StatusCode::InvalidArgument, "the bottom layer has no layer below");
  }
  Layer &upper = c.state.layers[idx];
  Layer &lower = c.state.layers[idx - 1];
  c.touched.insert(lower.id);
  lower.text.reset();
  IRect rect;
  if (upper.visible && upper.opacity > 0.0) {
    const LayerMask *mask = upper.mask && upper.mask->enabled ? &*upper.mask : nullptr;
    rect = merge_onto(lower.raster, upper.raster, static_cast<float>(upper.opacity), upper.blend, c.pool,
                      mask ? mask->grid.get() : nullptr, mask ? mask->value : 255);
  }
  add_rect(c, lower.id, rect);
  std::string id = upper.id;
  c.state.layers.erase(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx));
  c.rects.erase(id);
  c.mask_rects.erase(id);
  c.touched.erase(id);
}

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

std::vector<CompositeLayer> composite_layers(const DocState &state) {
  std::vector<CompositeLayer> out;
  for (const Layer &l : state.layers) {
    if (l.visible && l.opacity > 0.0) {
      CompositeLayer layer{&l.raster, static_cast<float>(l.opacity), l.blend};
      if (l.mask && l.mask->enabled) {
        layer.mask = l.mask->grid.get();
        layer.mask_value = l.mask->value;
      }
      out.push_back(layer);
    }
  }
  return out;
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

void op_image_place(OpContext &c, const Json &args) {
  std::int64_t bi = get_int_or(args, "binary_index", 0);
  if (bi < 0 || static_cast<std::size_t>(bi) >= c.binaries.size()) {
    fail(StatusCode::InvalidArgument, "binary_index " + std::to_string(bi) + " has no binary in the request");
  }
  const BinarySlice &slice = c.binaries[static_cast<std::size_t>(bi)];
  int w = 0;
  int h = 0;
  if (!image_dimensions(slice.data, slice.size, w, h)) {
    fail(StatusCode::InvalidArgument, "binary is not a readable PNG or JPEG");
  }
  if (w > kMaxCanvas || h > kMaxCanvas) {
    fail(StatusCode::OutOfBudget, "image larger than max_canvas");
  }
  std::int64_t x = get_int_or(args, "x", 0);
  std::int64_t y = get_int_or(args, "y", 0);
  const std::int64_t lim = std::int64_t{1} << 30;
  if (std::llabs(x) > lim || std::llabs(y) > lim) {
    fail(StatusCode::InvalidArgument, "x/y out of range");
  }
  Layer layer;
  layer.id = new_layer_id(c);
  layer.name = get_string_or(args, "name", "Image");
  layer.raster = Raster(c.state.width, c.state.height);
  std::size_t index = insert_index(c, args);
  const IRect canvas = canvas_of(c.state);
  IRect target = clip_rect64(x, y, w, h, canvas);
  std::string error;
  bool ok = decode_image(
      slice.data, slice.size,
      [&](int row, int rows, const std::uint8_t *rgba, std::size_t stride) {
        IRect strip = clip_rect64(x, y + row, w, rows, canvas);
        if (strip.empty()) {
          return;
        }
        const std::uint8_t *src =
            rgba + static_cast<std::size_t>(strip.y - (y + row)) * stride + static_cast<std::size_t>(strip.x - x) * 4;
        write_pixels(layer.raster, strip.x, strip.y, src, strip.w, strip.h, stride, c.pool);
      },
      error);
  if (!ok) {
    fail(StatusCode::InvalidArgument, error);
  }
  if (target.empty()) {
    c.warnings.push_back(c.prefix + "image lies outside the canvas");
  }
  c.touched.insert(layer.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(index), std::move(layer));
}

int parse_dimension(const Json &args, const char *key) {
  std::int64_t v = get_int(args, key);
  if (v < 1) {
    fail(StatusCode::InvalidArgument, std::string(key) + " must be >= 1");
  }
  if (v > kMaxCanvas) {
    fail(StatusCode::OutOfBudget, std::string(key) + " larger than max_canvas " + std::to_string(kMaxCanvas));
  }
  return static_cast<int>(v);
}

double parse_anchor(const Json &value) {
  if (!value.is_number()) {
    fail(StatusCode::InvalidArgument, "anchor must be [ax, ay] with each in {0, 0.5, 1}");
  }
  double a = value.get<double>();
  if (a != 0.0 && a != 0.5 && a != 1.0) {
    fail(StatusCode::InvalidArgument, "anchor must be [ax, ay] with each in {0, 0.5, 1}");
  }
  return a;
}

std::vector<const Raster *> layer_rasters(const DocState &state) {
  std::vector<const Raster *> out;
  out.reserve(state.layers.size());
  for (const Layer &l : state.layers) {
    out.push_back(&l.raster);
  }
  return out;
}

void install_rasters(OpContext &c, std::vector<Raster> rasters, std::vector<MaskPtr> masks, int width, int height) {
  c.state.width = width;
  c.state.height = height;
  c.state.selection = nullptr;
  const IRect canvas{0, 0, width, height};
  for (std::size_t i = 0; i < rasters.size(); ++i) {
    Layer &l = c.state.layers[i];
    l.raster = std::move(rasters[i]);
    c.rects[l.id] = canvas;
    if (l.mask) {
      l.mask->grid = std::move(masks[i]);
      c.mask_rects[l.id] = canvas;
    }
  }
}

void op_canvas_resize(OpContext &c, const Json &args) {
  int width = parse_dimension(args, "width");
  int height = parse_dimension(args, "height");
  const Json &anchor = require_field(args, "anchor");
  if (!anchor.is_array() || anchor.size() != 2) {
    fail(StatusCode::InvalidArgument, "anchor must be [ax, ay] with each in {0, 0.5, 1}");
  }
  double ax = parse_anchor(anchor[0]);
  double ay = parse_anchor(anchor[1]);
  bool has_fill = has_field(args, "fill") && !args["fill"].is_null();
  Rgba8 fill{};
  if (has_fill) {
    fill = parse_color(args["fill"], 4, "fill");
  }
  if (width == c.state.width && height == c.state.height) {
    c.warnings.push_back(c.prefix + "canvas size unchanged");
    return;
  }
  int dx = anchor_offset(width, c.state.width, ax);
  int dy = anchor_offset(height, c.state.height, ay);
  std::vector<Raster> out =
      resize_canvas(layer_rasters(c.state), width, height, dx, dy, has_fill ? &fill : nullptr, c.pool);
  std::vector<MaskPtr> masks(c.state.layers.size());
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    if (const auto &m = c.state.layers[i].mask) {
      masks[i] = shift_mask(*m->grid, m->value, width, height, dx, dy, c.pool);
    }
  }
  install_rasters(c, std::move(out), std::move(masks), width, height);
  shift_anchors(c, dx, dy);
}

void op_canvas_crop(OpContext &c, const Json &args) {
  std::int64_t x = get_int_in(args, "x", -kMaxCropCoord, kMaxCropCoord);
  std::int64_t y = get_int_in(args, "y", -kMaxCropCoord, kMaxCropCoord);
  std::int64_t w = get_int_in(args, "w", 0, kMaxCropCoord);
  std::int64_t h = get_int_in(args, "h", 0, kMaxCropCoord);
  std::int64_t x0 = std::max<std::int64_t>(x, 0);
  std::int64_t y0 = std::max<std::int64_t>(y, 0);
  std::int64_t x1 = std::min<std::int64_t>(x + w, c.state.width);
  std::int64_t y1 = std::min<std::int64_t>(y + h, c.state.height);
  if (x1 <= x0 || y1 <= y0) {
    fail(StatusCode::InvalidArgument, "crop rect does not intersect the canvas");
  }
  int dx = -static_cast<int>(x0);
  int dy = -static_cast<int>(y0);
  int width = static_cast<int>(x1 - x0);
  int height = static_cast<int>(y1 - y0);
  if (dx == 0 && dy == 0 && width == c.state.width && height == c.state.height) {
    c.warnings.push_back(c.prefix + "crop covers the whole canvas");
    return;
  }
  std::vector<Raster> out = resize_canvas(layer_rasters(c.state), width, height, dx, dy, nullptr, c.pool);
  std::vector<MaskPtr> masks(c.state.layers.size());
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    if (const auto &m = c.state.layers[i].mask) {
      masks[i] = shift_mask(*m->grid, m->value, width, height, dx, dy, c.pool);
    }
  }
  SelectionPtr selection;
  if (const Mask *sel = selection_of(c.state)) {
    MaskPtr shifted = shift_mask(*sel, 0, width, height, dx, dy, c.pool);
    if (!shifted->empty()) {
      selection = shifted;
    }
  }
  install_rasters(c, std::move(out), std::move(masks), width, height);
  shift_anchors(c, dx, dy);
  c.state.selection = selection;
}

Resample parse_resample(const Json &args) {
  std::string name = get_string(args, "resample");
  if (name == "nearest") {
    return Resample::Nearest;
  }
  if (name == "bilinear") {
    return Resample::Bilinear;
  }
  if (name != "bicubic") {
    fail(StatusCode::InvalidArgument, "resample must be \"nearest\", \"bilinear\" or \"bicubic\"");
  }
  return Resample::Bicubic;
}

void op_image_resize(OpContext &c, const Json &args) {
  int width = parse_dimension(args, "width");
  int height = parse_dimension(args, "height");
  Resample mode = parse_resample(args);
  if (width == c.state.width && height == c.state.height) {
    c.warnings.push_back(c.prefix + "image size unchanged");
    return;
  }
  std::vector<Raster> out = resample_layers(layer_rasters(c.state), width, height, mode, c.pool);
  std::vector<MaskPtr> masks(c.state.layers.size());
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    if (const auto &m = c.state.layers[i].mask) {
      masks[i] = resample_mask(*m->grid, m->value, width, height, mode, c.pool);
    }
  }
  install_rasters(c, std::move(out), std::move(masks), width, height);
  for (Layer &l : c.state.layers) {
    l.text.reset();
  }
}

void op_layer_transform(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_raster(c, idx);
  const Json &matrix = require_field(args, "matrix");
  if (!matrix.is_array() || matrix.size() != 6) {
    fail(StatusCode::InvalidArgument, "matrix must be [a, b, c, d, e, f]");
  }
  double v[6];
  for (std::size_t i = 0; i < 6; ++i) {
    if (!matrix[i].is_number()) {
      fail(StatusCode::InvalidArgument, "matrix must contain numbers");
    }
    v[i] = matrix[i].get<double>();
    if (!std::isfinite(v[i]) || std::fabs(v[i]) > 1.0e7) {
      fail(StatusCode::InvalidArgument, "matrix entries must be finite and within +-1e7");
    }
  }
  Affine m{v[0], v[1], v[2], v[3], v[4], v[5]};
  Resample mode = parse_resample(args);
  if (affine_singular(m)) {
    fail(StatusCode::InvalidArgument, "matrix is singular (|det| < 1e-8)");
  }
  if (m.a == 1.0 && m.b == 0.0 && m.c == 0.0 && m.d == 1.0 && m.e == std::floor(m.e) && m.f == std::floor(m.f)) {
    translate_layer(c, idx, static_cast<std::int64_t>(m.e), static_cast<std::int64_t>(m.f));
    return;
  }
  Layer &layer = c.state.layers[idx];
  bool mask_changed = false;
  if (layer.mask) {
    IRect old_stored = stored_bounds(*layer.mask->grid);
    if (!old_stored.empty()) {
      layer.mask->grid = transform_mask(*layer.mask->grid, layer.mask->value, m, mode, c.pool);
      add_mask_rect(c, layer.id, unite(old_stored, stored_bounds(*layer.mask->grid)));
      mask_changed = true;
    }
  }
  IRect before = layer.raster.bounds();
  if (before.empty()) {
    if (!mask_changed) {
      add_rect(c, layer.id, {});
    }
    return;
  }
  layer.raster = transform_raster(layer.raster, m, mode, c.pool);
  add_rect(c, layer.id, unite(before, layer.raster.bounds()));
}

SelectMode parse_mode(const Json &args) {
  SelectMode mode = SelectMode::Replace;
  if (has_field(args, "mode") && !parse_select_mode(get_string(args, "mode"), mode)) {
    fail(StatusCode::InvalidArgument, "mode must be \"replace\", \"add\", \"subtract\" or \"intersect\"");
  }
  return mode;
}

double finite_coordinate(const Json &value, const char *key) {
  double v = as_number(value, key);
  if (std::fabs(v) > 1.0e7) {
    fail(StatusCode::InvalidArgument, std::string(key) + ": must be within +-1e7");
  }
  return v;
}

SelectionShape parse_shape(const Json &args) {
  const Json &shape = require_object(args, "shape");
  std::string kind = get_string(shape, "kind");
  SelectionShape out;
  if (kind == "all") {
    out.kind = ShapeKind::All;
    return out;
  }
  if (kind == "rect" || kind == "ellipse") {
    out.kind = kind == "rect" ? ShapeKind::Rect : ShapeKind::Ellipse;
    out.x = finite_coordinate(require_field(shape, "x"), "x");
    out.y = finite_coordinate(require_field(shape, "y"), "y");
    out.w = finite_coordinate(require_field(shape, "w"), "w");
    out.h = finite_coordinate(require_field(shape, "h"), "h");
    if (out.w <= 0.0 || out.h <= 0.0) {
      fail(StatusCode::InvalidArgument, "shape: w and h must be > 0");
    }
    return out;
  }
  if (kind != "polygon") {
    fail(StatusCode::InvalidArgument, "shape.kind must be \"rect\", \"ellipse\", \"polygon\" or \"all\"");
  }
  out.kind = ShapeKind::Polygon;
  const Json &points = require_field(shape, "points");
  if (!points.is_array() || points.size() % 2 != 0 || points.size() < 6) {
    fail(StatusCode::InvalidArgument, "shape.points must be [x0, y0, x1, y1, ...] with at least 3 points");
  }
  out.points.reserve(points.size());
  for (const Json &v : points) {
    out.points.push_back(finite_coordinate(v, "points"));
  }
  return out;
}

double parse_feather(const Json &args, const char *key, bool required) {
  double v = required ? get_number(args, key) : get_number_or(args, key, 0.0);
  if (v < 0.0 || v > kMaxFeather || (required && v <= 0.0)) {
    fail(StatusCode::InvalidArgument,
         std::string(key) + (required ? " must be in (0, 250]" : " must be in [0, 250]"));
  }
  return v;
}

void op_selection_set(OpContext &c, const Json &args) {
  SelectMode mode = parse_mode(args);
  SelectionShape shape = parse_shape(args);
  bool antialias = has_field(args, "antialias") ? get_bool(args, "antialias") : true;
  double feather = parse_feather(args, "feather", false);
  Coverage coverage = rasterize_shape(shape, antialias, c.state.width, c.state.height, c.pool);
  c.state.selection = apply_coverage(selection_of(c.state), coverage, feather, mode, c.pool);
}

std::size_t source_layer(OpContext &c, const Json &op) {
  if (!has_field(op, "target_id")) {
    fail(StatusCode::InvalidArgument, "target_id is required");
  }
  const Json &t = op["target_id"];
  if (!t.is_string()) {
    fail(StatusCode::InvalidArgument, "target_id must be a string");
  }
  int idx = find_layer(c.state, t.get<std::string>());
  if (idx < 0) {
    fail(StatusCode::NotFound, "layer " + t.get<std::string>() + " not found");
  }
  return static_cast<std::size_t>(idx);
}

void op_selection_wand(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = source_layer(c, op);
  const IRect canvas = canvas_of(c.state);
  std::int64_t x = get_int(args, "x");
  std::int64_t y = get_int(args, "y");
  if (x < 0 || y < 0 || x >= canvas.w || y >= canvas.h) {
    fail(StatusCode::InvalidArgument, "seed (x, y) lies outside the canvas");
  }
  FloodParams p;
  p.x = static_cast<int>(x);
  p.y = static_cast<int>(y);
  p.tolerance = static_cast<int>(has_field(args, "tolerance") ? get_int_in(args, "tolerance", 0, 255) : 0);
  p.contiguous = has_field(args, "contiguous") ? get_bool(args, "contiguous") : true;
  std::string sample = get_string_or(args, "sample", "layer");
  if (sample != "layer" && sample != "composite") {
    fail(StatusCode::InvalidArgument, "sample must be \"layer\" or \"composite\"");
  }
  SelectMode mode = parse_mode(args);
  const Raster &raster = c.state.layers[idx].raster;
  Coverage coverage;
  if (sample == "composite") {
    std::vector<CompositeLayer> layers = composite_layers(c.state);
    coverage.grid = flood_select(raster, p, &layers, c.pool);
  } else {
    coverage.grid = flood_select(raster, p, nullptr, c.pool);
  }
  c.state.selection = apply_coverage(selection_of(c.state), coverage, 0.0, mode, c.pool);
}

void op_selection_from_alpha(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = source_layer(c, op);
  SelectMode mode = parse_mode(args);
  Coverage coverage = alpha_coverage(c.state.layers[idx].raster, c.pool);
  c.state.selection = apply_coverage(selection_of(c.state), coverage, 0.0, mode, c.pool);
}

void op_selection_feather(OpContext &c, const Json &args) {
  double radius = parse_feather(args, "radius", true);
  const Mask *current = selection_of(c.state);
  if (!current) {
    fail(StatusCode::InvalidArgument, "there is no selection to feather");
  }
  c.state.selection = feather_selection(*current, radius, c.pool);
}

void op_selection_translate(OpContext &c, const Json &args) {
  std::int64_t dx = get_int(args, "dx");
  std::int64_t dy = get_int(args, "dy");
  const Mask *current = selection_of(c.state);
  if (!current) {
    c.warnings.push_back(c.prefix + "no selection");
    return;
  }
  if (dx == 0 && dy == 0) {
    return;
  }
  dx = std::clamp<std::int64_t>(dx, -static_cast<std::int64_t>(c.state.width), c.state.width);
  dy = std::clamp<std::int64_t>(dy, -static_cast<std::int64_t>(c.state.height), c.state.height);
  c.state.selection = translate_selection(*current, static_cast<int>(dx), static_cast<int>(dy), c.pool);
}

void op_selection_clear(OpContext &c) {
  if (!c.state.selection) {
    c.warnings.push_back(c.prefix + "no selection");
  }
  c.state.selection = nullptr;
}

void op_mask_add(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  MaskSource source = MaskSource::RevealAll;
  if (has_field(args, "from") && !parse_mask_source(get_string(args, "from"), source)) {
    fail(StatusCode::InvalidArgument,
         "from must be \"reveal_all\", \"hide_all\", \"selection\" or \"selection_inverse\"");
  }
  Layer &layer = c.state.layers[idx];
  if (layer.mask) {
    fail(StatusCode::InvalidArgument, "layer " + layer.id + " already has a mask");
  }
  MaskPtr selection = selection_of(c.state) ? c.state.selection : nullptr;
  layer.mask = make_layer_mask(source, selection, c.state.width, c.state.height, c.pool);
  c.mask_rects[layer.id] = canvas_of(c.state);
}

void op_mask_delete(OpContext &c, const Json &op) {
  std::size_t idx = target_index(c, op);
  mask_for(c, idx);
  Layer &layer = c.state.layers[idx];
  layer.mask.reset();
  c.mask_rects[layer.id] = canvas_of(c.state);
}

void op_mask_apply(OpContext &c, const Json &op) {
  std::size_t idx = target_index(c, op);
  LayerMask &mask = mask_for(c, idx);
  require_raster(c, idx);
  Layer &layer = c.state.layers[idx];
  IRect rect = apply_mask_to_alpha(layer.raster, mask, c.pool);
  if (!rect.empty()) {
    add_rect(c, layer.id, rect);
  }
  layer.mask.reset();
  c.mask_rects[layer.id] = canvas_of(c.state);
}

void op_mask_enable(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  bool enabled = get_bool(args, "enabled");
  mask_for(c, idx).enabled = enabled;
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

Json parse_text(const Json &args) {
  const Json &text = require_object(args, "text");
  get_string(text, "content");
  get_string(text, "font");
  auto positive = [&](const char *key) {
    double v = get_number(text, key);
    if (!(v > 0.0) || v > 1.0e6) {
      fail(StatusCode::InvalidArgument, std::string("text.") + key + " must be in (0, 1e6]");
    }
  };
  positive("size");
  positive("leading");
  parse_color(require_field(text, "color"), 3, "text.color");
  finite_coordinate(require_field(text, "x"), "text.x");
  finite_coordinate(require_field(text, "y"), "text.y");
  std::string align = get_string(text, "align");
  if (align != "left" && align != "center" && align != "right") {
    fail(StatusCode::InvalidArgument, "text.align must be \"left\", \"center\" or \"right\"");
  }
  get_bool(text, "antialias");
  return text;
}

Raster text_raster(OpContext &c, const Json &args) {
  const Json &rect = require_object(args, "rect");
  const std::int64_t lim = std::int64_t{1} << 30;
  std::int64_t x = get_int_in(rect, "x", -lim, lim);
  std::int64_t y = get_int_in(rect, "y", -lim, lim);
  std::int64_t w = get_int_in(rect, "w", 0, kMaxCanvas * 4);
  std::int64_t h = get_int_in(rect, "h", 0, kMaxCanvas * 4);
  std::int64_t bi = get_int_or(args, "binary_index", 0);
  if (bi < 0 || static_cast<std::size_t>(bi) >= c.binaries.size()) {
    fail(StatusCode::InvalidArgument, "binary_index " + std::to_string(bi) + " has no binary in the request");
  }
  const BinarySlice &slice = c.binaries[static_cast<std::size_t>(bi)];
  std::size_t expected = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4;
  if (slice.size != expected) {
    fail(StatusCode::InvalidArgument, "binary has " + std::to_string(slice.size) + " bytes, rect needs w * h * 4 = " +
                                          std::to_string(expected));
  }
  Raster raster(c.state.width, c.state.height);
  IRect target = clip_rect64(x, y, w, h, canvas_of(c.state));
  if (!target.empty()) {
    const std::uint8_t *src =
        slice.data + static_cast<std::size_t>(target.y - y) * static_cast<std::size_t>(w) * 4 +
        static_cast<std::size_t>(target.x - x) * 4;
    write_pixels(raster, target.x, target.y, src, target.w, target.h, static_cast<std::size_t>(w) * 4, c.pool);
  } else if (w > 0 && h > 0) {
    c.warnings.push_back(c.prefix + "text pixels lie outside the canvas");
  }
  return raster;
}

void op_text_create(OpContext &c, const Json &args) {
  Json text = parse_text(args);
  Layer layer;
  layer.id = new_layer_id(c);
  layer.name = get_string_or(args, "name", text["content"].get<std::string>());
  std::size_t index = insert_index(c, args);
  layer.raster = text_raster(c, args);
  layer.text = std::move(text);
  c.touched.insert(layer.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(index), std::move(layer));
}

std::size_t text_target(OpContext &c, const Json &op) {
  std::size_t idx = target_index(c, op);
  if (!c.state.layers[idx].text) {
    fail(StatusCode::InvalidArgument, "layer " + c.state.layers[idx].id + " is not a text layer");
  }
  return idx;
}

void op_text_update(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = text_target(c, op);
  Json text = parse_text(args);
  Raster raster = text_raster(c, args);
  Layer &layer = c.state.layers[idx];
  IRect rect = unite(layer.raster.bounds(), raster.bounds());
  layer.raster = std::move(raster);
  layer.text = std::move(text);
  ++layer.text_version;
  if (!rect.empty()) {
    add_rect(c, layer.id, rect);
  }
}

void op_layer_rasterize(OpContext &c, const Json &op) {
  std::size_t idx = text_target(c, op);
  c.state.layers[idx].text.reset();
}

void apply_one(OpContext &c, const Json &op) {
  if (!op.is_object()) {
    fail(StatusCode::InvalidArgument, "operation must be an object");
  }
  std::string name = get_string(op, "op");
  static const Json kEmpty = Json::object();
  const Json &args = has_field(op, "args") ? op["args"] : kEmpty;
  if (!args.is_object()) {
    fail(StatusCode::InvalidArgument, "args must be an object");
  }
  if (name == "layer.create") {
    op_layer_create(c, args);
  } else if (name == "layer.delete") {
    op_layer_delete(c, op);
  } else if (name == "layer.duplicate") {
    op_layer_duplicate(c, op, args);
  } else if (name == "layer.rename") {
    std::size_t idx = target_index(c, op);
    c.state.layers[idx].name = get_string(args, "name");
  } else if (name == "layer.opacity.set") {
    std::size_t idx = target_index(c, op);
    c.state.layers[idx].opacity = get_unit(args, "opacity", 1.0, true);
  } else if (name == "layer.visibility.set") {
    std::size_t idx = target_index(c, op);
    c.state.layers[idx].visible = get_bool(args, "visible");
  } else if (name == "layer.blend.set") {
    std::size_t idx = target_index(c, op);
    BlendMode mode;
    if (!parse_blend_mode(get_string(args, "mode"), mode)) {
      fail(StatusCode::InvalidArgument, "unknown blend mode " + args["mode"].get<std::string>());
    }
    c.state.layers[idx].blend = mode;
  } else if (name == "layer.reorder") {
    op_layer_reorder(c, op, args);
  } else if (name == "layer.translate") {
    op_layer_translate(c, op, args);
  } else if (name == "layer.merge_down") {
    op_layer_merge_down(c, op);
  } else if (name == "stroke.apply") {
    op_stroke_apply(c, op, args);
  } else if (name == "fill.apply") {
    op_fill_apply(c, op, args);
  } else if (name == "pixels.clear") {
    op_pixels_clear(c, op, args);
  } else if (name == "filter.apply") {
    op_filter_apply(c, op, args);
  } else if (name == "image.place") {
    op_image_place(c, args);
  } else if (name == "fill.flood") {
    op_fill_flood(c, op, args);
  } else if (name == "gradient.apply") {
    op_gradient_apply(c, op, args);
  } else if (name == "canvas.crop") {
    op_canvas_crop(c, args);
  } else if (name == "canvas.resize") {
    op_canvas_resize(c, args);
  } else if (name == "image.resize") {
    op_image_resize(c, args);
  } else if (name == "layer.transform") {
    op_layer_transform(c, op, args);
  } else if (name == "selection.set") {
    op_selection_set(c, args);
  } else if (name == "selection.wand") {
    op_selection_wand(c, op, args);
  } else if (name == "selection.from_alpha") {
    op_selection_from_alpha(c, op, args);
  } else if (name == "selection.invert") {
    c.state.selection = invert_selection(selection_of(c.state), c.state.width, c.state.height, c.pool);
  } else if (name == "selection.feather") {
    op_selection_feather(c, args);
  } else if (name == "selection.translate") {
    op_selection_translate(c, args);
  } else if (name == "selection.clear") {
    op_selection_clear(c);
  } else if (name == "adjust.apply") {
    op_adjust_apply(c, op, args);
  } else if (name == "mask.add") {
    op_mask_add(c, op, args);
  } else if (name == "mask.delete") {
    op_mask_delete(c, op);
  } else if (name == "mask.apply") {
    op_mask_apply(c, op);
  } else if (name == "mask.enable") {
    op_mask_enable(c, op, args);
  } else if (name == "pixels.move") {
    op_pixels_move(c, op, args);
  } else if (name == "text.create") {
    op_text_create(c, args);
  } else if (name == "text.update") {
    op_text_update(c, op, args);
  } else if (name == "layer.rasterize") {
    op_layer_rasterize(c, op);
  } else {
    fail(StatusCode::Unsupported, "unknown op " + name);
  }
}

bool is_binary_op(const std::string &name) {
  return name == "image.place" || name == "text.create" || name == "text.update";
}

std::uint32_t read_u32(const std::uint8_t *p) {
  return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

}

const std::vector<std::string> &supported_ops() { return kOps; }

TxHeader parse_transaction(const Json &tx, const std::string &document_id) {
  if (!tx.is_object()) {
    fail(StatusCode::InvalidArgument, "transaction must be an object");
  }
  if (has_field(tx, "schema_version") && get_string(tx, "schema_version") != "1.0") {
    fail(StatusCode::InvalidArgument, "transaction.schema_version must be \"1.0\"");
  }
  TxHeader h;
  h.transaction_id = get_string(tx, "transaction_id");
  if (h.transaction_id.empty()) {
    fail(StatusCode::InvalidArgument, "transaction_id must not be empty");
  }
  if (has_field(tx, "document_id") && get_string(tx, "document_id") != document_id) {
    fail(StatusCode::InvalidArgument, "transaction.document_id does not match payload.document_id");
  }
  std::int64_t rev = get_int(tx, "expected_revision");
  if (rev < 0) {
    fail(StatusCode::InvalidArgument, "expected_revision must be >= 0");
  }
  h.expected_revision = static_cast<std::uint64_t>(rev);
  h.origin = get_string(tx, "origin");
  if (h.origin != "human" && h.origin != "agent" && h.origin != "automation" && h.origin != "plugin") {
    fail(StatusCode::InvalidArgument, "origin must be human, agent, automation or plugin");
  }
  h.label = get_string_or(tx, "label", "");
  const Json &ops = require_field(tx, "operations");
  if (!ops.is_array() || ops.empty()) {
    fail(StatusCode::InvalidArgument, "operations must be a non-empty array");
  }
  return h;
}

void check_policy(const Json &tx, const TxHeader &header) {
  if (!has_field(tx, "policy")) {
    fail(StatusCode::PermissionDenied, "transaction has no policy");
  }
  const Json &policy = tx["policy"];
  if (!policy.is_object()) {
    fail(StatusCode::InvalidArgument, "policy must be an object");
  }
  bool write = false;
  if (has_field(policy, "scopes")) {
    const Json &scopes = policy["scopes"];
    if (!scopes.is_array()) {
      fail(StatusCode::InvalidArgument, "policy.scopes must be an array");
    }
    for (const Json &s : scopes) {
      if (s.is_string() && s.get<std::string>() == "document:write") {
        write = true;
      }
    }
  }
  if (!write) {
    fail(StatusCode::PermissionDenied, "principal lacks scope document:write");
  }
  bool approved = has_field(policy, "approved") && policy["approved"].is_boolean() && policy["approved"].get<bool>();
  if (header.origin == "agent" && !approved) {
    fail(StatusCode::PermissionDenied, "agent transactions require approved: true");
  }
}

std::vector<BinarySlice> split_binaries(const Json &operations, const std::vector<std::uint8_t> &binary) {
  std::size_t binary_ops = 0;
  for (const Json &op : operations) {
    if (op.is_object() && op.contains("op") && op["op"].is_string() && is_binary_op(op["op"].get<std::string>())) {
      ++binary_ops;
    }
  }
  std::vector<BinarySlice> out;
  if (binary_ops == 0) {
    return out;
  }
  if (binary_ops == 1) {
    out.push_back({binary.data(), binary.size()});
    return out;
  }
  if (binary.size() < 4) {
    fail(StatusCode::InvalidArgument, "binary container: missing count");
  }
  std::uint32_t count = read_u32(binary.data());
  std::size_t pos = 4;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (binary.size() - pos < 4) {
      fail(StatusCode::InvalidArgument, "binary container: truncated length");
    }
    std::uint32_t len = read_u32(binary.data() + pos);
    pos += 4;
    if (binary.size() - pos < len) {
      fail(StatusCode::InvalidArgument, "binary container: truncated entry");
    }
    out.push_back({binary.data() + pos, len});
    pos += len;
  }
  return out;
}

TxOutcome apply_operations(const Document &doc, const Json &operations, const std::vector<BinarySlice> &binaries,
                           std::uint64_t &next_layer_id, ThreadPool &pool) {
  TxOutcome out;
  out.state = doc.state;
  OpContext c{doc, out.state, out.rects, out.mask_rects, out.touched, out.warnings, binaries, next_layer_id, pool, ""};
  for (std::size_t i = 0; i < operations.size(); ++i) {
    const Json &op = operations[i];
    std::string label = "operations[" + std::to_string(i) + "]";
    if (op.is_object() && op.contains("op") && op["op"].is_string()) {
      label += " (" + op["op"].get<std::string>() + ")";
    }
    c.prefix = label + ": ";
    try {
      apply_one(c, op);
    } catch (const Error &e) {
      throw Error(e.code(), c.prefix + e.what());
    } catch (const Json::exception &e) {
      throw Error(StatusCode::InvalidArgument, c.prefix + e.what());
    }
  }
  return out;
}

}
