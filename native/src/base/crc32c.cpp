#include "editor/base/crc32c.hpp"

#include <array>
#include <cstring>

#if defined(__aarch64__) && defined(__ARM_FEATURE_CRC32)
#include <arm_acle.h>
#define EDITOR_CRC32C_ARM 1
#elif defined(__x86_64__) && defined(__SSE4_2__)
#include <nmmintrin.h>
#define EDITOR_CRC32C_SSE42 1
#endif

namespace editor {

namespace {

constexpr std::uint32_t kPolynomial = 0x82F63B78u;

using Tables = std::array<std::array<std::uint32_t, 256>, 8>;

constexpr Tables make_tables() {
  Tables t{};
  for (std::uint32_t i = 0; i < 256; ++i) {
    std::uint32_t c = i;
    for (int k = 0; k < 8; ++k) {
      c = (c & 1u) != 0 ? (c >> 1) ^ kPolynomial : c >> 1;
    }
    t[0][i] = c;
  }
  for (std::size_t s = 1; s < 8; ++s) {
    for (std::size_t i = 0; i < 256; ++i) {
      const std::uint32_t prev = t[s - 1][i];
      t[s][i] = (prev >> 8) ^ t[0][prev & 0xFFu];
    }
  }
  return t;
}

constexpr Tables kTables = make_tables();

std::uint32_t update_portable(std::uint32_t c, const std::uint8_t *p, std::size_t n) {
  while (n >= 8) {
    std::uint32_t lo = 0;
    std::uint32_t hi = 0;
    std::memcpy(&lo, p, 4);
    std::memcpy(&hi, p + 4, 4);
    lo ^= c;
    c = kTables[7][lo & 0xFFu] ^ kTables[6][(lo >> 8) & 0xFFu] ^ kTables[5][(lo >> 16) & 0xFFu] ^ kTables[4][lo >> 24] ^
        kTables[3][hi & 0xFFu] ^ kTables[2][(hi >> 8) & 0xFFu] ^ kTables[1][(hi >> 16) & 0xFFu] ^ kTables[0][hi >> 24];
    p += 8;
    n -= 8;
  }
  while (n-- > 0) {
    c = (c >> 8) ^ kTables[0][(c ^ *p++) & 0xFFu];
  }
  return c;
}

}

std::uint32_t crc32c_portable(const void *data, std::size_t size, std::uint32_t crc) {
  return ~update_portable(~crc, static_cast<const std::uint8_t *>(data), size);
}

std::uint32_t crc32c(const void *data, std::size_t size, std::uint32_t crc) {
#if defined(EDITOR_CRC32C_ARM)
  const auto *p = static_cast<const std::uint8_t *>(data);
  std::uint32_t c = ~crc;
  while (size >= 8) {
    std::uint64_t v = 0;
    std::memcpy(&v, p, 8);
    c = __crc32cd(c, v);
    p += 8;
    size -= 8;
  }
  while (size-- > 0) {
    c = __crc32cb(c, *p++);
  }
  return ~c;
#elif defined(EDITOR_CRC32C_SSE42)
  const auto *p = static_cast<const std::uint8_t *>(data);
  std::uint64_t c = ~crc;
  while (size >= 8) {
    std::uint64_t v = 0;
    std::memcpy(&v, p, 8);
    c = _mm_crc32_u64(c, v);
    p += 8;
    size -= 8;
  }
  std::uint32_t c32 = static_cast<std::uint32_t>(c);
  while (size-- > 0) {
    c32 = _mm_crc32_u8(c32, *p++);
  }
  return ~c32;
#else
  return crc32c_portable(data, size, crc);
#endif
}

}
