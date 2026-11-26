#pragma once

#include <cstdint>

namespace editor {

struct SystemMemory {
  std::uint64_t physical = 0;
  std::uint64_t footprint = 0;
};

SystemMemory system_memory();

}
