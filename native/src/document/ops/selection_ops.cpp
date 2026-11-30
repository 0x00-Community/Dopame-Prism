#include "op_context.hpp"

#include "editor/operators/composite.hpp"

#include "editor/operators/quick_select.hpp"
#include "editor/operators/selection_refine.hpp"

#include "editor/base/tile_grid.hpp"
#include "editor/document/args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/operators/flood.hpp"
#include "editor/operators/focus_area.hpp"
#include "editor/operators/layer_mask.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/operators/selection.hpp"
#include "editor/operators/selection_modify.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace editor {

namespace ops {

namespace {

SelectMode parse_mode(const Json &args) {
  const SelectMode mode = get_enum_or(args, "mode", kSelectModeNames, SelectMode::Replace, true);
  return mode;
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
    fail(StatusCode::InvalidArgument, std::string(key) + (required ? " must be in (0, 250]" : " must be in [0, 250]"));
  }
  return v;
}

void op_selection_set(OpContext &c, const Json &args) {
  SelectMode mode = parse_mode(args);
  SelectionShape shape = parse_shape(args);
  bool antialias = get_bool_or(args, "antialias", true);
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
  if (c.state.layers[static_cast<std::size_t>(idx)].group) {
    fail(StatusCode::InvalidArgument, "the source is a layer group, which has no pixels");
  }
  if (c.state.layers[static_cast<std::size_t>(idx)].adjust) {
    fail(StatusCode::InvalidArgument, "the source is an adjustment layer, which has no pixels");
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
  p.contiguous = get_bool_or(args, "contiguous", true);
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

void op_selection_grow(OpContext &c, const Json &op, const Json &args) {
  const Mask *current = selection_of(c.state);
  if (!current) {
    fail(StatusCode::InvalidArgument, "there is no selection to grow");
  }
  std::size_t idx = source_layer(c, op);
  const int tol = static_cast<int>(has_field(args, "tolerance") ? get_int_in(args, "tolerance", 0, 255) : 32);
  const bool similar = get_bool_or(args, "similar", false);
  std::string sample = get_string_or(args, "sample", "layer");
  if (sample != "layer" && sample != "composite") {
    fail(StatusCode::InvalidArgument, "sample must be \"layer\" or \"composite\"");
  }
  const IRect canvas = canvas_of(c.state);
  const std::size_t w = static_cast<std::size_t>(canvas.w);
  const std::size_t h = static_cast<std::size_t>(canvas.h);
  std::vector<CompositeLayer> layers;
  if (sample == "composite") {
    layers = composite_layers(c.state);
  }
  const Raster &raster = c.state.layers[idx].raster;
  constexpr int kBand = 256;
  std::vector<std::uint8_t> px(w * kBand * 4);
  std::vector<std::uint8_t> sel(w * h, 0);
  read_selection(*current, canvas, sel.data(), w, c.pool);
  auto band = [&](int y0, int rows) {
    const IRect r{0, y0, canvas.w, rows};
    if (sample == "composite") {
      composite_region(layers, r, px.data(), w * 4, c.pool);
    } else {
      read_pixels(raster, r, px.data(), w * 4, c.pool);
    }
  };
  std::vector<std::uint64_t> bits((std::size_t{1} << 24) / 64, 0);
  int amin = 255;
  int amax = 0;
  for (int y0 = 0; y0 < canvas.h; y0 += kBand) {
    const int rows = std::min(kBand, canvas.h - y0);
    band(y0, rows);
    for (std::size_t i = 0; i < w * static_cast<std::size_t>(rows); ++i) {
      if (sel[static_cast<std::size_t>(y0) * w + i] < 128) {
        continue;
      }
      const std::uint8_t *p = px.data() + i * 4;
      const std::uint32_t key = (static_cast<std::uint32_t>(p[0]) << 16) | (p[1] << 8) | p[2];
      bits[key >> 6] |= std::uint64_t{1} << (key & 63);
      amin = std::min<int>(amin, p[3]);
      amax = std::max<int>(amax, p[3]);
    }
  }
  if (amin > amax) {
    return;
  }
  if (tol > 0) {
    auto get = [&](const std::vector<std::uint64_t> &b, std::uint32_t k) { return (b[k >> 6] >> (k & 63)) & 1u; };
    for (int axis = 0; axis < 3; ++axis) {
      const int shift = axis * 8;
      std::vector<std::uint64_t> out(bits.size(), 0);
      c.pool.parallel_for(256, [&](std::size_t outer) {
        for (std::uint32_t mid = 0; mid < 256; ++mid) {
          std::uint32_t base = 0;
          const std::uint32_t a = static_cast<std::uint32_t>(outer);
          if (axis == 0) {
            base = (a << 16) | (mid << 8);
          } else if (axis == 1) {
            base = (a << 16) | mid;
          } else {
            base = (a << 8) | mid;
          }
          int count = 0;
          auto at = [&](int v) { return base | (static_cast<std::uint32_t>(v) << shift); };
          for (int v = 0; v <= std::min(255, tol); ++v) {
            count += static_cast<int>(get(bits, at(v)));
          }
          for (int v = 0; v < 256; ++v) {
            if (count > 0) {
              const std::uint32_t k = at(v);
              __atomic_fetch_or(&out[k >> 6], std::uint64_t{1} << (k & 63), __ATOMIC_RELAXED);
            }
            if (v - tol >= 0) {
              count -= static_cast<int>(get(bits, at(v - tol)));
            }
            if (v + tol + 1 <= 255) {
              count += static_cast<int>(get(bits, at(v + tol + 1)));
            }
          }
        }
      });
      bits.swap(out);
    }
  }
  const int alo = amin - tol;
  const int ahi = amax + tol;
  std::vector<std::uint8_t> ok(w * h, 0);
  for (int y0 = 0; y0 < canvas.h; y0 += kBand) {
    const int rows = std::min(kBand, canvas.h - y0);
    band(y0, rows);
    c.pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
      for (std::size_t x = 0; x < w; ++x) {
        const std::uint8_t *p = px.data() + (r * w + x) * 4;
        const std::uint32_t key = (static_cast<std::uint32_t>(p[0]) << 16) | (p[1] << 8) | p[2];
        ok[(static_cast<std::size_t>(y0) + r) * w + x] =
            ((bits[key >> 6] >> (key & 63)) & 1u) && p[3] >= alo && p[3] <= ahi ? 1 : 0;
      }
    });
  }
  std::vector<std::uint8_t> out = sel;
  if (similar) {
    for (std::size_t i = 0; i < w * h; ++i) {
      if (ok[i]) {
        out[i] = 255;
      }
    }
  } else {
    std::vector<std::uint32_t> queue;
    for (std::size_t i = 0; i < w * h; ++i) {
      if (sel[i] >= 128) {
        queue.push_back(static_cast<std::uint32_t>(i));
      }
    }
    while (!queue.empty()) {
      const std::uint32_t i = queue.back();
      queue.pop_back();
      const std::size_t x = i % w;
      const std::size_t y = i / w;
      auto visit = [&](std::size_t j) {
        if (ok[j] && out[j] != 255) {
          out[j] = 255;
          queue.push_back(static_cast<std::uint32_t>(j));
        }
      };
      if (x > 0)
        visit(i - 1);
      if (x + 1 < w)
        visit(i + 1);
      if (y > 0)
        visit(i - w);
      if (y + 1 < h)
        visit(i + w);
    }
  }
  Coverage coverage;
  coverage.grid = Mask(canvas.w, canvas.h);
  for (int ty = 0; ty < coverage.grid.tiles_y(); ++ty) {
    for (int tx = 0; tx < coverage.grid.tiles_x(); ++tx) {
      const IRect tr = coverage.grid.tile_rect(tx, ty);
      auto tile = std::make_shared<MaskTile>();
      std::memset(tile->px, 0, kMaskTilePixels);
      for (int y = 0; y < tr.h; ++y) {
        std::memcpy(tile->px + static_cast<std::size_t>(y) * kTileSize,
                    out.data() + static_cast<std::size_t>(tr.y + y) * w + static_cast<std::size_t>(tr.x),
                    static_cast<std::size_t>(tr.w));
      }
      coverage.grid.set_tile(tx, ty, finish_mask_tile(std::move(tile), {0, 0, tr.w, tr.h}));
    }
  }
  c.state.selection = apply_coverage(nullptr, coverage, 0.0, SelectMode::Replace, c.pool);
}

void op_selection_quick(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = source_layer(c, op);
  const double size = get_number(args, "size");
  if (!(size >= 1.0 && size <= 5000.0)) {
    fail(StatusCode::InvalidArgument, "size must be in [1, 5000]");
  }
  const Json &dabs = require_field(args, "dabs");
  if (!dabs.is_array() || dabs.empty() || dabs.size() % 2 != 0) {
    fail(StatusCode::InvalidArgument, "dabs must be a flat array [x0, y0, x1, y1, ...]");
  }
  std::string sample = get_string_or(args, "sample", "layer");
  if (sample != "layer" && sample != "composite") {
    fail(StatusCode::InvalidArgument, "sample must be \"layer\" or \"composite\"");
  }
  const bool enhance = get_bool_or(args, "enhance_edge", false);
  const SelectMode mode = parse_mode(args);
  std::vector<double> pts(dabs.size());
  for (std::size_t i = 0; i < dabs.size(); ++i) {
    pts[i] = finite_coordinate(dabs[i], "dabs");
  }
  const IRect canvas = canvas_of(c.state);
  std::vector<CompositeLayer> layers;
  if (sample == "composite") {
    layers = composite_layers(c.state);
  }
  const Raster &raster = c.state.layers[idx].raster;
  RgbaReader read = [&](const IRect &rect, std::uint8_t *dst, std::size_t stride) {
    if (sample == "composite") {
      composite_region(layers, rect, dst, stride, c.pool);
    } else {
      read_pixels(raster, rect, dst, stride, c.pool);
    }
  };
  const Layer &layer = c.state.layers[idx];
  const bool drops_transparent = sample == "layer" && !layer.shape && !layer.fill_layer && !layer.smart;
  if (drops_transparent && raster.bounds().empty()) {
    c.state.selection = nullptr;
    return;
  }
  const Mask *existing = selection_of(c.state);
  const QuickBias bias = mode == SelectMode::Add ? QuickBias::Add
                         : mode == SelectMode::Subtract ? QuickBias::Subtract
                                                         : QuickBias::None;
  QuickRegion region;
  if (!quick_select(read, canvas.w, canvas.h, pts, size, existing, bias, c.pool, region)) {
    if (mode == SelectMode::Replace) {
      c.state.selection = nullptr;
    }
    return;
  }
  MaskPtr grid = mask_from_bytes(canvas.w, canvas.h, 0, region.rect, region.cover.data(),
                                 static_cast<std::size_t>(region.rect.w), c.pool);
  if (enhance && !grid->empty()) {
    RefineParams params;
    params.radius = 4;
    params.contrast = 25.0;
    MaskPtr refined = refine_selection(*grid, params, read, canvas.w, canvas.h, c.pool);
    const IRect sb = refined->bounds();
    const IRect r = intersect(IRect{sb.x - 13, sb.y - 13, sb.w + 26, sb.h + 26}, canvas);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(r.w) * static_cast<std::size_t>(r.h));
    read_selection(*refined, r, bytes.data(), static_cast<std::size_t>(r.w), c.pool);
    enhance_rim(bytes, r.w, r.h, 4.0f, 0.01f);
    grid = mask_from_bytes(canvas.w, canvas.h, 0, r, bytes.data(), static_cast<std::size_t>(r.w), c.pool);
  }
  Coverage coverage;
  coverage.grid = *grid;
  c.state.selection = apply_coverage(existing, coverage, 0.0, mode, c.pool);
  if (drops_transparent && c.state.selection) {
    const Coverage opaque = opaque_coverage(raster, *c.state.selection, c.pool);
    c.state.selection = apply_coverage(c.state.selection.get(), opaque, 0.0, SelectMode::Intersect, c.pool);
  }
}

