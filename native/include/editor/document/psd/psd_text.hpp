#pragma once

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/json_types.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace editor {

class TextEngine;

struct PsdTextImport {
  bool found = false;
  bool ok = false;
  Json spec;
  std::string why;
  std::vector<std::string> notes;
};

struct PsdTextFrame {
  int kind = 0;
  std::vector<std::array<double, 8>> segments;
  std::array<double, 6> matrix{1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
  double start = -1.0;
  double end = -1.0;
  bool reversed = false;
};

using PsdTextFrames = std::vector<std::optional<PsdTextFrame>>;

PsdTextFrames text_frames_from_psd(const std::vector<std::uint8_t> &txt2);
PsdTextImport text_from_psd(const PsdLayer &l, TextEngine &typeset, const PsdTextFrames *frames = nullptr);
PsdBlock text_to_psd(const Json &spec, const IRect &pixels, TextEngine &typeset);
Json text_effective_runs(const Json &spec);
std::vector<std::string> text_export_notes(const Json &spec);

}
