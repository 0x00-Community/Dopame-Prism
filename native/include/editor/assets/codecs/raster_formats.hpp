#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace editor {

std::vector<std::uint8_t> encode_tiff_rgba(int width, int height, const std::uint8_t *rgba, const std::vector<std::uint8_t> &icc,
                                           const std::string &xmp = {}, int depth = 8);
std::vector<std::uint8_t> encode_bmp_rgb(int width, int height, const std::uint8_t *rgba);

}
