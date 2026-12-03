#include "harness.hpp"
#include "service_env.hpp"

#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/filter/filter.hpp"
#include "editor/operators/filter/focus_area.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <cmath>
#include <cstring>
#include <random>
#include <set>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

ThreadPool &fpool() {
  static ThreadPool p(4);
  return p;
}

using Bytes = std::vector<std::uint8_t>;

Raster raster_of(int w, int h, const Bytes &data) {
  Raster r(w, h);
  write_pixels(r, 0, 0, data.data(), w, h, static_cast<std::size_t>(w) * 4, fpool());
  return r;
}

Bytes pixels_of(const Raster &r) {
  Bytes out(static_cast<std::size_t>(r.width()) * static_cast<std::size_t>(r.height()) * 4);
  read_pixels(r, r.canvas(), out.data(), static_cast<std::size_t>(r.width()) * 4, fpool());
  return out;
}

std::uint8_t q8(double v) {
  return static_cast<std::uint8_t>(std::floor(std::min(1.0, std::max(0.0, v)) * 255.0 + 0.5));
}

std::vector<std::vector<double>> premult(int w, int h, const Bytes &src) {
  std::vector<std::vector<double>> p(4, std::vector<double>(static_cast<std::size_t>(w) * h));
  for (std::size_t i = 0; i < p[0].size(); ++i) {
    const double a = src[i * 4 + 3] / 255.0;
    for (int c = 0; c < 3; ++c) {
      p[static_cast<std::size_t>(c)][i] = src[i * 4 + c] / 255.0 * a;
    }
    p[3][i] = a;
  }
  return p;
}

Bytes straight(int w, int h, const std::vector<std::vector<double>> &p) {
  Bytes out(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < p[0].size(); ++i) {
    for (int c = 0; c < 3; ++c) {
      out[i * 4 + c] = p[3][i] > 0 ? q8(p[static_cast<std::size_t>(c)][i] / p[3][i]) : 0;
    }
    out[i * 4 + 3] = q8(p[3][i]);
  }
  return out;
}

void box_axis(std::vector<double> &v, int w, int h, bool horizontal, int left, int right) {
  std::vector<double> out(v.size());
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      double sum = 0;
      for (int j = -left; j <= right; ++j) {
        const int xx = horizontal ? std::min(std::max(x + j, 0), w - 1) : x;
        const int yy = horizontal ? y : std::min(std::max(y + j, 0), h - 1);
        sum += v[static_cast<std::size_t>(yy) * w + xx];
      }
      out[static_cast<std::size_t>(y) * w + x] = sum / (left + right + 1);
    }
  }
  v.swap(out);
}

Bytes naive_box_blur(int w, int h, const Bytes &src, double sigma) {
  const int d = static_cast<int>(std::floor(sigma * 3.0 * std::sqrt(2.0 * 3.14159265358979323846) / 4.0 + 0.5));
  int plan[3][2] = {{(d - 1) / 2, (d - 1) / 2}, {(d - 1) / 2, (d - 1) / 2}, {(d - 1) / 2, (d - 1) / 2}};
  if (d % 2 == 0) {
    int even[3][2] = {{d / 2, d / 2 - 1}, {d / 2 - 1, d / 2}, {d / 2, d / 2}};
    std::memcpy(plan, even, sizeof(plan));
  }
  auto p = premult(w, h, src);
  for (auto &ch : p) {
    for (int k = 0; k < 3; ++k) {
      box_axis(ch, w, h, true, plan[k][0], plan[k][1]);
    }
    for (int k = 0; k < 3; ++k) {
      box_axis(ch, w, h, false, plan[k][0], plan[k][1]);
    }
  }
  return straight(w, h, p);
}

Bytes naive_gauss_blur(int w, int h, const Bytes &src, double radius) {
  const int r = blur_taps(radius);
  std::vector<double> wt(static_cast<std::size_t>(2 * r + 1));
  double sum = 0;
  for (int i = -r; i <= r; ++i) {
    wt[static_cast<std::size_t>(i + r)] = std::exp(-double(i) * i / (2 * radius * radius));
    sum += wt[static_cast<std::size_t>(i + r)];
  }
  for (double &v : wt) {
    v /= sum;
  }
  auto p = premult(w, h, src);
  for (auto &ch : p) {
    for (int axis = 0; axis < 2; ++axis) {
      std::vector<double> out(ch.size());
      for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
          double acc = 0;
          for (int i = -r; i <= r; ++i) {
            const int xx = axis == 0 ? std::min(std::max(x + i, 0), w - 1) : x;
            const int yy = axis == 0 ? y : std::min(std::max(y + i, 0), h - 1);
            acc += wt[static_cast<std::size_t>(i + r)] * ch[static_cast<std::size_t>(yy) * w + xx];
          }
          out[static_cast<std::size_t>(y) * w + x] = acc;
        }
      }
      ch.swap(out);
    }
  }
  return straight(w, h, p);
}

Bytes naive_blur(int w, int h, const Bytes &src, double radius) {
  return radius >= 2.0 ? naive_box_blur(w, h, src, radius) : naive_gauss_blur(w, h, src, radius);
}

SelectionPtr selection_of(int w, int h, const Bytes &bytes) {
  Mask m(w, h);
  for (int ty = 0; ty < m.tiles_y(); ++ty) {
    for (int tx = 0; tx < m.tiles_x(); ++tx) {
      IRect tr = m.tile_rect(tx, ty);
      auto tile = std::make_shared<MaskTile>();
      std::memset(tile->px, 0, kMaskTilePixels);
      for (int y = tr.y; y < tr.bottom(); ++y) {
        for (int x = tr.x; x < tr.right(); ++x) {
          tile->px[static_cast<std::size_t>(y - tr.y) * kTileSize + static_cast<std::size_t>(x - tr.x)] =
              bytes[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x];
        }
      }
      m.set_tile(tx, ty, finish_mask_tile(std::move(tile), {0, 0, tr.w, tr.h}));
    }
  }
  return std::make_shared<const Mask>(std::move(m));
}

int max_diff(const Bytes &a, const Bytes &b) {
  int worst = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (a[i / 4 * 4 + 3] == 0 && b[i / 4 * 4 + 3] == 0) {
      continue;
    }
    worst = std::max(worst, std::abs(int(a[i]) - int(b[i])));
  }
  return worst;
}

}

TEST(filter_gaussian_uniform_layer_is_unchanged) {
  const int w = 300;
  const int h = 280;
  Bytes px(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < px.size(); i += 4) {
    px[i] = 40;
    px[i + 1] = 120;
    px[i + 2] = 200;
    px[i + 3] = 255;
  }
  Raster r = raster_of(w, h, px);
  FilterParams p(FilterKind::GaussianBlur, RadiusParams{7.5});
  apply_filter(r, p, fpool());
  CHECK(pixels_of(r) == px);
}

TEST(filter_gaussian_matches_naive_2d_reference) {
  const int w = 90;
  const int h = 300;
  std::mt19937 rng(3);
  Bytes px(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < px.size(); i += 4) {
    px[i] = static_cast<std::uint8_t>(rng());
    px[i + 1] = static_cast<std::uint8_t>(rng());
    px[i + 2] = static_cast<std::uint8_t>(rng());
    const unsigned m = rng() % 3;
    px[i + 3] = m == 0 ? 0 : m == 1 ? 255 : static_cast<std::uint8_t>(rng());
  }
  for (double radius : {0.6, 1.7, 2.3, 5.0, 12.0}) {
    Raster r = raster_of(w, h, px);
    FilterParams p(FilterKind::GaussianBlur, RadiusParams{radius});
    apply_filter(r, p, fpool());
    Bytes got = pixels_of(r);
    CHECK(max_diff(got, naive_blur(w, h, px, radius)) <= 1);
    if (radius >= 2.0) {
      Bytes exact = naive_gauss_blur(w, h, px, radius);
      double total = 0;
      for (std::size_t i = 3; i < got.size(); i += 4) {
        total += std::abs(int(got[i]) - int(exact[i]));
      }
      CHECK(total / (got.size() / 4) < 2.0);
    }
  }
}

TEST(filter_gaussian_spreads_a_dot_symmetrically) {
  const int w = 41;
  const int h = 41;
  Bytes px(static_cast<std::size_t>(w) * h * 4, 0);
  std::uint8_t *c = &px[(static_cast<std::size_t>(20) * w + 20) * 4];
  c[0] = c[1] = c[2] = c[3] = 255;
  Raster r = raster_of(w, h, px);
  FilterParams p(FilterKind::GaussianBlur, RadiusParams{1.5});
  IRect changed = apply_filter(r, p, fpool());
  CHECK(changed.x == 15 && changed.w == 11);
  Bytes out = pixels_of(r);
  const std::vector<float> wt = blur_weights(1.5);
  const int taps = blur_taps(1.5);
  for (int d = 0; d <= taps; ++d) {
    const std::uint8_t right = out[(static_cast<std::size_t>(20) * w + 20 + d) * 4 + 3];
    const std::uint8_t down = out[(static_cast<std::size_t>(20 + d) * w + 20) * 4 + 3];
    CHECK_EQ(right, down);
    CHECK_EQ(int(right), int(q8(double(wt[static_cast<std::size_t>(taps)]) * wt[static_cast<std::size_t>(taps + d)])));
  }
  CHECK_EQ(int(out[(static_cast<std::size_t>(20) * w + 20) * 4]), 255);
  Raster big = raster_of(w, h, px);
  p.as<RadiusParams>().radius = 4.0;
  apply_filter(big, p, fpool());
  Bytes b = pixels_of(big);
  for (int d = 1; d <= 10; ++d) {
    CHECK_EQ(b[(static_cast<std::size_t>(20) * w + 20 + d) * 4 + 3],
             b[(static_cast<std::size_t>(20) * w + 20 - d) * 4 + 3]);
    CHECK_EQ(b[(static_cast<std::size_t>(20 + d) * w + 20) * 4 + 3],
             b[(static_cast<std::size_t>(20) * w + 20 + d) * 4 + 3]);
  }
}

TEST(filter_respects_the_selection) {
  const int w = 120;
  const int h = 80;
  std::mt19937 rng(9);
  Bytes px(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < px.size(); ++i) {
    px[i] = i % 4 == 3 ? 255 : static_cast<std::uint8_t>(rng());
  }
  Bytes m(static_cast<std::size_t>(w) * h, 0);
  for (int y = 0; y < h; ++y) {
    for (int x = 60; x < w; ++x) {
      m[static_cast<std::size_t>(y) * w + x] = 255;
    }
  }
  SelectionPtr sel = selection_of(w, h, m);
  Raster r = raster_of(w, h, px);
  FilterParams p(FilterKind::GaussianBlur, RadiusParams{3.0});
  apply_filter(r, p, fpool(), sel.get());
  Bytes out = pixels_of(r);
  int outside = 0;
  int inside = 0;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      bool same = std::equal(&out[(static_cast<std::size_t>(y) * w + x) * 4],
                             &out[(static_cast<std::size_t>(y) * w + x) * 4] + 4,
                             &px[(static_cast<std::size_t>(y) * w + x) * 4]);
      (x < 60 ? outside : inside) += same ? 0 : 1;
    }
  }
  CHECK_EQ(outside, 0);
  CHECK(inside > (w - 60) * h / 2);
}

