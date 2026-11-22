#pragma once

#include "editor/geometry.hpp"
#include "editor/tile_store.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;
class Mask;

enum class FilterKind : std::uint8_t { GaussianBlur, UnsharpMask, AddNoise };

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
};

// The noise value Add Noise adds at (x, y) to channel `c` (0..2; monochromatic uses
// 0 for all), in 8-bit levels before clamping.
float noise_offset(const FilterParams &params, int x, int y, int c);

constexpr double kMaxFilterRadius = 250.0;

bool parse_filter_kind(const std::string &name, FilterKind &kind);
int blur_taps(double radius);
std::vector<float> blur_weights(double radius);
IRect apply_filter(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection = nullptr);

}
