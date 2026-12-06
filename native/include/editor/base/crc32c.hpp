#pragma once

#include <cstddef>
#include <cstdint>

namespace editor {

std::uint32_t crc32c(const void *data, std::size_t size, std::uint32_t crc = 0);
std::uint32_t crc32c_portable(const void *data, std::size_t size, std::uint32_t crc = 0);

}