TEST(filter_stores_transparent_results_as_zero_and_keeps_unselected_bytes) {
  const int w = 200;
  const int h = 300;
  std::mt19937 rng(21);
  Bytes px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = &px[(static_cast<std::size_t>(y) * w + x) * 4];
      p[0] = static_cast<std::uint8_t>(rng());
      p[1] = static_cast<std::uint8_t>(rng());
      p[2] = static_cast<std::uint8_t>(rng());
      p[3] = (x / 40 + y / 50) % 2 == 0 ? 0 : 255;
    }
  }
  Bytes m(static_cast<std::size_t>(w) * h, 255);
  for (int y = 100; y < 140; ++y) {
    for (int x = 20; x < 60; ++x) {
      m[static_cast<std::size_t>(y) * w + x] = 0;
    }
  }
  SelectionPtr sel = selection_of(w, h, m);
  for (FilterKind kind : {FilterKind::GaussianBlur, FilterKind::UnsharpMask}) {
    for (double radius : {1.5, 6.0}) {
      Raster r = raster_of(w, h, px);
      const FilterParams p = kind == FilterKind::UnsharpMask ? FilterParams(kind, UnsharpMaskParams{radius, 2.0, 0})
                                                             : FilterParams(kind, RadiusParams{radius});
      apply_filter(r, p, fpool(), sel.get());
      Bytes out = pixels_of(r);
      int dirty = 0;
      int changed = 0;
      for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
          const std::size_t i = (static_cast<std::size_t>(y) * w + x) * 4;
          if (m[i / 4] == 0) {
            changed += std::equal(&out[i], &out[i] + 4, &px[i]) ? 0 : 1;
          } else if (out[i + 3] == 0 && (out[i] | out[i + 1] | out[i + 2]) != 0) {
            ++dirty;
          }
        }
      }
      CHECK_EQ(dirty, 0);
      CHECK_EQ(changed, 0);
    }
  }
}

TEST(filter_unsharp_mask_sharpens_edges_and_honours_threshold) {
  const int w = 64;
  const int h = 16;
  Bytes px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t v = x < 32 ? 80 : 160;
      std::uint8_t *p = &px[(static_cast<std::size_t>(y) * w + x) * 4];
      p[0] = p[1] = p[2] = v;
      p[3] = 255;
    }
  }
  FilterParams p(FilterKind::UnsharpMask, UnsharpMaskParams{2.0, 1.0, 0});
  Raster r = raster_of(w, h, px);
  apply_filter(r, p, fpool());
  Bytes out = pixels_of(r);
  CHECK(out[(8 * w + 31) * 4] < 80);
  CHECK(out[(8 * w + 32) * 4] > 160);
  CHECK_EQ(int(out[(8 * w + 5) * 4]), 80);
  CHECK_EQ(int(out[(8 * w + 60) * 4]), 160);
  CHECK_EQ(int(out[(8 * w + 31) * 4 + 3]), 255);
  p.as<UnsharpMaskParams>().threshold = 255;
  Raster t = raster_of(w, h, px);
  apply_filter(t, p, fpool());
  CHECK(pixels_of(t) == px);
}

TEST(service_filter_apply_undo_and_errors) {
  Env env;
  Json doc = env.create(400, 300);
  std::string id = doc["document_id"];
  std::string layer = doc["nodes"][0]["id"];
  Call painted = env.commit(
      id, 0,
      Json::array(
          {{{"op", "fill.apply"},
            {"target_id", layer},
            {"args", {{"color", {10, 20, 200, 255}}, {"rect", {{"x", 100}, {"y", 100}, {"w", 50}, {"h", 50}}}}}}}));
  REQUIRE(painted.ok());
  Bytes before = env.read_layer(id, layer);
  Call blurred = env.commit(
      id, 1,
      Json::array(
          {{{"op", "filter.apply"}, {"target_id", layer}, {"args", {{"kind", "gaussian_blur"}, {"radius", 4}}}}}));
  REQUIRE(blurred.ok());
  CHECK(env.read_layer(id, layer) != before);
  CHECK(!blurred.result()["affected"]["rects"].empty());
  Call undone = env.call("edit.undo", {{"document_id", id}, {"expected_revision", 2}});
  REQUIRE(undone.ok());
  CHECK(env.read_layer(id, layer) == before);
  auto code = [&](Json args) {
    return env
        .commit(id, env.snapshot(id)["revision"].get<std::uint64_t>(),
                Json::array({{{"op", "filter.apply"}, {"target_id", layer}, {"args", args}}}))
        .code();
  };
  CHECK_EQ(code({{"kind", "gaussian_blur"}, {"radius", 0}}), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(code({{"kind", "gaussian_blur"}, {"radius", 300}}), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(code({{"kind", "emboss"}, {"radius", 3}}), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(code({{"kind", "unsharp_mask"}, {"radius", 3}, {"amount", 9}}), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(code({{"kind", "gaussian_blur"}, {"radius", 3}, {"channel", "mask"}}), std::string("NOT_FOUND"));
}

TEST(service_argument_messages_come_from_the_name_tables) {
  Env env;
  Json doc = env.create(64, 64);
  std::string id = doc["document_id"];
  std::string layer = doc["nodes"][0]["id"];
  auto message = [&](Json op) {
    Call c = env.commit(id, 0, Json::array({std::move(op)}));
    return c.ok() ? std::string() : c.response["error"]["message"].get<std::string>();
  };
  const std::string kind = message({{"op", "filter.apply"}, {"target_id", layer}, {"args", {{"kind", "nope"}}}});
  CHECK(kind.find("operations[0] (filter.apply): kind must be gaussian_blur, unsharp_mask, add_noise, ") == 0);
  CHECK(kind.find(", trace_contour, tiles, custom, fibers, despeckle, hsb_hsl, surface_blur, shadows_highlights, "
                  "lens_flare, tilt_shift, iris_blur, field_blur, camera_raw, smart_sharpen, reduce_noise, "
                  "color_halftone, oil_paint, hdr_toning, lens_correction, cutout, poster_edges, glowing_edges, "
                  "photocopy, grain, ink_outlines, radial_blur, facet, fragment, mezzotint, smart_blur, glass, "
                  "ocean_ripple, diffuse_glow, color_lookup, stamp, torn_edges, reticulation, note_paper, "
                  "film_grain, dry_brush, plastic_wrap, watercolor, "
                  "accented_edges, dark_strokes, spatter, crosshatch, "
                  "stained_glass, craquelure, mosaic_tiles, patchwork, "
                  "charcoal, chalk_charcoal, bas_relief, chrome, "
                  "paint_daubs, palette_knife, sponge, neon_glow, "
                  "graphic_pen, halftone_pattern, plaster, water_paper, "
                  "conte_crayon, angled_strokes, sprayed_strokes, sumi_e, "
                  "colored_pencil, fresco, rough_pastels, smudge_stick, underpainting, texturizer, lens_blur, "
                         "sharpen_edges, de_interlace, ntsc_colors, shear, lighting_effects, displace, shape_blur, extrude, tree, picture_frame or flame") !=
        std::string::npos);
  CHECK_EQ(message({{"op", "filter.apply"},
                    {"target_id", layer},
                    {"args", {{"kind", "trace_contour"}, {"level", 9}, {"edge", "middle"}}}}),
           std::string("operations[0] (filter.apply): edge must be lower or upper"));
  CHECK_EQ(message({{"op", "filter.apply"}, {"target_id", layer}, {"args", {{"kind", "emboss"}, {"angle", 400}}}}),
           std::string("operations[0] (filter.apply): angle must be between -360 and 360"));
  Json shape{{"kind", "rect"}, {"x", 0}, {"y", 0}, {"w", 4}, {"h", 4}};
  Json args{{"mode", "xor"}, {"shape", shape}};
  CHECK_EQ(
      message({{"op", "selection.set"}, {"args", args}}),
      std::string("operations[0] (selection.set): mode must be \"replace\", \"add\", \"subtract\" or \"intersect\""));
}

TEST(filter_surface_blur_matches_a_brute_force_window_and_keeps_edges) {
  const int w = 40;
  const int h = 24;
  std::mt19937 rng(11);
  Bytes img(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const int base = x < w / 2 ? 50 : 200;
      std::uint8_t *p = img.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      for (int c = 0; c < 3; ++c) {
        p[c] = static_cast<std::uint8_t>(base + static_cast<int>(rng() % 11) - 5);
      }
      p[3] = 255;
    }
  }
  Raster r = raster_of(w, h, img);
  FilterParams params(FilterKind::SurfaceBlur, SurfaceBlurParams{4, 15});
  apply_filter(r, params, fpool());
  const Bytes got = pixels_of(r);
  const double reach = 2.5 * params.as<SurfaceBlurParams>().threshold;
  int mismatches = 0;
  double spread_before = 0;
  double spread_after = 0;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      for (int c = 0; c < 3; ++c) {
        const int v0 = img[(static_cast<std::size_t>(y) * w + x) * 4 + c];
        double num = 0;
        double den = 0;
        for (int j = -4; j <= 4; ++j) {
          for (int i = -4; i <= 4; ++i) {
            const int sx = std::clamp(x + i, 0, w - 1);
            const int sy = std::clamp(y + j, 0, h - 1);
            const int v = img[(static_cast<std::size_t>(sy) * w + sx) * 4 + c];
            const double wt = 1.0 - std::abs(v - v0) / reach;
            if (wt > 0) {
              num += wt * 255.0 * v;
              den += wt * 255.0;
            }
          }
        }
        const int want = static_cast<int>(std::lround(std::round(num / den)));
        const int have = got[(static_cast<std::size_t>(y) * w + x) * 4 + c];
        mismatches += std::abs(want - have) > 0;
        if (x > 4 && x < w / 2 - 5) {
          spread_before += std::abs(v0 - 50);
          spread_after += std::abs(have - 50);
        }
      }
    }
  }
  CHECK_EQ(mismatches, 0);
  CHECK(spread_after < spread_before * 0.5);
  CHECK(got[(static_cast<std::size_t>(10) * w + w / 2 - 1) * 4] < 60);
  CHECK(got[(static_cast<std::size_t>(10) * w + w / 2) * 4] > 190);
}

TEST(filter_shadows_highlights_lifts_darks_and_pulls_down_brights) {
  const int w = 64;
  const int h = 16;
  Bytes img(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = img.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const std::uint8_t v = x < w / 2 ? 30 : 230;
      p[0] = p[1] = p[2] = v;
      p[3] = 255;
    }
  }
  auto run = [&](double sa, double ha) {
    Raster r = raster_of(w, h, img);
    ShadowsHighlightsParams tones;
    tones.shadow_amount = sa;
    tones.highlight_amount = ha;
    tones.shadow_radius = 4;
    tones.highlight_radius = 4;
    FilterParams params(FilterKind::ShadowsHighlights, tones);
    apply_filter(r, params, fpool());
    return pixels_of(r);
  };
  auto at = [&](const Bytes &px, int x) { return +px[(static_cast<std::size_t>(8) * w + x) * 4]; };
  const Bytes lifted = run(0.5, 0.0);
  CHECK(at(lifted, 4) > 60);
  CHECK_EQ(at(lifted, w - 4), 230);
  const Bytes pulled = run(0.0, 0.5);
  CHECK_EQ(at(pulled, 4), 30);
  CHECK(at(pulled, w - 4) < 210);
  CHECK(run(0.0, 0.0) == img);
}

TEST(filter_lens_flare_brightens_the_centre_and_keeps_alpha) {
  const int w = 80;
  const int h = 60;
  Bytes img(static_cast<std::size_t>(w) * h * 4, 0);
  for (std::size_t i = 3; i < img.size(); i += 4) {
    img[i] = 200;
  }
  Raster r = raster_of(w, h, img);
  FilterParams params(FilterKind::LensFlare, LensFlareParams{1.0, 0, 20.0, 15.0});
  apply_filter(r, params, fpool());
  const Bytes got = pixels_of(r);
  auto at = [&](int x, int y, int c) { return +got[(static_cast<std::size_t>(y) * w + x) * 4 + c]; };
  CHECK(at(20, 15, 0) > 240);
  CHECK(at(79, 59, 0) < at(20, 15, 0));
  CHECK_EQ(at(79, 59, 3), 200);
  CHECK_EQ(at(20, 15, 3), 200);
}

