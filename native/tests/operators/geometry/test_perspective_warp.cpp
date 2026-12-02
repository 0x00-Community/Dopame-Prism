#include "harness.hpp"
#include "service_env.hpp"

#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/geometry/align.hpp"
#include "editor/operators/geometry/perspective_warp.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <vector>

using namespace editor;
using service_env::Call;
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

TEST(auto_align_moves_a_shifted_copy_back_onto_the_reference) {
  Env env;
  const int w = 300;
  const int h = 200;
  Json snap = env.create(w, h);
  const std::string doc = snap["document_id"];
  std::vector<std::uint8_t> a(static_cast<std::size_t>(w) * h * 4);
  std::uint32_t seed = 12345;
  for (std::size_t i = 0; i < a.size(); i += 4) {
    seed = seed * 1664525u + 1013904223u;
    a[i] = a[i + 1] = a[i + 2] = static_cast<std::uint8_t>(seed >> 24);
    a[i + 3] = 255;
  }
  std::vector<std::uint8_t> b(a.size(), 0);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const int sx = x - 13;
      const int sy = y + 7;
      if (sx < 0 || sy < 0 || sx >= w || sy >= h) continue;
      std::copy_n(a.begin() + (static_cast<std::ptrdiff_t>(sy) * w + sx) * 4, 4, b.begin() + (static_cast<std::ptrdiff_t>(y) * w + x) * 4);
    }
  }
  const Json rect{{"x", 0}, {"y", 0}, {"w", w}, {"h", h}};
  REQUIRE(env.commit(doc, 0, Json::array({{{"op", "pixels.paste"}, {"target_id", ""}, {"args", {{"rect", rect}, {"name", "A"}}}}}), Json::object(), a).ok());
  REQUIRE(env.commit(doc, 1, Json::array({{{"op", "pixels.paste"}, {"target_id", ""}, {"args", {{"rect", rect}, {"name", "B"}}}}}), Json::object(), b).ok());
  std::string ia, ib;
  const Json snap2 = env.call("document.snapshot", {{"document_id", doc}}).result();
  for (const Json &n : snap2["nodes"]) {
    if (n["name"] == "A") ia = n["id"];
    if (n["name"] == "B") ib = n["id"];
  }
  REQUIRE(!ia.empty() && !ib.empty());
  const Json align{{"op", "layers.auto_align"}, {"target_id", ""}, {"args", {{"ids", Json::array({ia, ib})}}}};
  REQUIRE(env.commit(doc, 2, Json::array({align})).ok());
  const std::vector<std::uint8_t> pa = env.read_layer(doc, ia);
  const std::vector<std::uint8_t> pb = env.read_layer(doc, ib);
  int same = 0;
  for (int y = 40; y < 160; y += 7) {
    for (int x = 40; x < 260; x += 11) {
      const std::size_t o = (static_cast<std::size_t>(y) * w + x) * 4;
      same += pa[o] == pb[o] && pb[o + 3] == 255 ? 1 : 0;
    }
  }
  CHECK(same > 300);
}

TEST(auto_blend_masks_keep_the_sharp_half_of_each_layer) {
  Env env;
  const int w = 200;
  const int h = 100;
  Json snap = env.create(w, h);
  const std::string doc = snap["document_id"];
  auto make = [&](bool left_sharp) {
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
    std::uint32_t seed = left_sharp ? 99u : 7u;
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
        seed = seed * 1664525u + 1013904223u;
        const bool sharp = (x < w / 2) == left_sharp;
        p[0] = p[1] = p[2] = sharp ? static_cast<std::uint8_t>(seed >> 24) : 128;
        p[3] = 255;
      }
    }
    return px;
  };
  const Json rect{{"x", 0}, {"y", 0}, {"w", w}, {"h", h}};
  REQUIRE(env.commit(doc, 0, Json::array({{{"op", "pixels.paste"}, {"target_id", ""}, {"args", {{"rect", rect}, {"name", "A"}}}}}), Json::object(), make(true)).ok());
  REQUIRE(env.commit(doc, 1, Json::array({{{"op", "pixels.paste"}, {"target_id", ""}, {"args", {{"rect", rect}, {"name", "B"}}}}}), Json::object(), make(false)).ok());
  std::string ia, ib;
  const Json now = env.call("document.snapshot", {{"document_id", doc}}).result();
  for (const Json &n : now["nodes"]) {
    if (n["name"] == "A") ia = n["id"];
    if (n["name"] == "B") ib = n["id"];
  }
  REQUIRE(env.commit(doc, 2, Json::array({{{"op", "layers.auto_blend"}, {"target_id", ""}, {"args", {{"ids", Json::array({ia, ib})}}}}})).ok());
  Call mb = env.call("mask.read", {{"document_id", doc}, {"layer_id", ib}});
  REQUIRE(mb.ok());
  const std::uint8_t *m = mb.binary.bytes();
  CHECK(m[50 * w + 20] < 20);
  CHECK(m[50 * w + 180] > 235);
  Call ma = env.call("mask.read", {{"document_id", doc}, {"layer_id", ia}});
  REQUIRE(ma.ok());
  CHECK_EQ(+ma.binary.bytes()[50 * w + 20], 255);
}

