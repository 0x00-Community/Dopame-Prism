#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace editor {

struct HeapState {
  std::size_t in_use = 0;
  std::size_t reserved = 0;
};

constexpr std::size_t kPageBlockMin = std::size_t{256} << 10;
constexpr std::size_t kTileCacheBlocks = 64;

HeapState heap_state();
std::size_t release_free_heap();

std::uint64_t physical_memory();
std::uint64_t process_footprint();

void *page_alloc(std::size_t bytes);
void page_free(void *block, std::size_t bytes);
void *cached_block_alloc(std::size_t bytes);
void cached_block_free(void *block, std::size_t bytes);
std::size_t cached_blocks();
void *heap_malloc(std::size_t bytes);
void *heap_realloc(void *block, std::size_t bytes);
void heap_free(void *block);

template <typename T> struct PageAllocator {
  using value_type = T;

  PageAllocator() = default;
  template <typename U> PageAllocator(const PageAllocator<U> &) {}

  T *allocate(std::size_t n) {
    const std::size_t bytes = n * sizeof(T);
    return static_cast<T *>(bytes >= kPageBlockMin ? page_alloc(bytes) : ::operator new(bytes));
  }

  void deallocate(T *p, std::size_t n) {
    const std::size_t bytes = n * sizeof(T);
    if (bytes >= kPageBlockMin) {
      page_free(p, bytes);
    } else {
      ::operator delete(p);
    }
  }

  template <typename U> bool operator==(const PageAllocator<U> &) const { return true; }
  template <typename U> bool operator!=(const PageAllocator<U> &) const { return false; }
};

using ByteBuffer = std::vector<std::uint8_t, PageAllocator<std::uint8_t>>;

}
