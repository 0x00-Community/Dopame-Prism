#pragma once

#include "editor/base/status.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace editor {

enum class Endian : std::uint8_t { Big, Little };

inline std::uint16_t load_be16(const std::uint8_t *p) { return static_cast<std::uint16_t>((p[0] << 8) | p[1]); }

inline std::uint32_t load_be32(const std::uint8_t *p) {
  return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
         (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

inline std::uint16_t load_le16(const std::uint8_t *p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }

inline std::uint32_t load_le32(const std::uint8_t *p) {
  return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

inline void store_be16(std::uint8_t *p, std::uint16_t v) {
  p[0] = static_cast<std::uint8_t>(v >> 8);
  p[1] = static_cast<std::uint8_t>(v);
}

inline void store_be32(std::uint8_t *p, std::uint32_t v) {
  p[0] = static_cast<std::uint8_t>(v >> 24);
  p[1] = static_cast<std::uint8_t>(v >> 16);
  p[2] = static_cast<std::uint8_t>(v >> 8);
  p[3] = static_cast<std::uint8_t>(v);
}

inline void store_le16(std::uint8_t *p, std::uint16_t v) {
  p[0] = static_cast<std::uint8_t>(v);
  p[1] = static_cast<std::uint8_t>(v >> 8);
}

inline void store_le32(std::uint8_t *p, std::uint32_t v) {
  p[0] = static_cast<std::uint8_t>(v);
  p[1] = static_cast<std::uint8_t>(v >> 8);
  p[2] = static_cast<std::uint8_t>(v >> 16);
  p[3] = static_cast<std::uint8_t>(v >> 24);
}

inline std::uint16_t load16(const std::uint8_t *p, Endian order) {
  return order == Endian::Big ? load_be16(p) : load_le16(p);
}

inline std::uint32_t load32(const std::uint8_t *p, Endian order) {
  return order == Endian::Big ? load_be32(p) : load_le32(p);
}

inline void store16(std::uint8_t *p, std::uint16_t v, Endian order) {
  order == Endian::Big ? store_be16(p, v) : store_le16(p, v);
}

inline void store32(std::uint8_t *p, std::uint32_t v, Endian order) {
  order == Endian::Big ? store_be32(p, v) : store_le32(p, v);
}

struct ByteRangeError : ParseError {
  using ParseError::ParseError;
};

class ByteReader {
public:
  ByteReader(const std::uint8_t *data, std::size_t size, Endian order = Endian::Big,
             const char *overrun = "data is truncated")
      : data_(data), size_(size), order_(order), overrun_(overrun) {}

  std::size_t size() const { return size_; }
  std::size_t pos() const { return pos_; }
  std::size_t left() const { return size_ - pos_; }
  Endian order() const { return order_; }
  const std::uint8_t *at(std::size_t p) const { return data_ + p; }
  const std::uint8_t *here() const { return data_ + pos_; }

  bool has(std::size_t at, std::size_t n) const { return at <= size_ && n <= size_ - at; }
  std::uint16_t u16_at(std::size_t at) const { return load16(data_ + at, order_); }
  std::uint32_t u32_at(std::size_t at) const { return load32(data_ + at, order_); }

  void need(std::size_t n) const {
    if (n > size_ - pos_) {
      throw ByteRangeError(overrun_);
    }
  }
  void seek(std::uint64_t p) {
    if (p > size_) {
      throw ByteRangeError(overrun_);
    }
    pos_ = static_cast<std::size_t>(p);
  }
  void skip(std::uint64_t n) {
    if (n > size_ - pos_) {
      throw ByteRangeError(overrun_);
    }
    pos_ += static_cast<std::size_t>(n);
  }

  std::uint8_t u8() {
    need(1);
    return data_[pos_++];
  }
  std::uint16_t u16() {
    need(2);
    const std::uint16_t v = load16(data_ + pos_, order_);
    pos_ += 2;
    return v;
  }
  std::uint32_t u32() {
    need(4);
    const std::uint32_t v = load32(data_ + pos_, order_);
    pos_ += 4;
    return v;
  }
  std::uint64_t u64() {
    const std::uint64_t a = u32();
    const std::uint64_t b = u32();
    return order_ == Endian::Big ? (a << 32) | b : (b << 32) | a;
  }
  std::int16_t i16() { return static_cast<std::int16_t>(u16()); }
  std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
  float f32() {
    const std::uint32_t bits = u32();
    float v = 0;
    std::memcpy(&v, &bits, 4);
    return v;
  }
  double f64() {
    const std::uint64_t bits = u64();
    double v = 0;
    std::memcpy(&v, &bits, 8);
    return v;
  }
  std::string raw(std::size_t n) {
    need(n);
    std::string s(reinterpret_cast<const char *>(data_ + pos_), n);
    pos_ += n;
    return s;
  }
  std::string fourcc() { return raw(4); }

private:
  const std::uint8_t *data_;
  std::size_t size_;
  std::size_t pos_ = 0;
  Endian order_;
  const char *overrun_;
};

template <class Out> class ByteWriter {
public:
  explicit ByteWriter(Out &out, Endian order = Endian::Big) : out_(out), order_(order) {}

  void bytes(const void *data, std::size_t n) {
    if (n == 0) {
      return;
    }
    const auto *p = static_cast<const std::uint8_t *>(data);
    if constexpr (std::is_invocable_v<Out &, const std::uint8_t *, std::size_t>) {
      out_(p, n);
    } else {
      out_.insert(out_.end(), p, p + n);
    }
  }
  void u8(std::uint8_t v) { bytes(&v, 1); }
  void u16(std::uint16_t v) {
    std::uint8_t b[2];
    store16(b, v, order_);
    bytes(b, 2);
  }
  void u32(std::uint32_t v) {
    std::uint8_t b[4];
    store32(b, v, order_);
    bytes(b, 4);
  }
  void u64(std::uint64_t v) {
    const auto hi = static_cast<std::uint32_t>(v >> 32);
    const auto lo = static_cast<std::uint32_t>(v);
    u32(order_ == Endian::Big ? hi : lo);
    u32(order_ == Endian::Big ? lo : hi);
  }
  void i16(std::int16_t v) { u16(static_cast<std::uint16_t>(v)); }
  void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
  void f32(float v) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, 4);
    u32(bits);
  }
  void f64(double v) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &v, 8);
    u64(bits);
  }
  void raw(const std::string &s) { bytes(s.data(), s.size()); }
  void fourcc(const char *k) { bytes(k, 4); }
  void zeros(std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
      u8(0);
    }
  }

  Out &out() { return out_; }

private:
  Out &out_;
  Endian order_;
};

template <class Bytes> void patch32(Bytes &out, std::size_t at, std::uint32_t v, Endian order) {
  store32(&out[at], v, order);
}

}
