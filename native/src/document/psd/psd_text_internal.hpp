#pragma once

#include "../../assets/psd/psd_descriptor_internal.hpp"
#include "editor/base/json_types.hpp"
#include "editor/document/psd/psd_text.hpp"
#include "editor/text/text_layout.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace editor {

bool parse_engine_data(const std::uint8_t *data, std::size_t size, Descriptor &out, std::string &error);
std::vector<std::uint8_t> write_engine_data(const Descriptor &value);
bool parse_engine_body(const std::uint8_t *data, std::size_t size, Descriptor &out, std::string &error);
std::vector<std::uint8_t> write_engine_body(const Descriptor &value);

struct EngineSpan {
  std::size_t begin = 0;
  std::size_t end = 0;
};

bool engine_body_array(const std::uint8_t *data, std::size_t size, const std::vector<std::string> &path,
                       std::vector<EngineSpan> &items, std::size_t &close);
std::string write_engine_body_value(const Descriptor &value);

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

struct PsdTextObject {
  std::string text;
  std::vector<std::int64_t> paragraphs;
  std::int64_t justification = 0;
  std::vector<std::string> fonts;
  std::vector<std::pair<Descriptor, std::int64_t>> styles;
  PsdTextFrame frame;
};

struct PsdTextOut {
  PsdBlock block;
  PsdTextObject object;
};

PsdTextOut text_to_psd_object(const Json &spec, const IRect &pixels, TextEngine &typeset, std::int64_t index);
std::vector<std::uint8_t> build_txt2(const std::vector<PsdTextObject> &objects);
std::int64_t txt2_object_count(const std::vector<std::uint8_t> &txt2);
std::vector<std::uint8_t> merge_txt2(const std::vector<std::uint8_t> &original,
                                     const std::vector<std::pair<std::int64_t, PsdTextObject>> &objects);
std::int64_t tysh_text_index(const std::vector<std::uint8_t> &tysh);
bool text_frame_path(const PsdTextFrame &frame, const double t[6], Json &path, std::string &why);
PsdTextFrame text_path_frame(const Json &path, double x, double y);

bool same_style(const RunStyle &a, const RunStyle &b);
bool has_character_extras(const RunStyle &s);
void apply_character(const Json &o, RunStyle &s);

Json run_json(const RunStyle &s);
std::string guess_postscript(const FontName &font);

}
