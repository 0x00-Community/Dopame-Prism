#include "op_context_internal.hpp"

#include "editor/base/color_math.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/vector_mask.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/composite.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace editor {

namespace ops {

namespace {

using Bytes = std::vector<std::uint8_t>;

struct Plane {
  Bytes value;
  Bytes alpha;
};

struct Blend {
  BlendMode mode = BlendMode::Multiply;
  int arithmetic = 0;
  double scale = 1.0;
  double offset = 0.0;
  float opacity = 1.0f;
};

std::size_t pixel_count(const DocState &state) {
  return static_cast<std::size_t>(state.width) * static_cast<std::size_t>(state.height);
}

const Layer *find_source_layer(const DocState &state, const std::string &id) {
  for (const Layer &l : state.layers) {
    if (l.id == id) {
      return &l;
    }
  }
  return nullptr;
}

Bytes source_rgba(OpContext &c, const std::string &id) {
  const int w = c.state.width;
  Bytes px(pixel_count(c.state) * 4);
  if (id == "merged") {
    composite_region(composite_layers(c.state), canvas_of(c.state), px.data(), static_cast<std::size_t>(w) * 4,
                     c.pool);
    return px;
  }
  const Layer *source = find_source_layer(c.state, id);
  if (!source || source->group || source->adjust) {
    fail(StatusCode::InvalidArgument, "source_id must be \"merged\" or name a layer with pixels");
  }
  read_pixels(source->raster, canvas_of(c.state), px.data(), static_cast<std::size_t>(w) * 4, c.pool);
  return px;
}

Bytes mask_plane(OpContext &c, const LayerMask &mask) {
  Bytes out(pixel_count(c.state));
  read_layer_mask(mask, canvas_of(c.state), out.data(), static_cast<std::size_t>(c.state.width), c.pool);
  return out;
}

Bytes selection_plane(OpContext &c) {
  if (!selection_of(c.state)) {
    fail(StatusCode::InvalidArgument, "there is no selection to use as a channel");
  }
  return mask_plane(c, LayerMask(c.state.selection, 0, true, 0));
}

Plane source_plane(OpContext &c, const Json &spec, const std::string &key) {
  const std::string id = get_string_or(spec, "source_id", "merged");
  const std::string channel = get_string(spec, "channel");
  Plane out;
  if (channel == "selection") {
    out.value = selection_plane(c);
  } else if (channel.size() > 1 && channel[0] == '#') {
    const int at = find_channel(c.state, channel.substr(1));
    if (at < 0) {
      fail(StatusCode::NotFound, "channel " + channel.substr(1) + " not found");
    }
    out.value = mask_plane(c, c.state.channels[static_cast<std::size_t>(at)].mask);
  } else if (channel == "mask") {
    const Layer *layer = id == "merged" ? nullptr : find_source_layer(c.state, id);
    const std::optional<LayerMask> mask = layer ? effective_mask(*layer) : std::nullopt;
    if (!mask) {
      fail(StatusCode::InvalidArgument, key + ": the source layer has no layer mask");
    }
    out.value = mask_plane(c, *mask);
  } else {
    const int pick = channel == "red"            ? 0
                     : channel == "green"        ? 1
                     : channel == "blue"         ? 2
                     : channel == "gray"         ? 3
                     : channel == "transparency" ? 4
                                                 : -1;
    if (pick < 0) {
      fail(StatusCode::InvalidArgument, key +
                                            ".channel must be \"gray\", \"red\", \"green\", \"blue\", "
                                            "\"transparency\", \"mask\", \"selection\" or \"#<alpha channel id>\"");
    }
    const Bytes px = source_rgba(c, id);
    const std::size_t n = pixel_count(c.state);
    out.value.resize(n);
    if (pick < 4) {
      out.alpha.resize(n);
    }
    for (std::size_t i = 0; i < n; ++i) {
      const std::uint8_t *p = px.data() + i * 4;
      if (pick == 4) {
        out.value[i] = p[3];
        continue;
      }
      out.value[i] = pick < 3 ? p[pick] : static_cast<std::uint8_t>((luma601_milli(p[0], p[1], p[2]) + 500) / 1000);
      out.alpha[i] = p[3];
    }
  }
  if (get_bool_or(spec, "invert", false)) {
    for (std::uint8_t &v : out.value) {
      v = static_cast<std::uint8_t>(255 - v);
    }
  }
  return out;
}

Blend parse_blend(const Json &args) {
  Blend b;
  const std::string mode = get_string_or(args, "mode", "multiply");
  if (mode == "add") {
    b.arithmetic = 1;
  } else if (mode == "subtract") {
    b.arithmetic = 2;
  } else if (!parse_blend_mode(mode, b.mode)) {
    fail(StatusCode::InvalidArgument, "mode must be a blend mode, \"add\" or \"subtract\"");
  }
  if (b.arithmetic) {
    b.mode = BlendMode::Normal;
  }
  b.scale = has_field(args, "scale") ? get_number_in(args, "scale", 1, 2) : 1.0;
  b.offset = has_field(args, "offset") ? get_number_in(args, "offset", -255, 255) : 0.0;
  b.opacity = static_cast<float>(get_unit(args, "opacity", 1.0, false));
  return b;
}

std::uint8_t arithmetic(const Blend &b, int base, int top) {
  const double v = (b.arithmetic == 1 ? base + top : base - top) / b.scale + b.offset;
  return static_cast<std::uint8_t>(std::clamp<long>(std::lround(v), 0, 255));
}

MaskPtr blend_mask(OpContext &c, const Json &args, bool with_selection) {
  const bool selected = with_selection && selection_of(c.state);
  if (!has_field(args, "mask")) {
    return selected ? c.state.selection : nullptr;
  }
  Bytes plane = source_plane(c, require_object(args, "mask"), "mask").value;
  if (selected) {
    const Bytes sel = selection_plane(c);
    for (std::size_t i = 0; i < plane.size(); ++i) {
      plane[i] = static_cast<std::uint8_t>((plane[i] * sel[i] + 127) / 255);
    }
  }
  return mask_from_bytes(c.state.width, c.state.height, 0, canvas_of(c.state), plane.data(),
                         static_cast<std::size_t>(c.state.width), c.pool);
}

Raster gray_raster(OpContext &c, const Plane &plane) {
  const std::size_t n = plane.value.size();
  Bytes px(n * 4);
  for (std::size_t i = 0; i < n; ++i) {
    std::uint8_t *p = px.data() + i * 4;
    p[0] = p[1] = p[2] = plane.value[i];
    p[3] = plane.alpha.empty() ? 255 : plane.alpha[i];
  }
  Raster r(c.state.width, c.state.height);
  write_pixels(r, 0, 0, px.data(), c.state.width, c.state.height, static_cast<std::size_t>(c.state.width) * 4, c.pool);
  return r;
}

void op_apply_image(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  require_paintable(c, idx);
  const Blend b = parse_blend(args);
  const std::string channel = get_string_or(args, "channel", "rgb");
  const bool invert = get_bool_or(args, "invert", false);
  const int w = c.state.width;
  const std::size_t stride = static_cast<std::size_t>(w) * 4;
  Bytes px;
  if (channel == "rgb") {
    px = source_rgba(c, get_string(args, "source_id"));
    if (invert) {
      for (std::size_t i = 0; i < px.size(); i += 4) {
        px[i] = static_cast<std::uint8_t>(255 - px[i]);
        px[i + 1] = static_cast<std::uint8_t>(255 - px[i + 1]);
        px[i + 2] = static_cast<std::uint8_t>(255 - px[i + 2]);
      }
    }
  } else {
    const Json spec{{"source_id", get_string(args, "source_id")}, {"channel", channel}, {"invert", invert}};
    const Plane plane = source_plane(c, spec, "source");
    px.resize(plane.value.size() * 4);
    for (std::size_t i = 0; i < plane.value.size(); ++i) {
      px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = plane.value[i];
      px[i * 4 + 3] = plane.alpha.empty() ? 255 : plane.alpha[i];
    }
  }
  Layer &layer = c.state.layers[idx];
  if (b.arithmetic) {
    Bytes base(px.size());
    read_pixels(layer.raster, canvas_of(c.state), base.data(), stride, c.pool);
    for (std::size_t i = 0; i < px.size(); i += 4) {
      for (std::size_t k = 0; k < 3; ++k) {
        px[i + k] = arithmetic(b, base[i + k], px[i + k]);
      }
    }
  }
  Raster src(w, c.state.height);
  write_pixels(src, 0, 0, px.data(), w, c.state.height, stride, c.pool);
  const MaskPtr mask = blend_mask(c, args, true);
  const IRect changed = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    return merge_onto(layer.raster, src, b.opacity, b.mode, c.pool, mask.get(), mask ? 0 : 255);
  });
  add_rect(c, layer.id, changed);
}

