#pragma once

#include "editor/document/args/adjust_args.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/args/style_args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "op_context_internal.hpp"

#include <algorithm>
#include <unordered_map>

namespace editor {
namespace ops {
namespace layer_internal {

inline void forget(OpContext &c, const std::string &id) {
  c.rects.erase(id);
  c.mask_rects.erase(id);
  c.touched.erase(id);
}

}
}
}
