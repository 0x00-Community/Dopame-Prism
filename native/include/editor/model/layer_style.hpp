#pragma once

#include "editor/base/tile_store.hpp"
#include "editor/model/blend_mode.hpp"
#include "editor/model/gradient.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace editor {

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

struct ShadowFields {
  bool enabled = false;
  bool global = true;
  std::array<std::uint8_t, 3> color{0, 0, 0};
  double opacity = 0.75;
  BlendMode mode = BlendMode::Multiply;
  double angle = 120.0;
  int distance = 5;
  int size = 5;
  Contour contour;
  bool anti_aliased = false;
  double noise = 0.0;
};

struct DropShadow : ShadowFields {
  int spread = 0;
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

struct InnerShadow : ShadowFields {
  int choke = 0;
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

}
