#include "harness.hpp"

#include "editor/document/filter_args.hpp"
#include "editor/operators/filter.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <memory>
#include <set>
#include <vector>

using namespace editor;

namespace {

using Bytes = std::vector<std::uint8_t>;

ThreadPool &xpool() {
  static ThreadPool p(4);
  return p;
}

Raster columns_raster(int w, int h) {
  Bytes px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      p[0] = 50;
      p[1] = static_cast<std::uint8_t>(x * 10);
      p[2] = 60;
      p[3] = 255;
    }
  }
  Raster r(w, h);
  write_pixels(r, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, xpool());
  return r;
}

Raster flat_raster(int w, int h, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
  Bytes px(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < px.size(); i += 4) {
    px[i] = r;
    px[i + 1] = g;
    px[i + 2] = b;
    px[i + 3] = 255;
  }
  Raster out(w, h);
  write_pixels(out, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, xpool());
  return out;
}

int green(const Raster &r, int x, int y) { return r.pixel(x, y)[1]; }

FilterParams displace_by(std::uint8_t value, std::uint8_t alpha, bool wrap) {
  FilterParams p;
  p.kind = FilterKind::Displace;
  p.displace_map = std::make_shared<const Bytes>(Bytes{value, 128, 128, alpha});
  p.map_w = 1;
  p.map_h = 1;
  p.displace = {300.0 / 127.0, 0.0};
  p.wrap = wrap;
  return p;
}

}

TEST(filter_displace_shifts_by_the_map_and_fills_undefined_areas) {
  Raster r = columns_raster(8, 4);
  apply_filter(r, displace_by(255, 255, false), xpool());
  CHECK_EQ(green(r, 2, 1), 50);
  CHECK_EQ(green(r, 6, 1), 70);
  Raster w = columns_raster(8, 4);
  apply_filter(w, displace_by(255, 255, true), xpool());
  CHECK_EQ(green(w, 6, 1), 10);
  Raster n = columns_raster(8, 4);
  apply_filter(n, displace_by(255, 0, false), xpool());
  CHECK_EQ(green(n, 2, 1), 20);
  Raster back = columns_raster(8, 4);
  apply_filter(back, displace_by(1, 255, false), xpool());
  CHECK_EQ(green(back, 5, 1), 20);
}

TEST(filter_shape_blur_averages_over_the_kernel_runs) {
  Raster r = columns_raster(8, 4);
  FilterParams p;
  p.kind = FilterKind::ShapeBlur;
  p.radius = 1;
  p.kernel_runs = {{1, 0, 2}};
  p.kernel_area = 3;
  apply_filter(r, p, xpool());
  CHECK_EQ(green(r, 3, 2), 30);
  CHECK_EQ(green(r, 0, 0), 3);
  CHECK_EQ(static_cast<int>(r.pixel(3, 2)[3]), 255);
  const Json square = Json::array(
      {{{"closed", true}, {"anchors", {{0, 0, 0, 0, 0, 0}, {5, 0, 5, 0, 5, 0}, {5, 5, 5, 5, 5, 5}, {0, 5, 0, 5, 0, 5}}}}});
  const FilterParams parsed = parse_filter({{"kind", "shape_blur"}, {"radius", 2}, {"shape", square}}, {0, 0, 8, 4}, nullptr);
  CHECK_EQ(parsed.kernel_area, 25);
  CHECK_EQ(parsed.kernel_runs.size(), static_cast<std::size_t>(5));
  bool refused = false;
  try {
    parse_filter({{"kind", "shape_blur"}, {"radius", 2}, {"shape", Json::array()}}, {0, 0, 8, 4}, nullptr);
  } catch (const Error &) {
    refused = true;
  }
  CHECK(refused);
}

TEST(filter_extrude_draws_front_faces_and_shaded_sides) {
  for (const bool pyramids : {false, true}) {
    Raster r = flat_raster(40, 40, 200, 100, 50);
    FilterParams p;
    p.kind = FilterKind::Extrude;
    p.extrude.pyramids = pyramids;
    p.extrude.size = 10;
    p.extrude.depth = 40;
    p.extrude.solid = true;
    p.seed = 3;
    apply_filter(r, p, xpool());
    std::set<int> reds;
    for (int y = 0; y < 40; ++y) {
      for (int x = 0; x < 40; ++x) {
        reds.insert(r.pixel(x, y)[0]);
      }
    }
    CHECK(reds.size() >= 3);
    for (int v : reds) {
      CHECK(v == 200 || v == 160 || v == 110 || v == 80);
    }
  }
}
