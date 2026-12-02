#include "op_context.hpp"

#include <algorithm>
#include <iterator>

#include "editor/document/args.hpp"
#include "editor/document/kernel.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/operators/layer_mask.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/operators/selection.hpp"
#include "editor/text/text_layout.hpp"

namespace editor {

namespace ops {

namespace {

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
  if (has_field(text, "aa")) {
    const std::string aa = get_string(text, "aa");
    if (aa != "sharp" && aa != "crisp" && aa != "strong" && aa != "smooth") {
      fail(StatusCode::InvalidArgument, "text.aa must be \"sharp\", \"crisp\", \"strong\" or \"smooth\"");
    }
  }
  if (has_field(text, "box")) {
    const Json &box = text["box"];
    if (!box.is_object()) {
      fail(StatusCode::InvalidArgument, "text.box must be {w, h}");
    }
    for (const char *key : {"w", "h"}) {
      const double v = get_number(box, key);
      if (!(v >= 1.0 && v <= 1.0e6)) {
        fail(StatusCode::InvalidArgument, std::string("text.box.") + key + " must be in [1, 1e6]");
      }
    }
  }
  if (has_field(text, "tracking")) {
    const double v = get_number(text, "tracking");
    if (!(v >= -1000.0 && v <= 10000.0)) {
      fail(StatusCode::InvalidArgument, "text.tracking must be in [-1000, 10000]");
    }
  }
  if (has_field(text, "justify")) {
    get_bool(text, "justify");
  }
  for (const char *key : {"vertical", "upright_roman", "tcy"}) {
    if (has_field(text, key)) {
      get_bool(text, key);
    }
  }
  if (has_field(text, "warp")) {
    const Json &warp = text["warp"];
    if (!warp.is_object()) {
      fail(StatusCode::InvalidArgument, "text.warp must be {style, bend, horizontal, vertical, orientation}");
    }
    static const char *const styles[] = {"none",      "arc",        "arcLower", "arcUpper", "arch",    "bulge",
                                         "shellLower", "shellUpper", "flag",     "wave",     "fish",    "rise",
                                         "fisheye",    "inflate",    "squeeze",  "twist"};
    const std::string style = get_string(warp, "style");
    if (std::find(std::begin(styles), std::end(styles), style) == std::end(styles)) {
      fail(StatusCode::InvalidArgument, "text.warp.style \"" + style + "\" is not a warp style");
    }
    for (const char *key : {"bend", "horizontal", "vertical"}) {
      const double v = get_number(warp, key);
      if (!(v >= -1.0 && v <= 1.0)) {
        fail(StatusCode::InvalidArgument, std::string("text.warp.") + key + " must be in [-1, 1]");
      }
    }
    const std::string orientation = get_string(warp, "orientation");
    if (orientation != "horizontal" && orientation != "vertical") {
      fail(StatusCode::InvalidArgument, "text.warp.orientation must be \"horizontal\" or \"vertical\"");
    }
  }
  if (has_field(text, "runs")) {
    const Json &runs = text["runs"];
    if (!runs.is_array() || runs.empty()) {
      fail(StatusCode::InvalidArgument, "text.runs must be a non-empty array");
    }
    static const char *const keys[] = {"length",      "font",        "size",      "color",  "tracking",
                                       "baseline_shift", "faux_bold", "faux_italic", "underline", "strike",
                                       "upright_roman",  "tcy"};
    std::int64_t total = 0;
    for (const Json &run : runs) {
      if (!run.is_object()) {
        fail(StatusCode::InvalidArgument, "text.runs[] must be objects");
      }
      for (auto it = run.begin(); it != run.end(); ++it) {
        if (std::find_if(std::begin(keys), std::end(keys), [&](const char *k) { return it.key() == k; }) ==
            std::end(keys)) {
          fail(StatusCode::InvalidArgument, "text.runs[] has unknown key \"" + it.key() + "\"");
        }
      }
      total += get_int_in(run, "length", 1, std::int64_t{1} << 30);
      if (has_field(run, "font")) {
        get_string(run, "font");
      }
      if (has_field(run, "size")) {
        const double v = get_number(run, "size");
        if (!(v > 0.0) || v > 1.0e6) {
          fail(StatusCode::InvalidArgument, "text.runs[].size must be in (0, 1e6]");
        }
      }
      if (has_field(run, "color")) {
        parse_color(run["color"], 3, "text.runs[].color");
      }
      if (has_field(run, "tracking")) {
        get_number_in(run, "tracking", -1000.0, 10000.0);
      }
      if (has_field(run, "baseline_shift")) {
        get_number_in(run, "baseline_shift", -1.0e6, 1.0e6);
      }
      for (const char *key : {"faux_bold", "faux_italic", "underline", "strike", "upright_roman", "tcy"}) {
        if (has_field(run, key)) {
          get_bool(run, key);
        }
      }
    }
    const std::size_t units = utf16_length(text["content"].get<std::string>());
    if (static_cast<std::size_t>(total) != units) {
      fail(StatusCode::InvalidArgument, "text.runs lengths add up to " + std::to_string(total) +
                                            " UTF-16 units, content has " + std::to_string(units));
    }
  }
  return text;
}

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
  TextLayout layout = c.typeset.layout(text, 1.0);
  TextRaster r = c.typeset.rasterize(text, layout);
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

void op_pixels_paste(OpContext &c, const Json &args) {
  Layer layer;
  layer.id = new_layer_id(c);
  layer.name = get_string_or(args, "name", "Layer");
  std::size_t index = insert_index(c, args);
  layer.parent = parent_for_insert(c.state, index);
  layer.raster = text_raster(c, args, "pasted");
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

void op_text_update(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = text_target(c, op);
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

Reply text_layout_reply(TextEngine &typeset, const Json &payload) {
  Json probe{{"text", payload.contains("text") ? payload["text"] : Json()}};
  Json text = ops::parse_text(probe);
  const double scale = has_field(payload, "scale") ? get_number_in(payload, "scale", 0.05, 16.0) : 1.0;
  const bool raster = has_field(payload, "raster") && get_bool(payload, "raster");
  TextLayout layout = typeset.layout(text, scale);
  if (!raster) {
    return Reply{text_layout_json(layout, nullptr), {}};
  }
  TextRect clip;
  const bool clipped = has_field(payload, "clip");
  if (clipped) {
    const Json &c = require_object(payload, "clip");
    const std::int64_t lim = std::int64_t{1} << 30;
    clip = {get_int_in(c, "x", -lim, lim), get_int_in(c, "y", -lim, lim), get_int_in(c, "w", 0, lim),
            get_int_in(c, "h", 0, lim)};
  }
  TextRaster r = typeset.rasterize(text, layout, clipped ? &clip : nullptr);
  Json result = text_layout_json(layout, &r);
  return Reply{std::move(result), blob_from(std::move(r.rgba))};
}

namespace ops {

void add_text_ops(OpTable &table) {
  table.insert(table.end(), {
      {"text.create", adapt<&op_text_create>(), {"binary_index", "index", "name", "parent", "rect",
          "text"}, one_binary},
      {"text.update", op_text_update, {"binary_index", "rect", "text"}, one_binary},
      {"layer.rasterize", adapt_op<&op_layer_rasterize>(), {}, no_binary},
      {"pixels.paste", adapt<&op_pixels_paste>(), {"binary_index", "index", "mask", "name", "pasted",
          "rect"}, one_binary},
  });
}

}

}