TEST(path_trace_marks_holes_as_subtract_and_offsets_to_the_rect) {
  Env env;
  const int w = 40;
  const int h = 40;
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4, 0);
  for (int y = 5; y < 35; ++y) {
    for (int x = 5; x < 35; ++x) {
      const bool hole = x >= 15 && x < 25 && y >= 15 && y < 25;
      px[(static_cast<std::size_t>(y) * w + x) * 4 + 3] = hole ? 0 : 255;
    }
  }
  Call c = env.call("path.trace", {{"rect", {{"x", 100}, {"y", -10}, {"w", w}, {"h", h}}}}, px);
  REQUIRE(c.ok());
  const Json sp = c.result()["subpaths"];
  REQUIRE(sp.size() == 2);
  CHECK(!sp[0].contains("op"));
  CHECK_EQ(sp[1]["op"].get<std::string>(), std::string("subtract"));
  double minx = 1e9;
  for (const Json &a : sp[0]["anchors"]) {
    minx = std::min(minx, a[0].get<double>());
  }
  CHECK(minx >= 104.0 && minx <= 106.0);
}

TEST(content_aware_fill_samples_only_the_given_area_and_can_output_a_new_layer) {
  Env env;
  const int w = 96;
  const int h = 64;
  Json snap = env.create(w, h);
  const std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const bool left = x < w / 2;
      p[0] = left ? 220 : 20;
      p[1] = static_cast<std::uint8_t>(((x / 4 + y / 4) % 2) * 40);
      p[2] = left ? 20 : 220;
      p[3] = 255;
    }
  }
  const Json rect{{"x", 0}, {"y", 0}, {"w", w}, {"h", h}};
  REQUIRE(env.commit(doc, 0, Json::array({{{"op", "pixels.paste"}, {"target_id", ""}, {"args", {{"rect", rect}, {"name", "P"}}}}}), Json::object(), px).ok());
  std::string layer;
  const Json now = env.call("document.snapshot", {{"document_id", doc}}).result();
  for (const Json &n : now["nodes"]) {
    if (n["name"] == "P") layer = n["id"];
  }
  const Json hole{{"op", "selection.set"}, {"target_id", ""}, {"args", {{"mode", "replace"}, {"shape", {{"kind", "rect"}, {"x", 40}, {"y", 24}, {"w", 16}, {"h", 16}}}, {"antialias", false}, {"feather", 0}}}};
  REQUIRE(env.commit(doc, 1, Json::array({hole})).ok());
  std::vector<std::uint8_t> sample(static_cast<std::size_t>(w) * h, 0);
  for (int y = 0; y < h; ++y) {
    for (int x = w / 2 + 8; x < w; ++x) {
      sample[static_cast<std::size_t>(y) * w + x] = 255;
    }
  }
  const Json fill{{"op", "fill.content_aware"}, {"target_id", layer}, {"args", {{"seed", 3}, {"sample", {{"binary_index", 0}}}, {"output", "new_layer"}}}};
  REQUIRE(env.commit(doc, 2, Json::array({fill}), Json::object(), sample).ok());
  std::string made;
  const Json after = env.call("document.snapshot", {{"document_id", doc}}).result();
  for (const Json &n : after["nodes"]) {
    if (n["name"].get<std::string>().find("Content-Aware Fill") != std::string::npos) made = n["id"];
  }
  REQUIRE(!made.empty());
  const std::vector<std::uint8_t> out = env.read_layer(doc, made);
  int blue = 0;
  int inside = 0;
  for (int y = 26; y < 38; ++y) {
    for (int x = 42; x < 54; ++x) {
      const std::uint8_t *p = out.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      ++inside;
      blue += p[2] > p[0] && p[3] == 255 ? 1 : 0;
    }
  }
  CHECK(blue == inside);
  CHECK_EQ(+out[(static_cast<std::size_t>(5) * w + 5) * 4 + 3], 0);
  const std::vector<std::uint8_t> orig = env.read_layer(doc, layer);
  CHECK_EQ(+orig[(static_cast<std::size_t>(30) * w + 44) * 4 + 0], 220);
}

