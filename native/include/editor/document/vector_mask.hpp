#pragma once

#include "editor/model/layer_mask.hpp"
#include "editor/model/mask.hpp"

#include "editor/base/json_types.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace editor {

class ThreadPool;
struct Layer;

struct VectorMask {
  Json subpaths = Json::array();
  bool invert = false;
  bool enabled = true;
  bool linked = true;
  double density = 1.0;
  double feather = 0.0;
  std::uint64_t generation = 0;
  bool in_pixels = false;

  MaskPtr coverage;
  std::uint8_t coverage_value = 0;
  Json coverage_of;
  bool coverage_invert = false;
  double coverage_density = -1.0;
  double coverage_feather = -1.0;
  int coverage_width = 0;
  int coverage_height = 0;

  MaskPtr combined;
  std::uint8_t combined_value = 0;
  MaskPtr combined_cov;
  MaskPtr combined_pixel;
  std::uint8_t combined_pixel_value = 0;
};

bool same_vector_mask(const VectorMask *a, const VectorMask *b);
bool same_vector_geometry(const VectorMask &a, const VectorMask &b);

IRect vector_mask_reach(const Json &subpaths, double feather);

MaskPtr multiply_masks(const Mask &a, std::uint8_t av, const Mask &b, std::uint8_t bv, std::uint8_t &value,
                       ThreadPool &pool);

void refresh_vector_mask(Layer &layer, int width, int height, ThreadPool &pool);

std::optional<LayerMask> effective_mask(const Layer &layer);

std::optional<LayerMask> display_mask(const Layer &layer);

std::uint64_t display_mask_generation(const Layer &layer);

Json vector_mask_json(const VectorMask &m);

VectorMask parse_vector_mask(const Json &value);

inline const char *const kVectorMaskPathPrefix = "vm:";

inline bool is_vector_mask_path(const std::string &id) { return id.rfind(kVectorMaskPathPrefix, 0) == 0; }

inline std::string vector_mask_path_id(const std::string &layer_id) { return kVectorMaskPathPrefix + layer_id; }

inline const char *const kTypePathPrefix = "tp:";

inline bool is_type_path(const std::string &id) { return id.rfind(kTypePathPrefix, 0) == 0; }

inline std::string type_path_id(const std::string &layer_id) { return kTypePathPrefix + layer_id; }

}
