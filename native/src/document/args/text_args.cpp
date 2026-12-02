#include "editor/document/args/text_args.hpp"

#include "editor/document/args/args.hpp"
#include "editor/text/text_layout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string>

namespace editor {

namespace {

std::optional<double> number_at(const Json &o, const char *key) {
  auto it = o.find(key);
  if (it != o.end() && it->is_number()) {
    return it->get<double>();
  }
  return std::nullopt;
}

std::optional<bool> flag_at(const Json &o, const char *key) {
  auto it = o.find(key);
  if (it != o.end() && it->is_boolean()) {
    return it->get<bool>();
  }
  return std::nullopt;
}

TextStyleSpec style_spec(const Json &o) {
  TextStyleSpec s;
  auto font = o.find("font");
  if (font != o.end() && font->is_string()) {
    s.font = font->get<std::string>();
  }
  s.size = number_at(o, "size");
  auto color = o.find("color");
  if (color != o.end() && color->is_array() && color->size() >= 3) {
    std::array<std::uint8_t, 3> rgb{};
    for (std::size_t i = 0; i < 3; ++i) {
      const double v = (*color)[i].is_number() ? (*color)[i].get<double>() : 0.0;
      rgb[i] = static_cast<std::uint8_t>(std::clamp(std::lround(v), 0L, 255L));
    }
    s.color = rgb;
  }
  s.tracking = number_at(o, "tracking");
  s.baseline_shift = number_at(o, "baseline_shift");
  s.faux_bold = flag_at(o, "faux_bold");
  s.faux_italic = flag_at(o, "faux_italic");
  s.underline = flag_at(o, "underline");
  s.strike = flag_at(o, "strike");
  s.upright_roman = flag_at(o, "upright_roman");
  s.tcy = flag_at(o, "tcy");
  return s;
}

TextAlign align_of(const std::string &name) {
  if (name == "left") {
    return TextAlign::Left;
  }
  return name == "center" ? TextAlign::Center : TextAlign::Right;
}

TextAntialias antialias_of(const std::string &name) {
  if (name == "sharp") {
    return TextAntialias::Sharp;
  }
  if (name == "crisp") {
    return TextAntialias::Crisp;
  }
  return name == "strong" ? TextAntialias::Strong : TextAntialias::Smooth;
}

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

TextSpec text_spec_from_json(const Json &spec) {
  TextSpec out;
  out.vertical = flag_at(spec, "vertical").value_or(false);
  out.style = style_spec(spec);
  out.content = spec.value("content", std::string());
  auto runs = spec.find("runs");
  if (runs != spec.end() && runs->is_array() && !runs->empty()) {
    for (const Json &r : *runs) {
      TextRunSpec run;
      run.style = style_spec(r);
      run.length = r.value("length", std::size_t{0});
      out.runs.push_back(std::move(run));
    }
  }
  out.leading = number_at(spec, "leading");
  out.x = number_at(spec, "x").value_or(0.0);
  out.y = number_at(spec, "y").value_or(0.0);
  auto box = spec.find("box");
  if (box != spec.end() && box->is_object()) {
    out.box = TextBoxSpec{number_at(*box, "w").value_or(0.0), number_at(*box, "h").value_or(0.0)};
  }
  out.justify = flag_at(spec, "justify").value_or(false);
  out.align = align_of(spec.value("align", std::string("left")));
  auto antialias = spec.find("antialias");
  out.antialias = !(antialias != spec.end() && antialias->is_boolean() && !antialias->get<bool>());
  out.aa = antialias_of(spec.value("aa", std::string("smooth")));
  return out;
}

}
