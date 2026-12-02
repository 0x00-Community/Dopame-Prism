#pragma once

#include "editor/operators/geometry/resize.hpp"
#include "editor/operators/geometry/transform.hpp"
#include "editor/operators/selection/selection.hpp"

#include <cstdint>

namespace editor {

class ThreadPool;

MaskPtr shift_mask(const Mask &src, std::uint8_t value, int width, int height, int dx, int dy, ThreadPool &pool);
MaskPtr resample_mask(const Mask &src, std::uint8_t value, int width, int height, Resample mode, ThreadPool &pool);
MaskPtr transform_mask(const Mask &src, std::uint8_t value, const Affine &m, Resample mode, ThreadPool &pool);
MaskPtr transform_mask_projective(const Mask &src, std::uint8_t value, const Projective &h, Resample mode,
                                  ThreadPool &pool);

}
