#pragma once

#include "editor/base/json_types.hpp"
#include "editor/operators/composite/blend_if.hpp"

#include <cstdint>

namespace editor {

BlendIf parse_blend_if(const Json &spec);
Json blend_if_json(const BlendIf &bi);
BlendIf blend_if_from_psd(const std::uint8_t *data, std::size_t size);
void blend_if_to_psd(const BlendIf &bi, std::uint8_t *out40);

}