TEST(stack_modes_reduce_selected_layers_per_pixel) {
  Env env;
  Json snap = env.create(8, 8);
  const std::string doc = snap["document_id"];
  std::vector<std::string> ids;
  std::uint64_t rev = 0;
  for (int v : {10, 200, 30}) {
    std::vector<std::uint8_t> px(8 * 8 * 4, 0);
    for (std::size_t i = 0; i < px.size(); i += 4) {
      px[i] = static_cast<std::uint8_t>(v);
      px[i + 3] = 255;
    }
    const Json paste{{"op", "pixels.paste"}, {"target_id", ""}, {"args", {{"rect", {{"x", 0}, {"y", 0}, {"w", 8}, {"h", 8}}}, {"name", "L" + std::to_string(v)}}}};
    REQUIRE(env.commit(doc, rev++, Json::array({paste}), Json::object(), px).ok());
  }
  const Json now = env.call("document.snapshot", {{"document_id", doc}}).result();
  for (const Json &n : now["nodes"]) {
    if (n["name"].get<std::string>()[0] == 'L') ids.push_back(n["id"]);
  }
  REQUIRE(ids.size() == 3);
  auto red_of = [&](const char *mode) -> int {
    const Json stack{{"op", "layers.stack"}, {"target_id", ""}, {"args", {{"ids", ids}, {"mode", mode}, {"name", mode}}}};
    if (!env.commit(doc, rev++, Json::array({stack})).ok()) {
      return -1;
    }
    const Json s = env.call("document.snapshot", {{"document_id", doc}}).result();
    std::string made;
    for (const Json &n : s["nodes"]) {
      if (n["name"] == mode) made = n["id"];
    }
    return +env.read_layer(doc, made)[4 * 9];
  };
  CHECK_EQ(red_of("median"), 30);
  CHECK_EQ(red_of("mean"), 80);
  CHECK_EQ(red_of("maximum"), 200);
  CHECK_EQ(red_of("range"), 190);
  CHECK_EQ(red_of("minimum"), 10);
  const Json bad{{"op", "layers.stack"}, {"target_id", ""}, {"args", {{"ids", ids}, {"mode", "mode"}}}};
  CHECK_EQ(env.commit(doc, rev, Json::array({bad})).code(), std::string("INVALID_ARGUMENT"));
}

TEST(estimate_shift_finds_panorama_overlaps_at_the_frame_edges) {
  const int W = 1400, H = 500, cw = 600;
  std::vector<std::uint8_t> src(static_cast<std::size_t>(W) * H * 4, 255);
  std::uint32_t seed = 5;
  auto rnd = [&]() {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) / 16777216.0;
  };
  for (int y = 0; y < H; ++y) {
    for (int x = 0; x < W; ++x) {
      std::uint8_t *p = src.data() + (static_cast<std::size_t>(y) * W + x) * 4;
      p[0] = static_cast<std::uint8_t>(110 - y / 6);
      p[1] = static_cast<std::uint8_t>(168 - y / 6);
      p[2] = static_cast<std::uint8_t>(220 - y / 3);
    }
  }
  for (int k = 0; k < 350; ++k) {
    const double cx = rnd() * W, cy = rnd() * H, r = 4 + rnd() * 30;
    const int col[3] = {static_cast<int>(rnd() * 255), static_cast<int>(rnd() * 255), static_cast<int>(rnd() * 255)};
    for (int y = std::max(0, int(cy - r)); y < std::min(H, int(cy + r)); ++y) {
      for (int x = std::max(0, int(cx - r)); x < std::min(W, int(cx + r)); ++x) {
        if ((x - cx) * (x - cx) + (y - cy) * (y - cy) < r * r) {
          for (int c = 0; c < 3; ++c) {
            src[(static_cast<std::size_t>(y) * W + x) * 4 + c] = static_cast<std::uint8_t>(col[c]);
          }
        }
      }
    }
  }
  ThreadPool pool(4);
  auto crop = [&](int x0, int add) {
    Raster r(cw, H);
    std::vector<std::uint8_t> c(static_cast<std::size_t>(cw) * H * 4);
    for (int y = 0; y < H; ++y) {
      for (int x = 0; x < cw * 4; ++x) {
        const std::uint8_t v = src[(static_cast<std::size_t>(y) * W + x0) * 4 + x];
        c[static_cast<std::size_t>(y) * cw * 4 + x] = (x % 4 == 3) ? v : static_cast<std::uint8_t>(std::min(255, v + add));
      }
    }
    write_pixels(r, 0, 0, c.data(), cw, H, static_cast<std::size_t>(cw) * 4, pool);
    return r;
  };
  const Raster a = crop(0, 0);
  const Raster b = crop(400, 20);
  const Raster c = crop(800, 40);
  CHECK(estimate_shift(a, b, pool) == std::make_pair(-400, 0));
  CHECK(estimate_shift(b, c, pool) == std::make_pair(-400, 0));
}

