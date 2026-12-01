#include "compression.hpp"

#if defined(EDITOR_HAVE_ZLIB)
#include "editor/assets/zlib_stream.hpp"
#endif

#include <algorithm>
#include <climits>
#include <cstring>

namespace editor {

bool packbits_decode(const std::uint8_t *src, std::size_t len, std::uint8_t *dst, std::size_t want) {
  std::size_t i = 0;
  std::size_t o = 0;
  while (i < len && o < want) {
    const auto n = static_cast<std::int8_t>(src[i++]);
    if (n >= 0) {
      const std::size_t run = static_cast<std::size_t>(n) + 1;
      const std::size_t count = std::min(run, want - o);
      if (count > len - i) {
        return false;
      }
      std::memcpy(dst + o, src + i, count);
      i += std::min(run, len - i);
      o += count;
    } else if (n != -128) {
      if (i >= len) {
        return false;
      }
      const std::size_t count = std::min(static_cast<std::size_t>(1 - n), want - o);
      std::memset(dst + o, src[i++], count);
      o += count;
    }
  }
  return o == want;
}

void packbits_encode(const std::uint8_t *src, std::size_t n, ByteBuffer &out) {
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

#if defined(EDITOR_HAVE_ZLIB)

bool inflate_exact(const std::uint8_t *src, std::size_t len, std::uint8_t *dst, std::size_t want) {
  if (want == 0) {
    return true;
  }
  InflateStream stream;
  if (!stream.ok()) {
    return false;
  }
  z_stream &zs = stream.get();
  zs.next_in = const_cast<Bytef *>(src);
  zs.next_out = dst;
  std::size_t in_left = len;
  std::size_t out_left = want;
  constexpr std::size_t kStep = UINT_MAX;
  for (;;) {
    if (zs.avail_in == 0 && in_left > 0) {
      zs.avail_in = static_cast<uInt>(std::min(in_left, kStep));
      in_left -= zs.avail_in;
    }
    if (zs.avail_out == 0) {
      if (out_left == 0) {
        return true;
      }
      zs.avail_out = static_cast<uInt>(std::min(out_left, kStep));
      out_left -= zs.avail_out;
    }
    const uInt in_before = zs.avail_in;
    const uInt out_before = zs.avail_out;
    const int rc = inflate(&zs, Z_NO_FLUSH);
    if (rc == Z_STREAM_END) {
      return zs.avail_out == 0 && out_left == 0;
    }
    if ((rc != Z_OK && rc != Z_BUF_ERROR) || (zs.avail_in == in_before && zs.avail_out == out_before)) {
      return false;
    }
  }
}

struct InflateReader::State {
  InflateStream stream;
  std::size_t in_left = 0;
  bool ended = false;
  bool failed = false;
};

InflateReader::InflateReader(const std::uint8_t *src, std::size_t len) : state_(std::make_unique<State>()) {
  state_->stream.get().next_in = const_cast<Bytef *>(src);
  state_->in_left = len;
  state_->failed = !state_->stream.ok();
}

InflateReader::~InflateReader() = default;

bool InflateReader::read(std::uint8_t *dst, std::size_t want) {
  if (want == 0) {
    return true;
  }
  State &s = *state_;
  if (s.failed || s.ended) {
    return false;
  }
  z_stream &zs = s.stream.get();
  zs.next_out = dst;
  zs.avail_out = 0;
  std::size_t out_left = want;
  constexpr std::size_t kStep = UINT_MAX;
  for (;;) {
    if (zs.avail_in == 0 && s.in_left > 0) {
      zs.avail_in = static_cast<uInt>(std::min(s.in_left, kStep));
      s.in_left -= zs.avail_in;
    }
    if (zs.avail_out == 0) {
      if (out_left == 0) {
        return true;
      }
      zs.avail_out = static_cast<uInt>(std::min(out_left, kStep));
      out_left -= zs.avail_out;
    }
    const uInt in_before = zs.avail_in;
    const uInt out_before = zs.avail_out;
    const int rc = inflate(&zs, Z_NO_FLUSH);
    if (rc == Z_STREAM_END) {
      s.ended = true;
      return zs.avail_out == 0 && out_left == 0;
    }
    if ((rc != Z_OK && rc != Z_BUF_ERROR) || (zs.avail_in == in_before && zs.avail_out == out_before)) {
      s.failed = true;
      return false;
    }
  }
}

#else

bool inflate_exact(const std::uint8_t *, std::size_t, std::uint8_t *, std::size_t) { return false; }

struct InflateReader::State {};

InflateReader::InflateReader(const std::uint8_t *, std::size_t) {}

InflateReader::~InflateReader() = default;

bool InflateReader::read(std::uint8_t *, std::size_t want) { return want == 0; }

#endif

}
