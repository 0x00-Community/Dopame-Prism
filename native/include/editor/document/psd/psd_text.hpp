#pragma once

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/json_types.hpp"

#include <cstddef>
#include <cstdint>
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

PsdTextImport text_from_psd(const PsdLayer &l, TextEngine &typeset);
PsdBlock text_to_psd(const Json &spec, const IRect &pixels, TextEngine &typeset);
Json text_effective_runs(const Json &spec);
std::vector<std::string> text_export_notes(const Json &spec);

}
