#include "editor/base/memory.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <sys/mman.h>
#include <vector>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#elif defined(__GLIBC__)
#include <malloc.h>
#endif

namespace editor {

namespace {

struct BlockCache {
  BlockCache() = default;
  BlockCache(const BlockCache &) = delete;
  BlockCache &operator=(const BlockCache &) = delete;
  ~BlockCache() {
    for (void *block : free) {
      page_free(block, bytes);
    }
  }

  std::mutex mutex;
  std::size_t bytes = 0;
  std::vector<void *> free;
};

BlockCache &block_cache() {
  static BlockCache cache;
  return cache;
}

}

void *page_alloc(std::size_t bytes) {
  void *block = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (block == MAP_FAILED) {
    throw std::bad_alloc();
  }
  return block;
}

void page_free(void *block, std::size_t bytes) {
  if (block) {
    ::munmap(block, bytes);
  }
}

void *cached_block_alloc(std::size_t bytes) {
  BlockCache &cache = block_cache();
  {
    std::lock_guard<std::mutex> lock(cache.mutex);
    if (cache.bytes == bytes && !cache.free.empty()) {
      void *block = cache.free.back();
      cache.free.pop_back();
      return block;
    }
  }
  return page_alloc(bytes);
}

void cached_block_free(void *block, std::size_t bytes) {
  if (!block) {
    return;
  }
  BlockCache &cache = block_cache();
  {
    std::lock_guard<std::mutex> lock(cache.mutex);
    if (cache.bytes == 0) {
      cache.bytes = bytes;
    }
    if (cache.bytes == bytes && cache.free.size() < kTileCacheBlocks) {
      cache.free.push_back(block);
      return;
    }
  }
  page_free(block, bytes);
}

namespace {

constexpr std::size_t kHeapHeader = 16;

std::size_t header_size(void *block) {
  std::size_t bytes = 0;
  std::memcpy(&bytes, static_cast<std::uint8_t *>(block) - kHeapHeader, sizeof(bytes));
  return bytes;
}

}

void *heap_malloc(std::size_t bytes) {
  if (bytes > SIZE_MAX - kHeapHeader) {
    return nullptr;
  }
  const std::size_t total = bytes + kHeapHeader;
  void *base = nullptr;
  if (total >= kPageBlockMin) {
    try {
      base = page_alloc(total);
    } catch (const std::bad_alloc &) {
      return nullptr;
    }
  } else {
    base = std::malloc(total);
    if (!base) {
      return nullptr;
    }
  }
  std::memcpy(base, &bytes, sizeof(bytes));
  return static_cast<std::uint8_t *>(base) + kHeapHeader;
}

void heap_free(void *block) {
  if (!block) {
    return;
  }
  const std::size_t total = header_size(block) + kHeapHeader;
  void *base = static_cast<std::uint8_t *>(block) - kHeapHeader;
  if (total >= kPageBlockMin) {
    page_free(base, total);
  } else {
    std::free(base);
  }
}

void *heap_realloc(void *block, std::size_t bytes) {
  if (!block) {
    return heap_malloc(bytes);
  }
  void *next = heap_malloc(bytes);
  if (!next) {
    return nullptr;
  }
  std::memcpy(next, block, std::min(bytes, header_size(block)));
  heap_free(block);
  return next;
}

std::size_t cached_blocks() {
  BlockCache &cache = block_cache();
  std::lock_guard<std::mutex> lock(cache.mutex);
  return cache.free.size();
}

HeapState heap_state() {
  HeapState s;
#if defined(__APPLE__)
  malloc_statistics_t stats{};
  malloc_zone_statistics(nullptr, &stats);
  s.in_use = stats.size_in_use;
  s.reserved = stats.size_allocated;
#elif defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
  struct mallinfo2 info = mallinfo2();
  s.in_use = info.uordblks + info.hblkhd;
  s.reserved = info.arena + info.hblkhd;
#endif
  return s;
}

std::size_t release_free_heap() {
#if defined(__APPLE__)
  return malloc_zone_pressure_relief(nullptr, 0);
#elif defined(__GLIBC__)
  HeapState before = heap_state();
  malloc_trim(0);
  HeapState after = heap_state();
  return before.reserved > after.reserved ? before.reserved - after.reserved : 0;
#else
  return 0;
#endif
}

}
