#include "editor/host/frame.hpp"

#include "editor/base/endian.hpp"

#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/uio.h>
#include <unistd.h>

namespace editor {

namespace {

bool readable(int fd, int cancel_fd) {
  if (cancel_fd < 0) {
    return true;
  }
  pollfd fds[2] = {{fd, POLLIN, 0}, {cancel_fd, POLLIN, 0}};
  for (;;) {
    const int n = ::poll(fds, 2, -1);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    return n > 0 && fds[1].revents == 0;
  }
}

bool drain(int fd, std::size_t size, bool &eof, int cancel_fd) {
  std::uint8_t scratch[65536];
  while (size > 0) {
    std::size_t n = size < sizeof(scratch) ? size : sizeof(scratch);
    if (!read_exact(fd, scratch, n, eof, cancel_fd)) {
      return false;
    }
    size -= n;
  }
  return true;
}

}

bool read_exact(int fd, void *data, std::size_t size, bool &eof, std::size_t &got, int cancel_fd) {
  auto *p = static_cast<std::uint8_t *>(data);
  eof = false;
  got = 0;
  while (got < size) {
    if (!readable(fd, cancel_fd)) {
      return false;
    }
    ssize_t n = ::read(fd, p + got, size - got);
    if (n == 0) {
      eof = true;
      return false;
    }
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    got += static_cast<std::size_t>(n);
  }
  return true;
}

bool read_exact(int fd, void *data, std::size_t size, bool &eof, int cancel_fd) {
  std::size_t got = 0;
  return read_exact(fd, data, size, eof, got, cancel_fd);
}

ReadStatus read_frame(int fd, InFrame &out, std::size_t max_json, std::size_t max_bin, int cancel_fd) {
  std::uint8_t header[kFrameHeaderBytes];
  bool eof = false;
  out.json.clear();
  out.binary.clear();
  out.oversized = false;
  std::size_t got = 0;
  if (!read_exact(fd, header, kFrameHeaderBytes, eof, got, cancel_fd)) {
    if (!eof) {
      return ReadStatus::IoError;
    }
    return got == 0 ? ReadStatus::Eof : ReadStatus::Truncated;
  }
  if (load_le32(header) != kFrameMagic) {
    return ReadStatus::BadMagic;
  }
  std::size_t json_len = load_le32(header + 4);
  std::size_t bin_len = load_le32(header + 8);
  bool too_large = json_len > max_json || bin_len > max_bin;
  if (json_len > max_json) {
    if (!drain(fd, json_len + bin_len, eof, cancel_fd)) {
      return eof ? ReadStatus::Truncated : ReadStatus::IoError;
    }
  } else {
    out.json.resize(json_len);
    if (json_len > 0 && !read_exact(fd, &out.json[0], json_len, eof, cancel_fd)) {
      return eof ? ReadStatus::Truncated : ReadStatus::IoError;
    }
    if (bin_len > max_bin) {
      if (!drain(fd, bin_len, eof, cancel_fd)) {
        return eof ? ReadStatus::Truncated : ReadStatus::IoError;
      }
    } else {
      out.binary.resize(bin_len);
      if (bin_len > 0 && !read_exact(fd, out.binary.data(), bin_len, eof, cancel_fd)) {
        return eof ? ReadStatus::Truncated : ReadStatus::IoError;
      }
    }
  }
  out.received = std::chrono::steady_clock::now();
  out.oversized = too_large;
  return too_large ? ReadStatus::TooLarge : ReadStatus::Ok;
}

bool write_frame(int fd, const std::string &json, const std::uint8_t *binary, std::size_t binary_size) {
  std::uint8_t header[kFrameHeaderBytes];
  store_le32(header, kFrameMagic);
  store_le32(header + 4, static_cast<std::uint32_t>(json.size()));
  store_le32(header + 8, static_cast<std::uint32_t>(binary_size));
  struct iovec parts[3];
  parts[0].iov_base = header;
  parts[0].iov_len = kFrameHeaderBytes;
  parts[1].iov_base = const_cast<char *>(json.data());
  parts[1].iov_len = json.size();
  parts[2].iov_base = const_cast<std::uint8_t *>(binary);
  parts[2].iov_len = binary_size;
  int first = 0;
  int count = binary_size > 0 ? 3 : 2;
  while (first < count) {
    ssize_t n = ::writev(fd, parts + first, count - first);
    if (n <= 0) {
      if (n < 0 && errno == EINTR) {
        continue;
      }
      return false;
    }
    std::size_t left = static_cast<std::size_t>(n);
    while (first < count && left >= parts[first].iov_len) {
      left -= parts[first].iov_len;
      ++first;
    }
    if (first < count) {
      parts[first].iov_base = static_cast<std::uint8_t *>(parts[first].iov_base) + left;
      parts[first].iov_len -= left;
    }
  }
  return true;
}

std::vector<std::uint8_t> encode_frame(const std::string &json, const std::uint8_t *binary, std::size_t binary_size) {
  std::vector<std::uint8_t> out(kFrameHeaderBytes + json.size() + binary_size);
  store_le32(out.data(), kFrameMagic);
  store_le32(out.data() + 4, static_cast<std::uint32_t>(json.size()));
  store_le32(out.data() + 8, static_cast<std::uint32_t>(binary_size));
  std::memcpy(out.data() + kFrameHeaderBytes, json.data(), json.size());
  if (binary_size > 0) {
    std::memcpy(out.data() + kFrameHeaderBytes + json.size(), binary, binary_size);
  }
  return out;
}

}
