#pragma once

#include "editor/memory.hpp"
#include "editor/psd_codec.hpp"
#include "editor/text_encoding.hpp"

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

void unpack_bits(const std::uint8_t *src, std::size_t len, std::uint8_t *dst, std::size_t want);
void pack_bits(const std::uint8_t *src, std::size_t n, ByteBuffer &out);
std::vector<std::uint8_t> inflate_all(const std::uint8_t *src, std::size_t len, std::size_t want);

}
}
