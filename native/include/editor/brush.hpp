#pragma once

#include "editor/geometry.hpp"
#include "editor/tile_store.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;
class Mask;
struct LayerMask;

// Dodge / Burn / Sponge (protocol §5): the brush changes tone instead of painting.
enum class ToneTool : std::uint8_t { None, Dodge, Burn, Saturate, Desaturate };
enum class ToneRange : std::uint8_t { Shadows, Midtones, Highlights };
// Blur / Sharpen (protocol §5): the brush mixes in a blurred or sharpened copy of the
// layer as it was before the stroke.
enum class FocusTool : std::uint8_t { None, Blur, Sharpen };

struct StrokeParams {
  bool eraser = false;
  ToneTool tone = ToneTool::None;
  ToneRange range = ToneRange::Midtones;
  FocusTool focus = FocusTool::None;
  // Smudge: dabs run in order and drag colour along the stroke; `opacity` is the
  // Strength. With `finger` (Finger Painting) the brush starts loaded with `color`.
  bool smudge = false;
  bool finger = false;
  // History Brush: paint `source` (the layer at a History step) like a clone with no
  // offset; set by the op, not parsed.
  const Raster *source = nullptr;
  // Clone Stamp: paint the layer's own pixels from (x - clone_dx, y - clone_dy), as
  // they were before the stroke, instead of `color`.
  bool clone = false;
  // Healing Brush: like the clone, then the copied texture is blended into the target's
  // colours (a Laplace solve of target - source over the stroke).
  bool heal = false;
  // Spot Healing Brush: heal with a source offset the worker picks nearby.
  bool spot = false;
  int clone_dx = 0;
  int clone_dy = 0;
  std::array<std::uint8_t, 3> color{{0, 0, 0}};
  float size = 1.0f;
  float hardness = 1.0f;
  // Brush tip shape (Photoshop's Angle and Roundness): an ellipse with its long axis at
  // `angle` degrees counter-clockwise from +x and its short axis `roundness` times as long.
  float angle = 0.0f;
  float roundness = 1.0f;
  float opacity = 1.0f;
  float flow = 1.0f;
  bool has_clip = false;
  IRect clip;
  std::vector<float> dabs;
};

float brush_radius(float size);
float brush_inner(float radius, float hardness);
float brush_falloff(float d, float inner);
IRect stroke_bounds(const StrokeParams &params, const IRect &canvas);
IRect apply_stroke(Raster &raster, const StrokeParams &params, ThreadPool &pool, const Mask *mask = nullptr);
IRect apply_stroke_mask(LayerMask &target, const StrokeParams &params, ThreadPool &pool, const Mask *mask = nullptr);

}
