#pragma once

#include "editor/operators/style/layer_style.hpp"

namespace editor::effects_detail {

enum : unsigned {
  kShadow = 1u << 0,
  kStroke = 1u << 1,
  kGradient = 1u << 2,
  kColor = 1u << 3,
  kPattern = 1u << 4,
  kGlow = 1u << 5,
  kInner = 1u << 6,
  kInnerGlow = 1u << 7,
  kSatin = 1u << 8,
  kBevel = 1u << 9,
  kOverlays = kGradient | kColor | kPattern,
  kPlanes = kShadow | kStroke | kGlow | kInner | kInnerGlow | kSatin | kBevel,
  kEverything = kOverlays | kPlanes,
};

struct EffectShape {
  int distance = 0;
  int choke = 0;
  int size = 0;
  bool cast = false;
  bool blurs() const { return size - choke >= 1; }
  double sigma() const { return (size - choke) / 3.0; }
};

EffectShape effect_shape(unsigned bit, const LayerStyle &style);
IRect effect_region(const IRect &bounds, const LayerStyle &style, int width, int height);
bool has_plane_effects(const LayerStyle &style);
int blur_reach(double sigma);
void render_overlays(const Raster &pixels, const LayerMask *mask, const LayerStyle &style, unsigned want,
                     const IRect &tiles, LayerEffects &fx, ThreadPool &pool);
std::shared_ptr<LayerEffects> render_one(const Raster &pixels, const LayerMask *mask, const LayerStyle &style,
                                         LayerEffects::Source source, ThreadPool &pool);
void render_planes(const Raster &pixels, const LayerMask *mask, const LayerStyle &style, const IRect &r, unsigned want,
                   LayerEffects &fx, ThreadPool &pool);

}
