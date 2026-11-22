#pragma once

#include "editor/geometry.hpp"
#include "editor/tile_store.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;
class Mask;

enum class AdjustKind : std::uint8_t {
  Invert,
  Desaturate,
  Threshold,
  Levels,
  HueSaturation,
  Curves,
  BrightnessContrast,
  Posterize
};

struct AdjustParams {
  AdjustKind kind = AdjustKind::Invert;
  int level = 128;
  int in_black = 0;
  int in_white = 255;
  float gamma = 1.0f;
  int out_black = 0;
  int out_white = 255;
  int hue = 0;
  int saturation = 0;
  int lightness = 0;
  std::array<std::uint8_t, 256> lut{};
  std::vector<std::array<int, 2>>
      points; // curves: the editor's control points, kept with the layer (not used to compute)
  int brightness = 0;
  int contrast = 0;
  int posterize = 255;
};

bool parse_adjust_kind(const std::string &name, AdjustKind &kind);
const char *adjust_kind_name(AdjustKind kind);

// An adjustment evaluated on 8-bit colour, for adjustment layers in the composite.
// Per-channel kinds (invert, levels, curves, brightness/contrast, posterize) go
// through a 256-entry table built once; the others are computed per pixel.
class AdjustMap {
public:
  explicit AdjustMap(const AdjustParams &params);
  void apply(const std::uint8_t *rgb, float *out) const;

private:
  AdjustParams params_;
  bool table_ = false;
  std::array<float, 256> values_{};
};
void adjust_target(const AdjustParams &params, const std::uint8_t *rgb, float *out);
std::uint8_t adjust_store(std::uint8_t c, float target, std::uint8_t k);
IRect apply_adjustment(Raster &raster, const AdjustParams &params, ThreadPool &pool, const Mask *mask = nullptr);

}
