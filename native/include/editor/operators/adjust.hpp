#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/operators/gradient.hpp"

#include <array>
#include <memory>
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
  Posterize,
  Exposure,
  Vibrance,
  ColorBalance,
  BlackWhite,
  GradientMap,
  PhotoFilter,
  ChannelMixer,
  SelectiveColor,
  ReplaceColor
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
  std::vector<std::array<int, 2>> points;
  int brightness = 0;
  int contrast = 0;
  int posterize = 255;
  float exposure = 0.0f;
  float offset = 0.0f;
  float exposure_gamma = 1.0f;
  int vibrance = 0;
  std::array<int, 9> balance{};
  bool preserve_luminosity = true;
  std::array<int, 6> bw{40, 60, 40, 60, 20, 80};
  std::array<int, 3> gradient_from{0, 0, 0};
  std::array<int, 3> gradient_to{255, 255, 255};
  std::vector<GradientColorStop> gradient_stops;
  std::array<int, 3> photo{236, 138, 0};
  int density = 25;
  std::array<int, 12> mixer{100, 0, 0, 0, 0, 100, 0, 0, 0, 0, 100, 0};
  bool monochrome = false;
  std::array<int, 36> selective{};
  bool relative = true;
  std::array<int, 3> replace{0, 0, 0};
  int fuzziness = 40;
};

void selective_color(const std::array<float, 36> &adjust, bool relative, float &r, float &g, float &b);

void color_balance_shift(const AdjustParams &params, int l8, float *out);

bool parse_adjust_kind(const std::string &name, AdjustKind &kind);
const char *adjust_kind_name(AdjustKind kind);

struct AdjustConsts;

class AdjustMap {
public:
  explicit AdjustMap(const AdjustParams &params);
  void apply(const std::uint8_t *rgb, float *out) const;
  void apply_deep(const float *rgb, float *out) const;

private:
  AdjustParams params_;
  bool table_ = false;
  std::array<float, 256> values_{};
  std::shared_ptr<const AdjustConsts> consts_;
};
void adjust_target(const AdjustParams &params, const std::uint8_t *rgb, float *out);
std::uint8_t adjust_store(std::uint8_t c, float target, std::uint8_t k);
IRect apply_adjustment(Raster &raster, const AdjustParams &params, ThreadPool &pool, const Mask *mask = nullptr);
const AdjustParams &grayscale_mixer();
IRect apply_adjustment_deep(Raster &raster, Raster &low, const AdjustParams &params, ThreadPool &pool,
                            const Mask *mask = nullptr);

enum class AutoMode : std::uint8_t { Tone, Contrast, Color, Equalize };
bool parse_auto_mode(const std::string &name, AutoMode &mode);
std::array<std::array<std::uint8_t, 256>, 3> auto_tables(AutoMode mode,
                                                         const std::array<std::array<std::uint64_t, 256>, 3> &hist);
IRect apply_auto(Raster &raster, AutoMode mode, ThreadPool &pool, const Mask *selection = nullptr);

}