TEST(filter_tilt_shift_keeps_the_focus_band_and_blurs_outside) {
  const int w = 64;
  const int h = 64;
  Bytes img(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = img.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const std::uint8_t v = ((x / 2) % 2) ? 255 : 0;
      p[0] = p[1] = p[2] = v;
      p[3] = 255;
    }
  }
  Raster r = raster_of(w, h, img);
  FilterParams params(FilterKind::TiltShift, TiltShiftParams{32, 32, 0, 10, 10, 6});
  apply_filter(r, params, fpool());
  const Bytes got = pixels_of(r);
  auto at = [&](const Bytes &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * w + x) * 4]; };
  for (int x = 0; x < w; ++x) {
    CHECK_EQ(at(got, x, 32), at(img, x, 32));
  }
  CHECK(at(got, 2, 2) > 60 && at(got, 2, 2) < 200);
  CHECK(at(got, 2, 61) > 60 && at(got, 2, 61) < 200);
}

TEST(filter_iris_blur_keeps_the_centre_and_blurs_the_corners) {
  const int w = 64;
  const int h = 64;
  Bytes img(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = img.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const std::uint8_t v = ((x / 2) % 2) ? 255 : 0;
      p[0] = p[1] = p[2] = v;
      p[3] = 255;
    }
  }
  Raster r = raster_of(w, h, img);
  FilterParams params(FilterKind::IrisBlur, IrisBlurParams{32, 32, 0, 20, 12, 0.5, 6});
  apply_filter(r, params, fpool());
  const Bytes got = pixels_of(r);
  auto at = [&](const Bytes &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * w + x) * 4]; };
  for (int x = 28; x < 36; ++x) {
    CHECK_EQ(at(got, x, 32), at(img, x, 32));
  }
  CHECK(at(got, 2, 2) > 60 && at(got, 2, 2) < 200);
  CHECK(at(got, 32, 2) > 60 && at(got, 32, 2) < 200);
}

TEST(filter_field_blur_follows_the_pins) {
  const int w = 64;
  const int h = 32;
  Bytes img(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = img.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const std::uint8_t v = ((x / 2 + y / 2) % 2) ? 255 : 0;
      p[0] = p[1] = p[2] = v;
      p[3] = 255;
    }
  }
  Raster r = raster_of(w, h, img);
  FilterParams params(FilterKind::FieldBlur, FieldBlurParams{{{{4.5, 16.5, 0.0}}, {{59.5, 16.5, 6.0}}}, 6.0});
  apply_filter(r, params, fpool());
  const Bytes got = pixels_of(r);
  auto at = [&](const Bytes &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * w + x) * 4]; };
  CHECK_EQ(at(got, 4, 16), at(img, 4, 16));
  CHECK(at(got, 59, 16) > 60 && at(got, 59, 16) < 200);
}

TEST(filter_camera_raw_exposure_temperature_and_saturation) {
  Bytes img(static_cast<std::size_t>(4) * 4 * 4);
  for (std::size_t i = 0; i < img.size(); i += 4) {
    img[i] = 100;
    img[i + 1] = 120;
    img[i + 2] = 140;
    img[i + 3] = 255;
  }
  auto run = [&](std::array<double, 11> raw) {
    Raster r = raster_of(4, 4, img);
    FilterParams params(FilterKind::CameraRaw, CameraRawParams{raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6],
                                                               raw[7], raw[8], raw[9], raw[10]});
    apply_filter(r, params, fpool());
    return pixels_of(r);
  };
  const Bytes same = run({});
  CHECK(same == img);
  const Bytes brighter = run({0, 0, 1.0, 0, 0, 0, 0, 0, 0, 0, 0});
  CHECK(brighter[0] > 120 && brighter[1] > 140);
  const Bytes warmer = run({50, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
  CHECK(warmer[0] > img[0] && warmer[2] < img[2]);
  const Bytes grey = run({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -100});
  CHECK(std::abs(grey[0] - grey[2]) <= 1);
  CHECK_EQ(+grey[3], 255);
}

TEST(filter_smart_sharpen_and_reduce_noise) {
  const int w = 48;
  const int h = 16;
  Bytes edge(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = edge.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      p[0] = p[1] = p[2] = x < w / 2 ? 80 : 170;
      p[3] = 255;
    }
  }
  Raster r = raster_of(w, h, edge);
  FilterParams sharpen(FilterKind::SmartSharpen, SmartSharpenParams{1.5, 2.0, 0, 0, 0.0});
  apply_filter(r, sharpen, fpool());
  const Bytes sharp = pixels_of(r);
  auto at = [&](const Bytes &px, int x) { return +px[(static_cast<std::size_t>(8) * w + x) * 4]; };
  CHECK(at(sharp, w / 2 - 1) < 80);
  CHECK(at(sharp, w / 2) > 170);
  CHECK_EQ(at(sharp, 2), 80);
  std::mt19937 rng(5);
  Bytes noisy(static_cast<std::size_t>(w) * h * 4);
  double before = 0;
  for (std::size_t i = 0; i < noisy.size(); i += 4) {
    const int n = static_cast<int>(rng() % 31) - 15;
    noisy[i] = static_cast<std::uint8_t>(128 + n);
    noisy[i + 1] = static_cast<std::uint8_t>(128 - n);
    noisy[i + 2] = 128;
    noisy[i + 3] = 255;
    before += std::abs(n) * 2;
  }
  Raster rn = raster_of(w, h, noisy);
  FilterParams denoise(FilterKind::ReduceNoise, ReduceNoiseParams{8.0, 0, 100, 0});
  apply_filter(rn, denoise, fpool());
  const Bytes clean = pixels_of(rn);
  double after = 0;
  for (std::size_t i = 0; i < clean.size(); i += 4) {
    after += std::abs(clean[i] - 128) + std::abs(clean[i + 1] - 128);
  }
  CHECK(after < before * 0.5);
}

TEST(filter_color_halftone_and_oil_paint) {
  const int w = 96;
  const int h = 96;
  Bytes grey(static_cast<std::size_t>(w) * h * 4, 128);
  for (std::size_t i = 3; i < grey.size(); i += 4) {
    grey[i] = 255;
  }
  Raster r = raster_of(w, h, grey);
  FilterParams ht(FilterKind::ColorHalftone, ColorHalftoneParams{8, {108.0, 162.0, 90.0, 45.0}});
  apply_filter(r, ht, fpool());
  const Bytes dots = pixels_of(r);
  double sum = 0;
  int binary = 0;
  for (std::size_t i = 0; i < dots.size(); i += 4) {
    sum += dots[i];
    binary += dots[i] == 0 || dots[i] == 255 ? 1 : 0;
  }
  const double mean = sum / (w * h);
  CHECK(mean > 100 && mean < 160);
  CHECK(binary > w * h * 7 / 10);
  std::mt19937 rng(3);
  Bytes step(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = step.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const int base = x < w / 2 ? 50 : 200;
      const int v = std::clamp(base + static_cast<int>(rng() % 21) - 10, 0, 255);
      p[0] = p[1] = p[2] = static_cast<std::uint8_t>(v);
      p[3] = 255;
    }
  }
  Raster o = raster_of(w, h, step);
  FilterParams oil(FilterKind::OilPaint, OilPaintParams{4.0, 0.0, 0.0, 0.0});
  apply_filter(o, oil, fpool());
  const Bytes painted = pixels_of(o);
  auto at = [&](int x, int y) { return +painted[(static_cast<std::size_t>(y) * w + x) * 4]; };
  CHECK(std::abs(at(w / 2 - 2, 40) - 50) <= 12);
  CHECK(std::abs(at(w / 2 + 1, 40) - 200) <= 12);
  double var_before = 0;
  double var_after = 0;
  for (int y = 10; y < 80; ++y) {
    for (int x = 5; x < 30; ++x) {
      const double b = step[(static_cast<std::size_t>(y) * w + x) * 4] - 50.0;
      const double a = at(x, y) - 50.0;
      var_before += b * b;
      var_after += a * a;
    }
  }
  CHECK(var_after < var_before * 0.5);
}

TEST(filter_hdr_toning_compresses_and_keeps_detail) {
  const int w = 128;
  const int h = 64;
  Bytes img(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = img.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const int base = x < w / 2 ? 20 : 235;
      const int t = ((x / 2 + y / 2) % 2) * 8 - 4;
      p[0] = p[1] = p[2] = static_cast<std::uint8_t>(std::clamp(base + t, 0, 255));
      p[3] = 255;
    }
  }
  Raster r = raster_of(w, h, img);
  FilterParams hdr(FilterKind::HdrToning, HdrToningParams{16.0, 0.52, 2.0, 0.0, 50.0, 0.0, 0.0, 0.0, 0.0});
  apply_filter(r, hdr, fpool());
  const Bytes out = pixels_of(r);
  auto mean = [&](const Bytes &px, int x0, int x1) {
    double s = 0;
    int n = 0;
    for (int y = 8; y < h - 8; ++y) {
      for (int x = x0; x < x1; ++x) {
        s += px[(static_cast<std::size_t>(y) * w + x) * 4];
        ++n;
      }
    }
    return s / n;
  };
  CHECK(mean(out, 8, 40) > mean(img, 8, 40) + 15);
  CHECK(mean(out, 88, 120) < mean(img, 88, 120));
  auto spread = [&](const Bytes &px) {
    int lo = 255;
    int hi = 0;
    for (int x = 10; x < 30; ++x) {
      lo = std::min(lo, +px[(static_cast<std::size_t>(30) * w + x) * 4]);
      hi = std::max(hi, +px[(static_cast<std::size_t>(30) * w + x) * 4]);
    }
    return hi - lo;
  };
  CHECK(spread(out) >= spread(img));
}

TEST(filter_lens_correction_vignette_and_distortion) {
  const int w = 80;
  const int h = 60;
  Bytes grey(static_cast<std::size_t>(w) * h * 4, 160);
  for (std::size_t i = 3; i < grey.size(); i += 4) {
    grey[i] = 255;
  }
  Raster r = raster_of(w, h, grey);
  FilterParams v(FilterKind::LensCorrection, LensCorrectionParams{0.0, 0.0, 0.0, -100.0, 0.0, 100.0, 0.0});
  apply_filter(r, v, fpool());
  const Bytes vig = pixels_of(r);
  auto at = [&](const Bytes &px, int x, int y, int c) { return +px[(static_cast<std::size_t>(y) * w + x) * 4 + c]; };
  CHECK(std::abs(at(vig, 40, 30, 0) - 160) <= 2);
  CHECK(at(vig, 1, 1, 0) < 40);
  Raster d = raster_of(w, h, grey);
  FilterParams dist(FilterKind::LensCorrection, LensCorrectionParams{100.0, 0.0, 0.0, 0.0, 50.0, 100.0, 0.0});
  apply_filter(d, dist, fpool());
  const Bytes out = pixels_of(d);
  CHECK_EQ(at(out, 40, 30, 3), 255);
  CHECK(at(out, 0, 0, 3) < 255);
}

TEST(filter_gallery_effects) {
  const int w = 64;
  const int h = 32;
  Bytes split(static_cast<std::size_t>(w) * h * 4);
  Bytes ramp(split.size());
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = split.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      p[0] = p[1] = p[2] = x < w / 2 ? 0 : 255;
      p[3] = 255;
      std::uint8_t *q = ramp.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      q[0] = q[1] = q[2] = static_cast<std::uint8_t>(x * 4);
      q[3] = 255;
    }
  }
  auto at = [&](const Bytes &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * w + x) * 4]; };
  Raster g = raster_of(w, h, split);
  GalleryParams glow_art;
  glow_art.settings = gallery::GlowingEdges{2.0, 6.0, 1.0};
  FilterParams glow(FilterKind::GlowingEdges, glow_art);
  apply_filter(g, glow, fpool());
  const Bytes glowing = pixels_of(g);
  CHECK(at(glowing, 5, 16) < 10);
  CHECK(at(glowing, 58, 16) < 10);
  CHECK(at(glowing, w / 2, 16) > 150);
  Raster pe = raster_of(w, h, split);
  GalleryParams poster_art;
  poster_art.settings = gallery::PosterEdges{2.0, 8.0, 2.0};
  FilterParams poster(FilterKind::PosterEdges, poster_art);
  apply_filter(pe, poster, fpool());
  const Bytes edged = pixels_of(pe);
  CHECK(at(edged, w / 2, 16) < 100);
  CHECK(at(edged, 58, 16) == 255);
  Raster c = raster_of(w, h, ramp);
  GalleryParams cut_art;
  cut_art.settings = gallery::Cutout{4.0, 0.0, 3.0};
  FilterParams cut(FilterKind::Cutout, cut_art);
  apply_filter(c, cut, fpool());
  const Bytes cutout = pixels_of(c);
  std::set<int> values;
  for (int x = 0; x < w; ++x) {
    values.insert(at(cutout, x, 16));
  }
  CHECK(values.size() <= 4);
}

