#pragma once

#include "editor/base/memory.hpp"

#include <cstddef>
#include <cstdint>

namespace editor {

bool packbits_decode(const std::uint8_t *src, std::size_t len, std::uint8_t *dst, std::size_t want);
void packbits_encode(const std::uint8_t *src, std::size_t n, ByteBuffer &out);
bool inflate_exact(const std::uint8_t *src, std::size_t len, std::uint8_t *dst, std::size_t want);

constexpr std::size_t kMaxInflateRatio = 1032;

inline bool inflate_fits(std::size_t len, std::size_t want) { return want / kMaxInflateRatio <= len; }

}
