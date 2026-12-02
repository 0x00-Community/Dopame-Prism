#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/operators/blend.hpp"
#include "editor/operators/gradient.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace editor {

class Mask;
class ThreadPool;
struct LayerMask;

struct ContourPoint {
  double x = 0.0;
  double y = 0.0;
  bool corner = false;
  bool operator==(const ContourPoint &o) const { return x == o.x && y == o.y && corner == o.corner; }
  bool operator!=(const ContourPoint &o) const { return !(*this == o); }
};

struct Contour {
  std::string name = "Linear";
  std::vector<ContourPoint> points{{0.0, 0.0, false}, {255.0, 255.0, false}};
  bool operator==(const Contour &o) const { return name == o.name && points == o.points; }
  bool operator!=(const Contour &o) const { return !(*this == o); }
  bool identity() const;
};

constexpr int kContourLut = 256;

struct ContourTable {
  bool identity = true;
  bool smooth = false;
  std::array<float, kContourLut + 1> v{};
  float operator()(float t) const;
};

ContourTable contour_table(const Contour &c, bool anti_aliased);
double contour_eval(const Contour &c, double x);

float style_noise(int x, int y, unsigned salt);
float glow_range(float v, int range);

enum class GradientStyle : std::uint8_t { Linear, Radial, Angle, Reflected, Diamond };

struct GradientOverlay {
  bool enabled = false;
  std::array<std::uint8_t, 3> from{0, 0, 0};
  std::array<std::uint8_t, 3> to{255, 255, 255};
  double from_alpha = 1.0;
  double to_alpha = 1.0;
  double opacity = 1.0;
  BlendMode mode = BlendMode::Normal;
  GradientStyle style = GradientStyle::Linear;
  double angle = 90.0;
  int scale = 100;
  bool reverse = false;
  std::vector<GradientColorStop> stops;
  std::vector<GradientAlphaStop> alpha_stops;
  GradientInterpolation interpolation = GradientInterpolation::Classic;
};

struct DropShadow {
  bool enabled = false;
  bool global = true;
  std::array<std::uint8_t, 3> color{0, 0, 0};
  double opacity = 0.75;
  BlendMode mode = BlendMode::Multiply;
  double angle = 120.0;
  int distance = 5;
  int spread = 0;
  int size = 5;
  Contour contour;
  bool anti_aliased = false;
  double noise = 0.0;
};


struct OuterGlow {
  bool enabled = false;
  std::array<std::uint8_t, 3> color{255, 255, 190};
  double opacity = 0.75;
  BlendMode mode = BlendMode::Screen;
  int spread = 0;
  int size = 5;
  Contour contour;
  bool anti_aliased = false;
  double noise = 0.0;
  int range = 50;
  double jitter = 0.0;
  bool gradient_fill = false;
  GradientOverlay gradient;
};

struct InnerShadow {
  bool enabled = false;
  bool global = true;
  std::array<std::uint8_t, 3> color{0, 0, 0};
  double opacity = 0.75;
  BlendMode mode = BlendMode::Multiply;
  double angle = 120.0;
  int distance = 5;
  int choke = 0;
  int size = 5;
  Contour contour;
  bool anti_aliased = false;
  double noise = 0.0;
};

enum class GlowSource : std::uint8_t { Edge, Center };

struct InnerGlow {
  bool enabled = false;
  std::array<std::uint8_t, 3> color{255, 255, 190};
  double opacity = 0.75;
  BlendMode mode = BlendMode::Screen;
  GlowSource source = GlowSource::Edge;
  int choke = 0;
  int size = 5;
  Contour contour;
  bool anti_aliased = false;
  double noise = 0.0;
  int range = 50;
  double jitter = 0.0;
  bool gradient_fill = false;
  GradientOverlay gradient;
};

