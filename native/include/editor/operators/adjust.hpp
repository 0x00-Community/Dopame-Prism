#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/model/adjust.hpp"
#include "editor/operators/paint/gradient.hpp"

#include <array>
#include <memory>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;
class Mask;

void selective_color(const std::array<float, 36> &adjust, bool relative, float &r, float &g, float &b);

void color_balance_shift(const AdjustParams &params, int l8, float *out);

struct AdjustConsts;

class AdjustMap {
public:
  explicit AdjustMap(const AdjustParams &params);
  void apply(const std::uint8_t *rgb, float *out) const;
  void apply_deep(const float *rgb, float *out) const;

private:
  AdjustParams params_;
  bool table_ = false;
  std::array<float, 768> values_{};
  std::shared_ptr<const AdjustConsts> consts_;
};
void adjust_target(const AdjustParams &params, const std::uint8_t *rgb, float *out);
std::uint8_t adjust_store(std::uint8_t c, float target, std::uint8_t k);
IRect apply_adjustment(Raster &raster, const AdjustParams &params, ThreadPool &pool, const Mask *mask = nullptr);
const AdjustParams &grayscale_mixer();
AdjustParams composite_channel_only(const AdjustParams &params);
float hue_range_weight(const std::array<int, 4> &bounds, float hue);
IRect apply_adjustment_deep(Raster &raster, Raster &low, const AdjustParams &params, ThreadPool &pool,
                            const Mask *mask = nullptr);

enum class AutoMode : std::uint8_t { Tone, Contrast, Color, Equalize };
bool parse_auto_mode(const std::string &name, AutoMode &mode);
std::array<std::array<std::uint8_t, 256>, 3> auto_tables(AutoMode mode,
                                                         const std::array<std::array<std::uint64_t, 256>, 3> &hist);
IRect apply_auto(Raster &raster, AutoMode mode, ThreadPool &pool, const Mask *selection = nullptr);

}
