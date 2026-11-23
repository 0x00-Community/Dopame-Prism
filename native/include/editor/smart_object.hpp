#pragma once

#include "editor/tile_store.hpp"
#include "editor/transform.hpp"

#include <memory>

namespace editor {

class ThreadPool;

struct SmartObject {
  Raster source;
  Projective matrix;
};

using SmartPtr = std::shared_ptr<const SmartObject>;

Projective compose(const Projective &outer, const Projective &inner);
Projective from_affine(const Affine &m);
bool is_affine(const Projective &h);
bool is_identity(const Projective &h);
Raster render_smart(const SmartObject &smart, int width, int height, ThreadPool &pool);

}
