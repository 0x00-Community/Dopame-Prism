#pragma once

#include "editor/assets/codecs/image_codec.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

bool tiff_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height);
bool tiff_sixteen_bit(const std::uint8_t *data, std::size_t size);
bool decode_tiff(const std::uint8_t *data, std::size_t size, const RowSink &sink, std::string &error,
                 const RowSink *low = nullptr);
std::vector<std::uint8_t> tiff_icc(const std::uint8_t *data, std::size_t size);
int tiff_orientation(const std::uint8_t *data, std::size_t size);
std::string tiff_xmp(const std::uint8_t *data, std::size_t size);

}
