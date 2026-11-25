#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/operators/blend.hpp"
#include "editor/operators/raster_ops.hpp"

#include <string>
#include <vector>

namespace editor {

class ThreadPool;
class Mask;
struct LayerMask;

enum class GradientKind { Linear, Radial, Angle, Reflected, Diamond };

bool parse_gradient_kind(const std::string &name, GradientKind &kind);

struct GradientColorStop {
  float at = 0.0f;
  float mid = 0.5f;
  Rgba8 color{{0, 0, 0, 255}};
};

struct GradientAlphaStop {
  float at = 0.0f;
  float mid = 0.5f;
  float opacity = 1.0f;
};

constexpr int kGradientLut = 4096;

struct GradientParams {
  GradientKind kind = GradientKind::Linear;
  float x0 = 0.0f;
  float y0 = 0.0f;
  float x1 = 0.0f;
  float y1 = 0.0f;
  Rgba8 from{{0, 0, 0, 255}};
  Rgba8 to{{255, 255, 255, 255}};
  std::vector<GradientColorStop> color_stops;
  std::vector<GradientAlphaStop> alpha_stops;
  float opacity = 1.0f;
  bool has_clip = false;
  IRect clip;
  BlendMode blend = BlendMode::Normal;
  bool dither = false;
};

std::vector<float> gradient_lut(const std::vector<GradientColorStop> &colors,
                                const std::vector<GradientAlphaStop> &alphas);
bool gradient_degenerate(const GradientParams &params);
float gradient_t(const GradientParams &params, float px, float py);
IRect apply_gradient(Raster &raster, const GradientParams &params, ThreadPool &pool, const Mask *mask = nullptr);
IRect apply_gradient_deep(Raster &raster, Raster &low, const GradientParams &params, ThreadPool &pool,
                          const Mask *mask = nullptr);
IRect apply_gradient_mask(LayerMask &target, const GradientParams &params, ThreadPool &pool,
                          const Mask *mask = nullptr);

}