TEST(filter_gallery_photocopy_grain_ink) {
  const int w = 64;
  const int h = 32;
  Bytes split(static_cast<std::size_t>(w) * h * 4);
  Bytes grey(split.size());
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = split.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      p[0] = p[1] = p[2] = x < w / 2 ? 0 : 255;
      p[3] = 255;
      std::uint8_t *q = grey.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      q[0] = q[1] = q[2] = 128;
      q[3] = 255;
    }
  }
  auto at = [&](const Bytes &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * w + x) * 4]; };
  Raster pc = raster_of(w, h, split);
  GalleryParams photo_art;
  photo_art.settings = gallery::Photocopy{7.0, 8.0};
  FilterParams photo(FilterKind::Photocopy, photo_art);
  apply_filter(pc, photo, fpool());
  const Bytes copy = pixels_of(pc);
  CHECK(at(copy, 3, 16) > 240);
  CHECK(at(copy, w / 2 - 2, 16) < 120);
  Raster gr = raster_of(w, h, grey);
  GalleryParams grain_art;
  grain_art.settings = gallery::Grain{60.0, 0.0};
  FilterParams grain(FilterKind::Grain, grain_art);
  apply_filter(gr, grain, fpool());
  const Bytes grained = pixels_of(gr);
  std::set<int> values;
  double sum = 0;
  for (int x = 0; x < w; ++x) {
    values.insert(at(grained, x, 10));
    sum += at(grained, x, 10);
  }
  CHECK(values.size() > 10);
  CHECK(std::abs(sum / w - 128) < 6);
  Raster io = raster_of(w, h, split);
  GalleryParams ink_art;
  ink_art.settings = gallery::InkOutlines{4.0, 40.0, 0.0};
  FilterParams ink(FilterKind::InkOutlines, ink_art);
  apply_filter(io, ink, fpool());
  const Bytes inked = pixels_of(io);
  CHECK(at(inked, w / 2, 16) < 60);
  CHECK(at(inked, 58, 16) == 255);
}

TEST(filter_radial_blur_spins_and_zooms_around_the_center) {
  const int s = 64;
  const float pi = 3.14159265358979323846f;
  Bytes rings(static_cast<std::size_t>(s) * s * 4);
  Bytes sectors(rings.size());
  for (int y = 0; y < s; ++y) {
    for (int x = 0; x < s; ++x) {
      const float dx = x + 0.5f - 32.0f;
      const float dy = y + 0.5f - 32.0f;
      const std::size_t i = (static_cast<std::size_t>(y) * s + x) * 4;
      rings[i] = rings[i + 1] = rings[i + 2] = static_cast<int>(std::hypot(dx, dy) / 4.0f) % 2 ? 255 : 0;
      const int sector = static_cast<int>(std::floor((std::atan2(dy, dx) + pi) / (pi / 4.0f)));
      sectors[i] = sectors[i + 1] = sectors[i + 2] = sector % 2 ? 255 : 0;
      rings[i + 3] = sectors[i + 3] = 255;
    }
  }
  auto run = [&](const Bytes &src, const char *method, double amount) {
    Raster r = raster_of(s, s, src);
    FilterParams p(FilterKind::RadialBlur, RadialBlurParams{amount, std::string(method) == "zoom", 2, 0.5, 0.5});
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto at = [&](const Bytes &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * s + x) * 4]; };
  const Bytes spun_rings = run(rings, "spin", 40);
  const Bytes zoomed_sectors = run(sectors, "zoom", 60);
  int worst_spin = 0;
  int worst_zoom = 0;
  for (int y = 0; y < s; ++y) {
    for (int x = 0; x < s; ++x) {
      const float dx = x + 0.5f - 32.0f;
      const float dy = y + 0.5f - 32.0f;
      const float r = std::hypot(dx, dy);
      const float ring = std::fmod(r, 4.0f);
      if (r < 30.0f && ring > 1.5f && ring < 2.5f) {
        worst_spin = std::max(worst_spin, std::abs(at(spun_rings, x, y) - at(rings, x, y)));
      }
      const float a = std::atan2(dy, dx) + pi;
      const float edge = std::fmod(a, pi / 4.0f);
      if (r > 6.0f && std::min(edge, pi / 4.0f - edge) * r * 0.5f > 1.5f) {
        worst_zoom = std::max(worst_zoom, std::abs(at(zoomed_sectors, x, y) - at(sectors, x, y)));
      }
    }
  }
  CHECK(worst_spin <= 3);
  CHECK(worst_zoom <= 3);
  const int spun = at(run(sectors, "spin", 30), 59, 32);
  CHECK(spun > 60 && spun < 200);
  const int zoomed = at(run(rings, "zoom", 100), 42, 32);
  CHECK(zoomed > 60 && zoomed < 200);
  CHECK_EQ(at(run(sectors, "spin", 100), 32, 32), at(sectors, 32, 32));
}

TEST(filter_facet_fragment_mezzotint) {
  const int s = 32;
  Bytes dot(static_cast<std::size_t>(s) * s * 4, 0);
  Bytes step(dot.size());
  Bytes grey(dot.size());
  for (std::size_t i = 0; i < dot.size(); i += 4) {
    const int x = static_cast<int>((i / 4) % s);
    step[i] = step[i + 1] = step[i + 2] = x < 16 ? 30 : 220;
    grey[i] = grey[i + 1] = grey[i + 2] = 128;
    dot[i + 3] = step[i + 3] = grey[i + 3] = 255;
  }
  const std::size_t centre = (16 * s + 16) * 4;
  dot[centre] = dot[centre + 1] = dot[centre + 2] = 255;
  auto run = [&](const Bytes &src, FilterKind kind, int type) {
    Raster r = raster_of(s, s, src);
    const FilterParams p =
        kind == FilterKind::Mezzotint ? FilterParams(kind, MezzotintParams{type, 7u}) : FilterParams(kind, {});
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto at = [&](const Bytes &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * s + x) * 4]; };
  const Bytes fragment = run(dot, FilterKind::Fragment, 0);
  CHECK_EQ(at(fragment, 12, 12), 64);
  CHECK_EQ(at(fragment, 20, 12), 64);
  CHECK_EQ(at(fragment, 20, 20), 64);
  CHECK_EQ(at(fragment, 16, 16), 0);
  const Bytes facet = run(step, FilterKind::Facet, 0);
  for (int x = 0; x < s; ++x) {
    CHECK_EQ(at(facet, x, 10), x < 16 ? 30 : 220);
  }
  for (int type = 0; type < 10; ++type) {
    const Bytes m = run(grey, FilterKind::Mezzotint, type);
    int white = 0;
    for (std::size_t i = 0; i < m.size(); i += 4) {
      CHECK(m[i] == 0 || m[i] == 255);
      white += m[i] == 255;
    }
    CHECK(std::abs(white - s * s / 2) < s * s / 6);
  }
  const Bytes lines = run(grey, FilterKind::Mezzotint, 6);
  int changes = 0;
  for (int x = 1; x < s; ++x) {
    changes += at(lines, x, 5) != at(lines, x - 1, 5);
  }
  CHECK(changes <= 4);
}

TEST(filter_smart_blur_smooths_inside_and_keeps_edges) {
  const int s = 32;
  Bytes step(static_cast<std::size_t>(s) * s * 4);
  for (int y = 0; y < s; ++y) {
    for (int x = 0; x < s; ++x) {
      const std::size_t i = (static_cast<std::size_t>(y) * s + x) * 4;
      const int noise = ((x * 7 + y * 13) % 5 - 2) * 5;
      step[i] = step[i + 1] = step[i + 2] = static_cast<std::uint8_t>((x < 16 ? 40 : 200) + noise);
      step[i + 3] = 255;
    }
  }
  auto run = [&](double quality, double mode) {
    Raster r = raster_of(s, s, step);
    FilterParams p(FilterKind::SmartBlur,
                   SmartBlurParams{3.0, 25.0, static_cast<int>(quality), static_cast<int>(mode)});
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto at = [&](const Bytes &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * s + x) * 4]; };
  auto spread = [&](const Bytes &px, int x0, int x1) {
    int lo = 255;
    int hi = 0;
    for (int y = 4; y < 28; ++y) {
      for (int x = x0; x < x1; ++x) {
        lo = std::min(lo, at(px, x, y));
        hi = std::max(hi, at(px, x, y));
      }
    }
    return hi - lo;
  };
  for (double quality : {0.0, 1.0, 2.0}) {
    const Bytes normal = run(quality, 0.0);
    CHECK(spread(normal, 2, 15) < spread(step, 2, 15));
    CHECK(spread(normal, 17, 30) < spread(step, 17, 30));
    CHECK(at(normal, 15, 16) < 60);
    CHECK(at(normal, 16, 16) > 180);
  }
  const Bytes edges = run(2.0, 1.0);
  for (int x = 0; x < s; ++x) {
    CHECK_EQ(at(edges, x, 16), x == 15 || x == 16 ? 255 : 0);
  }
  const Bytes overlay = run(2.0, 2.0);
  CHECK_EQ(at(overlay, 15, 16), 255);
  CHECK_EQ(at(overlay, 8, 16), at(run(2.0, 0.0), 8, 16));
}

TEST(filter_gallery_glass_ocean_ripple_diffuse_glow) {
  const int s = 64;
  Bytes stripes(static_cast<std::size_t>(s) * s * 4);
  for (int y = 0; y < s; ++y) {
    for (int x = 0; x < s; ++x) {
      const std::size_t i = (static_cast<std::size_t>(y) * s + x) * 4;
      const std::uint8_t v = x < 32 ? (x / 4 % 2 ? 230 : 20) : (y < 32 ? 40 : 250);
      stripes[i] = stripes[i + 1] = stripes[i + 2] = v;
      stripes[i + 3] = 255;
    }
  }
  auto run = [&](FilterKind kind, GallerySettings art) {
    Raster r = raster_of(s, s, stripes);
    GalleryParams art_args;
    art_args.settings = art;
    FilterParams p(kind, art_args);
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto at = [&](const Bytes &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * s + x) * 4]; };
  CHECK(run(FilterKind::Glass, gallery::Glass{0, 3, 100}) == stripes);
  CHECK(run(FilterKind::OceanRipple, gallery::OceanRipple{9, 0}) == stripes);
  for (const auto &[kind, art] : {std::pair{FilterKind::Glass, GallerySettings{gallery::Glass{10, 3, 100}}},
                                  std::pair{FilterKind::OceanRipple, GallerySettings{gallery::OceanRipple{9, 12}}}}) {
    const Bytes moved = run(kind, art);
    int changed = 0;
    for (int y = 0; y < s; ++y) {
      for (int x = 0; x < 32; ++x) {
        changed += at(moved, x, y) != at(stripes, x, y);
        if (x < 20) {
          CHECK(at(moved, x, y) >= 20 && at(moved, x, y) <= 230);
        }
      }
    }
    CHECK(changed > 200);
    CHECK_EQ(at(moved, 48, 8), 40);
    CHECK_EQ(at(moved, 48, 56), 250);
  }
  CHECK(run(FilterKind::DiffuseGlow, gallery::DiffuseGlow{6, 0, 15}) == stripes);
  const Bytes glow = run(FilterKind::DiffuseGlow, gallery::DiffuseGlow{0, 20, 10});
  CHECK_EQ(at(glow, 48, 8), 40);
  CHECK(at(glow, 2, 10) == 20);
  CHECK(at(glow, 48, 56) > 250 || at(glow, 48, 56) == 255);
  CHECK(at(glow, 5, 10) > 230);
}

