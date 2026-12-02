#include "editor/document/args/text_args.hpp"

#include <algorithm>
#include <cmath>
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