void op_selection_from_alpha(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = source_layer(c, op);
  SelectMode mode = parse_mode(args);
  Coverage coverage = alpha_coverage(c.state.layers[idx].raster, c.pool);
  c.state.selection = apply_coverage(selection_of(c.state), coverage, 0.0, mode, c.pool);
}

void op_selection_from_mask(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = source_layer(c, op);
  const Layer &layer = c.state.layers[idx];
  if (!layer.mask) {
    fail(StatusCode::NotFound, "layer " + layer.id + " has no mask");
  }
  SelectMode mode = parse_mode(args);
  const IRect canvas = canvas_of(c.state);
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(canvas.w) * static_cast<std::size_t>(canvas.h));
  read_layer_mask(*layer.mask, canvas, bytes.data(), static_cast<std::size_t>(canvas.w), c.pool);
  MaskPtr grid =
      mask_from_bytes(canvas.w, canvas.h, 0, canvas, bytes.data(), static_cast<std::size_t>(canvas.w), c.pool);
  Coverage coverage{*grid, 255};
  c.state.selection = apply_coverage(selection_of(c.state), coverage, 0.0, mode, c.pool);
}

void op_selection_from_bitmap(OpContext &c, const Json &, const Json &args) {
  SelectMode mode = parse_mode(args);
  const Json &rect = require_object(args, "rect");
  const std::int64_t lim = std::int64_t{1} << 30;
  const std::int64_t x = get_int_in(rect, "x", -lim, lim);
  const std::int64_t y = get_int_in(rect, "y", -lim, lim);
  const std::int64_t w = get_int_in(rect, "w", 0, kMaxCanvas * 4);
  const std::int64_t h = get_int_in(rect, "h", 0, kMaxCanvas * 4);
  const BinarySlice &slice = request_binary(c, args);
  if (slice.size != static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4) {
    fail(StatusCode::InvalidArgument, "binary must hold w * h RGBA pixels; the alpha becomes the selection");
  }
  const IRect canvas = canvas_of(c.state);
  const IRect target = clip_rect64(x, y, w, h, canvas);
  std::vector<std::uint8_t> alpha(static_cast<std::size_t>(std::max(0, target.w)) * static_cast<std::size_t>(std::max(0, target.h)));
  for (int row = 0; row < target.h; ++row) {
    const std::uint8_t *src = slice.data + (static_cast<std::size_t>(target.y + row - y) * static_cast<std::size_t>(w) +
                                            static_cast<std::size_t>(target.x - x)) * 4;
    for (int col = 0; col < target.w; ++col) {
      alpha[static_cast<std::size_t>(row) * static_cast<std::size_t>(target.w) + static_cast<std::size_t>(col)] = src[col * 4 + 3];
    }
  }
  MaskPtr grid = mask_from_bytes(canvas.w, canvas.h, 0, target, alpha.data(), static_cast<std::size_t>(target.w), c.pool);
  c.state.selection = apply_coverage(selection_of(c.state), Coverage{*grid, 255}, 0.0, mode, c.pool);
  if (!c.state.selection) {
    c.warnings.push_back(c.prefix + "no pixels are selected");
  }
}

