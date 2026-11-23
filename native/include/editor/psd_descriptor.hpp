#pragma once

#include "json.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

using Descriptor = nlohmann::ordered_json;

bool read_descriptor(const std::uint8_t *data, std::size_t size, std::size_t &pos, Descriptor &out, std::string &error);
void write_descriptor(std::vector<std::uint8_t> &out, const Descriptor &d);
bool read_versioned_descriptor(const std::vector<std::uint8_t> &block, std::size_t offset, Descriptor &out,
                               std::string &error);
std::vector<std::uint8_t> versioned_descriptor(const Descriptor &d, std::size_t prefix = 0);

Descriptor desc_object(const std::string &cls);
Descriptor desc_enum(const std::string &type, const std::string &value);
Descriptor desc_unit(const std::string &unit, double value);
double desc_number(const Descriptor &d, const char *key, double fallback);
bool desc_bool(const Descriptor &d, const char *key, bool fallback);
std::string desc_enum_value(const Descriptor &d, const char *key);

}
