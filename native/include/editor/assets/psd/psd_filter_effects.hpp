#pragma once

#include "editor/base/geometry.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

struct PsdFilterEffect {
  std::string id;
  std::size_t entry = 0;
  std::size_t entry_size = 0;
  bool has_mask = false;
  IRect mask_rect;
  std::vector<std::uint8_t> mask;
};

std::vector<PsdFilterEffect> psd_filter_effects(const std::vector<std::uint8_t> &block, bool decode_masks);
std::vector<std::uint8_t> psd_filter_effect_entry(const std::string &id, int width, int height,
                                                  const std::uint8_t *rgba, const std::uint8_t *mask);
std::vector<std::uint8_t> psd_filter_effects_block();
void append_filter_effect(std::vector<std::uint8_t> &block, const std::uint8_t *entry, std::size_t size);

}