void op_selection_feather(OpContext &c, const Json &args) {
  double radius = parse_feather(args, "radius", true);
  const Mask *current = selection_of(c.state);
  if (!current) {
    fail(StatusCode::InvalidArgument, "there is no selection to feather");
  }
  c.state.selection = feather_selection(*current, radius, c.pool);
}

RefineStroke parse_refine_stroke(const Json &value) {
  if (!value.is_object()) {
    fail(StatusCode::InvalidArgument, "each Select and Mask stroke must be an object");
  }
  RefineStroke s;
  const std::string kind = get_string(value, "kind");
  if (kind == "refine") {
    s.kind = RefineStrokeKind::Refine;
  } else if (kind == "add") {
    s.kind = RefineStrokeKind::Add;
  } else if (kind == "subtract") {
    s.kind = RefineStrokeKind::Subtract;
  } else {
    fail(StatusCode::InvalidArgument, "stroke kind must be refine, add or subtract");
  }
  s.size = get_number(value, "size");
  if (!(s.size >= 1.0 && s.size <= 2500.0)) {
    fail(StatusCode::InvalidArgument, "stroke size must be in [1, 2500]");
  }
  const Json &points = value.contains("points") ? value["points"] : Json();
  if (!points.is_array() || points.empty() || points.size() % 2 != 0 || points.size() > 200000) {
    fail(StatusCode::InvalidArgument, "stroke points must be a non-empty array of x, y pairs");
  }
  s.points.reserve(points.size());
  for (const Json &v : points) {
    if (!v.is_number() || !std::isfinite(v.get<double>()) || std::fabs(v.get<double>()) > 1e6) {
      fail(StatusCode::InvalidArgument, "stroke points must be finite numbers");
    }
    s.points.push_back(v.get<double>());
  }
  return s;
}

