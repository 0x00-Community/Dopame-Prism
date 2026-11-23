#pragma once

#include <cstdint>
#include <vector>

namespace editor {

struct RgbaImage {
  int w = 0;
  int h = 0;
  std::vector<std::uint8_t> px;
};

RgbaImage seam_carve(const RgbaImage &src, int width, int height);

}
