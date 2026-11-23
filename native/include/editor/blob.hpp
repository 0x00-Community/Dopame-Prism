#pragma once

#include "editor/memory.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <vector>

namespace editor {

struct Blob {
  std::shared_ptr<std::uint8_t> data;
  std::size_t size = 0;

  std::uint8_t *bytes() const { return data.get(); }
};

inline Blob make_blob(std::size_t size) {
  Blob b;
  b.size = size;
  if (size >= kPageBlockMin) {
    b.data = std::shared_ptr<std::uint8_t>(static_cast<std::uint8_t *>(page_alloc(size)),
                                           [size](std::uint8_t *p) { page_free(p, size); });
  } else {
    std::shared_ptr<std::uint8_t[]> owner(std::unique_ptr<std::uint8_t[]>(new std::uint8_t[size > 0 ? size : 1]));
    b.data = std::shared_ptr<std::uint8_t>(owner, owner.get());
  }
  return b;
}

template <typename Bytes> inline Blob blob_from(Bytes &&bytes) {
  auto holder = std::make_shared<std::decay_t<Bytes>>(std::move(bytes));
  Blob b;
  b.size = holder->size();
  b.data = std::shared_ptr<std::uint8_t>(holder, holder->data());
  return b;
}
}
