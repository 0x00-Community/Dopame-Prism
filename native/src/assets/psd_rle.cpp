#include "psd_internal.hpp"

#include "editor/memory.hpp"
#include "editor/zlib_stream.hpp"

#include <algorithm>
#include <cstring>

namespace editor {
namespace psd_internal {

void unpack_bits(const std::uint8_t *src, std::size_t len, std::uint8_t *dst, std::size_t want) {
  std::size_t i = 0;
  std::size_t o = 0;
  while (i < len && o < want) {
    const auto n = static_cast<std::int8_t>(src[i++]);
    if (n >= 0) {
      const std::size_t count = std::min<std::size_t>(static_cast<std::size_t>(n) + 1, std::min(len - i, want - o));
      std::memcpy(dst + o, src + i, count);
      i += static_cast<std::size_t>(n) + 1;
      o += count;
    } else if (n != -128) {
      if (i >= len) {
        break;
      }
      const std::size_t count = std::min<std::size_t>(static_cast<std::size_t>(1 - n), want - o);
      std::memset(dst + o, src[i++], count);
      o += count;
    }
  }
  if (o < want) {
    throw PsdError("PSD RLE row is shorter than the layer width");
  }
}

std::vector<std::uint8_t> inflate_all(const std::uint8_t *src, std::size_t len, std::size_t want) {
#if defined(EDITOR_HAVE_ZLIB)
  std::vector<std::uint8_t> out(want);
  InflateStream stream;
  if (!stream.ok()) {
    throw PsdError("zlib inflateInit failed");
  }
  z_stream &zs = stream.get();
  zs.next_in = const_cast<Bytef *>(src);
  zs.avail_in = static_cast<uInt>(len);
  zs.next_out = out.data();
  zs.avail_out = static_cast<uInt>(want);
  const int rc = inflate(&zs, Z_FINISH);
  if ((rc != Z_STREAM_END && rc != Z_OK && rc != Z_BUF_ERROR) || zs.total_out != want) {
    throw PsdError("PSD ZIP channel data is corrupt");
  }
  return out;
#else
  (void)src;
  (void)len;
  (void)want;
  throw PsdError("PSD ZIP channels need zlib");
#endif
}

void pack_bits(const std::uint8_t *src, std::size_t n, ByteBuffer &out) {
  std::size_t i = 0;
  while (i < n) {
    std::size_t run = 1;
    while (i + run < n && run < 128 && src[i + run] == src[i]) {
      ++run;
    }
    if (run >= 3) {
      out.push_back(static_cast<std::uint8_t>(257 - run));
      out.push_back(src[i]);
      i += run;
      continue;
    }
    std::size_t start = i;
    std::size_t len = 0;
    while (i < n && len < 128) {
      if (i + 2 < n && src[i] == src[i + 1] && src[i] == src[i + 2]) {
        break;
      }
      ++i;
      ++len;
    }
    out.push_back(static_cast<std::uint8_t>(len - 1));
    out.insert(out.end(), src + start, src + start + len);
  }
}

}
}
