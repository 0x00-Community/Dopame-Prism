#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/operators/composite/blend.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;
class Mask;
struct LayerMask;

enum class ToneTool : std::uint8_t { None, Dodge, Burn, Saturate, Desaturate };
enum class ToneRange : std::uint8_t { Shadows, Midtones, Highlights };
enum class FocusTool : std::uint8_t { None, Blur, Sharpen };
enum class ReplaceMode : std::uint8_t { Hue, Saturation, Color, Luminosity };
enum class ReplaceSampling : std::uint8_t { Continuous, Once, Swatch };

enum class SpotType : std::uint8_t { Proximity, Texture, ContentAware };

enum class DualMode { Multiply, Darken, Overlay, ColorDodge, ColorBurn, LinearBurn };

struct DualBrush {
  std::vector<float> dabs;
  float size = 0.0f;
  float hardness = 1.0f;
  std::vector<std::uint8_t> tip;
  int tip_w = 0;
  int tip_h = 0;
  DualMode mode = DualMode::Multiply;
};

struct StrokeParams {
  bool eraser = false;
  ToneTool tone = ToneTool::None;
  ToneRange range = ToneRange::Midtones;
  FocusTool focus = FocusTool::None;
  bool smudge = false;
  bool finger = false;
  float mixer_load = 1.0f;
  const Raster *source = nullptr;
  bool clone = false;
  bool heal = false;
  bool spot = false;
  SpotType spot_type = SpotType::Proximity;
  bool aliased = false;
  bool replace = false;
  ReplaceMode replace_mode = ReplaceMode::Color;
  ReplaceSampling sampling = ReplaceSampling::Continuous;
  bool contiguous = true;
  float tolerance = 0.3f;
  std::array<std::uint8_t, 3> sample{{0, 0, 0}};
  int clone_dx = 0;
  int clone_dy = 0;
  bool clone_xf = false;
  std::array<float, 6> clone_m{{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f}};
  std::array<std::uint8_t, 3> color{{0, 0, 0}};
  float size = 1.0f;
  float hardness = 1.0f;
  float angle = 0.0f;
  float roundness = 1.0f;
  float opacity = 1.0f;
  float flow = 1.0f;
  bool has_clip = false;
  IRect clip;
  std::vector<float> dabs;
  std::vector<float> shapes;
  std::vector<float> opacities;
  std::vector<std::uint8_t> tip;
  int tip_w = 0;
  int tip_h = 0;
  std::vector<std::uint8_t> texture;
  int tex_w = 0;
  int tex_h = 0;
  float tex_scale = 1.0f;
  float tex_depth = 1.0f;
  bool tex_subtract = false;
  bool tex_each = true;
  bool noise = false;
  bool wet_edges = false;
  bool has_dual = false;
  DualBrush dual;
  std::vector<float> dab_colors;
  BlendMode blend = BlendMode::Normal;
  bool behind = false;
  bool clear = false;
  bool protect_detail = false;
};

float wet_edge(float coverage);
float brush_radius(float size);
float brush_inner(float radius, float hardness);
float brush_falloff(float d, float inner);
IRect stroke_bounds(const StrokeParams &params, const IRect &canvas);
std::vector<std::uint8_t> stroke_footprint(const StrokeParams &params, const IRect &canvas, const Mask *mask, IRect &box);
IRect apply_stroke(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask = nullptr);
IRect apply_stroke_mask(LayerMask &target, const StrokeParams &params, ThreadPool &pool, const Mask *mask = nullptr);

}