void op_calculations(OpContext &c, const Json &, const Json &args) {
  if (find_channel(c.state, kQuickMaskId) >= 0) {
    fail(StatusCode::InvalidArgument, "leave Quick Mask mode first");
  }
  const std::string result = get_string_or(args, "result", "channel");
  if (result != "channel" && result != "selection") {
    fail(StatusCode::InvalidArgument, "result must be \"channel\" or \"selection\"");
  }
  Plane top = source_plane(c, require_object(args, "source1"), "source1");
  Plane base = source_plane(c, require_object(args, "source2"), "source2");
  top.alpha.clear();
  base.alpha.clear();
  const Blend b = parse_blend(args);
  if (b.arithmetic) {
    for (std::size_t i = 0; i < top.value.size(); ++i) {
      top.value[i] = arithmetic(b, base.value[i], top.value[i]);
    }
  }
  Raster out = gray_raster(c, base);
  const MaskPtr mask = blend_mask(c, args, false);
  merge_onto(out, gray_raster(c, top), b.opacity, b.mode, c.pool, mask.get(), mask ? 0 : 255);
  const int w = c.state.width;
  Bytes px(pixel_count(c.state) * 4);
  read_pixels(out, canvas_of(c.state), px.data(), static_cast<std::size_t>(w) * 4, c.pool);
  Bytes plane(pixel_count(c.state));
  for (std::size_t i = 0; i < plane.size(); ++i) {
    plane[i] = px[i * 4];
  }
  MaskPtr grid =
      mask_from_bytes(w, c.state.height, 0, canvas_of(c.state), plane.data(), static_cast<std::size_t>(w), c.pool);
  if (result == "selection") {
    c.state.selection = apply_coverage(nullptr, Coverage{*grid, 255}, 0.0, SelectMode::Replace, c.pool);
    if (!c.state.selection) {
      c.warnings.push_back(c.prefix + "no pixels are selected");
    }
    return;
  }
  AlphaChannel ch;
  ch.id = new_channel_id(c.state);
  ch.name = has_field(args, "name") ? get_string(args, "name") : default_channel_name(c.state);
  ch.mask = LayerMask(grid, 0, true, 0);
  add_channel_rect(c, ch.id, canvas_of(c.state));
  c.state.channels.push_back(std::move(ch));
}

}

void add_calc_ops(OpTable &table) {
  table.insert(table.end(), {
      {"image.apply", op_apply_image, {"channel", "channel_id", "invert", "mask", "mode", "offset", "opacity", "scale",
          "source_id"}, no_binary},
      {"image.calculations", op_calculations, {"mask", "mode", "name", "offset", "opacity", "result", "scale",
          "source1", "source2"}, no_binary},
  });
}

}

}
