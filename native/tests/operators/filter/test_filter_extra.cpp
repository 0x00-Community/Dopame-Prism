#include "harness.hpp"

#include "editor/document/args/filter_args.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/filter/filter.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <memory>
#include <set>
#include <variant>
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
  DisplaceParams d;
  d.map = std::make_shared<const Bytes>(Bytes{value, 128, 128, alpha});
  d.map_w = 1;
  d.map_h = 1;
  d.horizontal = 300.0 / 127.0;
  d.vertical = 0.0;
  d.wrap = wrap;
  return FilterParams(FilterKind::Displace, d);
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
  FilterParams p(FilterKind::ShapeBlur, ShapeBlurParams{1, {{1, 0, 2}}, 3});
  apply_filter(r, p, xpool());
  CHECK_EQ(green(r, 3, 2), 30);
  CHECK_EQ(green(r, 0, 0), 3);
  CHECK_EQ(static_cast<int>(r.pixel(3, 2)[3]), 255);
  const Json square = Json::array(
      {{{"closed", true}, {"anchors", {{0, 0, 0, 0, 0, 0}, {5, 0, 5, 0, 5, 0}, {5, 5, 5, 5, 5, 5}, {0, 5, 0, 5, 0, 5}}}}});
  const FilterParams parsed = parse_filter({{"kind", "shape_blur"}, {"radius", 2}, {"shape", square}}, {0, 0, 8, 4}, nullptr);
  CHECK_EQ(parsed.as<ShapeBlurParams>().area, 25);
  CHECK_EQ(parsed.as<ShapeBlurParams>().runs.size(), static_cast<std::size_t>(5));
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
    ExtrudeParams e;
    e.pyramids = pyramids;
    e.size = 10;
    e.depth = 40;
    e.solid = true;
    e.seed = 3;
    FilterParams p(FilterKind::Extrude, e);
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

TEST(filter_gallery_keys_parse_to_typed_settings) {
  std::size_t gallery_kinds = 0;
  for (const NameEntry<FilterKind> &entry : kFilterKindNames) {
    FilterParams parsed;
    try {
      parsed = parse_filter_params({{"kind", entry.name}});
    } catch (const Error &) {
      continue;
    }
    if (!std::holds_alternative<GalleryParams>(parsed.args)) {
      continue;
    }
    ++gallery_kinds;
    const FilterKind settings_kind =
        std::visit([](const auto &s) { return s.kKind; }, parsed.as<GalleryParams>().settings);
    CHECK(settings_kind == entry.value);
  }
  CHECK_EQ(gallery_kinds, static_cast<std::size_t>(47));
  const FilterParams pastels =
      parse_filter_params({{"kind", "rough_pastels"}, {"stroke_length", 30}, {"stroke_detail", 15}, {"relief", 40}});
  const auto &rough = std::get<gallery::RoughPastels>(pastels.as<GalleryParams>().settings);
  CHECK_EQ(rough.stroke_length, 30.0);
  CHECK_EQ(rough.stroke_detail, 15.0);
  CHECK_EQ(rough.relief, 40.0);
  const FilterParams charcoal = parse_filter_params({{"kind", "charcoal"}, {"thickness", 5}});
  const auto &coal = std::get<gallery::Charcoal>(charcoal.as<GalleryParams>().settings);
  CHECK_EQ(coal.thickness, 5.0);
  CHECK_EQ(coal.detail, 5.0);
  CHECK_EQ(coal.balance, 50.0);
  bool refused = false;
  try {
    parse_filter_params({{"kind", "texturizer"}, {"relief", 51}});
  } catch (const Error &) {
    refused = true;
  }
  CHECK(refused);
}
