#pragma once

#include "editor/document/args/args.hpp"
#include "editor/operators/paint/gradient.hpp"

#include <vector>

namespace editor {

std::vector<GradientColorStop> parse_color_stops(const Json &value, const char *key);
std::vector<GradientAlphaStop> parse_alpha_stops(const Json &value, const char *key);
Json color_stops_json(const std::vector<GradientColorStop> &stops);
Json alpha_stops_json(const std::vector<GradientAlphaStop> &stops);
void read_stop_fields(const Json &obj, std::vector<GradientColorStop> &colors, std::vector<GradientAlphaStop> &alphas);
void write_stop_fields(Json &obj, const std::vector<GradientColorStop> &colors,
                       const std::vector<GradientAlphaStop> &alphas);
GradientInterpolation read_interpolation(const Json &obj, const char *label);
void write_interpolation(Json &obj, GradientInterpolation method);

}
