#pragma once

#include "../../assets/psd/psd_descriptor_internal.hpp"
#include "editor/base/json_types.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

bool parse_engine_data(const std::uint8_t *data, std::size_t size, Descriptor &out, std::string &error);
std::vector<std::uint8_t> write_engine_data(const Descriptor &value);

struct RunStyle {
  std::string font;
  double size = 12.0;
  int color[3] = {0, 0, 0};
  double tracking = 0.0;
  double shift = 0.0;
  bool faux_bold = false;
  bool faux_italic = false;
  bool underline = false;
  bool strike = false;
  double leading = -1.0;
  bool upright_roman = false;
  bool tcy = false;
  std::string kerning = "metrics";
  double kern = 0.0;
  double h_scale = 100.0;
  double v_scale = 100.0;
  std::string caps = "normal";
  std::string position = "normal";
  int ligatures = -1;
  int contextual = -1;
  bool dligatures = false;
  bool swash = false;
  bool stylistic = false;
  bool titling = false;
  bool ordinals = false;
  bool fractions = false;
  bool oldstyle = false;
};

bool same_style(const RunStyle &a, const RunStyle &b);
bool has_character_extras(const RunStyle &s);
void apply_character(const Json &o, RunStyle &s);

Json run_json(const RunStyle &s);
void parse_font(const std::string &font, std::string &family, bool &bold, bool &italic);
std::string guess_postscript(const std::string &family, bool bold, bool italic);

}
