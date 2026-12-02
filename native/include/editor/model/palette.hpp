#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace editor {

using PaletteColor = std::array<std::uint8_t, 3>;
using PaletteLut = std::shared_ptr<const std::vector<std::uint8_t>>;

}
