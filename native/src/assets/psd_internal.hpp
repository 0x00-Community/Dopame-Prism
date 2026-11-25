#pragma once

#include "compression.hpp"

#include "editor/memory.hpp"
#include "editor/psd_codec.hpp"
#include "editor/text_encoding.hpp"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace editor {
namespace psd_internal {

struct PsdError : std::runtime_error {
  using std::runtime_error::runtime_error;
};


}
}
