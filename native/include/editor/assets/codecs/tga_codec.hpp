#pragma once

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace editor {

struct TgaOptions {
  int bits = 24;
  bool rle = false;
  bool gray = false;
};

bool tga_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height);
bool tga_grayscale(const std::uint8_t *data, std::size_t size);
bool decode_tga(const std::uint8_t *data, std::size_t size, const RowSink &sink, std::string &error);
void encode_tga(int width, int height, const TgaOptions &options, const BandSource &source, const ByteSink &sink);

}
