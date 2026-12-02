#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/operators/geometry/transform.hpp"

#include <array>
#include <optional>
#include <vector>

namespace editor {

class ThreadPool;

struct WarpPlane {
  std::array<double, 8> src{};
  std::array<double, 8> dst{};
};

std::optional<Projective> quad_homography(const std::array<double, 8> &from, const std::array<double, 8> &to);
Raster perspective_warp_raster(const Raster &src, const std::vector<WarpPlane> &planes, int offset_x, int offset_y,
                               ThreadPool &pool);

}
