#include "line_break_internal.hpp"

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

VerticalOrientation vertical_orientation(char32_t c) {
  switch (c) {
  case 0x2013: case 0x2014: case 0x2015: case 0x2018: case 0x2019: case 0x201C: case 0x201D: case 0x2025: case 0x2026:
  case 0x2E3A: case 0x2E3B: case 0x3008: case 0x3009: case 0x300A: case 0x300B: case 0x300C: case 0x300D: case 0x300E:
  case 0x300F: case 0x3010: case 0x3011: case 0x3014: case 0x3015: case 0x3016: case 0x3017: case 0x3018: case 0x3019:
  case 0x301A: case 0x301B: case 0x301C: case 0x301D: case 0x301E: case 0x301F: case 0x3030: case 0x30A0: case 0x30FC:
  case 0xFE59: case 0xFE5A: case 0xFE5B: case 0xFE5C: case 0xFE5D: case 0xFE5E: case 0xFF08: case 0xFF09: case 0xFF0D:
  case 0xFF1A: case 0xFF1B: case 0xFF1C: case 0xFF1D: case 0xFF1E: case 0xFF3B: case 0xFF3D: case 0xFF3F: case 0xFF5B:
  case 0xFF5C: case 0xFF5D: case 0xFF5E: case 0xFF5F: case 0xFF60: case 0xFFE3:
    return VerticalOrientation::RotatedUnlessVert;
  case 0x3001: case 0x3002: case 0x3041: case 0x3043: case 0x3045: case 0x3047: case 0x3049: case 0x3063: case 0x3083:
  case 0x3085: case 0x3087: case 0x308E: case 0x3095: case 0x3096: case 0x309B: case 0x309C: case 0x30A1: case 0x30A3:
  case 0x30A5: case 0x30A7: case 0x30A9: case 0x30C3: case 0x30E3: case 0x30E5: case 0x30E7: case 0x30EE: case 0x30F5:
  case 0x30F6: case 0xFE50: case 0xFE51: case 0xFE52: case 0xFF01: case 0xFF0C: case 0xFF0E: case 0xFF1F:
    return VerticalOrientation::UprightUnlessVert;
  case 0x00A7: case 0x00A9: case 0x00AE: case 0x00B1: case 0x00BC: case 0x00BD: case 0x00BE: case 0x00D7: case 0x00F7:
  case 0x2016: case 0x2020: case 0x2021: case 0x2030: case 0x2031: case 0x203B: case 0x203C: case 0x2042: case 0x2047:
  case 0x2048: case 0x2049:
    return VerticalOrientation::Upright;
  default:
    break;
  }
  const bool upright = (c >= 0x1100 && c <= 0x11FF) || (c >= 0x2100 && c <= 0x218F) || (c >= 0x2460 && c <= 0x24FF) ||
                       (c >= 0x25A0 && c <= 0x27BF) || (c >= 0x2E80 && c <= 0xA4CF) || (c >= 0xA960 && c <= 0xA97F) ||
                       (c >= 0xAC00 && c <= 0xD7FF) || (c >= 0xE000 && c <= 0xFAFF) || (c >= 0xFE10 && c <= 0xFE1F) ||
                       (c >= 0xFE30 && c <= 0xFE6F) || (c >= 0xFF01 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE7) ||
                       (c >= 0x1F000 && c <= 0x1FAFF) || (c >= 0x20000 && c <= 0x3FFFD);
  return upright ? VerticalOrientation::Upright : VerticalOrientation::Rotated;
}

char32_t vertical_presentation_form(char32_t c) {
  switch (c) {
  case 0xFF0C: return 0xFE10;
  case 0x3001: return 0xFE11;
  case 0x3002: return 0xFE12;
  case 0xFF1A: return 0xFE13;
  case 0xFF1B: return 0xFE14;
  case 0xFF01: return 0xFE15;
  case 0xFF1F: return 0xFE16;
  case 0x3016: return 0xFE17;
  case 0x3017: return 0xFE18;
  case 0x2026: return 0xFE19;
  case 0x2025: return 0xFE30;
  case 0x2014: return 0xFE31;
  case 0x2013: return 0xFE32;
  case 0xFF3F: return 0xFE33;
  case 0xFF08: return 0xFE35;
  case 0xFF09: return 0xFE36;
  case 0xFF5B: return 0xFE37;
  case 0xFF5D: return 0xFE38;
  case 0x3014: return 0xFE39;
  case 0x3015: return 0xFE3A;
  case 0x3010: return 0xFE3B;
  case 0x3011: return 0xFE3C;
  case 0x300A: return 0xFE3D;
  case 0x300B: return 0xFE3E;
  case 0x3008: return 0xFE3F;
  case 0x3009: return 0xFE40;
  case 0x300C: return 0xFE41;
  case 0x300D: return 0xFE42;
  case 0x300E: return 0xFE43;
  case 0x300F: return 0xFE44;
  case 0xFF3B: return 0xFE47;
  case 0xFF3D: return 0xFE48;
  default:
    return 0;
  }
}

}

}
