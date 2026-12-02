#pragma once

#include "../codecs/compression_internal.hpp"

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/memory.hpp"
#include "editor/base/status.hpp"
#include "editor/base/text_encoding.hpp"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace editor {
namespace psd_internal {

struct PsdError : ParseError {
  using ParseError::ParseError;
};


}
}
