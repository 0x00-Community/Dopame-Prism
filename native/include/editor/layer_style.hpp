#pragma once

#include "editor/blend.hpp"
#include "editor/geometry.hpp"
#include "editor/tile_store.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace editor {

class Mask;
class ThreadPool;
struct LayerMask;

// Layer styles (protocol §5.12): the effects Photoshop calls Drop Shadow, Stroke and
// Color Overlay. Colours are 8-bit sRGB; opacities 0..1; sizes in document pixels.
struct DropShadow {
  bool enabled = false;
  std::array<std::uint8_t, 3> color{0, 0, 0};
  double opacity = 0.75;
  BlendMode mode = BlendMode::Multiply;
  double angle = 120.0; // degrees; the light comes from this direction
  int distance = 5;
  int spread = 0; // percent of size that is a hard choke before the blur
  int size = 5;
};

enum class StrokePosition : std::uint8_t { Outside, Inside, Center };

struct StrokeEffect {
  bool enabled = false;
  int size = 3;
  StrokePosition position = StrokePosition::Outside;
  std::array<std::uint8_t, 3> color{0, 0, 0};
  double opacity = 1.0;
  BlendMode mode = BlendMode::Normal;
};

// Outer Glow: a blurred, spread copy of the shape (and stroke) behind the layer.
struct OuterGlow {
  bool enabled = false;
  std::array<std::uint8_t, 3> color{255, 255, 190};
  double opacity = 0.75;
  BlendMode mode = BlendMode::Screen;
  int spread = 0; // percent of size
  int size = 5;
};

// Inner Shadow: the shape's outside, offset and blurred, inside the shape.
struct InnerShadow {
  bool enabled = false;
  std::array<std::uint8_t, 3> color{0, 0, 0};
  double opacity = 0.75;
  BlendMode mode = BlendMode::Multiply;
  double angle = 120.0;
  int distance = 5;
  int choke = 0; // percent of size
  int size = 5;
};

// Inner Glow: light from the shape's edges inwards (or from its centre outwards).
enum class GlowSource : std::uint8_t { Edge, Center };

struct InnerGlow {
  bool enabled = false;
  std::array<std::uint8_t, 3> color{255, 255, 190};
  double opacity = 0.75;
  BlendMode mode = BlendMode::Screen;
  GlowSource source = GlowSource::Edge;
  int choke = 0; // percent of size
  int size = 5;
};

// Satin: two blurred copies of the shape moved apart along `angle` by `distance`,
// their difference (inverted by default) inside the shape (protocol §5.12).
struct Satin {
  bool enabled = false;
  std::array<std::uint8_t, 3> color{0, 0, 0};
  double opacity = 0.5;
  BlendMode mode = BlendMode::Multiply;
  double angle = 19.0;
  int distance = 11;
  int size = 14;
  bool invert = true;
};

// Bevel & Emboss (Smooth technique): a height profile from the distance to the shape's
// edge, lit from `angle` / `altitude`; slopes facing the light get the highlight,
// slopes facing away the shadow.
enum class BevelStyle : std::uint8_t { Inner, Outer, Emboss, Pillow };

struct BevelEmboss {
  bool enabled = false;
  BevelStyle style = BevelStyle::Inner;
  int depth = 100; // percent, 1..1000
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
};

// Gradient Overlay: a two-colour gradient over the layer's pixels, aligned with the
// layer's bounds (Photoshop's "Align with Layer"). Applied before Color Overlay.
enum class GradientStyle : std::uint8_t { Linear, Radial };

struct GradientOverlay {
  bool enabled = false;
  std::array<std::uint8_t, 3> from{0, 0, 0};
  std::array<std::uint8_t, 3> to{255, 255, 255};
  double opacity = 1.0;
  BlendMode mode = BlendMode::Normal;
  GradientStyle style = GradientStyle::Linear;
  double angle = 90.0; // degrees; the gradient runs from `from` towards this direction
  int scale = 100;     // percent
  bool reverse = false;
};

// t in [0, 1] of the gradient at pixel centre (px, py) for a layer with bounds `b`
// (protocol §5.12); the page's shader uses the same formula. GradientLine holds the
// per-raster part so loops do not redo the trigonometry per pixel.
struct GradientLine {
  bool radial = false;
  bool reverse = false;
  double cx = 0.0, cy = 0.0;
  double dx = 0.0, dy = 0.0; // linear: direction over twice the half-length
  double inv_radius = 0.0;   // radial
};
GradientLine gradient_line(const GradientOverlay &g, const IRect &b);
double gradient_at(const GradientLine &line, double px, double py);
double gradient_position(const GradientOverlay &g, const IRect &b, double px, double py);

struct ColorOverlay {
  bool enabled = false;
  std::array<std::uint8_t, 3> color{255, 0, 0};
  double opacity = 1.0;
  BlendMode mode = BlendMode::Normal;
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

  bool any_enabled() const {
    return shadow.enabled || stroke.enabled || overlay.enabled || glow.enabled || inner.enabled || inner_glow.enabled ||
           gradient.enabled || bevel.enabled || satin.enabled;
  }
};

// What the effects of one layer look like, derived from its pixels, mask and style.
// Kept with the layer (shared, immutable) and rebuilt only when `source` no longer
// matches, so undo/redo and unrelated edits reuse it.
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
  Raster shadow;          // drop shadow colour and coverage, already offset
  Raster stroke;          // stroke colour and coverage
  Raster fill;            // the layer's pixels after Gradient and Color Overlay (when either is on)
  Raster glow;            // outer glow colour and coverage, behind the layer
  Raster inner;           // inner shadow colour and coverage, already inside the shape
  Raster inner_glow;      // inner glow colour and coverage, inside the shape
  Raster satin;           // satin colour and coverage, inside the shape
  Raster bevel_highlight; // bevel highlight colour and coverage
  Raster bevel_shadow;    // bevel shadow colour and coverage
  bool has_shadow = false;
  bool has_stroke = false;
  bool has_fill = false;
  bool has_glow = false;
  bool has_inner = false;
  bool has_inner_glow = false;
  bool has_satin = false;
  bool has_bevel = false;
};

struct EffectPass {
  bool LayerEffects::*has;
  Raster LayerEffects::*raster;
  double (*opacity)(const LayerStyle &style);
  BlendMode (*mode)(const LayerStyle &style);
};

extern const EffectPass kEffectsBelow[2];
extern const EffectPass kEffectsAbove[6];

struct EffectChannel {
  const char *name;
  bool LayerEffects::*has;
  Raster LayerEffects::*raster;
};

extern const EffectChannel kEffectChannels[9];

const EffectChannel *find_effect_channel(const std::string &name);

// Renders the effects of `pixels` (alpha multiplied by an enabled `mask`).
std::shared_ptr<const LayerEffects> render_effects(const Raster &pixels, const LayerMask *mask, const LayerStyle &style,
                                                   LayerEffects::Source source, ThreadPool &pool);

// Exact squared Euclidean distance transform (Felzenszwalb & Huttenlocher) of a
// w*h grid in place: 0 = feature, a large value elsewhere. Exposed for tests.
void squared_distance_transform(std::vector<float> &grid, int w, int h, ThreadPool &pool);

// The drop shadow's blur: three box blurs per direction approximating a Gaussian of
// `sigma` (zero outside the plane), constant cost per pixel. Exposed for tests.
void gaussian_like_blur(std::vector<float> &plane, int w, int h, double sigma, ThreadPool &pool);

}
