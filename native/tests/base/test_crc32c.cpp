#include "harness.hpp"

#include "editor/base/crc32c.hpp"

#include <cstdint>
#include <algorithm>
#include <random>
#include <string>
#include <vector>

using namespace editor;

TEST(crc32c_known_vectors) {
  const std::string digits = "123456789";
  CHECK_EQ(crc32c(digits.data(), digits.size()), 0xE3069283u);
  CHECK_EQ(crc32c_portable(digits.data(), digits.size()), 0xE3069283u);
  CHECK_EQ(crc32c("", 0), 0u);
  std::vector<std::uint8_t> zeros(32, 0x00);
  std::vector<std::uint8_t> ones(32, 0xFF);
  std::vector<std::uint8_t> up(32);
  std::vector<std::uint8_t> down(32);
  for (std::size_t i = 0; i < 32; ++i) {
    up[i] = static_cast<std::uint8_t>(i);
    down[i] = static_cast<std::uint8_t>(31 - i);
  }
  for (auto *fn : {&crc32c, &crc32c_portable}) {
    CHECK_EQ(fn(zeros.data(), zeros.size(), 0), 0x8A9136AAu);
    CHECK_EQ(fn(ones.data(), ones.size(), 0), 0x62A8AB43u);
    CHECK_EQ(fn(up.data(), up.size(), 0), 0x46DD794Eu);
    CHECK_EQ(fn(down.data(), down.size(), 0), 0x113FDB5Cu);
  }
}

TEST(crc32c_hardware_matches_portable_and_streams) {
  std::mt19937 rng(5);
  std::vector<std::uint8_t> data(70001);
  for (auto &b : data) {
    b = static_cast<std::uint8_t>(rng());
  }
  for (std::size_t offset : {0u, 1u, 3u, 7u}) {
    for (std::size_t n : {0u, 1u, 7u, 8u, 9u, 63u, 4096u, 70000u - 7u}) {
      CHECK_EQ(crc32c(data.data() + offset, n), crc32c_portable(data.data() + offset, n));
    }
  }
  const std::uint32_t whole = crc32c(data.data(), data.size());
  std::uint32_t parts = 0;
  for (std::size_t at = 0; at < data.size(); at += 997) {
    parts = crc32c(data.data() + at, std::min<std::size_t>(997, data.size() - at), parts);
  }
  CHECK_EQ(parts, whole);
  std::vector<std::uint8_t> flipped = data;
  for (std::size_t bit = 0; bit < 64; ++bit) {
    flipped[bit * 1000 / 8] ^= static_cast<std::uint8_t>(1u << (bit % 8));
    CHECK(crc32c(flipped.data(), flipped.size()) != whole);
    flipped[bit * 1000 / 8] ^= static_cast<std::uint8_t>(1u << (bit % 8));
  }
}
