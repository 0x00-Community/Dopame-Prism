#include "harness.hpp"

#include "editor/base/sha256.hpp"

#include <cstdint>
#include <random>
#include <string>
#include <vector>

using namespace editor;

TEST(sha256_known_vectors) {
  CHECK_EQ(to_hex(sha256("", 0)), std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
  CHECK_EQ(to_hex(sha256("abc", 3)), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  std::string two_blocks = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  CHECK_EQ(to_hex(sha256(two_blocks.data(), two_blocks.size())),
           std::string("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
  std::string million(1000000, 'a');
  CHECK_EQ(to_hex(sha256(million.data(), million.size())),
           std::string("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
  CHECK_EQ(to_hex(sha256_portable(million.data(), million.size())),
           std::string("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
}

TEST(sha256_hardware_matches_portable_and_streaming) {
  std::mt19937 rng(7);
  std::vector<std::uint8_t> data(300000);
  for (auto &b : data) {
    b = static_cast<std::uint8_t>(rng());
  }
  for (std::size_t len : {0u, 1u, 55u, 56u, 63u, 64u, 65u, 119u, 120u, 128u, 1000u, 262144u, 300000u}) {
    Sha256Digest a = sha256(data.data(), len);
    Sha256Digest b = sha256_portable(data.data(), len);
    CHECK(a == b);
    Sha256 streaming;
    std::size_t pos = 0;
    std::size_t step = 1;
    while (pos < len) {
      std::size_t n = std::min(step, len - pos);
      streaming.update(data.data() + pos, n);
      pos += n;
      step = step * 3 + 1;
    }
    CHECK(streaming.finish() == a);
  }
}
