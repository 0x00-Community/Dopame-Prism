#pragma once

#include "editor/base/geometry.hpp"

#include <memory>

namespace editor {

constexpr int kMaxOffCanvas = 32768;

template <class Grid> struct OffCanvas {
  IRect frame;
  Grid pixels;
};

template <class Grid> using OffCanvasPtr = std::shared_ptr<const OffCanvas<Grid>>;

}
