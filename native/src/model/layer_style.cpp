#include "editor/model/layer_style.hpp"

namespace editor {

bool Contour::identity() const {
  return points.size() == 2 && points[0].x == 0.0 && points[0].y == 0.0 && points[1].x == 255.0 &&
         points[1].y == 255.0;
}

}
