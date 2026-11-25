#pragma once

#include "editor/base/hex.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace editor {

using Sha256Digest = std::array<std::uint8_t, 32>;

class Sha256 {
public:
  explicit Sha256(bool allow_hardware = true);
  void update(const void *data, std::size_t size);
  Sha256Digest finish();

private:
  void compress(const std::uint8_t *blocks, std::size_t count);

  std::uint32_t state_[8];
  std::uint8_t buffer_[64];
  std::size_t buffered_ = 0;
  std::uint64_t total_ = 0;
  bool hardware_ = false;
};

Sha256Digest sha256(const void *data, std::size_t size);
Sha256Digest sha256_portable(const void *data, std::size_t size);
std::string to_hex(const Sha256Digest &digest);
bool sha256_hardware_available();

}