void op_selection_refine(OpContext &c, const Json &op, const Json &args) {
  const Mask *current = selection_of(c.state);
  RefineParams p;
  p.radius = static_cast<int>(has_field(args, "radius") ? get_int_in(args, "radius", 0, 250) : 0);
  auto number = [&](const char *key, double lo, double hi) {
    if (!has_field(args, key)) {
      return 0.0;
    }
    const double v = get_number(args, key);
    if (!(v >= lo && v <= hi)) {
      fail(StatusCode::InvalidArgument,
           std::string(key) + " must be in [" + Json(lo).dump() + ", " + Json(hi).dump() + "]");
    }
    return v;
  };
  p.smooth = number("smooth", 0, 100);
  p.feather = number("feather", 0, 250);
  p.contrast = number("contrast", 0, 100);
  p.shift = number("shift", -100, 100);
  p.decontaminate = number("decontaminate", 0, 100);
  p.smart_radius = get_bool_or(args, "smart_radius", false);
  const bool show_edge = get_bool_or(args, "show_edge", false);
  if (has_field(args, "strokes")) {
    const Json &list = args["strokes"];
    if (!list.is_array() || list.size() > 4096) {
      fail(StatusCode::InvalidArgument, "strokes must be an array of at most 4096 strokes");
    }
    for (const Json &s : list) {
      p.strokes.push_back(parse_refine_stroke(s));
    }
  }
  const std::string output = get_string_or(args, "output", "selection");
  const bool to_layer = output == "new_layer" || output == "new_layer_mask";
  if (output != "selection" && output != "layer_mask" && !to_layer) {
    fail(StatusCode::InvalidArgument, "output must be selection, layer_mask, new_layer or new_layer_mask");
  }
  if (p.decontaminate > 0.0 && !to_layer) {
    fail(StatusCode::InvalidArgument, "Decontaminate Colors outputs to a new layer or a new layer with a layer mask");
  }
  if (show_edge && output != "selection") {
    fail(StatusCode::InvalidArgument, "show_edge is a preview of the selection output");
  }
  bool paints = false;
  for (const RefineStroke &s : p.strokes) {
    paints = paints || s.kind == RefineStrokeKind::Add;
  }
  Mask blank;
  if (!current) {
    if (!paints) {
      fail(StatusCode::InvalidArgument, "Select and Mask needs a selection");
    }
    blank = Mask(c.state.width, c.state.height);
    current = &blank;
  }
  std::size_t idx = 0;
  if (to_layer) {
    idx = target_index(c, op);
    require_raster(c, idx);
    if (c.state.depth != 8) {
      fail(StatusCode::Unsupported, "Select and Mask outputs to a new layer only in 8-bit documents");
    }
  }
  const std::vector<CompositeLayer> program = composite_program(c.state);
  const CompositeLayer *only = program.size() == 1 ? &program[0] : nullptr;
  const bool plain = only && only->op == CompositeOp::Layer && only->raster && only->mode == BlendMode::Normal &&
                     only->opacity >= 1.0f && only->fill >= 1.0f && !only->mask && !only->adjust && !only->low;
  const GuideReader guide = [&](const IRect &rect, std::uint8_t *dst, std::size_t stride) {
    if (!plain) {
      composite_region(program, rect, dst, stride, c.pool);
      return;
    }
    read_pixels(*only->raster, rect, dst, stride, c.pool);
    for (int y = 0; y < rect.h; ++y) {
      std::uint8_t *row = dst + static_cast<std::size_t>(y) * stride;
      for (int x = 0; x < rect.w; ++x) {
        if (row[x * 4 + 3] == 0) {
          std::memset(row + x * 4, 0, 4);
        }
      }
    }
  };
  const Raster *source = to_layer ? &c.state.layers[idx].raster : nullptr;
  const GuideReader colors = [&](const IRect &rect, std::uint8_t *dst, std::size_t stride) {
    read_pixels(*source, rect, dst, stride, c.pool);
  };
  RefineOutput result = refine_selection_tiles(*current, p, guide, to_layer && p.decontaminate > 0.0 ? &colors : nullptr,
                                               c.state.width, c.state.height, c.pool);
  if (output == "selection") {
    MaskPtr shown = std::move(result.alpha);
    if (show_edge) {
      Coverage band{*result.band, 255};
      shown = apply_coverage(shown.get(), band, 0.0, SelectMode::Intersect, c.pool);
    }
    c.state.selection = shown && !shown->empty() ? std::move(shown) : nullptr;
    return;
  }
  if (output == "layer_mask") {
    const std::size_t target = target_index(c, op);
    Layer &layer = c.state.layers[target];
    if (layer.mask) {
      fail(StatusCode::InvalidArgument, "the layer already has a mask; delete it or output to a selection");
    }
    layer.mask = make_layer_mask(MaskSource::Selection, result.alpha, c.state.width, c.state.height, c.pool);
    add_mask_rect(c, layer.id, canvas_of(c.state));
    c.state.selection = nullptr;
    return;
  }
  Layer copy = c.state.layers[idx];
  copy.id = new_layer_id(c);
  copy.name = get_string_or(args, "name", c.state.layers[idx].name + " copy");
  copy.visible = true;
  for (const RefineColorTile &t : result.colors) {
    const IRect r = intersect(copy.raster.tile_rect(t.tx, t.ty), canvas_of(c.state));
    if (r.empty()) {
      continue;
    }
    const std::uint8_t *src = t.rgba.data() + (static_cast<std::size_t>(r.y - t.ty * kTileSize) * kTileSize +
                                               static_cast<std::size_t>(r.x - t.tx * kTileSize)) * 4;
    write_pixels(copy.raster, r.x, r.y, src, r.w, r.h, kTileStride, c.pool);
  }
  copy.mask = make_layer_mask(MaskSource::Selection, result.alpha, c.state.width, c.state.height, c.pool);
  if (output == "new_layer") {
    apply_mask_to_alpha(copy.raster, *copy.mask, c.pool);
    copy.mask.reset();
  }
  c.touched.insert(copy.id);
  c.state.layers[idx].visible = false;
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx + 1), std::move(copy));
  c.state.selection = nullptr;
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
  } else {
    c.state.last_selection = c.state.selection;
  }
  c.state.selection = nullptr;
}

