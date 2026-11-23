#include "service_env.hpp"

#include "editor/content_aware.hpp"
#include "editor/layer_mask.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"

using namespace service_env;

namespace {

Raster stripes(int w, int h, int period) {
  Raster r(w, h);
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const bool on = (x / (period / 2)) % 2 == 0;
      p[0] = on ? 220 : 30;
      p[1] = on ? 40 : 200;
      p[2] = 90;
      p[3] = 255;
    }
  }
  ThreadPool pool{2};
  write_pixels(r, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  return r;
}

}

TEST(content_aware_continues_stripes_into_the_hole) {
  ThreadPool pool{4};
  const int w = 160;
  const int h = 120;
  Raster r = stripes(w, h, 16);
  const Raster original = r;
  const std::vector<std::uint8_t> ones(40 * 30, 255);
  MaskPtr hole_ptr = mask_from_bytes(w, h, 0, IRect{60, 40, 40, 30}, ones.data(), 40, pool);
  const Mask &hole = *hole_ptr;
  std::string error;
  ContentAwareStats stats;
  const IRect changed = content_aware_fill(r, hole, ContentAwareParams{}, pool, &stats, error);
  CHECK(error.empty());
  CHECK(changed == (IRect{60, 40, 40, 30}));
  int wrong = 0;
  for (int y = 40; y < 70; ++y) {
    for (int x = 60; x < 100; ++x) {
      const std::uint8_t *a = r.pixel(x, y);
      const std::uint8_t *b = original.pixel(x, y);
      wrong += std::abs(a[0] - b[0]) > 40 ? 1 : 0;
    }
  }
  CHECK(wrong < 40 * 30 / 20);
  CHECK(stats.levels >= 1);
}
