#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace editor {

std::array<std::uint8_t, 256> curve_lut(const std::vector<std::array<int, 2>> &points);
std::vector<float> curve_values(const std::vector<std::array<int, 2>> &points, int count);

}