struct Satin {
  bool enabled = false;
  std::array<std::uint8_t, 3> color{0, 0, 0};
  double opacity = 0.5;
  BlendMode mode = BlendMode::Multiply;
  double angle = 19.0;
  int distance = 11;
  int size = 14;
  bool invert = true;
  Contour contour;
  bool anti_aliased = true;
};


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

struct ColorOverlay {
  bool enabled = false;
  std::array<std::uint8_t, 3> color{255, 0, 0};
  double opacity = 1.0;
  BlendMode mode = BlendMode::Normal;
};

struct PatternOverlay {
  bool enabled = false;
  std::string pattern_id;
  int w = 0;
  int h = 0;
  int scale = 100;
  double opacity = 1.0;
  BlendMode mode = BlendMode::Normal;
  std::shared_ptr<const Raster> pattern;
};

enum class BevelStyle : std::uint8_t { Inner, Outer, Emboss, Pillow };
enum class BevelTechnique : std::uint8_t { Smooth, ChiselHard, ChiselSoft };

struct BevelEmboss {
  bool enabled = false;
  bool global = true;
  BevelStyle style = BevelStyle::Inner;
  BevelTechnique technique = BevelTechnique::Smooth;
  int depth = 100;
  bool up = true;
  int size = 5;
  int soften = 0;
  double angle = 120.0;
  double altitude = 30.0;
  std::array<std::uint8_t, 3> highlight_color{255, 255, 255};
  BlendMode highlight_mode = BlendMode::Screen;
  double highlight_opacity = 0.75;
  std::array<std::uint8_t, 3> shadow_color{0, 0, 0};
  BlendMode shadow_mode = BlendMode::Multiply;
  double shadow_opacity = 0.75;
  Contour gloss;
  bool gloss_anti_aliased = false;
  bool contour_enabled = false;
  Contour contour;
  bool contour_anti_aliased = false;
  bool texture_enabled = false;
  PatternOverlay texture;
  int texture_depth = 100;
  bool texture_invert = false;
  bool texture_link = true;
};

double bevel_sigma(const BevelEmboss &b);
double bevel_direction_sigma(const BevelEmboss &b);

enum class StrokePosition : std::uint8_t { Outside, Inside, Center };
enum class StrokeFill : std::uint8_t { Color, Gradient, Pattern };

struct StrokeEffect {
  bool enabled = false;
  int size = 3;
  StrokePosition position = StrokePosition::Outside;
  std::array<std::uint8_t, 3> color{0, 0, 0};
  double opacity = 1.0;
  BlendMode mode = BlendMode::Normal;
  StrokeFill fill = StrokeFill::Color;
  GradientOverlay gradient;
  PatternOverlay pattern;
};

struct LayerStyle {
  DropShadow shadow;
  StrokeEffect stroke;
  ColorOverlay overlay;
  OuterGlow glow;
  InnerShadow inner;
  InnerGlow inner_glow;
  GradientOverlay gradient;
  BevelEmboss bevel;
  Satin satin;
  PatternOverlay pattern_overlay;
  std::vector<DropShadow> more_shadows;
  std::vector<InnerShadow> more_inner;
  std::vector<StrokeEffect> more_strokes;
  std::vector<ColorOverlay> more_overlays;
  std::vector<GradientOverlay> more_gradients;

  bool any_enabled() const {
    auto on = [](const auto &v) {
      for (const auto &e : v) {
        if (e.enabled) {
          return true;
        }
      }
      return false;
    };
    return shadow.enabled || stroke.enabled || overlay.enabled || glow.enabled || inner.enabled || inner_glow.enabled ||
           gradient.enabled || bevel.enabled || satin.enabled || pattern_overlay.enabled || on(more_shadows) ||
           on(more_inner) || on(more_strokes) || on(more_overlays) || on(more_gradients);
  }
  bool has_instances() const {
    return !more_shadows.empty() || !more_inner.empty() || !more_strokes.empty() || !more_overlays.empty() ||
           !more_gradients.empty();
  }
};

constexpr std::size_t kMaxEffectInstances = 10;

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