TEST(focus_area_selects_the_sharp_half) {
  const int w = 160;
  const int h = 80;
  std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = rgba.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const int v = x < w / 2 ? ((x / 2 + y / 2) % 2 ? 220 : 30) : 60 + (x - w / 2) + y / 4;
      p[0] = p[1] = p[2] = static_cast<std::uint8_t>(v);
      p[3] = 255;
    }
  }
  for (const bool soften : {true, false}) {
    FocusAreaSpec spec;
    spec.soften = soften;
    const std::vector<std::uint8_t> mask = focus_area_mask(rgba.data(), w, h, spec, fpool());
    auto at = [&](int x, int y) { return +mask[static_cast<std::size_t>(y) * w + x]; };
    CHECK(at(30, 40) > 200);
    CHECK(at(130, 40) < 40);
    if (!soften) {
      CHECK(at(30, 40) == 255 && at(130, 40) == 0);
    }
  }
  FocusAreaSpec none;
  none.range = 0.0;
  const std::vector<std::uint8_t> strict = focus_area_mask(rgba.data(), w, h, none, fpool());
  CHECK(strict[static_cast<std::size_t>(40) * w + 130] == 0);
}

TEST(filter_color_lookup_interpolates_the_table) {
  const int s = 16;
  Bytes ramp(static_cast<std::size_t>(s) * s * 4);
  for (std::size_t i = 0; i < ramp.size(); i += 4) {
    const int k = static_cast<int>(i / 4);
    ramp[i] = static_cast<std::uint8_t>(k % 256);
    ramp[i + 1] = static_cast<std::uint8_t>((k * 7) % 256);
    ramp[i + 2] = static_cast<std::uint8_t>((k * 13) % 256);
    ramp[i + 3] = 255;
  }
  auto table = [](int n, auto fn) {
    std::vector<float> t;
    for (int b = 0; b < n; ++b) {
      for (int g = 0; g < n; ++g) {
        for (int r = 0; r < n; ++r) {
          const float v[3] = {r / float(n - 1), g / float(n - 1), b / float(n - 1)};
          for (int c = 0; c < 3; ++c) {
            t.push_back(fn(v[c]));
          }
        }
      }
    }
    return t;
  };
  auto run = [&](int n, std::vector<float> lut, std::array<float, 6> domain) {
    Raster r = raster_of(s, s, ramp);
    FilterParams p(FilterKind::ColorLookup, ColorLookupParams{n, std::move(lut), domain});
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  const std::array<float, 6> unit{0, 0, 0, 1, 1, 1};
  for (int n : {2, 17}) {
    const Bytes same = run(n, table(n, [](float v) { return v; }), unit);
    int worst = 0;
    for (std::size_t i = 0; i < same.size(); ++i) {
      worst = std::max(worst, std::abs(int(same[i]) - int(ramp[i])));
    }
    CHECK(worst <= 1);
  }
  const Bytes inverted = run(9, table(9, [](float v) { return 1.0f - v; }), unit);
  int worst = 0;
  for (std::size_t i = 0; i < inverted.size(); i += 4) {
    for (int c = 0; c < 3; ++c) {
      worst = std::max(worst, std::abs(int(inverted[i + c]) - (255 - int(ramp[i + c]))));
    }
    CHECK_EQ(int(inverted[i + 3]), 255);
  }
  CHECK(worst <= 1);
  const Bytes halved = run(2, table(2, [](float v) { return v; }), {0, 0, 0, 2, 2, 2});
  CHECK(std::abs(int(halved[200 * 4]) - int(ramp[200 * 4]) / 2) <= 1);
}

TEST(filter_gallery_sketch_uses_foreground_and_background) {
  const int s = 48;
  Bytes split(static_cast<std::size_t>(s) * s * 4);
  Bytes flat(split.size());
  for (std::size_t i = 0; i < split.size(); i += 4) {
    const int x = static_cast<int>((i / 4) % s);
    split[i] = split[i + 1] = split[i + 2] = x < s / 2 ? 30 : 225;
    flat[i] = flat[i + 1] = flat[i + 2] = 128;
    split[i + 3] = flat[i + 3] = 255;
  }
  auto run = [&](const Bytes &src, FilterKind kind, GallerySettings art) {
    Raster r = raster_of(s, s, src);
    GalleryParams art_args;
    art_args.settings = art;
    art_args.foreground = {200, 0, 0};
    art_args.background = {0, 0, 200};
    FilterParams p(kind, art_args);
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto rgb = [&](const Bytes &px, int x, int y) {
    const std::size_t i = (static_cast<std::size_t>(y) * s + x) * 4;
    return std::array<int, 3>{px[i], px[i + 1], px[i + 2]};
  };
  for (const auto &[kind, art] : {std::pair{FilterKind::Stamp, GallerySettings{gallery::Stamp{25, 5}}},
                                  std::pair{FilterKind::TornEdges, GallerySettings{gallery::TornEdges{25, 11, 17}}}}) {
    const Bytes out = run(split, kind, art);
    CHECK((rgb(out, 4, 20) == std::array<int, 3>{200, 0, 0}));
    CHECK((rgb(out, 43, 20) == std::array<int, 3>{0, 0, 200}));
  }
  for (const auto &[kind, art] :
       {std::pair{FilterKind::Stamp, GallerySettings{gallery::Stamp{25, 5}}},
        std::pair{FilterKind::TornEdges, GallerySettings{gallery::TornEdges{25, 11, 17}}},
        std::pair{FilterKind::Reticulation, GallerySettings{gallery::Reticulation{30, 40, 5}}}}) {
    const Bytes out = run(split, kind, art);
    for (int y = 0; y < s; y += 5) {
      for (int x = 0; x < s; ++x) {
        const auto c = rgb(out, x, y);
        CHECK(c[1] == 0 && std::abs(c[0] + c[2] - 200) <= 2);
      }
    }
  }
  const Bytes even = run(flat, FilterKind::Reticulation, gallery::Reticulation{0, 40, 5});
  CHECK(rgb(even, 3, 3) == rgb(even, 40, 30));
  const Bytes paper = run(split, FilterKind::NotePaper, gallery::NotePaper{25, 0, 11});
  CHECK((rgb(paper, 4, 20) == std::array<int, 3>{200, 0, 0}));
  CHECK((rgb(paper, 43, 20) == std::array<int, 3>{0, 0, 200}));
  CHECK(rgb(paper, s / 2, 20) != rgb(paper, s / 2 + 6, 20));
}

TEST(filter_gallery_artistic_film_grain_dry_brush_plastic_wrap_watercolor) {
  const int s = 50;
  Bytes split(static_cast<std::size_t>(s) * s * 4);
  for (std::size_t i = 0; i < split.size(); i += 4) {
    const int x = static_cast<int>((i / 4) % s);
    const int y = static_cast<int>((i / 4) / s);
    split[i] = static_cast<std::uint8_t>(x < s / 2 ? 40 + y : 200);
    split[i + 1] = static_cast<std::uint8_t>(x < s / 2 ? 90 : 150 + y);
    split[i + 2] = static_cast<std::uint8_t>(x < s / 2 ? 140 : 60);
    split[i + 3] = 255;
  }
  auto run = [&](FilterKind kind, GallerySettings art) {
    Raster r = raster_of(s, s, split);
    GalleryParams art_args;
    art_args.settings = art;
    FilterParams p(kind, art_args);
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto at = [&](const Bytes &px, int x, int y, int c) { return +px[(static_cast<std::size_t>(y) * s + x) * 4 + c]; };
  CHECK(run(FilterKind::FilmGrain, gallery::FilmGrain{0, 0, 10}) == split);
  const Bytes grain = run(FilterKind::FilmGrain, gallery::FilmGrain{20, 0, 10});
  std::set<int> values;
  for (int x = 0; x < 20; ++x) {
    values.insert(at(grain, x, 10, 0));
  }
  CHECK(values.size() > 5);
  const Bytes dry = run(FilterKind::DryBrush, gallery::DryBrush{2, 0, 1});
  std::set<int> levels;
  for (std::size_t i = 0; i < dry.size(); i += 4) {
    levels.insert(dry[i]);
  }
  CHECK(levels.size() <= 4);
  const Bytes wrap = run(FilterKind::PlasticWrap, gallery::PlasticWrap{20, 15, 2});
  CHECK(at(wrap, s / 2, 20, 0) > at(split, s / 2, 20, 0) + 20);
  CHECK(std::abs(at(wrap, 6, 20, 2) - at(split, 6, 20, 2)) <= 2);
  const Bytes water = run(FilterKind::Watercolor, gallery::Watercolor{9, 10, 1});
  CHECK(at(water, s / 2 - 1, 20, 2) < at(water, 6, 20, 2) - 20);
}

TEST(filter_gallery_brush_strokes_accented_dark_spatter_crosshatch) {
  const int s = 50;
  Bytes split(static_cast<std::size_t>(s) * s * 4);
  Bytes flat(split.size());
  for (std::size_t i = 0; i < split.size(); i += 4) {
    const int x = static_cast<int>((i / 4) % s);
    split[i] = split[i + 1] = split[i + 2] = x < s / 2 ? 60 : 190;
    flat[i] = flat[i + 1] = flat[i + 2] = 120;
    split[i + 3] = flat[i + 3] = 255;
  }
  auto run = [&](const Bytes &src, FilterKind kind, GallerySettings art) {
    Raster r = raster_of(s, s, src);
    GalleryParams art_args;
    art_args.settings = art;
    FilterParams p(kind, art_args);
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto at = [&](const Bytes &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * s + x) * 4]; };
  const Bytes bright = run(split, FilterKind::AccentedEdges, gallery::AccentedEdges{2, 50, 1});
  const Bytes dark = run(split, FilterKind::AccentedEdges, gallery::AccentedEdges{2, 0, 1});
  CHECK(at(bright, s / 2, 20) > at(dark, s / 2, 20) + 60);
  CHECK(std::abs(at(bright, 5, 20) - 60) <= 2);
  const Bytes strokes = run(split, FilterKind::DarkStrokes, gallery::DarkStrokes{5, 10, 10});
  CHECK(at(strokes, 5, 20) < 20);
  CHECK(at(strokes, 45, 20) > 230);
  CHECK(run(flat, FilterKind::Spatter, gallery::Spatter{0, 5}) == flat);
  const Bytes spatter = run(split, FilterKind::Spatter, gallery::Spatter{6, 1});
  int crossed = 0;
  for (int y = 0; y < s; ++y) {
    crossed += at(spatter, s / 2 + 2, y) < 100;
  }
  CHECK(crossed > 3);
  CHECK(at(spatter, 5, 20) == 60 && at(spatter, 45, 20) == 190);
  CHECK(run(flat, FilterKind::Crosshatch, gallery::Crosshatch{9, 0, 1}) == flat);
  const Bytes hatch = run(flat, FilterKind::Crosshatch, gallery::Crosshatch{9, 20, 3});
  std::set<int> values;
  for (int x = 0; x < s; ++x) {
    values.insert(at(hatch, x, 25));
  }
  CHECK(values.size() > 4);
}

TEST(filter_gallery_texture_stained_glass_craquelure_tiles_patchwork) {
  const int s = 60;
  Bytes flat(static_cast<std::size_t>(s) * s * 4);
  Bytes ramp(flat.size());
  for (std::size_t i = 0; i < flat.size(); i += 4) {
    const int x = static_cast<int>((i / 4) % s);
    flat[i] = flat[i + 1] = flat[i + 2] = 128;
    ramp[i] = ramp[i + 1] = ramp[i + 2] = static_cast<std::uint8_t>(40 + x * 3);
    flat[i + 3] = ramp[i + 3] = 255;
  }
  auto run = [&](const Bytes &src, FilterKind kind, GallerySettings art) {
    Raster r = raster_of(s, s, src);
    GalleryParams art_args;
    art_args.settings = art;
    FilterParams p(kind, art_args);
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto at = [&](const Bytes &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * s + x) * 4]; };
  const Bytes glass = run(flat, FilterKind::StainedGlass, gallery::StainedGlass{10, 2, 0});
  int lead = 0;
  for (std::size_t i = 0; i < glass.size(); i += 4) {
    CHECK(glass[i] == 0 || glass[i] == 128);
    lead += glass[i] == 0;
  }
  CHECK(lead > 30 && lead < s * s / 3);
  const Bytes lit = run(flat, FilterKind::StainedGlass, gallery::StainedGlass{10, 2, 10});
  int brighter = 0;
  for (std::size_t i = 0; i < lit.size(); i += 4) {
    brighter += lit[i] > 140;
  }
  CHECK(brighter > 100);
  CHECK(run(flat, FilterKind::Craquelure, gallery::Craquelure{15, 0, 5}) == flat);
  const Bytes cracked = run(flat, FilterKind::Craquelure, gallery::Craquelure{15, 10, 5});
  int dark = 0;
  for (std::size_t i = 0; i < cracked.size(); i += 4) {
    dark += cracked[i] < 60;
  }
  CHECK(dark > 50);
  const Bytes tiles = run(ramp, FilterKind::MosaicTiles, gallery::MosaicTiles{12, 3, 9});
  CHECK(std::abs(at(tiles, 13, 30) - static_cast<int>(std::lround(255.0 * ((40 + 13 * 3) / 255.0 * 0.5 + 0.54)))) <= 1);
  const Bytes patch = run(ramp, FilterKind::Patchwork, gallery::Patchwork{4, 8});
  CHECK_EQ(at(patch, 2, 3), at(patch, 5, 3));
  CHECK_EQ(at(patch, 2, 3), at(patch, 2, 5));
}

TEST(filter_gallery_sketch_charcoal_chalk_bas_relief_chrome) {
  const int s = 50;
  Bytes split(static_cast<std::size_t>(s) * s * 4);
  Bytes flat(split.size());
  for (std::size_t i = 0; i < split.size(); i += 4) {
    const int x = static_cast<int>((i / 4) % s);
    split[i] = split[i + 1] = split[i + 2] = x < s / 2 ? 30 : 225;
    flat[i] = flat[i + 1] = flat[i + 2] = 128;
    split[i + 3] = flat[i + 3] = 255;
  }
  auto run = [&](const Bytes &src, FilterKind kind, GallerySettings art) {
    Raster r = raster_of(s, s, src);
    GalleryParams art_args;
    art_args.settings = art;
    art_args.foreground = {200, 0, 0};
    art_args.background = {0, 0, 200};
    FilterParams p(kind, art_args);
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto rgb = [&](const Bytes &px, int x, int y) {
    const std::size_t i = (static_cast<std::size_t>(y) * s + x) * 4;
    return std::array<int, 3>{px[i], px[i + 1], px[i + 2]};
  };
  const Bytes charcoal = run(split, FilterKind::Charcoal, gallery::Charcoal{1, 5, 50});
  CHECK((rgb(charcoal, 5, 20) == std::array<int, 3>{200, 0, 0}));
  CHECK((rgb(charcoal, 44, 20) == std::array<int, 3>{0, 0, 200}));
  const auto mid = rgb(run(flat, FilterKind::ChalkCharcoal, gallery::ChalkCharcoal{6, 6, 1}), 20, 20);
  CHECK(std::abs(mid[0] - 100) <= 1 && std::abs(mid[2] - 100) <= 1);
  const Bytes chalk = run(split, FilterKind::ChalkCharcoal, gallery::ChalkCharcoal{6, 6, 1});
  CHECK(rgb(chalk, 5, 20)[0] > 100);
  CHECK(rgb(chalk, 44, 20)[2] > 100);
  const Bytes relief = run(split, FilterKind::BasRelief, gallery::BasRelief{13, 3, 3});
  CHECK(std::abs(rgb(relief, 5, 20)[0] - 100) <= 1);
  CHECK(std::abs(rgb(relief, s / 2, 20)[0] - 100) > 30);
  const Bytes chrome = run(flat, FilterKind::Chrome, gallery::Chrome{4, 7});
  CHECK(rgb(chrome, 3, 3) == rgb(chrome, 40, 30));
  const auto c = rgb(run(split, FilterKind::Chrome, gallery::Chrome{4, 7}), 10, 10);
  CHECK(c[0] == c[1] && c[1] == c[2]);
}

TEST(filter_gallery_artistic_paint_daubs_palette_knife_sponge_neon_glow) {
  const int s = 50;
  Bytes split(static_cast<std::size_t>(s) * s * 4);
  Bytes flat(split.size());
  Bytes ramp(split.size());
  for (std::size_t i = 0; i < split.size(); i += 4) {
    const int x = static_cast<int>((i / 4) % s);
    split[i] = split[i + 1] = split[i + 2] = x < s / 2 ? 60 : 190;
    flat[i] = flat[i + 1] = flat[i + 2] = 128;
    ramp[i] = ramp[i + 1] = ramp[i + 2] = static_cast<std::uint8_t>(x * 5);
    split[i + 3] = flat[i + 3] = ramp[i + 3] = 255;
  }
  auto run = [&](const Bytes &src, FilterKind kind, GallerySettings art) {
    Raster r = raster_of(s, s, src);
    GalleryParams art_args;
    art_args.settings = art;
    art_args.foreground = {255, 0, 0};
    FilterParams p(kind, art_args);
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto at = [&](const Bytes &px, int x, int y, int c) { return +px[(static_cast<std::size_t>(y) * s + x) * 4 + c]; };
  CHECK(run(flat, FilterKind::PaintDaubs, gallery::PaintDaubs{8, 40, 0}) == flat);
  CHECK(at(run(split, FilterKind::PaintDaubs, gallery::PaintDaubs{8, 40, 0}), s / 2 - 1, 20, 0) < 50);
  const Bytes knife = run(ramp, FilterKind::PaletteKnife, gallery::PaletteKnife{25, 3, 0});
  std::set<int> levels;
  for (std::size_t i = 0; i < knife.size(); i += 4) {
    levels.insert(knife[i]);
  }
  CHECK(levels.size() <= 12);
  CHECK(run(flat, FilterKind::Sponge, gallery::Sponge{2, 0, 5}) == flat);
  const Bytes sponge = run(flat, FilterKind::Sponge, gallery::Sponge{2, 25, 5});
  int pits = 0;
  for (std::size_t i = 0; i < sponge.size(); i += 4) {
    pits += sponge[i] < 110;
  }
  CHECK(pits > 50);
  const Bytes neon = run(split, FilterKind::NeonGlow, gallery::NeonGlow{5, 15});
  CHECK(std::abs(at(neon, 5, 20, 0) - static_cast<int>(std::lround(60 * 0.35))) <= 1);
  CHECK(at(neon, s / 2, 20, 0) > at(neon, 45, 20, 0) + 50);
  CHECK(at(neon, s / 2, 20, 1) == at(neon, s / 2, 20, 2));
}

TEST(filter_gallery_sketch_graphic_pen_halftone_plaster_water_paper) {
  const int s = 50;
  Bytes split(static_cast<std::size_t>(s) * s * 4);
  Bytes white(split.size());
  Bytes black(split.size());
  Bytes flat(split.size());
  for (std::size_t i = 0; i < split.size(); i += 4) {
    const int x = static_cast<int>((i / 4) % s);
    split[i] = split[i + 1] = split[i + 2] = x < s / 2 ? 30 : 225;
    white[i] = white[i + 1] = white[i + 2] = 255;
    flat[i] = flat[i + 1] = flat[i + 2] = 128;
    split[i + 3] = white[i + 3] = black[i + 3] = flat[i + 3] = 255;
  }
  auto run = [&](const Bytes &src, FilterKind kind, GallerySettings art) {
    Raster r = raster_of(s, s, src);
    GalleryParams art_args;
    art_args.settings = art;
    art_args.foreground = {200, 0, 0};
    art_args.background = {0, 0, 200};
    FilterParams p(kind, art_args);
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto count_fg = [&](const Bytes &px, int x0, int x1) {
    int n = 0;
    for (int y = 0; y < s; ++y) {
      for (int x = x0; x < x1; ++x) {
        n += px[(static_cast<std::size_t>(y) * s + x) * 4] == 200;
      }
    }
    return n;
  };
  const Bytes pen = run(split, FilterKind::GraphicPen, gallery::GraphicPen{15, 50, 0});
  for (std::size_t i = 0; i < pen.size(); i += 4) {
    CHECK((pen[i] == 200 && pen[i + 2] == 0) || (pen[i] == 0 && pen[i + 2] == 200));
  }
  CHECK(count_fg(pen, 0, 20) > 900);
  CHECK(count_fg(pen, 30, 50) < 100);
  CHECK_EQ(count_fg(run(white, FilterKind::HalftonePattern, gallery::HalftonePattern{3, 5, 0}), 0, s), 0);
  CHECK(count_fg(run(black, FilterKind::HalftonePattern, gallery::HalftonePattern{3, 5, 0}), 0, s) > s * s / 2);
  const Bytes plaster = run(split, FilterKind::Plaster, gallery::Plaster{20, 2, 0});
  for (std::size_t i = 0; i < plaster.size(); i += 16) {
    CHECK(plaster[i + 1] == 0 && std::abs(plaster[i] + plaster[i + 2] - 200) <= 2);
  }
  const Bytes water = run(flat, FilterKind::WaterPaper, gallery::WaterPaper{15, 50, 80});
  for (std::size_t i = 0; i < water.size(); i += 4) {
    CHECK(std::abs(int(water[i]) - 128) <= 1);
  }
}

TEST(filter_gallery_conte_angled_sprayed_sumi_e) {
  const int s = 50;
  Bytes split(static_cast<std::size_t>(s) * s * 4);
  Bytes flat(split.size());
  for (std::size_t i = 0; i < split.size(); i += 4) {
    const int x = static_cast<int>((i / 4) % s);
    split[i] = split[i + 1] = split[i + 2] = x < s / 2 ? 40 : 215;
    flat[i] = flat[i + 1] = flat[i + 2] = 128;
    split[i + 3] = flat[i + 3] = 255;
  }
  auto run = [&](const Bytes &src, FilterKind kind, GallerySettings art) {
    Raster r = raster_of(s, s, src);
    GalleryParams art_args;
    art_args.settings = art;
    art_args.foreground = {200, 0, 0};
    art_args.background = {0, 0, 200};
    FilterParams p(kind, art_args);
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto at = [&](const Bytes &px, int x, int y, int c) { return +px[(static_cast<std::size_t>(y) * s + x) * 4 + c]; };
  const Bytes conte = run(split, FilterKind::ConteCrayon, gallery::ConteCrayon{15, 15});
  for (std::size_t i = 0; i < conte.size(); i += 12) {
    CHECK(conte[i + 1] == 0 && std::abs(conte[i] + conte[i + 2] - 200) <= 2);
  }
  CHECK(at(conte, 7, 21, 0) > 150);
  CHECK(at(conte, 43, 21, 2) > 150);
  CHECK(run(flat, FilterKind::AngledStrokes, gallery::AngledStrokes{50, 15, 0}) == flat);
  CHECK(run(flat, FilterKind::SprayedStrokes, gallery::SprayedStrokes{12, 7, 0}) == flat);
  CHECK(run(flat, FilterKind::SumiE, gallery::SumiE{10, 0, 0}) == flat);
  const Bytes sprayed = run(split, FilterKind::SprayedStrokes, gallery::SprayedStrokes{0, 6, 0});
  int crossed = 0;
  for (int y = 0; y < s; ++y) {
    crossed += at(sprayed, s / 2 + 2, y, 0) < 100;
  }
  CHECK(crossed > 3);
  CHECK(at(run(split, FilterKind::SumiE, gallery::SumiE{3, 0, 40}), 5, 20, 0) < 10);
}

TEST(filter_gallery_pencil_fresco_pastels_smudge_underpainting_texturizer) {
  const int s = 50;
  Bytes split(static_cast<std::size_t>(s) * s * 4);
  Bytes flat(split.size());
  for (std::size_t i = 0; i < split.size(); i += 4) {
    const int x = static_cast<int>((i / 4) % s);
    split[i] = split[i + 1] = split[i + 2] = x < s / 2 ? 40 : 215;
    flat[i] = flat[i + 1] = flat[i + 2] = 128;
    split[i + 3] = flat[i + 3] = 255;
  }
  auto run = [&](const Bytes &src, FilterKind kind, GallerySettings art) {
    Raster r = raster_of(s, s, src);
    GalleryParams art_args;
    art_args.settings = art;
    art_args.background = {0, 0, 200};
    FilterParams p(kind, art_args);
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  const Bytes pencil = run(split, FilterKind::ColoredPencil, gallery::ColoredPencil{4, 8, 50});
  int dark_strokes = 0;
  int light_strokes = 0;
  for (std::size_t i = 0; i < pencil.size(); i += 4) {
    const bool paper = pencil[i] == 0 && pencil[i + 1] == 0 && pencil[i + 2] == 200;
    CHECK(paper || pencil[i] == pencil[i + 2]);
    const int x = static_cast<int>((i / 4) % s);
    (x < s / 2 - 3 ? dark_strokes : x > s / 2 + 3 ? light_strokes : dark_strokes) += paper ? 0 : 1;
  }
  CHECK(dark_strokes > light_strokes + 200);
  const Bytes fresco = run(flat, FilterKind::Fresco, gallery::Fresco{2, 8, 1});
  std::set<int> fresco_values;
  for (std::size_t i = 0; i < fresco.size(); i += 4) {
    fresco_values.insert(fresco[i]);
  }
  CHECK(fresco_values.size() == 1);
  CHECK(run(flat, FilterKind::RoughPastels, gallery::RoughPastels{6, 20, 0}) == flat);
  CHECK(run(flat, FilterKind::SmudgeStick, gallery::SmudgeStick{2, 0, 10}) == flat);
  CHECK(run(flat, FilterKind::Underpainting, gallery::Underpainting{6, 0, 4}) == flat);
  CHECK(run(flat, FilterKind::Texturizer, gallery::Texturizer{100, 0, 0}) == flat);
  for (const auto &[kind, art] :
       {std::pair{FilterKind::Texturizer, GallerySettings{gallery::Texturizer{100, 50, 0}}},
        std::pair{FilterKind::Underpainting, GallerySettings{gallery::Underpainting{6, 40, 50}}}}) {
    const Bytes textured = run(flat, kind, art);
    std::set<int> values;
    for (std::size_t i = 0; i < textured.size(); i += 4) {
      values.insert(textured[i]);
    }
    CHECK(values.size() > 10);
  }
}

TEST(filter_gallery_graphic_pen_direction_and_halftone_pattern) {
  const int s = 60;
  Bytes flat(static_cast<std::size_t>(s) * s * 4);
  for (std::size_t i = 0; i < flat.size(); i += 4) {
    flat[i] = flat[i + 1] = flat[i + 2] = 128;
    flat[i + 3] = 255;
  }
  auto run = [&](FilterKind kind, GallerySettings art) {
    Raster r = raster_of(s, s, flat);
    GalleryParams art_args;
    art_args.settings = art;
    FilterParams p(kind, art_args);
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto at = [&](const Bytes &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * s + x) * 4]; };
  auto changes = [&](const Bytes &px, bool along_x) {
    int n = 0;
    for (int a = 0; a < s; ++a) {
      for (int b = 1; b < s; ++b) {
        n += along_x ? at(px, b, a) != at(px, b - 1, a) : at(px, a, b) != at(px, a, b - 1);
      }
    }
    return n;
  };
  const Bytes horizontal = run(FilterKind::GraphicPen, gallery::GraphicPen{15, 50, 1});
  const Bytes vertical = run(FilterKind::GraphicPen, gallery::GraphicPen{15, 50, 3});
  CHECK(changes(horizontal, true) * 2 < changes(horizontal, false));
  CHECK(changes(vertical, false) * 2 < changes(vertical, true));
  const Bytes lines = run(FilterKind::HalftonePattern, gallery::HalftonePattern{4, 20, 2});
  CHECK_EQ(changes(lines, true), 0);
  CHECK(changes(lines, false) > 0);
  const Bytes circles = run(FilterKind::HalftonePattern, gallery::HalftonePattern{4, 20, 1});
  CHECK_EQ(at(circles, s / 2 + 7, s / 2), at(circles, s / 2, s / 2 + 7));
}

TEST(filter_gallery_light_and_spray_directions) {
  const int s = 40;
  Bytes split(static_cast<std::size_t>(s) * s * 4);
  Bytes stripes(split.size());
  for (std::size_t i = 0; i < split.size(); i += 4) {
    const int x = static_cast<int>((i / 4) % s);
    const int y = static_cast<int>((i / 4) / s);
    split[i] = split[i + 1] = split[i + 2] = x < s / 2 ? 40 : 215;
    stripes[i] = stripes[i + 1] = stripes[i + 2] = (y / 4) % 2 ? 220 : 30;
    split[i + 3] = stripes[i + 3] = 255;
  }
  auto run = [&](const Bytes &src, FilterKind kind, GallerySettings art) {
    Raster r = raster_of(s, s, src);
    GalleryParams art_args;
    art_args.settings = art;
    FilterParams p(kind, art_args);
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto at = [&](const Bytes &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * s + x) * 4]; };
  CHECK(std::abs(at(run(split, FilterKind::BasRelief, gallery::BasRelief{13, 3, 0}), s / 2, 20) - 128) <= 1);
  CHECK(std::abs(at(run(split, FilterKind::BasRelief, gallery::BasRelief{13, 3, 2}), s / 2, 20) - 128) > 30);
  const Bytes along = run(stripes, FilterKind::SprayedStrokes, gallery::SprayedStrokes{12, 0, 1});
  const Bytes across = run(stripes, FilterKind::SprayedStrokes, gallery::SprayedStrokes{12, 0, 3});
  CHECK(at(along, 20, 1) < 60 && at(along, 20, 5) > 190);
  CHECK(std::abs(at(across, 20, 1) - at(across, 20, 5)) < 60);
}

TEST(filter_gallery_texturizer_textures_differ) {
  const int s = 48;
  Bytes flat(static_cast<std::size_t>(s) * s * 4);
  for (std::size_t i = 0; i < flat.size(); i += 4) {
    flat[i] = flat[i + 1] = flat[i + 2] = 128;
    flat[i + 3] = 255;
  }
  std::vector<Bytes> outs;
  for (double texture : {0.0, 1.0, 2.0, 3.0}) {
    Raster r = raster_of(s, s, flat);
    GalleryParams art_args;
    art_args.settings = gallery::Texturizer{100.0, 50.0, texture};
    FilterParams p(FilterKind::Texturizer, art_args);
    apply_filter(r, p, fpool());
    outs.push_back(pixels_of(r));
    CHECK(outs.back() != flat);
  }
  for (std::size_t a = 0; a < outs.size(); ++a) {
    for (std::size_t b = a + 1; b < outs.size(); ++b) {
      CHECK(outs[a] != outs[b]);
    }
  }
}

TEST(filter_gallery_paint_daubs_brush_types) {
  const int s = 40;
  Bytes flat(static_cast<std::size_t>(s) * s * 4);
  for (std::size_t i = 0; i < flat.size(); i += 4) {
    flat[i] = flat[i + 1] = flat[i + 2] = 128;
    flat[i + 3] = 255;
  }
  auto run = [&](double type) {
    Raster r = raster_of(s, s, flat);
    GalleryParams art_args;
    art_args.settings = gallery::PaintDaubs{8.0, 20.0, type};
    FilterParams p(FilterKind::PaintDaubs, art_args);
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto stats = [&](const Bytes &px) {
    int lo = 255;
    int hi = 0;
    for (std::size_t i = 0; i < px.size(); i += 4) {
      lo = std::min(lo, int(px[i]));
      hi = std::max(hi, int(px[i]));
    }
    return std::pair{lo, hi};
  };
  CHECK(run(0.0) == flat);
  CHECK(run(3.0) == flat);
  CHECK(run(4.0) == flat);
  CHECK(stats(run(1.0)).first >= 128 && stats(run(1.0)).second > 135);
  CHECK(stats(run(2.0)).second <= 128 && stats(run(2.0)).first < 121);
  CHECK(stats(run(5.0)).second > 200 && stats(run(5.0)).first == 128);
}

TEST(filter_lens_blur_iris_depth_and_specular) {
  const int s = 48;
  Bytes dot(static_cast<std::size_t>(s) * s * 4, 0);
  for (std::size_t i = 0; i < dot.size(); i += 4) {
    dot[i + 3] = 255;
  }
  const std::size_t c = (24 * static_cast<std::size_t>(s) + 24) * 4;
  dot[c] = dot[c + 1] = dot[c + 2] = 255;
  auto run = [&](const Bytes &src, std::array<double, 9> lens, int depth) {
    Raster r = raster_of(s, s, src);
    FilterParams p(FilterKind::LensBlur, LensBlurParams{lens[0], lens[1], lens[2], lens[3], lens[4], lens[5], lens[6],
                                                        lens[7], lens[8] > 0.5, depth, nullptr});
    apply_filter(r, p, fpool());
    return pixels_of(r);
  };
  auto at = [&](const Bytes &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * s + x) * 4]; };
  CHECK(run(dot, {0, 6, 0, 0, 0, 255, 0, 0, 0}, 0) == dot);
  const Bytes round = run(dot, {6, 6, 100, 0, 0, 255, 0, 0, 0}, 0);
  CHECK(at(round, 24, 24) > 0 && at(round, 24, 24) < 20);
  CHECK(at(round, 29, 24) == at(round, 24, 29));
  CHECK(at(round, 29, 24) == at(round, 24, 19));
  CHECK_EQ(at(round, 31, 24), 0);
  const Bytes hex = run(dot, {6, 6, 0, 0, 0, 255, 0, 0, 0}, 0);
  int lit_round = 0;
  int lit_hex = 0;
  for (std::size_t i = 0; i < hex.size(); i += 4) {
    lit_round += round[i] > 0;
    lit_hex += hex[i] > 0;
  }
  CHECK(lit_hex < lit_round);
  const Bytes bright = run(dot, {6, 6, 100, 0, 100, 200, 0, 0, 0}, 0);
  CHECK(at(bright, 24, 24) > at(round, 24, 24) * 3);
  Bytes half = dot;
  for (int y = 0; y < s; ++y) {
    for (int x = 0; x < s / 2; ++x) {
      half[(static_cast<std::size_t>(y) * s + x) * 4 + 3] = 0;
    }
  }
  half[c + 3] = 255;
  const Bytes focused = run(half, {10, 6, 100, 0, 0, 255, 0, 255, 0}, 1);
  CHECK_EQ(at(focused, 24, 24), 255);
}

TEST(filter_tree_draws_a_seeded_tree_from_the_bottom_centre) {
  auto run = [](std::uint32_t seed, TreeKind kind) {
    Raster r(240, 200);
    TreeParams tree;
    tree.kind = kind;
    tree.seed = seed;
    FilterParams p(FilterKind::Tree, tree);
    apply_filter(r, p, fpool());
    std::vector<std::uint8_t> out(240 * 200 * 4);
    read_pixels(r, r.canvas(), out.data(), 240 * 4, fpool());
    return out;
  };
  const std::vector<std::uint8_t> oak = run(7, TreeKind::Oak);
  const std::vector<std::uint8_t> again = run(7, TreeKind::Oak);
  const std::vector<std::uint8_t> other = run(8, TreeKind::Oak);
  CHECK(oak == again);
  CHECK(oak != other);
  auto alpha = [](const std::vector<std::uint8_t> &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * 240 + x) * 4 + 3]; };
  CHECK_EQ(alpha(oak, 120, 192), 255);
  CHECK_EQ(alpha(oak, 2, 190), 0);
  std::size_t green = 0;
  for (std::size_t i = 0; i < oak.size(); i += 4) {
    green += oak[i + 3] > 200 && oak[i + 1] > oak[i] && oak[i + 1] > oak[i + 2];
  }
  CHECK(green > 500);
  const std::vector<std::uint8_t> bare = run(7, TreeKind::Bare);
  std::size_t bare_green = 0;
  for (std::size_t i = 0; i < bare.size(); i += 4) {
    bare_green += bare[i + 3] > 200 && bare[i + 1] > bare[i] + 20 && bare[i + 1] > bare[i + 2] + 20;
  }
  CHECK_EQ(bare_green, std::size_t{0});
  Raster sel_raster(240, 200);
  Bytes left(240 * 200, 0);
  for (int y = 0; y < 200; ++y) {
    std::memset(left.data() + static_cast<std::size_t>(y) * 240, 255, 120);
  }
  SelectionPtr selection = selection_of(240, 200, left);
  TreeParams tree;
  tree.seed = 7;
  FilterParams p(FilterKind::Tree, tree);
  apply_filter(sel_raster, p, fpool(), selection.get());
  CHECK_EQ(+sel_raster.pixel(200, 120)[3], 0);
}

TEST(filter_picture_frame_draws_only_near_the_edges) {
  auto run = [](FrameStyle style, std::uint32_t seed) {
    Raster r(300, 200);
    FrameParams frame;
    frame.style = style;
    frame.seed = seed;
    FilterParams p(FilterKind::PictureFrame, frame);
    apply_filter(r, p, fpool());
    std::vector<std::uint8_t> out(300 * 200 * 4);
    read_pixels(r, r.canvas(), out.data(), 300 * 4, fpool());
    return out;
  };
  auto alpha = [](const std::vector<std::uint8_t> &px, int x, int y) { return +px[(static_cast<std::size_t>(y) * 300 + x) * 4 + 3]; };
  const std::vector<std::uint8_t> bevel = run(FrameStyle::Bevel, 1);
  CHECK_EQ(alpha(bevel, 150, 100), 0);
  CHECK_EQ(alpha(bevel, 150, 12), 255);
  CHECK_EQ(alpha(bevel, 150, 2), 0);
  CHECK(bevel[(12 * 300 + 150) * 4 + 1] > bevel[(187 * 300 + 150) * 4 + 1]);
  const std::vector<std::uint8_t> vine = run(FrameStyle::Flowers, 3);
  CHECK(vine == run(FrameStyle::Flowers, 3));
  CHECK_EQ(alpha(vine, 150, 100), 0);
  std::size_t edge = 0;
  for (int y = 0; y < 200; ++y) {
    for (int x = 0; x < 300; ++x) {
      const bool border = x < 40 || x >= 260 || y < 40 || y >= 160;
      if (alpha(vine, x, y) > 0) {
        CHECK(border);
        edge += border;
      }
    }
  }
  CHECK(edge > 1000);
}

TEST(service_flame_burns_along_the_path_and_needs_one) {
  Env env;
  Json doc = env.create(400, 300);
  std::string id = doc["document_id"];
  std::string layer = doc["nodes"][0]["id"];
  const Json line = Json::array({Json{{"closed", false},
                                      {"anchors", Json::array({Json::array({100, 250, 100, 250, 100, 250}),
                                                               Json::array({300, 250, 300, 250, 300, 250})})}}});
  Json args{{"kind", "flame"}, {"style", "multiple"}, {"seed", 4},        {"length", 120}, {"width", 40},
            {"interval", 30},  {"turbulence", 40},    {"angle", -90},    {"subpaths", line}};
  REQUIRE(env.commit(id, 0, Json::array({{{"op", "filter.apply"}, {"target_id", layer}, {"args", args}}})).ok());
  Bytes px = env.read_layer(id, layer);
  auto at = [&](int x, int y, int c) { return +px[(static_cast<std::size_t>(y) * 400 + x) * 4 + c]; };
  int hot = 0;
  for (int x = 110; x < 290; x += 5) {
    hot += at(x, 220, 2) < 230;
  }
  CHECK(hot > 20);
  CHECK_EQ(at(200, 40, 2), 255);
  CHECK_EQ(at(20, 250, 2), 255);
  CHECK_EQ(at(200, 290, 2), 255);
  Json none = args;
  none["subpaths"] = Json::array();
  CHECK_EQ(env.commit(id, 1, Json::array({{{"op", "filter.apply"}, {"target_id", layer}, {"args", none}}})).code(),
           std::string("INVALID_ARGUMENT"));
}

namespace {

void reference_mix(const std::uint8_t *orig, const float *filtered, float k, std::uint8_t *out) {
  if (k <= 0.0f) {
    std::copy(orig, orig + 4, out);
    return;
  }
  const float a0 = unorm8(orig[3]);
  const float a1 = filtered[3];
  const float a = a0 + (a1 - a0) * k;
  if (quantize8(a) == 0) {
    out[0] = out[1] = out[2] = out[3] = 0;
    return;
  }
  for (int c = 0; c < 3; ++c) {
    out[c] = quantize8((unorm8(orig[c]) * a0 * (1.0f - k) + filtered[c] * a1 * k) / a);
  }
  out[3] = quantize8(a);
}

void reference_median(Raster &raster, const FilterParams &params, const Mask *selection) {
  const MedianParams &median = params.as<MedianParams>();
  ThreadPool &pool = fpool();
  const IRect canvas = raster.canvas();
  const int r = std::max(1, static_cast<int>(std::lround(median.radius)));
  IRect region = intersect(expand(raster.bounds(), r), canvas);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return;
  }
  const IRect src = intersect(expand(region, r), canvas);
  const std::size_t sstride = static_cast<std::size_t>(src.w) * 4;
  Bytes in(sstride * static_cast<std::size_t>(src.h));
  read_pixels(raster, src, in.data(), sstride, pool);
  Bytes sel;
  if (selection) {
    sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h), 0);
    read_selection(*selection, region, sel.data(), static_cast<std::size_t>(region.w), pool);
  }
  auto at = [&](int x, int y) {
    const int sx = std::min(std::max(x, 0), canvas.w - 1) - src.x;
    const int sy = std::min(std::max(y, 0), canvas.h - 1) - src.y;
    return in.data() + static_cast<std::size_t>(sy) * sstride + static_cast<std::size_t>(sx) * 4;
  };
  const int n = (2 * r + 1) * (2 * r + 1);
  const int want = (n - 1) / 2 + 1;
  const bool dust = params.kind == FilterKind::DustScratches;
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  Bytes out(stride * static_cast<std::size_t>(region.h));
  for (int ry = 0; ry < region.h; ++ry) {
    const int y = region.y + ry;
    std::array<std::array<int, 256>, 4> hist{};
    auto column = [&](int x, int delta) {
      for (int j = -r; j <= r; ++j) {
        const std::uint8_t *p = at(x, y + j);
        for (int c = 0; c < 4; ++c) {
          hist[static_cast<std::size_t>(c)][p[c]] += delta;
        }
      }
    };
    for (int i = -r; i <= r; ++i) {
      column(region.x + i, 1);
    }
    for (int x = region.x; x < region.right(); ++x) {
      if (x > region.x) {
        column(x - r - 1, -1);
        column(x + r, 1);
      }
      std::uint8_t med[4];
      const std::uint8_t *self = at(x, y);
      for (int c = 0; c < 4; ++c) {
        int acc = 0;
        int v = 0;
        const auto &h = hist[static_cast<std::size_t>(c)];
        while (v < 255 && acc + h[static_cast<std::size_t>(v)] < want) {
          acc += h[static_cast<std::size_t>(v)];
          ++v;
        }
        med[c] = dust && std::abs(v - static_cast<int>(self[c])) <= median.threshold ? self[c]
                                                                                     : static_cast<std::uint8_t>(v);
      }
      const float filtered[4] = {unorm8(med[0]), unorm8(med[1]), unorm8(med[2]), unorm8(med[3])};
      const float k = selection ? unorm8(sel[static_cast<std::size_t>(ry) * static_cast<std::size_t>(region.w) +
                                             static_cast<std::size_t>(x - region.x)])
                                : 1.0f;
      reference_mix(at(x, y), filtered, k,
                    out.data() + static_cast<std::size_t>(ry) * stride + static_cast<std::size_t>(x - region.x) * 4);
    }
  }
  write_pixels(raster, region.x, region.y, out.data(), region.w, region.h, stride, pool);
}

