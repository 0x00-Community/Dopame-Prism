#include "editor/text/text_layout.hpp"

#include <cctype>

namespace editor {

namespace {

std::string lowered(std::string s) {
  for (char &c : s) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return s;
}

}

FontName parse_font_name(const std::string &font) {
  FontName out;
  const std::size_t q = font.find('"');
  if (q == std::string::npos) {
    out.family = font;
    return out;
  }
  const std::string prefix = lowered(font.substr(0, q));
  const std::size_t last = font.rfind('"');
  out.family = last > q ? font.substr(q + 1, last - q - 1) : font.substr(q + 1);
  out.bold = prefix.find("bold") != std::string::npos;
  out.italic = prefix.find("italic") != std::string::npos;
  return out;
}

std::string font_name_string(const FontName &name) {
  const std::string prefix = name.bold && name.italic ? "bold italic " : name.bold ? "bold " : name.italic ? "italic " : "";
  return prefix + "\"" + name.family + "\"";
}

}
