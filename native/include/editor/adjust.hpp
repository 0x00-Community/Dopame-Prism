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
  std::vector<std::array<int, 2>>
      points; // curves: the editor's control points, kept with the layer (not used to compute)
  int brightness = 0;
  int contrast = 0;
  int posterize = 255;
  float exposure = 0.0f; // stops
  float offset = 0.0f;   // added in linear light
  float exposure_gamma = 1.0f;
  int vibrance = 0;             // vibrance also uses `saturation`
  std::array<int, 9> balance{}; // shadows, midtones, highlights x (cyan-red, magenta-green, yellow-blue)
  bool preserve_luminosity = true;
  std::array<int, 6> bw{40, 60, 40, 60, 20, 80}; // reds, yellows, greens, cyans, blues, magentas (%)
  std::array<int, 3> gradient_from{0, 0, 0};
  std::array<int, 3> gradient_to{255, 255, 255};
  // Photo Filter: the filter colour and Density (%); Preserve Luminosity is
  // `preserve_luminosity`. Default: Photoshop's Warming Filter (85) at 25 %.
  std::array<int, 3> photo{236, 138, 0};
  int density = 25;
  // Channel Mixer: per output channel (red, green, blue) the source red, green and blue
  // weights and the constant, in %; Monochrome uses the red row for all three.
  std::array<int, 12> mixer{100, 0, 0, 0, 0, 100, 0, 0, 0, 0, 100, 0};
  bool monochrome = false;
  // Selective Color: per range (reds, yellows, greens, cyans, blues, magentas, whites,
  // neutrals, blacks) the cyan, magenta, yellow and black change in % (-100..100);
  // Relative scales each change by the ink already there, Absolute adds it.
  std::array<int, 36> selective{};
  bool relative = true;
  // Replace Color: pixels near `replace` (Color Range's sampled-colour weight with
  // `fuzziness`, 0..200) move toward their Hue/Saturation result (hue, saturation,
  // lightness above) by that weight.
  std::array<int, 3> replace{0, 0, 0};
  int fuzziness = 40;
};

// Selective Color's result for one straight 0..1 colour (protocol §5.7); the page's
// shader computes the same.
void selective_color(const std::array<float, 36> &adjust, bool relative, float &r, float &g, float &b);

// Color Balance's per-channel shift for a pixel of 8-bit HSL lightness `l8`
// (round((max + min) / 2)): GIMP's shadows / midtones / highlights masks
// (protocol §5.7). out[c] for c = red, green, blue.
void color_balance_shift(const AdjustParams &params, int l8, float *out);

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

// Image > Auto Tone / Auto Contrast / Auto Color and Adjustments > Equalize (protocol
// §5.7): per-channel tables built from the histogram of the selected, non-transparent
// pixels.
enum class AutoMode : std::uint8_t { Tone, Contrast, Color, Equalize };
bool parse_auto_mode(const std::string &name, AutoMode &mode);
// The three 256-entry tables (red, green, blue) for a histogram hist[channel][value].
std::array<std::array<std::uint8_t, 256>, 3> auto_tables(AutoMode mode,
                                                         const std::array<std::array<std::uint64_t, 256>, 3> &hist);
IRect apply_auto(Raster &raster, AutoMode mode, ThreadPool &pool, const Mask *selection = nullptr);

}
