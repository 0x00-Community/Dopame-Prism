#pragma once

#include "editor/base/off_canvas.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/model/mask.hpp"

namespace editor {

using Overflow = OffCanvas<Raster>;
using OverflowPtr = OffCanvasPtr<Raster>;
using MaskOverflow = OffCanvas<Mask>;
using MaskOverflowPtr = OffCanvasPtr<Mask>;

}
