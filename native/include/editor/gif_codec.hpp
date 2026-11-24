#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace editor {

std::vector<std::uint8_t> encode_gif(int width, int height, const std::vector<std::array<std::uint8_t, 3>> &palette,
                                     const std::uint8_t *indices, int transparent);

}
