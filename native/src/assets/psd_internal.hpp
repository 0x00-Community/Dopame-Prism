#pragma once

#include "editor/memory.hpp"
#include "editor/psd_codec.hpp"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace editor {
namespace psd_internal {

struct PsdError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

std::string utf16_to_utf8(const std::vector<std::uint16_t> &units);
std::vector<std::uint16_t> utf8_to_utf16(const std::string &s);
std::string mac_roman_to_utf8(const std::string &bytes);
std::string utf8_to_mac_roman(const std::string &text);

void unpack_bits(const std::uint8_t *src, std::size_t len, std::uint8_t *dst, std::size_t want);
void pack_bits(const std::uint8_t *src, std::size_t n, ByteBuffer &out);
std::vector<std::uint8_t> inflate_all(const std::uint8_t *src, std::size_t len, std::size_t want);

}
}
