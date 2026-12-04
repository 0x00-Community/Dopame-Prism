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

std::string trimmed(const std::string &s) {
  std::size_t a = 0;
  std::size_t b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) {
    ++a;
  }
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) {
    --b;
  }
  return s.substr(a, b - a);
}

bool contains(const std::string &s, const char *word) { return s.find(word) != std::string::npos; }

}

bool classic_style(const std::string &style) {
  const std::string l = lowered(style);
  return l == "regular" || l == "bold" || l == "italic" || l == "bold italic";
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
  const std::string style = last > q ? trimmed(font.substr(last + 1)) : std::string();
  if (!style.empty() && !classic_style(style)) {
    const std::string l = lowered(style);
    out.style = style;
    out.bold = contains(l, "bold") || contains(l, "black") || contains(l, "heavy");
    out.italic = contains(l, "italic") || contains(l, "oblique");
    return out;
  }
  const std::string traits = style.empty() ? prefix : lowered(style);
  out.bold = contains(traits, "bold");
  out.italic = contains(traits, "italic");
  return out;
}

std::string font_name_string(const FontName &name) {
  if (!name.style.empty() && !classic_style(name.style)) {
    return "\"" + name.family + "\" " + name.style;
  }
  bool bold = name.bold;
  bool italic = name.italic;
  if (!name.style.empty()) {
    const std::string l = lowered(name.style);
    bold = contains(l, "bold");
    italic = contains(l, "italic");
  }
  const std::string prefix = bold && italic ? "bold italic " : bold ? "bold " : italic ? "italic " : "";
  return prefix + "\"" + name.family + "\"";
}

}
