#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace editor {

std::string utf16_to_utf8(const std::vector<std::uint16_t> &units);
std::vector<std::uint16_t> utf8_to_utf16(const std::string &s);
std::string mac_roman_to_utf8(const std::string &bytes);
std::string utf8_to_mac_roman(const std::string &text);

}
