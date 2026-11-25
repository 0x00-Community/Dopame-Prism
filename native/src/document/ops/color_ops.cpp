#include "op_context.hpp"

#include "editor/document/args.hpp"
#include "editor/operators/color_convert.hpp"
#include "editor/operators/fill_layer.hpp"

#include <string>

namespace editor {

namespace ops {

namespace {

ProfilePtr parse_profile(const Json &args, bool allow_none) {
  const std::string key = get_string(args, "profile");
  if (allow_none && key == "none") {
    return nullptr;
  }
  ProfilePtr p = builtin_profile(key);
  if (!p) {
    std::string keys;
    for (const std::string &k : builtin_profile_keys()) {
      keys += (keys.empty() ? "\"" : ", \"") + k + "\"";
    }
    fail(StatusCode::InvalidArgument, "profile must be one of " + keys + (allow_none ? " or \"none\"" : ""));
  }
  return p;
}

std::array<std::uint8_t, 3> convert_rgb(const ColorTransform &t, const std::array<std::uint8_t, 3> &c) {
  return t.apply(c[0], c[1], c[2]);
}

void convert_text_color(const ColorTransform &t, Json &text) {
  if (!text.contains("color") || !text.at("color").is_array() || text.at("color").size() < 3) {
    return;
  }
  Json &color = text["color"];
  const auto out = t.apply(color[0].get<std::uint8_t>(), color[1].get<std::uint8_t>(), color[2].get<std::uint8_t>());
  for (std::size_t i = 0; i < 3; ++i) {
    color[i] = out[i];
  }
}

void op_assign_profile(OpContext &c, const Json &args) { c.state.profile = parse_profile(args, true); }

void op_convert_profile(OpContext &c, const Json &args) {
  ProfilePtr target = parse_profile(args, false);
  const ColorProfile &source = c.state.profile ? *c.state.profile : *srgb_profile();
  const ColorTransform t(source, *target);
  c.state.profile = target;
  if (t.identity()) {
    c.warnings.push_back(c.prefix + "the document already uses " + target->name);
    return;
  }
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    Layer &layer = c.state.layers[i];
    if (layer.group || layer.adjust) {
      continue;
    }
    if (layer.fill_layer) {
      FillLayerSpec spec = *layer.fill_layer;
      spec.color = convert_rgb(t, spec.color);
      spec.gradient.from = convert_rgb(t, spec.gradient.from);
      spec.gradient.to = convert_rgb(t, spec.gradient.to);
      for (GradientColorStop &s : spec.gradient.stops) {
        const auto rgb = convert_rgb(t, std::array<std::uint8_t, 3>{s.color[0], s.color[1], s.color[2]});
        s.color = {{rgb[0], rgb[1], rgb[2], 255}};
      }
      if (spec.pattern) {
        auto pattern = std::make_shared<Raster>(*spec.pattern);
        convert_raster(*pattern, t, c.pool);
        spec.pattern = std::move(pattern);
      }
      layer.fill_layer = spec;
      layer.raster = render_fill_layer(spec, c.state.width, c.state.height, c.pool);
      ++layer.fill_layer_version;
      c.touched.insert(layer.id);
      add_rect(c, layer.id, canvas_of(c.state));
      continue;
    }
    if (layer.shape) {
      ShapeSpec s = *layer.shape;
      s.fill = convert_rgb(t, s.fill);
      c.touched.insert(layer.id);
      set_shape(c, i, s);
      continue;
    }
    if (layer.text) {
      convert_text_color(t, *layer.text);
      ++layer.text_version;
    }
    const IRect rect = convert_raster(layer.raster, t, c.pool);
    if (!rect.empty()) {
      c.touched.insert(layer.id);
      add_rect(c, layer.id, rect);
    }
  }
}

}

void add_color_ops(OpTable &table) {
  table.insert(table.end(),
               {
                   {"image.assign_profile",
                    [](OpContext &c, const Json &, const Json &args) { op_assign_profile(c, args); }, false},
                   {"image.convert_profile",
                    [](OpContext &c, const Json &, const Json &args) { op_convert_profile(c, args); }, false},
               });
}

}

}
