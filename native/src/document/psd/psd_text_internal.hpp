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
};

Json run_json(const RunStyle &s);
void parse_font(const std::string &font, std::string &family, bool &bold, bool &italic);
std::string guess_postscript(const std::string &family, bool bold, bool italic);

}