TEST(auto_align_chain_lines_up_a_panorama_whose_ends_do_not_overlap) {
  Env env;
  const int W = 900, H = 160, cw = 400;
  Json snap = env.create(cw, H);
  const std::string doc = snap["document_id"];
  std::vector<std::uint8_t> src(static_cast<std::size_t>(W) * H * 4, 255);
  std::uint32_t seed = 77;
  for (std::size_t i = 0; i < src.size(); i += 4) {
    seed = seed * 1664525u + 1013904223u;
    src[i] = src[i + 1] = src[i + 2] = static_cast<std::uint8_t>(seed >> 24);
  }
  const Json rect{{"x", 0}, {"y", 0}, {"w", cw}, {"h", H}};
  std::uint64_t rev = 0;
  for (int k = 0; k < 3; ++k) {
    std::vector<std::uint8_t> c(static_cast<std::size_t>(cw) * H * 4);
    for (int y = 0; y < H; ++y) {
      std::copy_n(src.begin() + (static_cast<std::ptrdiff_t>(y) * W + k * 250) * 4, cw * 4, c.begin() + static_cast<std::ptrdiff_t>(y) * cw * 4);
    }
    Call r = env.commit(doc, rev, Json::array({{{"op", "pixels.paste"}, {"target_id", ""}, {"args", {{"rect", rect}, {"name", "P" + std::to_string(k)}}}}}), Json::object(), c);
    REQUIRE(r.ok());
    rev = r.result()["revision"];
  }
  Json ids = Json::array();
  const Json before = env.call("document.snapshot", {{"document_id", doc}}).result();
  for (const Json &n : before["nodes"]) {
    if (n["name"].get<std::string>()[0] == 'P') ids.push_back(n["id"]);
  }
  REQUIRE(ids.size() == 3);
  REQUIRE(env.commit(doc, rev, Json::array({{{"op", "layers.auto_align"}, {"target_id", ""}, {"args", {{"ids", ids}, {"chain", true}}}}})).ok());
  std::vector<int> xs;
  const Json after = env.call("document.snapshot", {{"document_id", doc}}).result();
  for (const Json &n : after["nodes"]) {
    if (n["name"].get<std::string>()[0] == 'P') xs.push_back((n.contains("content_bounds") && n["content_bounds"].is_object() ? n["content_bounds"] : n["bounds"])["x"].get<int>());
  }
  REQUIRE(xs.size() == 3);
  CHECK_EQ(xs[0], 0);
  CHECK_EQ(xs[1], 250);
  CHECK_EQ(xs[2], 500);
}

