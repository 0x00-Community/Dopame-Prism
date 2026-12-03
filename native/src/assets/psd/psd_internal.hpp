#pragma once

#include "../codecs/compression_internal.hpp"

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/memory.hpp"
#include "editor/base/status.hpp"
#include "editor/base/text_encoding.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace editor {
namespace psd_internal {

struct PsdError : ParseError {
  using ParseError::ParseError;
};

inline bool psb_wide_block(const std::string &key) {
  static const char *const kWide[] = {"LMsk", "Lr16", "Lr32", "Layr", "Mt16", "Mt32", "Mtrn",
                                      "Alph", "FMsk", "lnk2", "lnk3", "lnkE", "FEid", "FXid",
                                      "FELS", "PxSD", "pths", "extd", "extn", "cinf", "artd"};
  return std::any_of(std::begin(kWide), std::end(kWide), [&](const char *k) { return key == k; });
}

}
}
