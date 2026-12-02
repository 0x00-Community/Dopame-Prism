#pragma once

#include "../../assets/psd/psd_descriptor_internal.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

bool parse_engine_data(const std::uint8_t *data, std::size_t size, Descriptor &out, std::string &error);
std::vector<std::uint8_t> write_engine_data(const Descriptor &value);

}
