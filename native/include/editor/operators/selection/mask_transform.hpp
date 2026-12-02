#pragma once

#include "editor/model/mask.hpp"
#include "editor/model/transform.hpp"
#include "editor/operators/geometry/resize.hpp"

#include <cstdint>

namespace editor {

class ThreadPool;

MaskPtr shift_mask(const Mask &src, std::uint8_t value, int width, int height, int dx, int dy, ThreadPool &pool);
MaskPtr resample_mask(const Mask &src, std::uint8_t value, int width, int height, Resample mode, ThreadPool &pool);
MaskPtr transform_mask(const Mask &src, std::uint8_t value, const Affine &m, Resample mode, ThreadPool &pool);
MaskPtr transform_mask_projective(const Mask &src, std::uint8_t value, const Projective &h, Resample mode,
                                  ThreadPool &pool);

}