void op_selection_color_range(OpContext &c, const Json &op, const Json &args) {
  ColorRangeSpec spec;
  const std::string range = get_string_or(args, "range", "sampled");
  using Range = ColorRangeSpec::Range;
  if (range == "sampled") {
    const Json &colors = require_field(args, "colors");
    if (!colors.is_array() || colors.empty() || colors.size() > 32) {
      fail(StatusCode::InvalidArgument, "colors must be 1 to 32 [r, g, b] colours");
    }
    for (const Json &col : colors) {
      const Rgba8 v = parse_color(col, 3, "colors");
      spec.colors.push_back({v[0], v[1], v[2]});
    }
  } else if (range == "highlights") {
    spec.range = Range::Highlights;
  } else if (range == "midtones") {
    spec.range = Range::Midtones;
  } else if (range == "shadows") {
    spec.range = Range::Shadows;
  } else {
    fail(StatusCode::InvalidArgument, "range must be \"sampled\", \"highlights\", \"midtones\" or \"shadows\"");
  }
  spec.fuzziness = static_cast<int>(has_field(args, "fuzziness") ? get_int_in(args, "fuzziness", 0, 200) : 40);
  const std::string sample = get_string_or(args, "sample", "composite");
  if (sample != "layer" && sample != "composite") {
    fail(StatusCode::InvalidArgument, "sample must be \"layer\" or \"composite\"");
  }
  const SelectMode mode = parse_mode(args);
  Coverage coverage;
  if (sample == "composite") {
    std::vector<CompositeLayer> layers = composite_layers(c.state);
    coverage = color_range_coverage(c.state.layers.front().raster, &layers, spec, c.pool);
  } else {
    coverage = color_range_coverage(c.state.layers[source_layer(c, op)].raster, nullptr, spec, c.pool);
  }
  c.state.selection = apply_coverage(selection_of(c.state), coverage, 0.0, mode, c.pool);
  if (!c.state.selection) {
    c.warnings.push_back(c.prefix + "no pixels are selected");
  }
}

