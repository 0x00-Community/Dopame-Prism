#pragma once

#include "editor/memory.hpp"

#include <cstdint>
#include <memory>

namespace editor {
namespace codec_internal {

struct HeapFree {
  void operator()(void *p) const { heap_free(p); }
};

template <typename T> using HeapPtr = std::unique_ptr<T, HeapFree>;

inline std::uint8_t paeth(int a, int b, int c) {
  int p = a + b - c;
  int pa = p > a ? p - a : a - p;
  int pb = p > b ? p - b : b - p;
  int pc = p > c ? p - c : c - p;
  if (pa <= pb && pa <= pc) {
    return static_cast<std::uint8_t>(a);
  }
  return static_cast<std::uint8_t>(pb <= pc ? b : c);
}

}
}
