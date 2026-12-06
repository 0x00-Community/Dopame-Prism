#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/name_table.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/model/filter.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace editor {

class ThreadPool;
class Mask;

void lens_flare_value(const LensFlareParams &flare, int width, int height, float px, float py, float *rgb);

float clouds_value(std::uint32_t seed, int x, int y);

float fbm_value(std::uint32_t seed, float px, float py);

float fibers_value(std::uint32_t seed, int variance, int strength, int x, int y);

void crystal_seed(int cell, int x, int y, float &sx, float &sy, float &d2);

void distort_source(FilterKind kind, const DistortParams &distort, float px, float py, float &sx, float &sy);

std::pair<int, int> emboss_offset(double angle, int height);

std::vector<std::pair<int, int>> motion_offsets(double angle, int distance);

float noise_offset(const AddNoiseParams &noise, int x, int y, int c);

double shear_offset(const std::vector<std::array<double, 2>> &curve, double t);

void lighting_value(const LightingParams &light, int width, int height, double px, double py, const float *surface,
                    float nx, float ny, float *out);

constexpr double kMaxFilterRadius = 250.0;

extern const NameEntry<FilterKind> kFilterKindNames[117];

bool parse_filter_kind(const std::string &name, FilterKind &kind);
int blur_taps(double radius);
std::vector<float> blur_weights(double radius);
IRect apply_filter(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection = nullptr);
bool filter_runs_deep(const FilterParams &params);
IRect apply_filter_deep(Raster &raster, Raster &low, const FilterParams &params, ThreadPool &pool,
                        const Mask *selection = nullptr);

}
