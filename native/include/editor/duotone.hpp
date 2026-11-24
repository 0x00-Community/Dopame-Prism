#pragma once

#include "editor/adjust.hpp"

#include "json.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace editor {

using Json = nlohmann::json;

struct DuotoneInk {
  std::string name;
  std::array<std::uint8_t, 3> color{0, 0, 0};
  std::array<float, 13> curve{0, 5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 95, 100};
  bool operator==(const DuotoneInk &o) const { return name == o.name && color == o.color && curve == o.curve; }
};

inline constexpr std::array<float, 13> kDuotoneTints{0, 5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 95, 100};
inline constexpr int kDuotoneStops = 33;

std::vector<DuotoneInk> parse_duotone_inks(const Json &value, const char *key);
Json duotone_inks_json(const std::vector<DuotoneInk> &inks);
std::array<float, 3> duotone_color(const std::vector<DuotoneInk> &inks, float gray);
std::shared_ptr<const AdjustParams> duotone_map(const std::vector<DuotoneInk> &inks);

}
