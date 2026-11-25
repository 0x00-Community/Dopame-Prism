#pragma once

#include <cstdint>
#include <vector>

namespace editor {

struct FoundPhoto {
  double cx = 0;
  double cy = 0;
  double width = 0;
  double height = 0;
  double angle = 0;
};

std::vector<FoundPhoto> find_photos(const std::uint8_t *rgba, int width, int height, int threshold);

}
