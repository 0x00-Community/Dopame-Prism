#pragma once

#include "editor/args.hpp"
#include "editor/gradient.hpp"

#include <vector>

namespace editor {

std::vector<GradientColorStop> parse_color_stops(const Json &value, const char *key);
std::vector<GradientAlphaStop> parse_alpha_stops(const Json &value, const char *key);
Json color_stops_json(const std::vector<GradientColorStop> &stops);
Json alpha_stops_json(const std::vector<GradientAlphaStop> &stops);

}
