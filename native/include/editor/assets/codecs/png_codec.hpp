#pragma once

#include "editor/base/memory.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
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
inline void flatten_over_white(const std::uint8_t *rgba, std::uint8_t *rgb, int width) {
  for (int x = 0; x < width; ++x) {
    const unsigned a = rgba[x * 4 + 3];
    for (int c = 0; c < 3; ++c) {
      rgb[x * 3 + c] = static_cast<std::uint8_t>((rgba[x * 4 + c] * a + 255u * (255u - a) + 127u) / 255u);
    }
  }
}

ByteBuffer encode_jpeg_rgb(const std::uint8_t *rgb, int width, int height, int quality);
ByteBuffer encode_jpeg(const std::uint8_t *rgba, int width, int height, std::size_t stride, int quality);
using BandSource = std::function<void(int y, int rows, std::uint8_t *rgba, std::size_t stride)>;
using ByteSink = std::function<void(const std::uint8_t *data, std::size_t size)>;

bool encode_png_bands(int width, int height, const BandSource &source, const ByteSink &sink, ThreadPool *pool,
                      int level = kPngDefaultLevel, std::size_t band_bytes = std::size_t{16} << 20, int depth = 8);
ByteSink with_png_icc(const ByteSink &sink, const std::vector<std::uint8_t> &icc, const std::string &name);
ByteSink with_png_xmp(const ByteSink &sink, const std::string &xmp);
ByteBuffer jpeg_with_icc(const ByteBuffer &jpeg, const std::vector<std::uint8_t> &icc, bool *embedded = nullptr);
ByteBuffer jpeg_with_xmp(const ByteBuffer &jpeg, const std::string &xmp);
ByteBuffer encode_png_stb(const std::uint8_t *rgba, int width, int height, std::size_t stride);
}
