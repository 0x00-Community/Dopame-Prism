#pragma once

#include "editor/geometry.hpp"
#include "editor/tile_store.hpp"

#include <cstdint>
#include <string>

namespace editor {

class ThreadPool;
class Mask;

enum class AdjustKind : std::uint8_t { Invert, Desaturate, Threshold, Levels, HueSaturation };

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
};

bool parse_adjust_kind(const std::string &name, AdjustKind &kind);
void adjust_target(const AdjustParams &params, const std::uint8_t *rgb, float *out);
std::uint8_t adjust_store(std::uint8_t c, float target, std::uint8_t k);
IRect apply_adjustment(Raster &raster, const AdjustParams &params, ThreadPool &pool, const Mask *mask = nullptr);

}
