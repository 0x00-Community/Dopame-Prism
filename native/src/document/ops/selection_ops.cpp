#include "op_context.hpp"

#include "editor/args.hpp"
#include "editor/flood.hpp"
#include "editor/layer_tree.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/selection_modify.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cstring>

namespace editor {

namespace ops {

namespace {

SelectMode parse_mode(const Json &args) {
  SelectMode mode = SelectMode::Replace;
  if (has_field(args, "mode") && !parse_select_mode(get_string(args, "mode"), mode)) {
    fail(StatusCode::InvalidArgument, "mode must be \"replace\", \"add\", \"subtract\" or \"intersect\"");
  }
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

// Select > Grow / Similar (protocol §5.6): pixels whose colour lies within `tolerance`
// (per channel, as the Magic Wand) of a colour in the selection (coverage >= 128), and
// whose alpha lies within `tolerance` of the selection's alpha range, join it — the
// adjacent ones (4-connected, Grow) or all of them (Similar). The selected colours are
// marked in a 256^3 bitset that is dilated by the tolerance along each axis.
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
  // The selected colours, and their alpha range.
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
    return; // nothing selected strongly enough
  }
  // Dilate by `tol` along blue, green, red (a max filter per axis on the bitset).
  if (tol > 0) {
    auto get = [&](const std::vector<std::uint64_t> &b, std::uint32_t k) { return (b[k >> 6] >> (k & 63)) & 1u; };
    for (int axis = 0; axis < 3; ++axis) {
      const int shift = axis * 8; // 0 blue, 8 green, 16 red
      std::vector<std::uint64_t> out(bits.size(), 0);
      c.pool.parallel_for(256, [&](std::size_t outer) {
        for (std::uint32_t mid = 0; mid < 256; ++mid) {
          // The two other axes fixed; run along `axis` with a sliding count.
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
              // Distinct `outer` values write distinct words only for axis 0; guard others.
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

// Quick Selection (protocol §5.6): the brushed pixels are seeds; their colours, in a
// 16^3 grid dilated by one cell, are the region's colour model; the region floods out
// (4-connected) from the seeds through pixels whose colour cell is in the model and
// whose edge strength (Sobel / 4, the strongest channel) stays below 48 — over the
// whole canvas up to 4096^2, else within the stroke's box grown by max(4 x size, 2048).
// The result is added to the selection (or subtracted, or replaces it).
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
  const SelectMode mode = parse_mode(args);
  const IRect canvas = canvas_of(c.state);
  const double r = size / 2.0;
  std::vector<double> pts(dabs.size());
  IRect stroke;
  for (std::size_t i = 0; i < dabs.size(); ++i) {
    pts[i] = dabs[i].get<double>();
  }
  for (std::size_t i = 0; i + 1 < pts.size(); i += 2) {
    const int x0 = static_cast<int>(std::floor(pts[i] - r));
    const int y0 = static_cast<int>(std::floor(pts[i + 1] - r));
    const int d = static_cast<int>(std::ceil(2 * r)) + 1;
    stroke = unite(stroke, IRect{x0, y0, d, d});
  }
  // The whole canvas up to 4096 x 4096 pixels; beyond that the stroke's box grown by
  // max(4 x size, 2048).
  const bool whole = static_cast<std::int64_t>(canvas.w) * canvas.h <= std::int64_t{4096} * 4096;
  const int grow = static_cast<int>(std::max(std::ceil(4.0 * size), 2048.0));
  const IRect roi =
      whole ? canvas : intersect({stroke.x - grow, stroke.y - grow, stroke.w + 2 * grow, stroke.h + 2 * grow}, canvas);
  if (roi.empty()) {
    return;
  }
  const std::size_t w = static_cast<std::size_t>(roi.w);
  const std::size_t h = static_cast<std::size_t>(roi.h);
  std::vector<std::uint8_t> px(w * h * 4);
  if (sample == "composite") {
    composite_region(composite_layers(c.state), roi, px.data(), w * 4, c.pool);
  } else {
    read_pixels(c.state.layers[idx].raster, roi, px.data(), w * 4, c.pool);
  }
  // Seeds and the colour model.
  std::vector<std::uint8_t> seed(w * h, 0);
  std::vector<std::uint8_t> model(4096, 0);
  auto cell = [&](std::size_t i) {
    const std::uint8_t *p = px.data() + i * 4;
    return (static_cast<int>(p[0] >> 4) << 8) | (static_cast<int>(p[1] >> 4) << 4) | (p[2] >> 4);
  };
  for (std::size_t k = 0; k + 1 < pts.size(); k += 2) {
    const double cx = pts[k] - roi.x;
    const double cy = pts[k + 1] - roi.y;
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - r)));
    const int y1 = std::min(static_cast<int>(h) - 1, static_cast<int>(std::ceil(cy + r)));
    const int x0 = std::max(0, static_cast<int>(std::floor(cx - r)));
    const int x1 = std::min(static_cast<int>(w) - 1, static_cast<int>(std::ceil(cx + r)));
    for (int y = y0; y <= y1; ++y) {
      for (int x = x0; x <= x1; ++x) {
        const double dx = x + 0.5 - cx;
        const double dy = y + 0.5 - cy;
        if (dx * dx + dy * dy <= r * r) {
          const std::size_t i = static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x);
          seed[i] = 1;
          model[static_cast<std::size_t>(cell(i))] = 1;
        }
      }
    }
  }
  std::vector<std::uint8_t> accept(4096, 0);
  for (int rr = 0; rr < 16; ++rr) {
    for (int gg = 0; gg < 16; ++gg) {
      for (int bb = 0; bb < 16; ++bb) {
        if (!model[static_cast<std::size_t>((rr << 8) | (gg << 4) | bb)]) {
          continue;
        }
        for (int dr = -1; dr <= 1; ++dr) {
          for (int dg = -1; dg <= 1; ++dg) {
            for (int db = -1; db <= 1; ++db) {
              const int a = rr + dr;
              const int b = gg + dg;
              const int d = bb + db;
              if (a >= 0 && a < 16 && b >= 0 && b < 16 && d >= 0 && d < 16) {
                accept[static_cast<std::size_t>((a << 8) | (b << 4) | d)] = 1;
              }
            }
          }
        }
      }
    }
  }
  // Edge strength and the flood.
  std::vector<std::uint8_t> ok(w * h, 0);
  c.pool.parallel_for(h, [&](std::size_t y) {
    for (std::size_t x = 0; x < w; ++x) {
      const std::size_t i = y * w + x;
      if (!accept[static_cast<std::size_t>(cell(i))]) {
        continue;
      }
      auto at = [&](std::ptrdiff_t xx, std::ptrdiff_t yy) {
        xx = std::clamp<std::ptrdiff_t>(xx, 0, static_cast<std::ptrdiff_t>(w) - 1);
        yy = std::clamp<std::ptrdiff_t>(yy, 0, static_cast<std::ptrdiff_t>(h) - 1);
        return px.data() + (static_cast<std::size_t>(yy) * w + static_cast<std::size_t>(xx)) * 4;
      };
      const std::ptrdiff_t X = static_cast<std::ptrdiff_t>(x);
      const std::ptrdiff_t Y = static_cast<std::ptrdiff_t>(y);
      float g = 0.0f;
      for (int ch = 0; ch < 3; ++ch) {
        const float gx = (at(X + 1, Y - 1)[ch] + 2.0f * at(X + 1, Y)[ch] + at(X + 1, Y + 1)[ch]) -
                         (at(X - 1, Y - 1)[ch] + 2.0f * at(X - 1, Y)[ch] + at(X - 1, Y + 1)[ch]);
        const float gy = (at(X - 1, Y + 1)[ch] + 2.0f * at(X, Y + 1)[ch] + at(X + 1, Y + 1)[ch]) -
                         (at(X - 1, Y - 1)[ch] + 2.0f * at(X, Y - 1)[ch] + at(X + 1, Y - 1)[ch]);
        g = std::max(g, std::sqrt(gx * gx + gy * gy) * 0.25f);
      }
      ok[i] = g < 48.0f ? 1 : 0;
    }
  });
  std::vector<std::uint8_t> region(w * h, 0);
  std::vector<std::uint32_t> queue;
  for (std::size_t i = 0; i < w * h; ++i) {
    if (seed[i]) {
      region[i] = 255;
      queue.push_back(static_cast<std::uint32_t>(i));
    }
  }
  while (!queue.empty()) {
    const std::uint32_t i = queue.back();
    queue.pop_back();
    const std::size_t x = i % w;
    const std::size_t y = i / w;
    auto visit = [&](std::size_t j) {
      if (ok[j] && !region[j]) {
        region[j] = 255;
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
  Coverage coverage;
  coverage.grid = Mask(canvas.w, canvas.h);
  for (int ty = roi.y / kTileSize; ty <= (roi.bottom() - 1) / kTileSize; ++ty) {
    for (int tx = roi.x / kTileSize; tx <= (roi.right() - 1) / kTileSize; ++tx) {
      const IRect tr = coverage.grid.tile_rect(tx, ty);
      const IRect part = intersect(tr, roi);
      auto tile = std::make_shared<MaskTile>();
      std::memset(tile->px, 0, kMaskTilePixels);
      for (int y = part.y; y < part.bottom(); ++y) {
        std::memcpy(tile->px + static_cast<std::size_t>(y - tr.y) * kTileSize + static_cast<std::size_t>(part.x - tr.x),
                    region.data() + static_cast<std::size_t>(y - roi.y) * w + static_cast<std::size_t>(part.x - roi.x),
                    static_cast<std::size_t>(part.w));
      }
      coverage.grid.set_tile(tx, ty, finish_mask_tile(std::move(tile), {0, 0, tr.w, tr.h}));
    }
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
  } else {
    c.state.last_selection = c.state.selection;
  }
  c.state.selection = nullptr;
}

// Select > Color Range.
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

// Select > Modify > Expand / Contract / Border / Smooth.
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

// Select > Reselect: the selection the last Deselect removed.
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
          {"selection.grow", [](OpContext &c, const Json &op, const Json &args) { op_selection_grow(c, op, args); },
           false},
          {"selection.quick", [](OpContext &c, const Json &op, const Json &args) { op_selection_quick(c, op, args); },
           false},
          {"selection.wand", [](OpContext &c, const Json &op, const Json &args) { op_selection_wand(c, op, args); },
           false},
          {"selection.from_alpha",
           [](OpContext &c, const Json &op, const Json &args) { op_selection_from_alpha(c, op, args); }, false},
          {"selection.feather", [](OpContext &c, const Json &, const Json &args) { op_selection_feather(c, args); },
           false},
          {"selection.translate", [](OpContext &c, const Json &, const Json &args) { op_selection_translate(c, args); },
           false},
          {"selection.clear", [](OpContext &c, const Json &, const Json &) { op_selection_clear(c); }, false},
          {"selection.reselect", [](OpContext &c, const Json &, const Json &) { op_selection_reselect(c); }, false},
          {"selection.modify", [](OpContext &c, const Json &, const Json &args) { op_selection_modify(c, args); },
           false},
          {"selection.color_range",
           [](OpContext &c, const Json &op, const Json &args) { op_selection_color_range(c, op, args); }, false},
          {"selection.invert", [](OpContext &c, const Json &op, const Json &args) { op_selection_invert(c, op, args); },
           false},
      });
}

}

}
