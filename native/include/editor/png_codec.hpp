#pragma once

#include "editor/memory.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;

constexpr int kPngDefaultLevel = 3;

struct PngTimings {
  double filter_ms = 0;
  double deflate_ms = 0;
  double assemble_ms = 0;
};

struct Image {
  int width = 0;
  int height = 0;
  std::vector<std::uint8_t> rgba;
};

bool png_signature(const std::uint8_t *data, std::size_t size);
bool png_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height);
bool decode_png(const std::uint8_t *data, std::size_t size, Image &out, std::string &error);
ByteBuffer encode_png(const std::uint8_t *rgba, int width, int height, std::size_t stride, ThreadPool *pool);
ByteBuffer encode_png_level(const std::uint8_t *rgba, int width, int height, std::size_t stride, ThreadPool *pool,
                            int level, PngTimings *timings);
ByteBuffer encode_jpeg(const std::uint8_t *rgba, int width, int height, std::size_t stride, int quality);
ByteBuffer encode_png_stb(const std::uint8_t *rgba, int width, int height, std::size_t stride);
}
