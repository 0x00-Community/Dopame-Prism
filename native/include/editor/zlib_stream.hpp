#pragma once

#if defined(EDITOR_HAVE_ZLIB)

#include <zlib.h>

namespace editor {

class InflateStream {
public:
  InflateStream() { ok_ = inflateInit(&zs_) == Z_OK; }
  ~InflateStream() {
    if (ok_) {
      inflateEnd(&zs_);
    }
  }
  InflateStream(const InflateStream &) = delete;
  InflateStream &operator=(const InflateStream &) = delete;

  bool ok() const { return ok_; }
  z_stream &get() { return zs_; }

private:
  z_stream zs_{};
  bool ok_ = false;
};

class DeflateStream {
public:
  DeflateStream(int level, int window_bits, int mem_level) {
    ok_ = deflateInit2(&zs_, level, Z_DEFLATED, window_bits, mem_level, Z_DEFAULT_STRATEGY) == Z_OK;
  }
  ~DeflateStream() {
    if (ok_) {
      deflateEnd(&zs_);
    }
  }
  DeflateStream(const DeflateStream &) = delete;
  DeflateStream &operator=(const DeflateStream &) = delete;

  bool ok() const { return ok_; }
  z_stream &get() { return zs_; }

private:
  z_stream zs_{};
  bool ok_ = false;
};

}

#endif
