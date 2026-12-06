#include "op_context_internal.hpp"

#include <algorithm>
#include <iterator>

#include "editor/document/args/args.hpp"
#include "editor/document/args/text_args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/text/text_layout.hpp"

namespace editor {

namespace ops {

namespace {

bool warped(const Json &text) {
  if (!has_field(text, "warp")) {
    return false;
  }
  const Json &w = text["warp"];
  return w["style"] != "none" && (w["bend"] != 0 || w["horizontal"] != 0 || w["vertical"] != 0);
}

Raster engine_raster(OpContext &c, const Json &text) {
  if (warped(text)) {
    fail(StatusCode::InvalidArgument, "warped text needs the page's pixels (rect and binary_index)");
  }
  const TextSpec spec = text_spec_from_json(text);
  TextLayout layout = c.typeset.layout(spec, 1.0);
  TextRaster r = c.typeset.rasterize(spec, layout);
  Raster raster(c.state.width, c.state.height);
  IRect target = clip_rect64(r.rect.x, r.rect.y, r.rect.w, r.rect.h, canvas_of(c.state));
  if (!target.empty()) {
    const std::size_t stride = static_cast<std::size_t>(r.rect.w) * 4;
    const std::uint8_t *src = r.rgba.data() + static_cast<std::size_t>(target.y - r.rect.y) * stride +
                              static_cast<std::size_t>(target.x - r.rect.x) * 4;
    write_pixels(raster, target.x, target.y, src, target.w, target.h, stride, c.pool);
  }
  return raster;
}

Raster text_raster(OpContext &c, const Json &args, const char *what = "text") {
  if (std::string(what) == "text" && !has_field(args, "rect") && !has_field(args, "binary_index")) {
    return engine_raster(c, args["text"]);
  }
  const Json &rect = require_object(args, "rect");
  const std::int64_t lim = std::int64_t{1} << 30;
  std::int64_t x = get_int_in(rect, "x", -lim, lim);
  std::int64_t y = get_int_in(rect, "y", -lim, lim);
  std::int64_t w = get_int_in(rect, "w", 0, kMaxCanvas * 4);
  std::int64_t h = get_int_in(rect, "h", 0, kMaxCanvas * 4);
  const BinarySlice &slice = request_binary(c, args);
  std::size_t expected = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4;
  if (slice.size != expected) {
    fail(StatusCode::InvalidArgument,
         "binary has " + std::to_string(slice.size) + " bytes, rect needs w * h * 4 = " + std::to_string(expected));
  }
  Raster raster(c.state.width, c.state.height);
  IRect target = clip_rect64(x, y, w, h, canvas_of(c.state));
  if (!target.empty()) {
    const std::uint8_t *src = slice.data + static_cast<std::size_t>(target.y - y) * static_cast<std::size_t>(w) * 4 +
                              static_cast<std::size_t>(target.x - x) * 4;
    write_pixels(raster, target.x, target.y, src, target.w, target.h, static_cast<std::size_t>(w) * 4, c.pool);
  } else if (w > 0 && h > 0) {
    c.warnings.push_back(c.prefix + what + " pixels lie outside the canvas");
  }
  return raster;
}

void op_text_create(OpContext &c, const Json &args) {
  Json text = parse_text(args);
  Layer layer;
  layer.id = new_layer_id(c);
  layer.name = get_string_or(args, "name", text["content"].get<std::string>());
  std::size_t index = insert_index(c, args);
  layer.parent = insert_parent(c, args, index);
  layer.raster = text_raster(c, args);
  layer.text = std::move(text);
  c.touched.insert(layer.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(index), std::move(layer));
}

void paste_planes(OpContext &c, const Json &args, Layer &layer) {
  const Json &rect = require_object(args, "rect");
  const std::int64_t lim = std::int64_t{1} << 30;
  const std::int64_t x = get_int_in(rect, "x", -lim, lim);
  const std::int64_t y = get_int_in(rect, "y", -lim, lim);
  const std::int64_t w = get_int_in(rect, "w", 0, kMaxCanvas * 4);
  const std::int64_t h = get_int_in(rect, "h", 0, kMaxCanvas * 4);
  const BinarySlice &slice = request_binary(c, args);
  const std::size_t plane = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4;
  if (slice.size != plane * 2) {
    fail(StatusCode::InvalidArgument, "binary has " + std::to_string(slice.size) +
                                          " bytes, a 16-bit paste needs the high and the low plane, w * h * 8 = " +
                                          std::to_string(plane * 2));
  }
  layer.raster = Raster(c.state.width, c.state.height);
  const IRect target = clip_rect64(x, y, w, h, canvas_of(c.state));
  if (target.empty()) {
    if (w > 0 && h > 0) {
      c.warnings.push_back(c.prefix + "pasted pixels lie outside the canvas");
    }
    if (c.state.depth == 16) {
      layer.low = Raster(c.state.width, c.state.height);
    }
    return;
  }
  const std::size_t stride = static_cast<std::size_t>(w) * 4;
  const std::size_t skip = static_cast<std::size_t>(target.y - y) * stride + static_cast<std::size_t>(target.x - x) * 4;
  const std::uint8_t *hi = slice.data + skip;
  const std::uint8_t *lo = slice.data + plane + skip;
  if (c.state.depth == 16) {
    layer.low = Raster(c.state.width, c.state.height);
    write_pixels(layer.raster, target.x, target.y, hi, target.w, target.h, stride, c.pool);
    write_plane(layer.low, target.x, target.y, lo, target.w, target.h, stride, c.pool);
    return;
  }
  std::vector<std::uint8_t> rounded(static_cast<std::size_t>(target.w) * static_cast<std::size_t>(target.h) * 4);
  for (int r = 0; r < target.h; ++r) {
    for (std::size_t i = 0; i < static_cast<std::size_t>(target.w) * 4; ++i) {
      const std::size_t at = static_cast<std::size_t>(r) * stride + i;
      const unsigned v = (static_cast<unsigned>(hi[at]) << 8) | lo[at];
      rounded[static_cast<std::size_t>(r) * static_cast<std::size_t>(target.w) * 4 + i] =
          static_cast<std::uint8_t>((v + 128u) / 257u);
    }
  }
  write_pixels(layer.raster, target.x, target.y, rounded.data(), target.w, target.h,
               static_cast<std::size_t>(target.w) * 4, c.pool);
}

void op_pixels_paste(OpContext &c, const Json &args) {
  Layer layer;
  layer.id = new_layer_id(c);
  layer.name = get_string_or(args, "name", "Layer");
  std::size_t index = insert_index(c, args);
  layer.parent = parent_for_insert(c.state, index);
  const std::int64_t depth = has_field(args, "depth") ? get_int(args, "depth") : 8;
  if (depth != 8 && depth != 16) {
    fail(StatusCode::InvalidArgument, "depth must be 8 or 16");
  }
  if (depth == 16) {
    paste_planes(c, args, layer);
  } else {
    layer.raster = text_raster(c, args, "pasted");
  }
  if (has_field(args, "mask")) {
    MaskSource source = MaskSource::Selection;
    const std::string from = get_string(args, "mask");
    if ((from != "selection" && from != "selection_inverse") || !parse_mask_source(from, source)) {
      fail(StatusCode::InvalidArgument, "mask must be \"selection\" or \"selection_inverse\"");
    }
    if (!selection_of(c.state)) {
      fail(StatusCode::InvalidArgument, "Paste Into and Paste Outside need a selection");
    }
    layer.mask = make_layer_mask(source, c.state.selection, c.state.width, c.state.height, c.pool);
    c.mask_rects[layer.id] = canvas_of(c.state);
    c.state.last_selection = c.state.selection;
    c.state.selection = nullptr;
  }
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

void op_text_update(OpContext &c, const Json &op, const Json &args) { replace_text(c, text_target(c, op), args); }

}

void replace_text(OpContext &c, std::size_t idx, const Json &args) {
  if (layer_locked(c, idx, kLockPixels)) {
    fail(StatusCode::InvalidArgument, "the layer's pixels are locked");
  }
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

namespace {

void op_layer_rasterize(OpContext &c, const Json &op) {
  std::size_t idx = target_index(c, op);
  require_unlocked(c, idx);
  Layer &layer = c.state.layers[idx];
  if (layer.smart) {
    layer.smart.reset();
    ++layer.smart_version;
    return;
  }
  if (layer.shape) {
    layer.shape.reset();
    ++layer.shape_version;
    return;
  }
  if (layer.fill_layer) {
    layer.fill_layer.reset();
    ++layer.fill_layer_version;
    return;
  }
  text_target(c, op);
  layer.text.reset();
}

}

}

TextSpec parse_text_spec(const Json &args) { return text_spec_from_json(parse_text(args)); }

namespace ops {

void add_text_ops(OpTable &table) {
  table.insert(table.end(), {
      {"text.create", adapt<&op_text_create>(), {"binary_index", "index", "name", "parent", "rect",
          "text"}, one_binary},
      {"text.update", op_text_update, {"binary_index", "rect", "text"}, one_binary},
      {"layer.rasterize", adapt_op<&op_layer_rasterize>(), {}, no_binary},
      {"pixels.paste", adapt<&op_pixels_paste>(), {"binary_index", "depth", "index", "mask", "name", "pasted",
          "rect"}, one_binary},
  });
}

}

}
