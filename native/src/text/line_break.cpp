#include "line_break.hpp"

namespace editor {

namespace text {

namespace {

bool closing(char32_t c) {
  switch (c) {
  case U',': case U'.': case U';': case U':': case U'!': case U'?': case U')': case U']': case U'}': case U'%':
  case U'’': case U'”': case U'…': case U'‥': case U'»': case U'、': case U'。':
  case U'々': case U'〉': case U'》': case U'」': case U'』': case U'】': case U'〕':
  case U'〗': case U'〙': case U'〟': case U'ゝ': case U'ゞ': case U'ー': case U'ヽ':
  case U'ヾ': case U'・': case U'！': case U'）': case U'，': case U'．': case U'：':
  case U'；': case U'？': case U'］': case U'｝': case U'｠':
    return true;
  default:
    break;
  }
  return (c >= 0x3041 && c <= 0x3049 && (c % 2) == 1) || c == 0x3063 || c == 0x3083 || c == 0x3085 || c == 0x3087 ||
         c == 0x308E || (c >= 0x30A1 && c <= 0x30A9 && (c % 2) == 1) || c == 0x30C3 || c == 0x30E3 || c == 0x30E5 ||
         c == 0x30E7 || c == 0x30EE || c == 0x30F5 || c == 0x30F6;
}

bool opening(char32_t c) {
  switch (c) {
  case U'(': case U'[': case U'{': case U'‘': case U'“': case U'«': case U'〈': case U'《':
  case U'「': case U'『': case U'【': case U'〔': case U'〖': case U'〘': case U'〝':
  case U'（': case U'［': case U'｛': case U'｟':
    return true;
  default:
    return false;
  }
}

}

bool is_space(char32_t c) { return c == U' ' || c == U'\t' || c == 0x3000; }

bool is_ideographic(char32_t c) {
  return (c >= 0x2E80 && c <= 0x2FFF) || (c >= 0x3000 && c <= 0x30FF) || (c >= 0x3100 && c <= 0x9FFF) ||
         (c >= 0xAC00 && c <= 0xD7AF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF00 && c <= 0xFFEF) ||
         (c >= 0x20000 && c <= 0x3FFFF);
}

std::vector<bool> break_opportunities(const std::u32string &text) {
  std::vector<bool> out(text.size() + 1, false);
  for (std::size_t i = 1; i < text.size(); ++i) {
    const char32_t a = text[i - 1];
    const char32_t b = text[i];
    if (closing(b) || opening(a) || (is_space(b) && b != 0x3000)) {
      continue;
    }
    if (is_space(a) || a == U'-' || is_ideographic(a) || is_ideographic(b)) {
      out[i] = true;
    }
  }
  return out;
}

}

}
