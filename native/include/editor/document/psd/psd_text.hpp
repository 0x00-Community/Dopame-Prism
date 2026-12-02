#pragma once

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/assets/psd/psd_descriptor.hpp"
#include "editor/base/json_types.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

class TextEngine;

bool parse_engine_data(const std::uint8_t *data, std::size_t size, Descriptor &out, std::string &error);
std::vector<std::uint8_t> write_engine_data(const Descriptor &value);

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

}
