#pragma once

#include "editor/geometry.hpp"
#include "editor/name_table.hpp"
#include "editor/tile_store.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;
class Mask;

enum class FilterKind : std::uint8_t {
  GaussianBlur,
  UnsharpMask,
  AddNoise,
  BoxBlur,
  MotionBlur,
  HighPass,
  Minimum,
  Maximum,
  Emboss,
  FindEdges,
  Twirl,
  Pinch,
  Spherize,
  Polar,
  Ripple,
  Clouds,
  DifferenceClouds,
  Mosaic,
  Solarize,
  Wave,
  ZigZag,
  Crystallize,
  Pointillize,
  Blur,
  BlurMore,
  Sharpen,
  SharpenMore,
  Average,
  Median,
  Diffuse,
  Wind,
  Offset,
  DustScratches,
  TraceContour,
  Tiles,
  Custom,
  Fibers,
  Despeckle,
  HsbHsl
};

struct FilterParams {
  FilterKind kind = FilterKind::GaussianBlur;
  double radius = 1.0;
  double amount = 1.0;
  int threshold = 0;
  // Add Noise (protocol §5.11): `amount` as a fraction (1 = 100 %), a per-pixel hash of
  // (x, y, channel, seed) so the page's preview draws the same noise.
  bool gaussian = false;
  bool monochromatic = false;
  std::uint32_t seed = 0;
  // Motion Blur: the direction (degrees, counter-clockwise from +x) and the length
  // (`radius` is unused); Box Blur uses round(radius).
  double angle = 0.0;
  int distance = 10;
  // Emboss: the light's `angle`, `distance` is the Height and `amount` the Amount
  // (1 = 100 %); Minimum / Maximum use round(radius).
  // Distort (over `box`, the selection's bounds or the canvas): Twirl `angle`
  // (degrees); Pinch / Spherize `amount` (-1..1); Polar `distance` 0 rectangular to
  // polar, 1 polar to rectangular; Ripple `amount` (0..2) and `distance` (wavelength).
  IRect box;
  // Clouds / Difference Clouds: fBm value noise from `seed` between `background` (0)
  // and `foreground` (1); Difference Clouds takes |pixel - clouds| per channel.
  std::array<std::uint8_t, 3> foreground{0, 0, 0};
  std::array<std::uint8_t, 3> background{255, 255, 255};
  // Custom: a 5x5 kernel (row-major, centre at 12), Scale and Offset.
  std::array<int, 25> kernel{};
  int scale = 1;
  int offset = 0;
  // Mosaic: `distance` is the cell size; cells start at the canvas origin.
  // Wave: `distance` the wavelength, `amount` the amplitude (px), `angle` the type (0
  // sine, 1 triangle, 2 square). ZigZag: `amount` (-1..1), `distance` the ridges,
  // `angle` the style (0 around centre, 1 out from centre, 2 pond ripples).
  // Crystallize / Pointillize: `distance` the cell size; Pointillize paints the gaps
  // with `background`. Wind: `distance` the longest streak (8 Wind, 24 Blast), `angle`
  // +1 from the left (streaks run right) or -1 from the right.
  // Trace Contour: `threshold` the level, `angle` the edge (0 lower, 1 upper).
  // Tiles: `distance` the tile size in px, `amount` the maximum offset (fraction of a
  // tile), gaps filled with `background`.
  // Offset: shift by (`distance`, `threshold`) px; `angle` the undefined areas (0
  // transparent, 1 repeat edge pixels, 2 wrap around).
};

// Clouds' value at the pixel centre (x + 0.5, y + 0.5), 0..1, in float as the page's
// shader computes it (protocol §5.11).
float clouds_value(std::uint32_t seed, int x, int y);

// The 8-octave value-noise sum behind Clouds and Fibers at (px, py), normalised to 0..1.
float fbm_value(std::uint32_t seed, float px, float py);

// Fibers' value at the pixel (x, y): the noise stretched vertically by `strength`, its
// contrast set by `variance` (both 1..64).
float fibers_value(std::uint32_t seed, int variance, int strength, int x, int y);

// Crystallize / Pointillize: the seed point nearest the pixel centre (x + 0.5, y + 0.5)
// on a jittered grid of `cell` px, and its squared distance; the page's shader matches.
void crystal_seed(int cell, int x, int y, float &sx, float &sy, float &d2);

// Where Distort's output pixel centre (px, py) samples the source (protocol §5.11),
// in float as the page's shader computes it.
void distort_source(const FilterParams &params, float px, float py, float &sx, float &sy);

// Emboss's sample offset: (round(h cos a), round(-h sin a)) with h the Height.
std::pair<int, int> emboss_offset(double angle, int height);

// Motion Blur's sample offsets: a Bresenham line between the two endpoints
// (+-round(distance / 2 * cos), -+round(distance / 2 * sin)); the page uses the same list.
std::vector<std::pair<int, int>> motion_offsets(double angle, int distance);

// The noise value Add Noise adds at (x, y) to channel `c` (0..2; monochromatic uses
// 0 for all), in 8-bit levels before clamping.
float noise_offset(const FilterParams &params, int x, int y, int c);

constexpr double kMaxFilterRadius = 250.0;

extern const NameEntry<FilterKind> kFilterKindNames[39];

bool parse_filter_kind(const std::string &name, FilterKind &kind);
int blur_taps(double radius);
std::vector<float> blur_weights(double radius);
IRect apply_filter(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection = nullptr);

}
