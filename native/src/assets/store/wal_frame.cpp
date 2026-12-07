#include "editor/assets/store/wal_frame.hpp"

#include "editor/base/crc32c.hpp"

#include <cstring>

namespace editor {

namespace {

constexpr char kTag[] = "R1 ";
constexpr std::size_t kTagSize = 3;
constexpr std::size_t kMaxLengthDigits = 10;
constexpr std::size_t kCrcDigits = 8;
constexpr char kHex[] = "0123456789abcdef";

int hex_value(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  return -1;
}

WalFrame read_framed(const char *data, std::size_t size, std::size_t pos, bool check_crc = true) {
  WalFrame bad;
  std::size_t at = pos + kTagSize;
  std::uint64_t length = 0;
  const std::size_t digits_from = at;
  while (at < size && data[at] >= '0' && data[at] <= '9' && at - digits_from < kMaxLengthDigits) {
    length = length * 10 + static_cast<std::uint64_t>(data[at] - '0');
    ++at;
  }
  const std::size_t digits = at - digits_from;
  if (digits == 0 || (digits > 1 && data[digits_from] == '0') || at >= size || data[at] != ' ') {
    return bad;
  }
  ++at;
  if (size - at < kCrcDigits + 1) {
    return bad;
  }
  std::uint32_t crc = 0;
  for (std::size_t i = 0; i < kCrcDigits; ++i) {
    const int v = hex_value(data[at + i]);
    if (v < 0) {
      return bad;
    }
    crc = (crc << 4) | static_cast<std::uint32_t>(v);
  }
  at += kCrcDigits;
  if (data[at] != ' ') {
    return bad;
  }
  ++at;
  if (length >= size - at || data[at + length] != '\n') {
    return bad;
  }
  if (check_crc && crc32c(data + at, static_cast<std::size_t>(length)) != crc) {
    return bad;
  }
  return WalFrame{WalFrameKind::Framed, at, static_cast<std::size_t>(length), at + static_cast<std::size_t>(length) + 1};
}

}

std::string frame_wal_record(const std::string &json) {
  const std::uint32_t crc = crc32c(json.data(), json.size());
  std::string out;
  out.reserve(json.size() + 24);
  out.append(kTag, kTagSize);
  out.append(std::to_string(json.size()));
  out.push_back(' ');
  for (int shift = 28; shift >= 0; shift -= 4) {
    out.push_back(kHex[(crc >> shift) & 0xFu]);
  }
  out.push_back(' ');
  out.append(json);
  out.push_back('\n');
  return out;
}

WalFrame read_wal_frame(const char *data, std::size_t size, std::size_t pos) {
  if (pos >= size) {
    return WalFrame{};
  }
  if (data[pos] == '{') {
    const void *nl = std::memchr(data + pos, '\n', size - pos);
    if (!nl) {
      return WalFrame{};
    }
    const std::size_t end = static_cast<std::size_t>(static_cast<const char *>(nl) - data);
    return WalFrame{WalFrameKind::Legacy, pos, end - pos, end + 1};
  }
  if (size - pos > kTagSize && std::memcmp(data + pos, kTag, kTagSize) == 0) {
    return read_framed(data, size, pos);
  }
  return WalFrame{};
}

bool wal_frame_follows(const char *data, std::size_t size, std::size_t from) {
  std::size_t at = from;
  while (at < size) {
    const void *hit = std::memchr(data + at, 'R', size - at);
    if (!hit) {
      return false;
    }
    at = static_cast<std::size_t>(static_cast<const char *>(hit) - data);
    if (size - at > kTagSize && std::memcmp(data + at, kTag, kTagSize) == 0 &&
        read_framed(data, size, at).kind == WalFrameKind::Framed) {
      return true;
    }
    ++at;
  }
  return false;
}

bool wal_frame_complete(const char *data, std::size_t size, std::size_t pos) {
  return pos < size && size - pos > kTagSize && std::memcmp(data + pos, kTag, kTagSize) == 0 &&
         read_framed(data, size, pos, false).kind == WalFrameKind::Framed;
}

}