void op_selection_focus_area(OpContext &c, const Json &args) {
  FocusAreaSpec spec;
  spec.range = has_field(args, "range") ? get_number_in(args, "range", 0.0, 100.0) : -1.0;
  spec.noise = has_field(args, "noise") ? get_number_in(args, "noise", 0.0, 100.0) : 0.0;
  spec.soften = get_bool_or(args, "soften", true);
  const SelectMode mode = parse_mode(args);
  const IRect canvas{0, 0, c.state.width, c.state.height};
  const std::size_t stride = static_cast<std::size_t>(canvas.w) * 4;
  std::vector<std::uint8_t> rgba(stride * static_cast<std::size_t>(canvas.h));
  composite_region(composite_layers(c.state), canvas, rgba.data(), stride, c.pool);
  const std::vector<std::uint8_t> mask = focus_area_mask(rgba.data(), canvas.w, canvas.h, spec, c.pool);
  const MaskPtr grid =
      mask_from_bytes(canvas.w, canvas.h, 0, canvas, mask.data(), static_cast<std::size_t>(canvas.w), c.pool);
  c.state.selection = apply_coverage(selection_of(c.state), Coverage{*grid, 255}, 0.0, mode, c.pool);
  if (!c.state.selection) {
    c.warnings.push_back(c.prefix + "no pixels are selected");
  }
}

