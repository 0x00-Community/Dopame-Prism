#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace editor {

enum class ImageFormat { Unknown, Png, Jpeg, Gif, Bmp, Tiff, Pnm, Tga };

enum class ImageMode { Rgb, Gray, Bitmap };

constexpr std::uint64_t kMaxImagePixels = std::uint64_t{1} << 28;

inline bool image_fits(int width, int height) {
  return width > 0 && height > 0 &&
         static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) <= kMaxImagePixels;
}

using RowSink = std::function<void(int y, int rows, const std::uint8_t *rgba, std::size_t stride)>;

struct ImportEstimate {
  int width = 0;
  int height = 0;
  int layers = 1;
  std::uint64_t bytes = 0;
  bool partial = false;
};

std::uint64_t tile_grid_bytes(std::int64_t width, std::int64_t height);

struct DecodeStats {
  bool streamed = false;
  double inflate_ms = 0;
  double unfilter_ms = 0;
  double sink_ms = 0;
};

ImageFormat sniff_image(const std::uint8_t *data, std::size_t size);
const char *image_format_name(ImageFormat format);
ImageMode image_mode(const std::uint8_t *data, std::size_t size);
bool image_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height);
bool decode_image(const std::uint8_t *data, std::size_t size, const RowSink &sink, std::string &error,
                  DecodeStats *stats = nullptr, const RowSink *low = nullptr);
std::vector<std::uint8_t> embedded_icc(const std::uint8_t *data, std::size_t size);
std::string embedded_xmp(const std::uint8_t *data, std::size_t size);
int image_orientation(const std::uint8_t *data, std::size_t size);
inline bool orientation_swaps(int orientation) { return orientation >= 5 && orientation <= 8; }
bool oriented_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height);
bool estimate_image(const std::uint8_t *data, std::size_t size, ImportEstimate &out);
bool decode_image_stb(const std::uint8_t *data, std::size_t size, const RowSink &sink, std::string &error);

}
