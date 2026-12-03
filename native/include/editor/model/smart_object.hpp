#pragma once

#include "editor/base/parsed.hpp"
#include "editor/base/sha256.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/model/blend_mode.hpp"
#include "editor/model/layer_mask.hpp"
#include "editor/model/filter.hpp"
#include "editor/model/transform.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace editor {

struct SmartFilterArgs;

struct SmartFilter {
  Parsed<FilterParams> params;
  std::shared_ptr<const SmartFilterArgs> args;
  bool enabled = true;
  BlendMode blend = BlendMode::Normal;
  double opacity = 1.0;
};

struct SmartFile {
  std::string id;
  std::string name;
  std::string type;
  std::shared_ptr<const std::vector<std::uint8_t>> data;
  Sha256Digest digest{};
};

struct SmartObject {
  Raster source;
  std::shared_ptr<const SmartFile> file;
  Projective matrix;
  std::vector<SmartFilter> filters;
  std::optional<LayerMask> mask;
};

using SmartPtr = std::shared_ptr<const SmartObject>;

}