TEST(exposure_fusion_keeps_identity_and_recovers_shadows_and_highlights) {
  Env env;
  const int w = 256, h = 128;
  Json snap = env.create(w, h);
  const std::string doc = snap["document_id"];
  std::vector<float> scene(static_cast<std::size_t>(w) * h);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const float base = 0.05f + 0.9f * static_cast<float>(x) / static_cast<float>(w - 1);
      const float tex = ((x / 4 + y / 4) % 2) ? 0.06f : -0.06f;
      scene[static_cast<std::size_t>(y) * w + x] = base * (1.0f + tex * 3.0f);
    }
  }
  auto exposure = [&](float gain) {
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
    for (std::size_t i = 0; i < scene.size(); ++i) {
      const std::uint8_t v = static_cast<std::uint8_t>(std::clamp(std::lround(scene[i] * gain * 255.0f), 0L, 255L));
      px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = v;
      px[i * 4 + 3] = 255;
    }
    return px;
  };
  const Json rect{{"x", 0}, {"y", 0}, {"w", w}, {"h", h}};
  std::uint64_t rev = 0;
  auto paste = [&](const std::vector<std::uint8_t> &px, const std::string &name) {
    Call r = env.commit(doc, rev, Json::array({{{"op", "pixels.paste"}, {"target_id", ""}, {"args", {{"rect", rect}, {"name", name}}}}}), Json::object(), px);
    REQUIRE(r.ok());
    rev = r.result()["revision"];
  };
  auto ids_named = [&](char first) {
    Json ids = Json::array();
    const Json s = env.call("document.snapshot", {{"document_id", doc}}).result();
    for (const Json &n : s["nodes"]) {
      if (n["name"].get<std::string>()[0] == first) ids.push_back(n["id"]);
    }
    return ids;
  };
  auto fused_pixels = [&](const Json &ids, const std::string &name) -> std::vector<std::uint8_t> {
    Call r = env.commit(doc, rev, Json::array({{{"op", "layers.stack"}, {"target_id", ""}, {"args", {{"ids", ids}, {"mode", "exposure_fusion"}, {"name", name}}}}}));
    CHECK(r.ok());
    if (!r.ok()) return std::vector<std::uint8_t>(static_cast<std::size_t>(w) * h * 4, 0);
    rev = r.result()["revision"];
    const Json s = env.call("document.snapshot", {{"document_id", doc}}).result();
    std::string id;
    for (const Json &n : s["nodes"]) {
      if (n["name"] == name) id = n["id"];
    }
    Call read = env.call("layer.read", {{"document_id", doc}, {"layer_id", id}, {"rect", rect}});
    CHECK(read.ok());
    if (!read.ok()) return std::vector<std::uint8_t>(static_cast<std::size_t>(w) * h * 4, 0);
    return std::vector<std::uint8_t>(read.binary.bytes(), read.binary.bytes() + static_cast<std::size_t>(w) * h * 4);
  };
  const std::vector<std::uint8_t> mid = exposure(1.0f);
  for (int k = 0; k < 3; ++k) paste(mid, "S" + std::to_string(k));
  const std::vector<std::uint8_t> same = fused_pixels(ids_named('S'), "FusedSame");
  int worst = 0;
  for (std::size_t i = 0; i < same.size(); i += 4) worst = std::max(worst, std::abs(int(same[i]) - int(mid[i])));
  CHECK(worst <= 2);
  const std::vector<std::uint8_t> under = exposure(0.4f);
  const std::vector<std::uint8_t> over = exposure(2.5f);
  paste(under, "E0");
  paste(mid, "E1");
  paste(over, "E2");
  const std::vector<std::uint8_t> fused = fused_pixels(ids_named('E'), "FusedHdr");
  auto stats = [&](const std::vector<std::uint8_t> &px, int x0, int x1) {
    double sum = 0, sq = 0;
    int n = 0;
    for (int y = 8; y < h - 8; ++y) {
      for (int x = x0; x < x1; ++x) {
        const double v = px[(static_cast<std::size_t>(y) * w + x) * 4];
        sum += v;
        sq += v * v;
        ++n;
      }
    }
    const double m = sum / n;
    return std::make_pair(m, std::sqrt(std::max(0.0, sq / n - m * m)));
  };
  const auto shadow_under = stats(under, 8, 48);
  const auto shadow_fused = stats(fused, 8, 48);
  const auto high_over = stats(over, 200, 248);
  const auto high_fused = stats(fused, 200, 248);
  CHECK(high_over.second < 1.0);
  CHECK(high_fused.first < 250.0);
  CHECK(high_fused.second > 5.0);
  CHECK(shadow_fused.second > shadow_under.second * 1.5);
  CHECK(shadow_fused.first > shadow_under.first);
}