Bytes median_input(int w, int h, int variant, std::mt19937 &rng) {
  Bytes px(static_cast<std::size_t>(w) * h * 4, 0);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = &px[(static_cast<std::size_t>(y) * w + x) * 4];
      if (variant == 3 && (x < 40 || y < 30)) {
        continue;
      }
      const bool solid = y < 24 || (variant == 2 && x > w / 2);
      for (int c = 0; c < 3; ++c) {
        p[c] = solid ? static_cast<std::uint8_t>(60 + 50 * c)
                     : static_cast<std::uint8_t>((x * (c + 1) + y * 3 + static_cast<int>(rng() % 40)) & 255);
      }
      if (variant == 0) {
        p[3] = 255;
      } else if (variant == 1) {
        p[3] = (x / 17 + y / 13) % 3 == 0 ? 0 : static_cast<std::uint8_t>(rng());
      } else {
        p[3] = (x / 23) % 2 == 0 ? 255 : static_cast<std::uint8_t>(128 + rng() % 128);
      }
    }
  }
  return px;
}

}

TEST(median_and_dust_match_the_full_histogram_scan) {
  const int w = 150;
  const int h = 110;
  std::mt19937 rng(77);
  Bytes m(static_cast<std::size_t>(w) * h, 0);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const double d = std::hypot(x - 70.0, y - 50.0);
      m[static_cast<std::size_t>(y) * w + x] =
          static_cast<std::uint8_t>(std::clamp(255.0 - (d - 30.0) * 8.0, 0.0, 255.0));
    }
  }
  SelectionPtr sel = selection_of(w, h, m);
  int cases = 0;
  int mismatched = 0;
  for (int variant = 0; variant < 4; ++variant) {
    const Bytes px = median_input(w, h, variant, rng);
    for (FilterKind kind : {FilterKind::Median, FilterKind::DustScratches}) {
      for (double radius : {1.0, 2.0, 3.0, 5.0, 9.0}) {
        for (const Mask *s : {static_cast<const Mask *>(nullptr), static_cast<const Mask *>(sel.get())}) {
          FilterParams p(kind, MedianParams{radius, variant * 7});
          Raster fast = raster_of(w, h, px);
          Raster slow = raster_of(w, h, px);
          apply_filter(fast, p, fpool(), s);
          reference_median(slow, p, s);
          mismatched += pixels_of(fast) != pixels_of(slow);
          ++cases;
        }
      }
    }
  }
  CHECK_EQ(cases, 80);
  CHECK_EQ(mismatched, 0);
}
