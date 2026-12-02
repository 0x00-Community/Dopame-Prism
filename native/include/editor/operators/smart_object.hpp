#pragma once

#include "editor/base/json_types.hpp"
#include "editor/base/sha256.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/model/smart_object.hpp"
#include "editor/operators/geometry/transform.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;

Projective compose(const Projective &outer, const Projective &inner);
Projective from_affine(const Affine &m);
bool is_affine(const Projective &h);
bool is_identity(const Projective &h);
Raster render_smart(const SmartObject &smart, int width, int height, ThreadPool &pool);

}
