#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace editor {

enum class ImageFormat { Unknown, Png, Jpeg, Gif, Bmp, Tiff };

using RowSink = std::function<void(int y, int rows, const std::uint8_t *rgba, std::size_t stride)>;

struct DecodeStats {
  bool streamed = false;
  double inflate_ms = 0;
  double unfilter_ms = 0;
  double sink_ms = 0;
};

ImageFormat sniff_image(const std::uint8_t *data, std::size_t size);
const char *image_format_name(ImageFormat format);
bool image_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height);
bool decode_image(const std::uint8_t *data, std::size_t size, const RowSink &sink, std::string &error,
                  DecodeStats *stats = nullptr, const RowSink *low = nullptr);
std::vector<std::uint8_t> embedded_icc(const std::uint8_t *data, std::size_t size);
std::string embedded_xmp(const std::uint8_t *data, std::size_t size);
bool decode_image_stb(const std::uint8_t *data, std::size_t size, const RowSink &sink, std::string &error);

}