void op_selection_modify(OpContext &c, const Json &args) {
  ModifyKind kind;
  if (!parse_modify_kind(get_string(args, "kind"), kind)) {
    fail(StatusCode::InvalidArgument, "kind must be \"expand\", \"contract\", \"border\" or \"smooth\"");
  }
  const int radius = static_cast<int>(get_int_in(args, "radius", 1, kind == ModifyKind::Border ? 200 : 500));
  const Mask *current = selection_of(c.state);
  if (!current) {
    fail(StatusCode::InvalidArgument, "there is no selection to modify");
  }
  c.state.selection = modify_selection(*current, kind, radius, c.pool);
  if (!c.state.selection) {
    c.warnings.push_back(c.prefix + "no pixels are selected");
  }
}

void op_selection_reselect(OpContext &c) {
  if (!c.state.last_selection) {
    fail(StatusCode::InvalidArgument, "there is no selection to reselect");
  }
  if (find_channel(c.state, kQuickMaskId) >= 0) {
    fail(StatusCode::InvalidArgument, "leave Quick Mask mode first");
  }
  c.state.selection = c.state.last_selection;
}

void op_selection_invert(OpContext &c, const Json &, const Json &) {
  c.state.selection = invert_selection(selection_of(c.state), c.state.width, c.state.height, c.pool);
}

}

void add_selection_ops(OpTable &table) {
  table.insert(
      table.end(),
      {
          {"selection.set", [](OpContext &c, const Json &, const Json &args) { op_selection_set(c, args); }, false},
          {"selection.grow", op_selection_grow, false},
          {"selection.quick", op_selection_quick, false},
          {"selection.wand", op_selection_wand, false},
          {"selection.from_alpha", op_selection_from_alpha, false},
          {"selection.from_mask", op_selection_from_mask, false},
          {"selection.from_bitmap", op_selection_from_bitmap, true},
          {"selection.refine", op_selection_refine, false},
          {"selection.feather", [](OpContext &c, const Json &, const Json &args) { op_selection_feather(c, args); },
           false},
          {"selection.translate", [](OpContext &c, const Json &, const Json &args) { op_selection_translate(c, args); },
           false},
          {"selection.clear", [](OpContext &c, const Json &, const Json &) { op_selection_clear(c); }, false},
          {"selection.reselect", [](OpContext &c, const Json &, const Json &) { op_selection_reselect(c); }, false},
          {"selection.modify", [](OpContext &c, const Json &, const Json &args) { op_selection_modify(c, args); },
           false},
          {"selection.color_range", op_selection_color_range, false},
          {"selection.focus_area",
           [](OpContext &c, const Json &, const Json &args) { op_selection_focus_area(c, args); }, false},
          {"selection.invert", op_selection_invert, false},
      });
}

}

}
