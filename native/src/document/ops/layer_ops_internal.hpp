#pragma once

#include "editor/adjust_args.hpp"
#include "editor/args.hpp"
#include "editor/blend.hpp"
#include "editor/layer_mask.hpp"
#include "editor/layer_tree.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/style_args.hpp"
#include "editor/thread_pool.hpp"
#include "op_context.hpp"

#include <algorithm>
#include <unordered_map>

namespace editor {
namespace ops {
namespace layer_internal {

namespace {

inline void forget(OpContext &c, const std::string &id) {
  c.rects.erase(id);
  c.mask_rects.erase(id);
  c.touched.erase(id);
}

}

}
}
}
