#pragma once

#include "editor/geometry.hpp"
#include "editor/raster_ops.hpp"
#include "editor/tile_store.hpp"

#include <string>

namespace editor {

class ThreadPool;
class Mask;
struct LayerMask;

// Photoshop's five gradient types. t runs from the start point a toward the end
// point b: Linear along a->b, Radial by distance from a, Angle as a
// counterclockwise sweep from the a->b direction, Reflected mirrored about a,
// Diamond by the L1 distance in the frame of a->b (b is a corner).
enum class GradientKind { Linear, Radial, Angle, Reflected, Diamond };

bool parse_gradient_kind(const std::string &name, GradientKind &kind);

struct GradientParams {
  GradientKind kind = GradientKind::Linear;
  float x0 = 0.0f;
  float y0 = 0.0f;
  float x1 = 0.0f;
  float y1 = 0.0f;
  Rgba8 from{{0, 0, 0, 255}};
  Rgba8 to{{255, 255, 255, 255}};
  float opacity = 1.0f;
  bool has_clip = false;
  IRect clip;
};

bool gradient_degenerate(const GradientParams &params);
float gradient_t(const GradientParams &params, float px, float py);
IRect apply_gradient(Raster &raster, const GradientParams &params, ThreadPool &pool, const Mask *mask = nullptr);
IRect apply_gradient_mask(LayerMask &target, const GradientParams &params, ThreadPool &pool,
                          const Mask *mask = nullptr);

}
