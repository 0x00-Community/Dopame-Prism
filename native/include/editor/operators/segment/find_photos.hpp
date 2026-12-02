#pragma once

#include "editor/model/found_photo.hpp"

#include <cstdint>
#include <vector>

namespace editor {

std::vector<FoundPhoto> find_photos(const std::uint8_t *rgba, int width, int height, int threshold);

}
