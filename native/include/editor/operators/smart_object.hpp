#pragma once

#include "editor/base/json_types.hpp"
#include "editor/base/sha256.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/operators/transform.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;

struct SmartFilter {
  Json args;
  bool enabled = true;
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
};

using SmartPtr = std::shared_ptr<const SmartObject>;

Projective compose(const Projective &outer, const Projective &inner);
Projective from_affine(const Affine &m);
bool is_affine(const Projective &h);
bool is_identity(const Projective &h);
Raster render_smart(const SmartObject &smart, int width, int height, ThreadPool &pool);

}
