#pragma once

#include "editor/document/document.hpp"

namespace editor {

class ThreadPool;

class ReadCache {
public:
  OverflowPtr outside(const Layer &layer, ThreadPool &pool);
  const Raster *fitted_outside(const Layer &layer, int width, int height, ThreadPool &pool);
  const Raster *mask_gray(const LayerMask &mask, int width, int height, ThreadPool &pool);

private:
  OverflowPtr ghost_source_;
  Raster ghost_;
  OverflowPtr masked_source_;
  MaskPtr masked_grid_;
  OffCanvasPtr<Mask> masked_outside_;
  int masked_value_ = -1;
  OverflowPtr masked_;
  MaskPtr mask_view_source_;
  int mask_view_value_ = -1;
  Raster mask_view_;
};

}
