#include "editor/base/text_encoding.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>

namespace editor {

namespace {

constexpr std::uint16_t kMacRoman[128] = {
    0x00c4, 0x00c5, 0x00c7, 0x00c9, 0x00d1, 0x00d6, 0x00dc, 0x00e1, 0x00e0, 0x00e2, 0x00e4, 0x00e3, 0x00e5,
    0x00e7, 0x00e9, 0x00e8, 0x00ea, 0x00eb, 0x00ed, 0x00ec, 0x00ee, 0x00ef, 0x00f1, 0x00f3, 0x00f2, 0x00f4,
    0x00f6, 0x00f5, 0x00fa, 0x00f9, 0x00fb, 0x00fc, 0x2020, 0x00b0, 0x00a2, 0x00a3, 0x00a7, 0x2022, 0x00b6,
    0x00df, 0x00ae, 0x00a9, 0x2122, 0x00b4, 0x00a8, 0x2260, 0x00c6, 0x00d8, 0x221e, 0x00b1, 0x2264, 0x2265,
    0x00a5, 0x00b5, 0x2202, 0x2211, 0x220f, 0x03c0, 0x222b, 0x00aa, 0x00ba, 0x03a9, 0x00e6, 0x00f8, 0x00bf,
    0x00a1, 0x00ac, 0x221a, 0x0192, 0x2248, 0x2206, 0x00ab, 0x00bb, 0x2026, 0x00a0, 0x00c0, 0x00c3, 0x00d5,
    0x0152, 0x0153, 0x2013, 0x2014, 0x201c, 0x201d, 0x2018, 0x2019, 0x00f7, 0x25ca, 0x00ff, 0x0178, 0x2044,
    0x20ac, 0x2039, 0x203a, 0xfb01, 0xfb02, 0x2021, 0x00b7, 0x201a, 0x201e, 0x2030, 0x00c2, 0x00ca, 0x00c1,
    0x00cb, 0x00c8, 0x00cd, 0x00ce, 0x00cf, 0x00cc, 0x00d3, 0x00d4, 0xf8ff, 0x00d2, 0x00da, 0x00db, 0x00d9,
    0x0131, 0x02c6, 0x02dc, 0x00af, 0x02d8, 0x02d9, 0x02da, 0x00b8, 0x02dd, 0x02db, 0x02c7,
};

}

std::string utf16_to_utf8(const std::vector<std::uint16_t> &units) {
  std::string out;
  for (std::size_t i = 0; i < units.size(); ++i) {
    std::uint32_t c = units[i];
    if (c >= 0xd800 && c < 0xdc00 && i + 1 < units.size() && units[i + 1] >= 0xdc00 && units[i + 1] < 0xe000) {
      c = 0x10000 + ((c - 0xd800) << 10) + (units[i + 1] - 0xdc00);
      ++i;
    }
    if (c == 0) {
      continue;
    }
    if (c < 0x80) {
      out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
      out.push_back(static_cast<char>(0xc0 | (c >> 6)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    } else if (c < 0x10000) {
      out.push_back(static_cast<char>(0xe0 | (c >> 12)));
      out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    } else {
      out.push_back(static_cast<char>(0xf0 | (c >> 18)));
      out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3f)));
      out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    }
  }
  return out;
}

std::vector<std::uint16_t> utf8_to_utf16(const std::string &s) {
  std::vector<std::uint16_t> out;
  for (std::size_t i = 0; i < s.size();) {
    const auto b = static_cast<std::uint8_t>(s[i]);
    std::uint32_t c = 0xfffd;
    std::size_t n = 1;
    if (b < 0x80) {
      c = b;
    } else if ((b >> 5) == 6 && i + 1 < s.size()) {
      c = ((b & 0x1fu) << 6) | (static_cast<std::uint8_t>(s[i + 1]) & 0x3fu);
      n = 2;
    } else if ((b >> 4) == 14 && i + 2 < s.size()) {
      c = ((b & 0x0fu) << 12) | ((static_cast<std::uint8_t>(s[i + 1]) & 0x3fu) << 6) |
          (static_cast<std::uint8_t>(s[i + 2]) & 0x3fu);
      n = 3;
    } else if ((b >> 3) == 30 && i + 3 < s.size()) {
      c = ((b & 0x07u) << 18) | ((static_cast<std::uint8_t>(s[i + 1]) & 0x3fu) << 12) |
          ((static_cast<std::uint8_t>(s[i + 2]) & 0x3fu) << 6) | (static_cast<std::uint8_t>(s[i + 3]) & 0x3fu);
      n = 4;
    }
    i += n;
    if (c >= 0x10000) {
      c -= 0x10000;
      out.push_back(static_cast<std::uint16_t>(0xd800 + (c >> 10)));
      out.push_back(static_cast<std::uint16_t>(0xdc00 + (c & 0x3ff)));
    } else {
      out.push_back(static_cast<std::uint16_t>(c));
    }
  }
  return out;
}

std::string mac_roman_to_utf8(const std::string &bytes) {
  std::vector<std::uint16_t> units;
  for (char ch : bytes) {
    const auto b = static_cast<std::uint8_t>(ch);
    units.push_back(b < 0x80 ? b : kMacRoman[b - 0x80]);
  }
  return utf16_to_utf8(units);
}

std::string utf8_to_mac_roman(const std::string &text) {
  std::string out;
  for (std::uint16_t u : utf8_to_utf16(text)) {
    if (u < 0x80) {
      out.push_back(static_cast<char>(u));
      continue;
    }
    const auto *hit = std::find(std::begin(kMacRoman), std::end(kMacRoman), u);
    out.push_back(hit == std::end(kMacRoman) ? '?' : static_cast<char>(0x80 + (hit - std::begin(kMacRoman))));
  }
  return out;
}

}
