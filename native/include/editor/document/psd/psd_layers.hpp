#pragma once

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/model/adjust.hpp"
#include "editor/model/blend_mode.hpp"
#include "editor/model/fill_layer.hpp"
#include "editor/model/layer_style.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

struct PsdAdjustImport {
  bool found = false;
  bool ok = false;
  std::string name;
  AdjustParams params;
  std::vector<std::string> notes;
};

PsdAdjustImport adjust_from_psd(const std::vector<PsdBlock> &blocks);
std::vector<PsdBlock> adjust_to_psd(const AdjustParams &params, std::vector<std::string> &notes);

struct PsdFillImport {
  bool found = false;
  bool ok = false;
  FillLayerSpec spec;
  std::vector<std::string> notes;
};

PsdFillImport fill_from_psd(const std::vector<PsdBlock> &blocks);
std::vector<PsdBlock> fill_to_psd(const FillLayerSpec &spec);

struct PsdStyleImport {
  bool hidden = false;
  bool found = false;
  bool ok = false;
  LayerStyle style;
  std::vector<std::string> notes;
};

PsdStyleImport style_from_psd(const std::vector<PsdBlock> &blocks);
std::vector<PsdBlock> style_to_psd(const LayerStyle &style, bool hidden = false);

std::array<std::uint8_t, 256> curve_lut(const std::vector<std::array<int, 2>> &points);

bool psd_blend_from_enum(const std::string &value, BlendMode &out);
const char *psd_blend_enum(BlendMode mode);

}
