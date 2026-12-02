#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/model/layer_style.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/kernels/hash.hpp"
#include "editor/operators/paint/gradient.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace editor {

class Mask;
class ThreadPool;
struct LayerMask;

constexpr int kContourLut = 256;

struct ContourTable {
  bool identity = true;
  bool smooth = false;
  std::array<float, kContourLut + 1> v{};
  float operator()(float t) const;
};

ContourTable contour_table(const Contour &c, bool anti_aliased);
double contour_eval(const Contour &c, double x);

float glow_range(float v, int range);

struct GradientLine {
  GradientStyle style = GradientStyle::Linear;
  bool reverse = false;
  double cx = 0.0, cy = 0.0;
  double dx = 0.0, dy = 0.0;
  double ux = 1.0, uy = 0.0;
  double inv_radius = 0.0;
};
GradientLine gradient_line(const GradientOverlay &g, const IRect &b);
double gradient_at(const GradientLine &line, double px, double py);
double gradient_position(const GradientOverlay &g, const IRect &b, double px, double py);
std::vector<float> overlay_table(const GradientOverlay &g);
void sync_gradient_ends(GradientOverlay &g);

double bevel_sigma(const BevelEmboss &b);
double bevel_direction_sigma(const BevelEmboss &b);

std::vector<LayerStyle> instance_styles(const LayerStyle &style);

struct LayerEffects {
  struct Source {
    std::vector<TilePtr> tiles;
    std::shared_ptr<const Mask> mask;
    int mask_value = 255;
    bool mask_enabled = false;
    std::uint64_t style_version = 0;
    int width = 0;
    int height = 0;
    bool operator==(const Source &o) const {
      return tiles == o.tiles && mask == o.mask && mask_value == o.mask_value && mask_enabled == o.mask_enabled &&
             style_version == o.style_version && width == o.width && height == o.height;
    }
  };

  Source source;
  LayerStyle style;
  IRect bounds;
  Raster shadow;
  Raster stroke;
  Raster gradient_fill;
  Raster color_fill;
  Raster pattern_fill;
  Raster glow;
  Raster inner;
  Raster inner_glow;
  Raster satin;
  Raster bevel_highlight;
  Raster bevel_shadow;
  bool has_shadow = false;
  bool has_stroke = false;
  bool has_gradient_fill = false;
  bool has_color_fill = false;
  bool has_pattern_fill = false;
  bool has_glow = false;
  bool has_inner = false;
  bool has_inner_glow = false;
  bool has_satin = false;
  bool has_bevel = false;
  std::vector<std::shared_ptr<const LayerEffects>> more;
};

struct EffectPass {
  bool LayerEffects::*has;
  Raster LayerEffects::*raster;
  double (*opacity)(const LayerStyle &style);
  BlendMode (*mode)(const LayerStyle &style);
};

extern const EffectPass kEffectsBelow[2];
extern const EffectPass kEffectsOverlay[3];
extern const EffectPass kEffectsAbove[6];

struct EffectChannel {
  const char *name;
  bool LayerEffects::*has;
  Raster LayerEffects::*raster;
};

extern const EffectChannel kEffectChannels[11];

const EffectChannel *find_effect_channel(const std::string &name);

bool is_effect_channel(const std::string &name);
const Raster *effect_channel_raster(const LayerEffects *fx, const std::string &name);

enum class EffectStage : std::uint8_t { Below, Overlay, Above };

struct EffectDraw {
  const Raster *raster;
  Raster LayerEffects::*member;
  double opacity;
  BlendMode mode;
};

std::vector<EffectDraw> effect_draws(const LayerEffects &fx, const LayerStyle &style, EffectStage stage);

std::shared_ptr<const LayerEffects> render_effects(const Raster &pixels, const LayerMask *mask, const LayerStyle &style,
                                                   LayerEffects::Source source, ThreadPool &pool);

LayerEffects::Source effects_source(const Raster &pixels, const LayerMask *mask, std::uint64_t style_version);

struct EffectsUpdate {
  enum class Kind : std::uint8_t { Full, Reused, Partial };
  Kind kind = Kind::Full;
  int changed_tiles = 0;
  unsigned rebuilt = 0;
  unsigned windowed = 0;
  IRect window;
};

std::shared_ptr<const LayerEffects> update_effects(const std::shared_ptr<const LayerEffects> &old, const Raster &pixels,
                                                   const LayerMask *mask, const LayerStyle &style,
                                                   LayerEffects::Source source, ThreadPool &pool,
                                                   EffectsUpdate *info = nullptr);

void squared_distance_transform(std::vector<float> &grid, int w, int h, ThreadPool &pool);

void gaussian_like_blur(std::vector<float> &plane, int w, int h, double sigma, ThreadPool &pool);

}
