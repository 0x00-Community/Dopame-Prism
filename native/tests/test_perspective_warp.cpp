#include "harness.hpp"
#include "service_env.hpp"

#include "editor/perspective_warp.hpp"
#include "editor/raster_ops.hpp"
#include "editor/thread_pool.hpp"

#include <vector>

using namespace editor;
using service_env::Env;

namespace {

ThreadPool &wpool() {
  static ThreadPool p(4);
  return p;
}

Raster ramp(int w, int h) {
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      p[0] = static_cast<std::uint8_t>(x * 8);
      p[1] = static_cast<std::uint8_t>(y * 8);
      p[2] = 0;
      p[3] = 255;
    }
  }
  Raster r(w, h);
  write_pixels(r, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, wpool());
  return r;
}

}

TEST(quad_homography_maps_corners) {
  const std::array<double, 8> from{0, 0, 10, 0, 10, 10, 0, 10};
  const std::array<double, 8> to{0, 0, 20, 0, 20, 20, 0, 20};
  const auto h = quad_homography(from, to);
  REQUIRE(h.has_value());
  const double *m = h->m;
  const double z = m[6] * 10 + m[7] * 10 + m[8];
  CHECK_NEAR((m[0] * 10 + m[1] * 10 + m[2]) / z, 20.0, 1e-9);
  CHECK(!quad_homography(from, {0, 0, 0, 0, 10, 10, 0, 10}).has_value() ||
        !quad_homography({0, 0, 0, 0, 10, 10, 0, 10}, to).has_value());
}

TEST(perspective_warp_identity_and_shift) {
  const Raster src = ramp(16, 8);
  const WarpPlane same{{0, 0, 16, 0, 16, 8, 0, 8}, {0, 0, 16, 0, 16, 8, 0, 8}};
  const Raster id = perspective_warp_raster(src, {same}, 0, 0, wpool());
  CHECK_EQ(+id.pixel(5, 3)[0], +src.pixel(5, 3)[0]);
  CHECK_EQ(+id.pixel(5, 3)[1], +src.pixel(5, 3)[1]);
  const WarpPlane shift{{0, 0, 16, 0, 16, 8, 0, 8}, {2, 0, 18, 0, 18, 8, 2, 8}};
  const Raster moved = perspective_warp_raster(src, {shift}, 0, 0, wpool());
  CHECK_EQ(+moved.pixel(7, 3)[0], +src.pixel(5, 3)[0]);
  CHECK_EQ(+moved.pixel(0, 3)[3], 0);
}

TEST(layer_perspective_warp_op_validates_planes) {
  Env env;
  Json snap = env.create(32, 16);
  const std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  const Json plane{{"src", {0, 0, 32, 0, 32, 16, 0, 16}}, {"dst", {0, 0, 16, 0, 16, 16, 0, 16}}};
  REQUIRE(env.commit(doc, 0, Json::array({{{"op", "layer.perspective_warp"}, {"target_id", bg}, {"args", {{"planes", {plane}}}}}})).ok());
  const std::vector<std::uint8_t> px = env.read_layer(doc, bg);
  CHECK_EQ(+px[(8 * 32 + 8) * 4 + 3], 255);
  CHECK_EQ(+px[(8 * 32 + 24) * 4 + 3], 0);
  const Json flat{{"src", {0, 0, 32, 0, 32, 16, 0, 16}}, {"dst", {0, 0, 0, 0, 0, 0, 0, 0}}};
  CHECK_EQ(env.commit(doc, 1, Json::array({{{"op", "layer.perspective_warp"}, {"target_id", bg}, {"args", {{"planes", {flat}}}}}}))
               .code(),
           std::string("INVALID_ARGUMENT"));
}
