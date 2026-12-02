#pragma once

#include <cstddef>

namespace editor {

constexpr std::size_t kMaxJsonBytes = std::size_t{16} << 20;
constexpr std::size_t kMaxBinBytes = std::size_t{256} << 20;

}
