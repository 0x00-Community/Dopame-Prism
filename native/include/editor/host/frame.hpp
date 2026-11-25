#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

constexpr std::uint32_t kFrameMagic = 0x31465044;
constexpr std::size_t kFrameHeaderBytes = 12;
constexpr std::size_t kMaxJsonBytes = std::size_t{16} << 20;
constexpr std::size_t kMaxBinBytes = std::size_t{256} << 20;

enum class ReadStatus { Ok, Eof, Truncated, BadMagic, TooLarge, IoError };

struct InFrame {
  std::string json;
  std::vector<std::uint8_t> binary;
  bool oversized = false;
  std::chrono::steady_clock::time_point received;
};

ReadStatus read_frame(int fd, InFrame &out, std::size_t max_json, std::size_t max_bin, int cancel_fd = -1);
bool write_frame(int fd, const std::string &json, const std::uint8_t *binary, std::size_t binary_size);
std::vector<std::uint8_t> encode_frame(const std::string &json, const std::uint8_t *binary, std::size_t binary_size);
bool read_exact(int fd, void *data, std::size_t size, bool &eof, int cancel_fd = -1);
bool read_exact(int fd, void *data, std::size_t size, bool &eof, std::size_t &got, int cancel_fd);

}
