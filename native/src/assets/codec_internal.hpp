#pragma once

#include "editor/base/endian.hpp"
#include "editor/base/memory.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

namespace editor {
namespace codec_internal {

struct HeapFree {
  void operator()(void *p) const { heap_free(p); }
};

template <typename T> using HeapPtr = std::unique_ptr<T, HeapFree>;

inline constexpr std::uint8_t kPngSignature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};

struct PngChunk {
  const std::uint8_t *type;
  const std::uint8_t *body;
  std::uint32_t length;

  bool is(const char *name) const { return std::memcmp(type, name, 4) == 0; }
};

enum class ChunkWalk : std::uint8_t { Stopped, End, Overrun, Exhausted };

template <class Visit> ChunkWalk walk_png_chunks(const std::uint8_t *data, std::size_t size, Visit &&visit) {
  std::size_t at = 8;
  while (at + 12 <= size) {
    const PngChunk chunk{data + at + 4, data + at + 8, load_be32(data + at)};
    if (chunk.length > size - at - 12) {
      return ChunkWalk::Overrun;
    }
    if (chunk.is("IEND")) {
      return ChunkWalk::End;
    }
    if (!visit(chunk)) {
      return ChunkWalk::Stopped;
    }
    at += 12 + static_cast<std::size_t>(chunk.length);
  }
  return ChunkWalk::Exhausted;
}

struct JpegSegment {
  std::uint8_t marker;
  const std::uint8_t *body;
  std::size_t length;
};

template <class Visit> void walk_jpeg_segments(const std::uint8_t *data, std::size_t size, Visit &&visit) {
  std::size_t pos = 2;
  while (pos + 4 <= size && data[pos] == 0xFF) {
    const std::uint8_t marker = data[pos + 1];
    if (marker == 0xDA || marker == 0xD9) {
      return;
    }
    if (marker == 0xFF || (marker >= 0xD0 && marker <= 0xD7) || marker == 0x01) {
      pos += marker == 0xFF ? 1 : 2;
      continue;
    }
    const std::size_t len = load_be16(data + pos + 2);
    if (len < 2 || len > size - pos - 2) {
      return;
    }
    if (!visit(JpegSegment{marker, data + pos + 4, len - 2})) {
      return;
    }
    pos += 2 + len;
  }
}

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
