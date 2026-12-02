#include "harness.hpp"
#include "service_env.hpp"

#include "editor/operators/segment/find_photos.hpp"

#include <cmath>
#include <vector>

using namespace editor;
using namespace service_env;

namespace {

void draw_rect(std::vector<std::uint8_t> &img, int w, int h, double cx, double cy, double rw, double rh, double deg, std::uint8_t r,
               std::uint8_t g, std::uint8_t b) {
  const double a = deg * M_PI / 180.0;
  const double ux = std::cos(a);
  const double uy = std::sin(a);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const double px = x + 0.5 - cx;
      const double py = y + 0.5 - cy;
      const double u = px * ux + py * uy;
      const double v = -px * uy + py * ux;
      if (std::abs(u) <= rw / 2 && std::abs(v) <= rh / 2) {
        std::uint8_t *p = img.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
        p[0] = r;
        p[1] = g;
        p[2] = b;
      }
    }
  }
}

}

TEST(find_photos_returns_rotated_rectangles_in_reading_order) {
  const int w = 600;
  const int h = 400;
  std::vector<std::uint8_t> img(static_cast<std::size_t>(w) * h * 4, 250);
  draw_rect(img, w, h, 420, 150, 200, 120, 12, 40, 90, 160);
  draw_rect(img, w, h, 150, 120, 160, 100, 0, 200, 60, 40);
  draw_rect(img, w, h, 300, 320, 220, 90, -20, 30, 140, 60);
  draw_rect(img, w, h, 560, 370, 3, 3, 0, 0, 0, 0);
  const std::vector<FoundPhoto> found = find_photos(img.data(), w, h, 24);
  REQUIRE(found.size() == 3);
  const double want[3][5] = {{150, 120, 160, 100, 0}, {420, 150, 200, 120, 12}, {300, 320, 220, 90, -20}};
  for (int i = 0; i < 3; ++i) {
    const FoundPhoto &f = found[static_cast<std::size_t>(i)];
    CHECK(std::abs(f.cx - want[i][0]) < 1.5);
    CHECK(std::abs(f.cy - want[i][1]) < 1.5);
    CHECK(std::abs(f.width - want[i][2]) < 3);
    CHECK(std::abs(f.height - want[i][3]) < 3);
    CHECK(std::abs(f.angle - want[i][4]) < 1);
  }
}

TEST(image_find_photos_reads_the_composite) {
  Env env;
  Json made = env.create(300, 200);
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  REQUIRE(env.commit(doc, 0, {{{"op", "fill.apply"}, {"target_id", bg}, {"args", {{"color", {20, 20, 20, 255}}, {"rect", {{"x", 40}, {"y", 30}, {"w", 100}, {"h", 60}}}}}}}).ok());
  Call c = env.call("image.find_photos", {{"document_id", doc}});
  REQUIRE(c.ok());
  const Json &p = c.result()["photos"];
  REQUIRE(p.size() == 1);
  CHECK(std::abs(p[0]["cx"].get<double>() - 90) < 1);
  CHECK(std::abs(p[0]["cy"].get<double>() - 60) < 1);
  CHECK(std::abs(p[0]["width"].get<double>() - 98) < 1);
  CHECK(std::abs(p[0]["angle"].get<double>()) < 0.5);
  CHECK_EQ(env.call("image.find_photos", {{"document_id", doc}, {"threshold", 0}}).code(), std::string("INVALID_ARGUMENT"));
}

