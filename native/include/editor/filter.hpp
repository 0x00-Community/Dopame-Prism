#pragma once

#include "editor/geometry.hpp"
#include "editor/tile_store.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;
class Mask;

enum class FilterKind : std::uint8_t { GaussianBlur, UnsharpMask };

struct FilterParams {
  FilterKind kind = FilterKind::GaussianBlur;
  double radius = 1.0;
  double amount = 1.0;
  int threshold = 0;
};

constexpr double kMaxFilterRadius = 250.0;

bool parse_filter_kind(const std::string &name, FilterKind &kind);
int blur_taps(double radius);
std::vector<float> blur_weights(double radius);
IRect apply_filter(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection = nullptr);

}
