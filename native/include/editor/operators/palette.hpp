#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;

using PaletteColor = std::array<std::uint8_t, 3>;
using PaletteLut = std::shared_ptr<const std::vector<std::uint8_t>>;

bool build_palette(const std::uint8_t *rgba, std::size_t pixels, const std::string &kind, int colors,
                   std::vector<PaletteColor> &out, std::string &error);
PaletteLut palette_lut(const std::vector<PaletteColor> &palette, ThreadPool &pool);
std::vector<std::uint8_t> index_pixels(const std::uint8_t *rgba, int width, int height, const std::vector<PaletteColor> &palette,
                                       const PaletteLut &lut, bool dither, int transparent);
IRect quantize_raster(Raster &raster, const IRect &rect, const std::vector<PaletteColor> &palette, const PaletteLut &lut,
                      bool dither, ThreadPool &pool);

}
