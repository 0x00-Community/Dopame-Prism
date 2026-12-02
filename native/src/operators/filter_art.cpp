#include "editor/operators/filter.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/blend.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/operators/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "filter_internal.hpp"

namespace editor {
namespace filter_internal {

namespace {


std::vector<float> plane_box(const std::vector<float> &src, int w, int h, int r, ThreadPool &pool) {
  std::vector<float> tmp(src.size());
  std::vector<float> out(src.size());
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t yy) {
    const float *row = src.data() + yy * static_cast<std::size_t>(w);
    float *dst = tmp.data() + yy * static_cast<std::size_t>(w);
    double sum = 0.0;
    for (int x = -r; x <= r; ++x) {
      sum += row[std::clamp(x, 0, w - 1)];
    }
    for (int x = 0; x < w; ++x) {
      dst[x] = static_cast<float>(sum / (2 * r + 1));
      sum += row[std::min(x + r + 1, w - 1)] - row[std::max(x - r, 0)];
    }
  });
  pool.parallel_for(static_cast<std::size_t>(w), [&](std::size_t xx) {
    double sum = 0.0;
    for (int y = -r; y <= r; ++y) {
      sum += tmp[static_cast<std::size_t>(std::clamp(y, 0, h - 1)) * static_cast<std::size_t>(w) + xx];
    }
    for (int y = 0; y < h; ++y) {
      out[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + xx] = static_cast<float>(sum / (2 * r + 1));
      sum += tmp[static_cast<std::size_t>(std::min(y + r + 1, h - 1)) * static_cast<std::size_t>(w) + xx] -
             tmp[static_cast<std::size_t>(std::max(y - r, 0)) * static_cast<std::size_t>(w) + xx];
    }
  });
  return out;
}

std::vector<std::uint8_t> canvas_rgba(const Raster &r, ThreadPool &pool) {
  const IRect c = r.canvas();
  std::vector<std::uint8_t> px(static_cast<std::size_t>(c.w) * static_cast<std::size_t>(c.h) * 4);
  read_pixels(r, c, px.data(), static_cast<std::size_t>(c.w) * 4, pool);
  return px;
}

}

IRect apply_color_halftone(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const ColorHalftoneParams &halftone = params.as<ColorHalftoneParams>();
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const IRect canvas = raster.canvas();
  const int w = canvas.w;
  const int h = canvas.h;
  const std::vector<std::uint8_t> px = canvas_rgba(raster, pool);
  const float rmax = static_cast<float>(halftone.radius);
  const float cell = 2.0f * rmax;
  const int blur = std::max(1, static_cast<int>(std::lround(rmax * 0.5)));
  std::vector<float> means[3];
  for (int c = 0; c < 3; ++c) {
    std::vector<float> plane(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
    for (std::size_t i = 0; i < plane.size(); ++i) {
      plane[i] = unorm8(px[i * 4 + static_cast<std::size_t>(c)]);
    }
    means[c] = plane_box(plane, w, h, blur, pool);
  }
  float cs[3];
  float sn[3];
  for (int c = 0; c < 3; ++c) {
    const float a = static_cast<float>(halftone.angles[static_cast<std::size_t>(c)]) * kPiF / 180.0f;
    cs[c] = std::cos(a);
    sn[c] = std::sin(a);
  }
  const Raster source = raster;
  return run_pixel_filter(
      raster, source, region, pool, selection, [&](int x, int y, const std::uint8_t *orig, float *filtered) {
        const float px0 = static_cast<float>(x) + 0.5f;
        const float py0 = static_cast<float>(y) + 0.5f;
        for (int c = 0; c < 3; ++c) {
          const float u = px0 * cs[c] + py0 * sn[c];
          const float v = -px0 * sn[c] + py0 * cs[c];
          const float bu = std::floor(u / cell);
          const float bv = std::floor(v / cell);
          float best = 0.0f;
          for (int oy = -1; oy <= 1; ++oy) {
            for (int ox = -1; ox <= 1; ++ox) {
              const float cu = (bu + static_cast<float>(ox) + 0.5f) * cell;
              const float cv = (bv + static_cast<float>(oy) + 0.5f) * cell;
              const float sx = cu * cs[c] - cv * sn[c];
              const float sy = cu * sn[c] + cv * cs[c];
              const int ix = std::clamp(static_cast<int>(std::floor(sx)), 0, w - 1);
              const int iy = std::clamp(static_cast<int>(std::floor(sy)), 0, h - 1);
              const float value =
                  means[c][static_cast<std::size_t>(iy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(ix)];
              const float v4 = value * value * value * value;
              const float radius = cell * (std::sqrt(value / kPiF) + v4 * 0.1429f);
              const float d = std::hypot(u - cu, v - cv);
              best = std::max(best, std::clamp(radius - d + 0.5f, 0.0f, 1.0f));
            }
          }
          filtered[c] = best;
        }
        filtered[3] = unorm8(orig[3]);
      });
}

const int kLightDirections[8][2] = {{0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}, {1, 0}, {1, 1}};

namespace {

struct Gallery {
  Gallery(const FilterParams &p, int width, int height, std::vector<std::uint8_t> pixels)
      : params(p), art(p.as<GalleryParams>()), w(width), h(height), px(std::move(pixels)) {}

  float at(int x, int y, int c) const {
    return static_cast<float>(px[(static_cast<std::size_t>(std::clamp(y, 0, h - 1)) * static_cast<std::size_t>(w) +
                                  static_cast<std::size_t>(std::clamp(x, 0, w - 1))) *
                                     4 +
                                 static_cast<std::size_t>(c)]) /
           255.0f;
  }

  float sobel(int x, int y, int c) const {
    const float gx = at(x + 1, y - 1, c) + 2 * at(x + 1, y, c) + at(x + 1, y + 1, c) - at(x - 1, y - 1, c) -
                     2 * at(x - 1, y, c) - at(x - 1, y + 1, c);
    const float gy = at(x - 1, y + 1, c) + 2 * at(x, y + 1, c) + at(x + 1, y + 1, c) - at(x - 1, y - 1, c) -
                     2 * at(x, y - 1, c) - at(x + 1, y - 1, c);
    return std::hypot(gx, gy) * 0.25f;
  }

  float posterize(float v) const { return std::round(v * (levels - 1.0f)) / (levels - 1.0f); }

  float bilinear(float sx, float sy, int c) const {
    const float fx = sx - 0.5f;
    const float fy = sy - 0.5f;
    const int x0 = static_cast<int>(std::floor(fx));
    const int y0 = static_cast<int>(std::floor(fy));
    const float ax = fx - static_cast<float>(x0);
    const float ay = fy - static_cast<float>(y0);
    const float top = at(x0, y0, c) + (at(x0 + 1, y0, c) - at(x0, y0, c)) * ax;
    const float bottom = at(x0, y0 + 1, c) + (at(x0 + 1, y0 + 1, c) - at(x0, y0 + 1, c)) * ax;
    return top + (bottom - top) * ay;
  }

  const FilterParams &params;
  const GalleryParams &art;
  int w;
  int h;
  std::vector<std::uint8_t> px;
  std::vector<float> edge;
  std::vector<float> dark;
  float dark_scale = 1.0f;
  float scale = 1.0f;
  float levels = 0.0f;
};

float value_noise(std::uint32_t seed, float fx, float fy) {
  const float x0 = std::floor(fx);
  const float y0 = std::floor(fy);
  float u = fx - x0;
  float v = fy - y0;
  u = u * u * (3.0f - 2.0f * u);
  v = v * v * (3.0f - 2.0f * v);
  const int ix = static_cast<int>(x0);
  const int iy = static_cast<int>(y0);
  const float a = unit_hash(seed, ix, iy, 0, 0u);
  const float b = unit_hash(seed, ix + 1, iy, 0, 0u);
  const float c = unit_hash(seed, ix, iy + 1, 0, 0u);
  const float d = unit_hash(seed, ix + 1, iy + 1, 0, 0u);
  const float top = a + (b - a) * u;
  return top + (c + (d - c) * u - top) * v;
}

float noise2(std::uint32_t seed, float fx, float fy) {
  return (value_noise(seed, fx, fy) * 2.0f + value_noise(seed + 101u, fx * 2.0f, fy * 2.0f)) / 3.0f;
}

bool gallery_wants_edges(const FilterParams &params) {
  return params.kind == FilterKind::PosterEdges || params.kind == FilterKind::GlowingEdges ||
         params.kind == FilterKind::InkOutlines || params.kind == FilterKind::PlasticWrap ||
         params.kind == FilterKind::Watercolor || params.kind == FilterKind::AccentedEdges ||
         params.kind == FilterKind::NeonGlow;
}

bool gallery_surface(const FilterParams &params) {
  return params.kind == FilterKind::Cutout || params.kind == FilterKind::DryBrush ||
         params.kind == FilterKind::Watercolor || params.kind == FilterKind::PaintDaubs ||
         params.kind == FilterKind::PaletteKnife || params.kind == FilterKind::Fresco;
}

double gallery_soften(const FilterParams &params) {
  const GalleryParams &art = params.as<GalleryParams>();
  return params.kind == FilterKind::Cutout          ? art.sliders[1] * (4.0 - art.sliders[2]) * 0.4
         : params.kind == FilterKind::GlowingEdges  ? art.sliders[2] * 0.3
         : params.kind == FilterKind::Stamp         ? art.sliders[1] * 0.3
         : params.kind == FilterKind::TornEdges     ? art.sliders[1] * 0.4
         : params.kind == FilterKind::NotePaper     ? 1.5
         : params.kind == FilterKind::DryBrush      ? 1.0 + art.sliders[0] * 1.5
         : params.kind == FilterKind::Watercolor    ? 2.0 + (14.0 - art.sliders[0]) * 0.6
         : params.kind == FilterKind::PlasticWrap   ? art.sliders[2] * 0.8
         : params.kind == FilterKind::AccentedEdges ? art.sliders[2] * 0.3
         : params.kind == FilterKind::Spatter       ? art.sliders[1] * 0.2
         : params.kind == FilterKind::Charcoal      ? 1.0
         : params.kind == FilterKind::ChalkCharcoal ? 1.0
         : params.kind == FilterKind::BasRelief     ? art.sliders[1] * 0.5
         : params.kind == FilterKind::Chrome        ? 1.0 + art.sliders[1] * 0.8
         : params.kind == FilterKind::PaintDaubs    ? 1.0 + art.sliders[0] / 3.0
         : params.kind == FilterKind::PaletteKnife  ? 1.0 + art.sliders[0] / 4.0
         : params.kind == FilterKind::Sponge        ? art.sliders[2] * 0.3
         : params.kind == FilterKind::NeonGlow      ? 1.0
         : params.kind == FilterKind::Plaster       ? 1.0 + art.sliders[1] * 0.5
         : params.kind == FilterKind::SumiE         ? art.sliders[0] * 0.4
         : params.kind == FilterKind::Fresco        ? 1.0 + art.sliders[0] * 1.5
         : params.kind == FilterKind::Underpainting ? art.sliders[0] * 0.5
         : params.kind == FilterKind::ColoredPencil || params.kind == FilterKind::RoughPastels ||
                 params.kind == FilterKind::SmudgeStick
             ? 0.8
         : params.kind == FilterKind::Texturizer ? 0.0
         : params.kind == FilterKind::ConteCrayon || params.kind == FilterKind::AngledStrokes ||
                 params.kind == FilterKind::SprayedStrokes
             ? 0.8
         : params.kind == FilterKind::GraphicPen || params.kind == FilterKind::HalftonePattern ||
                 params.kind == FilterKind::WaterPaper
             ? 0.6
         : params.kind == FilterKind::Grain || params.kind == FilterKind::Glass ||
                 params.kind == FilterKind::OceanRipple || params.kind == FilterKind::DiffuseGlow ||
                 params.kind == FilterKind::Reticulation || params.kind == FilterKind::FilmGrain ||
                 params.kind == FilterKind::DarkStrokes || params.kind == FilterKind::Crosshatch ||
                 params.kind == FilterKind::StainedGlass || params.kind == FilterKind::Craquelure ||
                 params.kind == FilterKind::MosaicTiles || params.kind == FilterKind::Patchwork
             ? 0.0
             : 0.8;
}

int gallery_spread(const FilterParams &params) {
  const GalleryParams &art = params.as<GalleryParams>();
  return params.kind == FilterKind::GlowingEdges  ? static_cast<int>(art.sliders[0] / 2.0)
         : params.kind == FilterKind::InkOutlines ? static_cast<int>(art.sliders[0] / 10.0)
         : params.kind == FilterKind::PlasticWrap || params.kind == FilterKind::Watercolor ? 0
         : params.kind == FilterKind::AccentedEdges ? static_cast<int>(art.sliders[0] / 2.0)
         : params.kind == FilterKind::NeonGlow      ? static_cast<int>(std::abs(art.sliders[0]) / 3.0)
                                                    : static_cast<int>(art.sliders[0] / 3.0);
}

void dilate_edges(std::vector<float> &edge, int w, int h, int spread, ThreadPool &pool) {
  for (int pass = 0; pass < spread; ++pass) {
    std::vector<float> next = edge;
    pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t yy) {
      const int y = static_cast<int>(yy);
      for (int x = 0; x < w; ++x) {
        const std::size_t i = yy * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
        for (int c = 0; c < 3; ++c) {
          float m = edge[i * 3 + static_cast<std::size_t>(c)];
          for (int oy = -1; oy <= 1; ++oy) {
            for (int ox = -1; ox <= 1; ++ox) {
              const int nx = std::clamp(x + ox, 0, w - 1);
              const int ny = std::clamp(y + oy, 0, h - 1);
              m = std::max(
                  m,
                  edge[(static_cast<std::size_t>(ny) * static_cast<std::size_t>(w) + static_cast<std::size_t>(nx)) *
                           3 +
                       static_cast<std::size_t>(c)]);
            }
          }
          next[i * 3 + static_cast<std::size_t>(c)] = m;
        }
      }
    });
    edge.swap(next);
  }
}

void gallery_edges(Gallery &g, ThreadPool &pool) {
  const int w = g.w;
  const int h = g.h;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  g.edge.assign(n * 3, 0.0f);
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t yy) {
    for (int x = 0; x < w; ++x) {
      const std::size_t i = yy * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
      for (int c = 0; c < 3; ++c) {
        g.edge[i * 3 + static_cast<std::size_t>(c)] = g.sobel(x, static_cast<int>(yy), c);
      }
    }
  });
  dilate_edges(g.edge, w, h, gallery_spread(g.params), pool);
}

void photocopy_dark(Gallery &g, ThreadPool &pool) {
  const GalleryParams &art = g.art;
  const int w = g.w;
  const int h = g.h;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  std::vector<float> lum(n);
  for (std::size_t i = 0; i < n; ++i) {
    lum[i] = (luma601(g.px[i * 4], g.px[i * 4 + 1], g.px[i * 4 + 2])) / 255.0f;
  }
  const int r = std::max(1, static_cast<int>(art.sliders[0]));
  const std::vector<float> mean = plane_box(plane_box(lum, w, h, r, pool), w, h, r, pool);
  g.dark.resize(n);
  std::vector<float> sample;
  for (std::size_t i = 0; i < n; ++i) {
    g.dark[i] = std::max(0.0f, mean[i] - lum[i]);
    if (i % 16 == 0) {
      sample.push_back(g.dark[i]);
    }
  }
  const std::size_t k = std::min(sample.size() - 1, sample.size() * 99 / 100);
  std::nth_element(sample.begin(), sample.begin() + static_cast<std::ptrdiff_t>(k), sample.end());
  g.dark_scale = 1.0f / std::max(sample[k], 0.02f);
}

float edge_scale(const std::vector<float> &edge, std::size_t n) {
  std::vector<float> sample;
  sample.reserve(n / 16 + 1);
  for (std::size_t i = 0; i < n; i += 16) {
    sample.push_back(std::max({edge[i * 3], edge[i * 3 + 1], edge[i * 3 + 2]}));
  }
  const std::size_t k = std::min(sample.size() - 1, sample.size() * 99 / 100);
  std::nth_element(sample.begin(), sample.begin() + static_cast<std::ptrdiff_t>(k), sample.end());
  return 1.0f / std::max(sample[k], 0.02f);
}

float gallery_levels(const FilterParams &params) {
  const GalleryParams &art = params.as<GalleryParams>();
  return params.kind == FilterKind::Cutout         ? static_cast<float>(art.sliders[0])
         : params.kind == FilterKind::DryBrush     ? static_cast<float>(4.0 + art.sliders[1] * 1.2)
         : params.kind == FilterKind::PaletteKnife ? static_cast<float>(3.0 + art.sliders[1] * 3.0)
         : params.kind == FilterKind::Fresco       ? static_cast<float>(4.0 + art.sliders[1] * 1.2)
                                                   : static_cast<float>(2.0 + art.sliders[2]);
}

void gallery_glowing_edges(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(g.w) + static_cast<std::size_t>(x);
  const float gain = static_cast<float>(art.sliders[1]) / 8.0f * g.scale;
  for (int c = 0; c < 3; ++c) {
    filtered[c] = std::clamp(g.edge[i * 3 + static_cast<std::size_t>(c)] * gain, 0.0f, 1.0f);
  }
}

void gallery_poster_edges(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(g.w) + static_cast<std::size_t>(x);
  const float e = (g.edge[i * 3] + g.edge[i * 3 + 1] + g.edge[i * 3 + 2]) / 3.0f * g.scale;
  const float ink = std::clamp((e - 0.3f) * static_cast<float>(art.sliders[1]) * 0.4f, 0.0f, 1.0f);
  for (int c = 0; c < 3; ++c) {
    filtered[c] = g.posterize(g.at(x, y, c)) * (1.0f - ink);
  }
}

void gallery_photocopy(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(g.w) + static_cast<std::size_t>(x);
  const float v = 1.0f - std::clamp(g.dark[i] * g.dark_scale * static_cast<float>(art.sliders[1]) / 12.0f, 0.0f, 1.0f);
  filtered[0] = filtered[1] = filtered[2] = v;
}

void gallery_grain(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const float noise = (unit_hash(7u, x, y, 0, 0u) - 0.5f) * static_cast<float>(art.sliders[0]) / 100.0f * 0.6f;
  const float k = 1.0f + static_cast<float>(art.sliders[1]) / 100.0f * 0.5f;
  for (int c = 0; c < 3; ++c) {
    filtered[c] = std::clamp((g.at(x, y, c) + noise - 0.5f) * k + 0.5f, 0.0f, 1.0f);
  }
}

void gallery_ink_outlines(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(g.w) + static_cast<std::size_t>(x);
  const float e = (g.edge[i * 3] + g.edge[i * 3 + 1] + g.edge[i * 3 + 2]) / 3.0f * g.scale;
  const float ink = std::clamp((e - 0.25f) * static_cast<float>(art.sliders[1]) / 25.0f, 0.0f, 1.0f);
  const float light = static_cast<float>(art.sliders[2]) / 50.0f * 0.3f;
  for (int c = 0; c < 3; ++c) {
    filtered[c] = std::clamp((g.at(x, y, c) + light) * (1.0f - ink), 0.0f, 1.0f);
  }
}

void gallery_glass_ripple(const Gallery &g, int x, int y, float *filtered) {
  const FilterParams &params = g.params;
  const GalleryParams &art = g.art;
  const bool glass = params.kind == FilterKind::Glass;
  const float cell =
      glass ? (2.0f + static_cast<float>(art.sliders[1]) * 1.5f) * static_cast<float>(art.sliders[2]) / 100.0f
            : 1.0f + static_cast<float>(art.sliders[0]) * 1.2f;
  const float reach = glass ? static_cast<float>(art.sliders[0]) * 0.6f : static_cast<float>(art.sliders[1]) * 0.8f;
  const float fx = (static_cast<float>(x) + 0.5f) / cell;
  const float fy = (static_cast<float>(y) + 0.5f) / cell;
  float nx = noise2(11u, fx, fy) - 0.5f;
  float ny = noise2(29u, fx, fy) - 0.5f;
  if (!glass) {
    nx = std::sin(nx * 6.2831853f * 3.0f) * 0.5f;
    ny = std::sin(ny * 6.2831853f * 3.0f) * 0.5f;
  }
  const float sx = static_cast<float>(x) + 0.5f + nx * 2.0f * reach;
  const float sy = static_cast<float>(y) + 0.5f + ny * 2.0f * reach;
  for (int c = 0; c < 3; ++c) {
    filtered[c] = std::clamp(g.bilinear(sx, sy, c), 0.0f, 1.0f);
  }
}

void gallery_paper_tone(const Gallery &g, int x, int y, float *filtered) {
  const FilterParams &params = g.params;
  const GalleryParams &art = g.art;
  const auto luma = [&](int ax, int ay) {
    return luma601(g.at(ax, ay, 0), g.at(ax, ay, 1), g.at(ax, ay, 2));
  };
  const float lum = luma(x, y);
  float paper = 0.0f;
  float shade = 0.0f;
  if (params.kind == FilterKind::Stamp) {
    paper = std::clamp((lum - static_cast<float>(art.sliders[0]) / 50.0f) / 0.04f + 0.5f, 0.0f, 1.0f);
  } else if (params.kind == FilterKind::TornEdges) {
    const float rough = (noise2(41u, x * 0.35f, y * 0.35f) - 0.5f) * 0.25f;
    const float k = static_cast<float>(art.sliders[2]) * 0.8f;
    paper = std::clamp((lum + rough - static_cast<float>(art.sliders[0]) / 50.0f) * k + 0.5f, 0.0f, 1.0f);
  } else if (params.kind == FilterKind::Reticulation) {
    const float grain = (unit_hash(53u, x, y, 0, 0u) - 0.5f) * static_cast<float>(art.sliders[0]) / 50.0f * 1.2f;
    const float dark = (1.0f - lum) * (0.5f + static_cast<float>(art.sliders[1]) / 50.0f);
    const float light = static_cast<float>(art.sliders[2]) / 50.0f * 0.5f;
    paper = 1.0f - std::clamp((dark - light + grain - 0.25f) * 3.0f + 0.5f, 0.0f, 1.0f);
  } else {
    const float t = static_cast<float>(art.sliders[0]) / 50.0f;
    const auto tone = [&](int ax, int ay) { return std::clamp((luma(ax, ay) - t) / 0.06f + 0.5f, 0.0f, 1.0f); };
    paper = tone(x, y);
    const float relief = static_cast<float>(art.sliders[2]) / 25.0f;
    shade = ((tone(x - 1, y - 1) - tone(x + 1, y + 1)) * 0.35f * relief +
             (unit_hash(59u, x, y, 0, 0u) - 0.5f) * static_cast<float>(art.sliders[1]) / 20.0f * 0.2f);
  }
  for (int c = 0; c < 3; ++c) {
    const float fg = static_cast<float>(art.foreground[static_cast<std::size_t>(c)]) / 255.0f;
    const float bg = static_cast<float>(art.background[static_cast<std::size_t>(c)]) / 255.0f;
    filtered[c] = std::clamp(fg + (bg - fg) * paper + shade, 0.0f, 1.0f);
  }
}

void gallery_film_grain(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const float lum = luma601(g.at(x, y, 0), g.at(x, y, 1), g.at(x, y, 2));
  const float grain = (unit_hash(61u, x, y, 0, 0u) - 0.5f) * static_cast<float>(art.sliders[0]) / 20.0f * 0.5f *
                      (1.0f - lum * lum);
  const float edge0 = 1.0f - static_cast<float>(art.sliders[1]) / 20.0f * 0.5f;
  const float t = std::clamp((lum - edge0) / std::max(0.05f, 1.0f - edge0), 0.0f, 1.0f);
  const float glow = art.sliders[1] > 0.0 ? t * t * (3.0f - 2.0f * t) * static_cast<float>(art.sliders[2]) / 10.0f : 0.0f;
  for (int c = 0; c < 3; ++c) {
    const float v = g.at(x, y, c) + grain;
    filtered[c] = std::clamp(v + (1.0f - v) * glow, 0.0f, 1.0f);
  }
}

void gallery_dry_brush(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const float texture = (unit_hash(67u, x / 2, y / 2, 0, 0u) - 0.5f) * static_cast<float>(art.sliders[2] - 1.0) * 0.06f;
  for (int c = 0; c < 3; ++c) {
    filtered[c] = std::clamp(g.posterize(g.at(x, y, c)) + texture, 0.0f, 1.0f);
  }
}

void gallery_plastic_wrap(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(g.w) + static_cast<std::size_t>(x);
  const float e = (g.edge[i * 3] + g.edge[i * 3 + 1] + g.edge[i * 3 + 2]) / 3.0f * g.scale;
  const float cut = (1.0f - static_cast<float>(art.sliders[1]) / 15.0f) * 0.6f;
  const float shine = std::clamp((e - cut) * static_cast<float>(art.sliders[0]) / 10.0f, 0.0f, 1.0f);
  for (int c = 0; c < 3; ++c) {
    const float v = g.at(x, y, c);
    filtered[c] = v + (1.0f - v) * shine;
  }
}

void gallery_watercolor(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(g.w) + static_cast<std::size_t>(x);
  const float e = (g.edge[i * 3] + g.edge[i * 3 + 1] + g.edge[i * 3 + 2]) / 3.0f * g.scale;
  const float shadow = std::clamp(e * (0.15f + static_cast<float>(art.sliders[1]) * 0.06f), 0.0f, 0.8f);
  const float paper = (unit_hash(71u, x, y, 0, 0u) - 0.5f) * static_cast<float>(art.sliders[2]) * 0.03f;
  for (int c = 0; c < 3; ++c) {
    filtered[c] = std::clamp(g.at(x, y, c) * (1.0f - shadow) + paper, 0.0f, 1.0f);
  }
}

void gallery_accented_edges(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(g.w) + static_cast<std::size_t>(x);
  const float e = std::min(1.0f, (g.edge[i * 3] + g.edge[i * 3 + 1] + g.edge[i * 3 + 2]) / 3.0f * g.scale);
  const float push = (static_cast<float>(art.sliders[1]) - 25.0f) / 25.0f;
  for (int c = 0; c < 3; ++c) {
    filtered[c] = std::clamp(g.at(x, y, c) + push * e, 0.0f, 1.0f);
  }
}

void gallery_diagonal_strokes(const Gallery &g, int x, int y, float *filtered) {
  const FilterParams &params = g.params;
  const GalleryParams &art = g.art;
  const int length = params.kind == FilterKind::DarkStrokes ? 3 : static_cast<int>(art.sliders[0]) / 2;
  float down[3] = {0, 0, 0};
  float up[3] = {0, 0, 0};
  float streak = 0.0f;
  for (int k = -length; k <= length; ++k) {
    for (int c = 0; c < 3; ++c) {
      down[c] += g.at(x + k, y + k, c);
      up[c] += g.at(x + k, y - k, c);
    }
    streak += (unit_hash(73u, x - y, (x + y + k * 2) / 4, 0, 0u) +
               unit_hash(101u, x + y, (x - y + k * 2) / 4, 0, 0u)) *
              0.5f;
  }
  const float inv = 1.0f / static_cast<float>(2 * length + 1);
  for (int c = 0; c < 3; ++c) {
    down[c] *= inv;
    up[c] *= inv;
  }
  if (params.kind == FilterKind::DarkStrokes) {
    const float tone = luma601(down[0], down[1], down[2]);
    const bool dark = tone < static_cast<float>(art.sliders[0]) / 10.0f;
    for (int c = 0; c < 3; ++c) {
      const float v = dark ? down[c] : up[c];
      filtered[c] = dark ? v * (1.0f - static_cast<float>(art.sliders[1]) / 10.0f * 0.8f)
                         : v + (1.0f - v) * static_cast<float>(art.sliders[2]) / 10.0f * 0.8f;
    }
  } else {
    const float texture = (streak * inv - 0.5f) * static_cast<float>(art.sliders[1]) / 20.0f * 0.6f *
                          static_cast<float>(art.sliders[2]);
    for (int c = 0; c < 3; ++c) {
      filtered[c] = std::clamp((down[c] + up[c]) * 0.5f + texture, 0.0f, 1.0f);
    }
  }
}

void gallery_spatter(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const float cell = 1.0f + static_cast<float>(art.sliders[1]) * 0.6f;
  const float reach = static_cast<float>(art.sliders[0]);
  const float jx = (unit_hash(79u, x, y, 0, 0u) * 0.6f + value_noise(83u, x / cell, y / cell) * 0.4f - 0.5f) * 2.0f;
  const float jy = (unit_hash(89u, x, y, 0, 0u) * 0.6f + value_noise(97u, x / cell, y / cell) * 0.4f - 0.5f) * 2.0f;
  const int sx = x + static_cast<int>(std::lround(jx * reach));
  const int sy = y + static_cast<int>(std::lround(jy * reach));
  for (int c = 0; c < 3; ++c) {
    filtered[c] = g.at(sx, sy, c);
  }
}

void gallery_cells(const Gallery &g, int x, int y, float *filtered) {
  const FilterParams &params = g.params;
  const GalleryParams &art = g.art;
  const float cell = static_cast<float>(art.sliders[0]) * (params.kind == FilterKind::StainedGlass ? 1.6f : 1.0f);
  const float fx = (static_cast<float>(x) + 0.5f) / cell;
  const float fy = (static_cast<float>(y) + 0.5f) / cell;
  const int gx = static_cast<int>(std::floor(fx));
  const int gy = static_cast<int>(std::floor(fy));
  float f1 = 1e30f;
  float f2 = 1e30f;
  float sx = 0.0f;
  float sy = 0.0f;
  for (int j = gy - 1; j <= gy + 1; ++j) {
    for (int k = gx - 1; k <= gx + 1; ++k) {
      const float qx = static_cast<float>(k) + unit_hash(103u, k, j, 0, 0u);
      const float qy = static_cast<float>(j) + unit_hash(107u, k, j, 0, 0u);
      const float d = std::hypot(qx - fx, qy - fy) * cell;
      if (d < f1) {
        f2 = f1;
        f1 = d;
        sx = qx * cell;
        sy = qy * cell;
      } else if (d < f2) {
        f2 = d;
      }
    }
  }
  const float border = (f2 - f1) * 0.5f;
  if (params.kind == FilterKind::StainedGlass) {
    const bool lead = border < static_cast<float>(art.sliders[1]) * 0.25f;
    const float light = 1.0f + static_cast<float>(art.sliders[2]) / 10.0f * 0.5f * std::max(0.0f, 1.0f - f1 / cell);
    const int cx = std::clamp(static_cast<int>(sx), 0, g.w - 1);
    const int cy = std::clamp(static_cast<int>(sy), 0, g.h - 1);
    for (int c = 0; c < 3; ++c) {
      filtered[c] = lead ? static_cast<float>(art.foreground[static_cast<std::size_t>(c)]) / 255.0f
                         : std::clamp(g.at(cx, cy, c) * light, 0.0f, 1.0f);
    }
  } else {
    const float crack = std::clamp(1.0f - border / 1.5f, 0.0f, 1.0f);
    const float relief = std::clamp(border / (cell * 0.5f), 0.0f, 1.0f);
    const float depth = static_cast<float>(art.sliders[1]) / 10.0f;
    const float lift = (static_cast<float>(art.sliders[2]) - 5.0f) * 0.03f + (relief - 0.5f) * depth * 0.15f;
    for (int c = 0; c < 3; ++c) {
      filtered[c] = std::clamp((g.at(x, y, c) + lift) * (1.0f - crack * depth * 0.8f), 0.0f, 1.0f);
    }
  }
}

void gallery_tiles(const Gallery &g, int x, int y, float *filtered) {
  const FilterParams &params = g.params;
  const GalleryParams &art = g.art;
  const bool tiles = params.kind == FilterKind::MosaicTiles;
  const int size = tiles ? static_cast<int>(art.sliders[0]) : 2 + static_cast<int>(art.sliders[0] * 1.5);
  const int tx = x / size;
  const int ty = y / size;
  const int lx = x - tx * size;
  const int ly = y - ty * size;
  if (tiles) {
    const int grout = std::min(static_cast<int>(art.sliders[1]), size - 1);
    const float lum = luma601(g.at(x, y, 0), g.at(x, y, 1), g.at(x, y, 2));
    const bool in_grout = lx < grout || ly < grout;
    const float vary = (unit_hash(109u, tx, ty, 0, 0u) - 0.5f) * 0.12f;
    for (int c = 0; c < 3; ++c) {
      filtered[c] = in_grout ? std::clamp(lum * 0.5f + static_cast<float>(art.sliders[2]) * 0.06f, 0.0f, 1.0f)
                             : std::clamp(g.at(x, y, c) + vary, 0.0f, 1.0f);
    }
  } else {
    const int cx = std::min(tx * size + size / 2, g.w - 1);
    const int cy = std::min(ty * size + size / 2, g.h - 1);
    const float relief = static_cast<float>(art.sliders[1]) / 25.0f * 0.3f;
    const float bevel = lx == 0 || ly == 0 ? relief : lx == size - 1 || ly == size - 1 ? -relief : 0.0f;
    for (int c = 0; c < 3; ++c) {
      filtered[c] = std::clamp(g.at(cx, cy, c) + bevel, 0.0f, 1.0f);
    }
  }
}

void gallery_sketch(const Gallery &g, int x, int y, float *filtered) {
  const FilterParams &params = g.params;
  const GalleryParams &art = g.art;
  const auto luma = [&](int ax, int ay) {
    return luma601(g.at(ax, ay, 0), g.at(ax, ay, 1), g.at(ax, ay, 2));
  };
  const float lum = luma(x, y);
  const auto streaks = [&](std::uint32_t seed, int dir, int length) {
    float sum = 0.0f;
    for (int k = -length; k <= length; ++k) {
      sum += unit_hash(seed, x + dir * y, (x - dir * y + 2 * k) / 3, 0, 0u);
    }
    return sum / static_cast<float>(2 * length + 1);
  };
  float paper = 0.0f;
  if (params.kind == FilterKind::Charcoal) {
    const int length = 2 + static_cast<int>(art.sliders[0]);
    const float edge = std::abs(luma(x + 1, y) - luma(x - 1, y)) + std::abs(luma(x, y + 1) - luma(x, y - 1));
    const float shade =
        lum - static_cast<float>(art.sliders[2]) / 100.0f + 0.5f - edge * static_cast<float>(art.sliders[1]);
    paper = std::clamp((shade - 0.5f + (streaks(113u, -1, length) - 0.5f) * 0.6f) * 4.0f + 0.5f, 0.0f, 1.0f);
  } else if (params.kind == FilterKind::ChalkCharcoal) {
    const float pressure = 0.3f + static_cast<float>(art.sliders[2]) * 0.1f;
    const float dark = 0.5f - static_cast<float>(art.sliders[0]) / 40.0f;
    const float light = 0.5f + static_cast<float>(art.sliders[1]) / 40.0f;
    paper = 0.5f;
    if (lum < dark + 0.1f) {
      paper = std::clamp(
          0.5f - (dark + 0.1f - lum) * 4.0f * pressure - (streaks(127u, -1, 4) - 0.5f) * pressure, 0.0f, 0.5f);
    } else if (lum > light - 0.1f) {
      paper = std::clamp(
          0.5f + (lum - light + 0.1f) * 4.0f * pressure + (streaks(131u, 1, 4) - 0.5f) * pressure, 0.5f, 1.0f);
    }
  } else if (params.kind == FilterKind::BasRelief) {
    const float gx = luma(x + 1, y) - luma(x - 1, y);
    const float gy = luma(x, y + 1) - luma(x, y - 1);
    const int *light = kLightDirections[std::clamp(static_cast<int>(art.sliders[2]), 0, 7)];
    paper = std::clamp(0.5f + (gx * light[0] + gy * light[1]) * static_cast<float>(art.sliders[0]) * 0.6f, 0.0f,
                       1.0f);
  } else {
    const float bands = 1.5f + static_cast<float>(art.sliders[0]) * 0.35f;
    const float v = 0.5f + 0.5f * std::sin(lum * 3.14159265f * 2.0f * bands);
    filtered[0] = filtered[1] = filtered[2] = v;
  }
  if (params.kind != FilterKind::Chrome) {
    for (int c = 0; c < 3; ++c) {
      const float fg = static_cast<float>(art.foreground[static_cast<std::size_t>(c)]) / 255.0f;
      const float bg = static_cast<float>(art.background[static_cast<std::size_t>(c)]) / 255.0f;
      filtered[c] = fg + (bg - fg) * paper;
    }
  }
}

void gallery_paint_daubs(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const float k = static_cast<float>(art.sliders[1]) / 10.0f;
  const int type = std::clamp(static_cast<int>(art.sliders[2]), 0, 5);
  const int reach = type == 3 || type == 4 ? 2 : 1;
  const float rough = (unit_hash(211u, x, y, 0, 0u) - 0.5f) * 0.2f * k;
  const bool sparkle = type == 5 && unit_hash(223u, x, y, 0, 0u) > 0.985f;
  for (int c = 0; c < 3; ++c) {
    float mean = 0.0f;
    for (int dy = -reach; dy <= reach; ++dy) {
      for (int dx = -reach; dx <= reach; ++dx) {
        mean += g.at(x + dx, y + dy, c);
      }
    }
    mean /= static_cast<float>((2 * reach + 1) * (2 * reach + 1));
    const float v = g.at(x, y, c);
    float out = type == 4 ? v + (mean - v) * std::min(1.0f, k) : v + (v - mean) * k;
    if (type == 1) {
      out += std::abs(rough);
    } else if (type == 2) {
      out -= std::abs(rough);
    } else if (sparkle) {
      out += (1.0f - out) * 0.7f;
    }
    filtered[c] = std::clamp(out, 0.0f, 1.0f);
  }
}

void gallery_palette_knife(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const float soft = static_cast<float>(art.sliders[2]) / 10.0f;
  for (int c = 0; c < 3; ++c) {
    const float v = g.at(x, y, c);
    filtered[c] = g.posterize(v) + (v - g.posterize(v)) * soft;
  }
}

void gallery_sponge(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const float cell = 2.0f + static_cast<float>(art.sliders[0]) * 1.5f;
  const float blob = value_noise(137u, x / cell, y / cell) * 0.6f +
                     value_noise(139u, x / (cell * 0.5f), y / (cell * 0.5f)) * 0.4f;
  const float pit = std::clamp((blob - 0.55f) * 6.0f, 0.0f, 1.0f);
  const float k = static_cast<float>(art.sliders[1]) / 25.0f * 0.6f;
  for (int c = 0; c < 3; ++c) {
    filtered[c] = std::clamp(g.at(x, y, c) * (1.0f - pit * k), 0.0f, 1.0f);
  }
}

void gallery_neon_glow(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(g.w) + static_cast<std::size_t>(x);
  const float e = std::min(1.0f, (g.edge[i * 3] + g.edge[i * 3 + 1] + g.edge[i * 3 + 2]) / 3.0f * g.scale);
  const float lum = luma601(g.at(x, y, 0), g.at(x, y, 1), g.at(x, y, 2));
  const float glow = std::clamp(e * static_cast<float>(art.sliders[1]) / 15.0f, 0.0f, 1.0f);
  for (int c = 0; c < 3; ++c) {
    const float tint = static_cast<float>(art.foreground[static_cast<std::size_t>(c)]) / 255.0f;
    filtered[c] = std::clamp(lum * 0.35f + tint * glow, 0.0f, 1.0f);
  }
}

void gallery_pen(const Gallery &g, int x, int y, float *filtered) {
  const FilterParams &params = g.params;
  const GalleryParams &art = g.art;
  const auto luma = [&](int ax, int ay) {
    return luma601(g.at(ax, ay, 0), g.at(ax, ay, 1), g.at(ax, ay, 2));
  };
  const float lum = luma(x, y);
  float paper = 0.0f;
  if (params.kind == FilterKind::GraphicPen) {
    const int length = 1 + static_cast<int>(art.sliders[0]);
    float streak = 0.0f;
    const int direction = static_cast<int>(art.sliders[2]);
    const int line = direction == 0 ? x + y : direction == 1 ? y : direction == 2 ? x - y : x;
    const int along = direction == 0 ? x - y : direction == 1 ? 2 * x : direction == 2 ? x + y : 2 * y;
    for (int k = -length; k <= length; ++k) {
      streak += unit_hash(149u, line, (along + 2 * k) / 3, 0, 0u);
    }
    streak /= static_cast<float>(2 * length + 1);
    paper = lum + (streak - 0.5f) * 0.9f > static_cast<float>(art.sliders[1]) / 100.0f ? 1.0f : 0.0f;
  } else if (params.kind == FilterKind::HalftonePattern) {
    const int cell = 2 + static_cast<int>(art.sliders[0]) * 2;
    const int pattern = static_cast<int>(art.sliders[2]);
    const float half = cell * 0.5f;
    float d = 0.0f;
    if (pattern == 1) {
      const float r = std::hypot(static_cast<float>(x) + 0.5f - g.w * 0.5f, static_cast<float>(y) + 0.5f - g.h * 0.5f);
      d = std::abs(std::fmod(r, static_cast<float>(cell)) - half) / half;
    } else if (pattern == 2) {
      d = std::abs(static_cast<float>(y % cell) + 0.5f - half) / half;
    } else {
      d = std::hypot(static_cast<float>(x % cell) + 0.5f - half, static_cast<float>(y % cell) + 0.5f - half) /
          half;
    }
    const float radius = std::sqrt(std::max(0.0f, 1.0f - lum)) * 1.1f;
    const float k = 2.0f + static_cast<float>(art.sliders[1]) * 0.6f;
    paper = std::clamp((d - radius) * k + 0.5f, 0.0f, 1.0f);
  } else {
    const float t = static_cast<float>(art.sliders[0]) / 50.0f;
    const auto tone = [&](int ax, int ay) { return std::clamp((luma(ax, ay) - t) / 0.08f + 0.5f, 0.0f, 1.0f); };
    const int *light = kLightDirections[std::clamp(static_cast<int>(art.sliders[2]), 0, 7)];
    const float shade = (tone(x + light[0], y + light[1]) - tone(x - light[0], y - light[1])) * 0.4f;
    paper = std::clamp(0.25f + tone(x, y) * 0.5f + shade, 0.0f, 1.0f);
  }
  for (int c = 0; c < 3; ++c) {
    const float fg = static_cast<float>(art.foreground[static_cast<std::size_t>(c)]) / 255.0f;
    const float bg = static_cast<float>(art.background[static_cast<std::size_t>(c)]) / 255.0f;
    filtered[c] = fg + (bg - fg) * paper;
  }
}

void gallery_water_paper(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const int length = static_cast<int>(art.sliders[0]) / 3;
  const bool vertical = unit_hash(151u, x / 3, y / 3, 0, 0u) < 0.5f;
  float acc[3] = {0, 0, 0};
  for (int k = -length; k <= length; ++k) {
    for (int c = 0; c < 3; ++c) {
      acc[c] += vertical ? g.at(x, y + k, c) : g.at(x + k, y, c);
    }
  }
  const float inv = 1.0f / static_cast<float>(2 * length + 1);
  const float gain = 0.2f + static_cast<float>(art.sliders[2]) / 80.0f;
  const float lift = (static_cast<float>(art.sliders[1]) - 50.0f) / 100.0f * 0.5f;
  for (int c = 0; c < 3; ++c) {
    filtered[c] = std::clamp((acc[c] * inv - 0.5f) * gain + 0.5f + lift, 0.0f, 1.0f);
  }
}

void gallery_crayon(const Gallery &g, int x, int y, float *filtered) {
  const FilterParams &params = g.params;
  const GalleryParams &art = g.art;
  const float lum = luma601(g.at(x, y, 0), g.at(x, y, 1), g.at(x, y, 2));
  if (params.kind == FilterKind::ConteCrayon) {
    const float canvas_tex =
        ((x % 6 == 0) || (y % 6 == 0) ? -0.06f : 0.0f) + (unit_hash(157u, x, y, 0, 0u) - 0.5f) * 0.06f;
    const float dark = static_cast<float>(art.sliders[0]) / 15.0f;
    const float light = static_cast<float>(art.sliders[1]) / 15.0f;
    const float paper =
        lum < 0.5f ? 0.5f - (0.5f - lum) * 2.0f * dark * 0.5f : 0.5f + (lum - 0.5f) * 2.0f * light * 0.5f;
    const float p = std::clamp(paper + canvas_tex, 0.0f, 1.0f);
    for (int c = 0; c < 3; ++c) {
      const float fg = static_cast<float>(art.foreground[static_cast<std::size_t>(c)]) / 255.0f;
      const float bg = static_cast<float>(art.background[static_cast<std::size_t>(c)]) / 255.0f;
      filtered[c] = fg + (bg - fg) * p;
    }
  } else if (params.kind == FilterKind::AngledStrokes || params.kind == FilterKind::SprayedStrokes) {
    const bool angled = params.kind == FilterKind::AngledStrokes;
    const int length = angled ? static_cast<int>(art.sliders[1]) / 3 : 1 + static_cast<int>(art.sliders[0]) / 3;
    const bool up = angled ? lum > static_cast<float>(art.sliders[0]) / 100.0f : true;
    const int direction = angled ? (up ? 0 : 2) : static_cast<int>(art.sliders[2]);
    const int step_x = direction == 3 ? 0 : 1;
    const int step_y = direction == 0 ? -1 : direction == 1 ? 0 : 1;
    int ox = 0;
    int oy = 0;
    if (!angled) {
      const float r = static_cast<float>(art.sliders[1]);
      ox = static_cast<int>(std::lround((unit_hash(163u, x, y, 0, 0u) - 0.5f) * 2.0f * r));
      oy = static_cast<int>(std::lround((unit_hash(167u, x, y, 0, 0u) - 0.5f) * 2.0f * r));
    }
    float acc[3] = {0, 0, 0};
    float streak = 0.0f;
    for (int k = -length; k <= length; ++k) {
      const int sx = x + ox + k * step_x;
      const int sy = y + oy + k * step_y;
      for (int c = 0; c < 3; ++c) {
        acc[c] += g.at(sx, sy, c);
      }
      streak += unit_hash(173u, up ? x + y : x - y, ((up ? x - y : x + y) + 2 * k) / 4, 0, 0u);
    }
    const float inv = 1.0f / static_cast<float>(2 * length + 1);
    const float texture = angled ? (streak * inv - 0.5f) * static_cast<float>(art.sliders[2]) * 0.06f : 0.0f;
    for (int c = 0; c < 3; ++c) {
      filtered[c] = std::clamp(acc[c] * inv + texture, 0.0f, 1.0f);
    }
  } else {
    const float k = 1.0f + static_cast<float>(art.sliders[2]) / 10.0f;
    const float press = static_cast<float>(art.sliders[1]) * 0.02f;
    for (int c = 0; c < 3; ++c) {
      filtered[c] = std::clamp((g.at(x, y, c) - 0.5f) * k + 0.5f - press, 0.0f, 1.0f);
    }
  }
}

float texture_weave(int texture, float scale, int ax, int ay) {
  const float fx = static_cast<float>(ax);
  const float fy = static_cast<float>(ay);
  if (texture == 0) {
    const float row = 8.0f * scale;
    const int course = static_cast<int>(std::floor(fy / row));
    const float shift = course % 2 ? 8.0f * scale : 0.0f;
    const float bx = std::fmod(fx + shift, 16.0f * scale);
    const float by = fy - static_cast<float>(course) * row;
    const float mortar = std::min({bx, 16.0f * scale - bx, by, row - by});
    return std::clamp(mortar / 1.5f, 0.0f, 1.0f) * 1.6f - 0.8f +
           (unit_hash(193u, ax / 2, ay / 2, 0, 0u) - 0.5f) * 0.3f;
  }
  if (texture == 3) {
    return (value_noise(197u, fx / (3.0f * scale), fy / (3.0f * scale)) * 0.6f +
            value_noise(199u, fx / (1.2f * scale), fy / (1.2f * scale)) * 0.4f - 0.5f) *
           2.0f;
  }
  const float period = (texture == 1 ? 4.0f : 6.0f) * scale;
  const int cell = std::max(1, static_cast<int>(2.0f * scale));
  const float rough = texture == 1 ? 1.2f : 0.6f;
  return std::sin(6.2831853f * fx / period) * std::sin(6.2831853f * fy / period) +
         (unit_hash(191u, ax / cell, ay / cell, 0, 0u) - 0.5f) * rough;
}

void gallery_texture(const Gallery &g, int x, int y, float *filtered) {
  const FilterParams &params = g.params;
  const GalleryParams &art = g.art;
  const float lum = luma601(g.at(x, y, 0), g.at(x, y, 1), g.at(x, y, 2));
  const int texture = params.kind == FilterKind::Texturizer ? std::clamp(static_cast<int>(art.sliders[2]), 0, 3) : 2;
  const auto weave = [&](float scale, int ax, int ay) { return texture_weave(texture, scale, ax, ay); };
  const auto relief = [&](float scale) {
    return (weave(scale, x - 1, y - 1) - weave(scale, x + 1, y + 1)) * 0.5f;
  };
  const auto diagonal = [&](int length, int dir, int c) {
    float sum = 0.0f;
    for (int k = -length; k <= length; ++k) {
      sum += g.at(x + k, y + dir * k, c);
    }
    return sum / static_cast<float>(2 * length + 1);
  };
  if (params.kind == FilterKind::ColoredPencil) {
    const int width = std::max(1, static_cast<int>(art.sliders[0]) / 2);
    float hatch = 0.0f;
    for (int k = -width; k <= width; ++k) {
      hatch += unit_hash(179u, x + y + k, (x - y) / 6, 0, 0u);
    }
    hatch /= static_cast<float>(2 * width + 1);
    const bool stroke = hatch < (1.0f - lum) * (0.4f + static_cast<float>(art.sliders[1]) / 15.0f * 0.6f) + 0.15f;
    const float paper = static_cast<float>(art.sliders[2]) / 50.0f;
    for (int c = 0; c < 3; ++c) {
      const float bg = static_cast<float>(art.background[static_cast<std::size_t>(c)]) / 255.0f * paper;
      filtered[c] = stroke ? g.at(x, y, c) : bg;
    }
  } else if (params.kind == FilterKind::Fresco) {
    const float texture =
        (unit_hash(181u, x / 2, y / 2, 0, 0u) - 0.5f) * static_cast<float>(art.sliders[2] - 1.0) * 0.05f;
    for (int c = 0; c < 3; ++c) {
      filtered[c] = std::clamp((g.posterize(g.at(x, y, c)) - 0.5f) * 1.4f + 0.45f + texture, 0.0f, 1.0f);
    }
  } else if (params.kind == FilterKind::RoughPastels) {
    const int length = static_cast<int>(art.sliders[0]) / 4;
    const float shade = relief(1.0f) * static_cast<float>(art.sliders[2]) / 50.0f * 0.3f;
    const float detail = static_cast<float>(art.sliders[1]) / 20.0f;
    for (int c = 0; c < 3; ++c) {
      const float stroke = diagonal(length, -1, c);
      filtered[c] = std::clamp(stroke + (g.at(x, y, c) - stroke) * detail + shade, 0.0f, 1.0f);
    }
  } else if (params.kind == FilterKind::SmudgeStick) {
    const int length = 1 + static_cast<int>(art.sliders[0]);
    const float edge0 = 1.0f - static_cast<float>(art.sliders[1]) / 20.0f * 0.5f;
    const float t = std::clamp((lum - edge0) / std::max(0.05f, 1.0f - edge0), 0.0f, 1.0f);
    const float glow =
        art.sliders[1] > 0.0 ? t * t * (3.0f - 2.0f * t) * static_cast<float>(art.sliders[2]) / 10.0f : 0.0f;
    for (int c = 0; c < 3; ++c) {
      const float v = diagonal(length, 1, c);
      filtered[c] = std::clamp(v + (1.0f - v) * glow, 0.0f, 1.0f);
    }
  } else {
    const bool under = params.kind == FilterKind::Underpainting;
    const float scale = under ? 1.0f : static_cast<float>(art.sliders[0]) / 100.0f;
    const float amount =
        under ? static_cast<float>(art.sliders[1]) / 40.0f * static_cast<float>(art.sliders[2]) / 50.0f
              : static_cast<float>(art.sliders[1]) / 50.0f;
    const float shade = relief(scale) * amount * 0.6f;
    for (int c = 0; c < 3; ++c) {
      filtered[c] = std::clamp(g.at(x, y, c) + shade, 0.0f, 1.0f);
    }
  }
}

void gallery_diffuse_glow(const Gallery &g, int x, int y, float *filtered) {
  const GalleryParams &art = g.art;
  const float lum = luma601(g.at(x, y, 0), g.at(x, y, 1), g.at(x, y, 2));
  const float clear = static_cast<float>(art.sliders[2]) / 20.0f;
  const float t = std::clamp((lum - clear * 0.9f) / std::max(0.05f, 1.0f - clear * 0.9f), 0.0f, 1.0f);
  const float glow =
      std::clamp(static_cast<float>(art.sliders[1]) / 20.0f * t * t * (3.0f - 2.0f * t) * 1.5f, 0.0f, 1.0f);
  const bool grain = unit_hash(17u, x, y, 0, 0u) < static_cast<float>(art.sliders[0]) / 10.0f * glow * 0.5f;
  for (int c = 0; c < 3; ++c) {
    const float bg = static_cast<float>(art.background[static_cast<std::size_t>(c)]) / 255.0f;
    const float v = g.at(x, y, c) + (bg - g.at(x, y, c)) * glow;
    filtered[c] = grain ? std::clamp(v * 0.55f, 0.0f, 1.0f) : v;
  }
}

void gallery_posterize(const Gallery &g, int x, int y, float *filtered) {
  for (int c = 0; c < 3; ++c) {
    filtered[c] = g.posterize(g.at(x, y, c));
  }
}
void gallery_pixel(const Gallery &g, int x, int y, float *filtered) {
  switch (g.params.kind) {
  case FilterKind::GlowingEdges:
    return gallery_glowing_edges(g, x, y, filtered);
  case FilterKind::PosterEdges:
    return gallery_poster_edges(g, x, y, filtered);
  case FilterKind::Photocopy:
    return gallery_photocopy(g, x, y, filtered);
  case FilterKind::Grain:
    return gallery_grain(g, x, y, filtered);
  case FilterKind::InkOutlines:
    return gallery_ink_outlines(g, x, y, filtered);
  case FilterKind::Glass:
  case FilterKind::OceanRipple:
    return gallery_glass_ripple(g, x, y, filtered);
  case FilterKind::Stamp:
  case FilterKind::TornEdges:
  case FilterKind::Reticulation:
  case FilterKind::NotePaper:
    return gallery_paper_tone(g, x, y, filtered);
  case FilterKind::FilmGrain:
    return gallery_film_grain(g, x, y, filtered);
  case FilterKind::DryBrush:
    return gallery_dry_brush(g, x, y, filtered);
  case FilterKind::PlasticWrap:
    return gallery_plastic_wrap(g, x, y, filtered);
  case FilterKind::Watercolor:
    return gallery_watercolor(g, x, y, filtered);
  case FilterKind::AccentedEdges:
    return gallery_accented_edges(g, x, y, filtered);
  case FilterKind::DarkStrokes:
  case FilterKind::Crosshatch:
    return gallery_diagonal_strokes(g, x, y, filtered);
  case FilterKind::Spatter:
    return gallery_spatter(g, x, y, filtered);
  case FilterKind::StainedGlass:
  case FilterKind::Craquelure:
    return gallery_cells(g, x, y, filtered);
  case FilterKind::MosaicTiles:
  case FilterKind::Patchwork:
    return gallery_tiles(g, x, y, filtered);
  case FilterKind::Charcoal:
  case FilterKind::ChalkCharcoal:
  case FilterKind::BasRelief:
  case FilterKind::Chrome:
    return gallery_sketch(g, x, y, filtered);
  case FilterKind::PaintDaubs:
    return gallery_paint_daubs(g, x, y, filtered);
  case FilterKind::PaletteKnife:
    return gallery_palette_knife(g, x, y, filtered);
  case FilterKind::Sponge:
    return gallery_sponge(g, x, y, filtered);
  case FilterKind::NeonGlow:
    return gallery_neon_glow(g, x, y, filtered);
  case FilterKind::GraphicPen:
  case FilterKind::HalftonePattern:
  case FilterKind::Plaster:
    return gallery_pen(g, x, y, filtered);
  case FilterKind::WaterPaper:
    return gallery_water_paper(g, x, y, filtered);
  case FilterKind::ConteCrayon:
  case FilterKind::AngledStrokes:
  case FilterKind::SprayedStrokes:
  case FilterKind::SumiE:
    return gallery_crayon(g, x, y, filtered);
  case FilterKind::ColoredPencil:
  case FilterKind::Fresco:
  case FilterKind::RoughPastels:
  case FilterKind::SmudgeStick:
  case FilterKind::Underpainting:
  case FilterKind::Texturizer:
    return gallery_texture(g, x, y, filtered);
  case FilterKind::DiffuseGlow:
    return gallery_diffuse_glow(g, x, y, filtered);
  default:
    return gallery_posterize(g, x, y, filtered);
  }
}
}

IRect apply_gallery(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const IRect canvas = raster.canvas();
  const std::size_t n = static_cast<std::size_t>(canvas.w) * static_cast<std::size_t>(canvas.h);
  Raster smooth = raster;
  const bool wants_edges = gallery_wants_edges(params);
  const bool surface = gallery_surface(params);
  const double soften = gallery_soften(params);
  if (soften > 0.0) {
    const FilterParams blur = surface
                                  ? FilterParams(FilterKind::SurfaceBlur, SurfaceBlurParams{std::max(1.0, std::round(soften)), 40})
                                  : FilterParams(FilterKind::GaussianBlur, RadiusParams{soften});
    apply_filter(smooth, blur, pool, nullptr);
  }
  Gallery g(params, canvas.w, canvas.h, canvas_rgba(smooth, pool));
  if (wants_edges) {
    gallery_edges(g, pool);
  }
  if (params.kind == FilterKind::Photocopy) {
    photocopy_dark(g, pool);
  }
  if (wants_edges) {
    g.scale = edge_scale(g.edge, n);
  }
  g.levels = gallery_levels(params);
  const Raster source = raster;
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *orig, float *filtered) {
                            gallery_pixel(g, x, y, filtered);
                            filtered[3] = unorm8(orig[3]);
                          });
}

IRect apply_hdr_toning(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const HdrToningParams &hdr = params.as<HdrToningParams>();
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const IRect canvas = raster.canvas();
  const int w = canvas.w;
  const int h = canvas.h;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  const std::vector<std::uint8_t> px = canvas_rgba(raster, pool);
  auto lin = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
  std::vector<float> table(256);
  for (int i = 0; i < 256; ++i) {
    table[static_cast<std::size_t>(i)] = lin(static_cast<float>(i) / 255.0f);
  }
  std::vector<float> logl(n);
  double key = 0.0;
  std::size_t counted = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const float y = 0.2126f * table[px[i * 4]] + 0.7152f * table[px[i * 4 + 1]] + 0.0722f * table[px[i * 4 + 2]];
    logl[i] = std::log2(y + 1e-4f);
    if (px[i * 4 + 3] > 0) {
      key += logl[i];
      ++counted;
    }
  }
  const float mid = counted ? static_cast<float>(key / static_cast<double>(counted)) : -2.0f;
  const int r = std::max(1, static_cast<int>(std::lround(hdr.radius * 0.58)));
  std::vector<float> base = plane_box(plane_box(plane_box(logl, w, h, r, pool), w, h, r, pool), w, h, r, pool);
  const float sigma = static_cast<float>(hdr.strength);
  const float inv_gamma = 1.0f / static_cast<float>(hdr.gamma);
  const float exposure = static_cast<float>(hdr.exposure);
  const float detail = 1.0f + static_cast<float>(hdr.detail) / 100.0f;
  const float shadow = static_cast<float>(hdr.shadow) / 100.0f;
  const float highlight = static_cast<float>(hdr.highlight) / 100.0f;
  auto srgb = [](float v) {
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(std::max(v, 0.0f), 1.0f / 2.4f) - 0.055f;
  };
  const Raster source = raster;
  run_pixel_filter(
      raster, source, region, pool, selection, [&](int x, int y, const std::uint8_t *orig, float *filtered) {
        const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
        const float d0 = logl[i] - base[i];
        const float edge = std::exp(-(d0 * d0) / (2.0f * sigma * sigma));
        const float b = base[i] + d0 * (1.0f - edge);
        const float dt = logl[i] - b;
        const float out_log = (b - mid) * inv_gamma + mid + dt * detail + exposure;
        float l = std::clamp(std::exp2(out_log), 0.0f, 1.0f);
        l += shadow * 0.5f * (1.0f - l) * (1.0f - l) * (1.0f - l) * 4.0f * l;
        l += highlight * 0.5f * l * l * (1.0f - l) * 4.0f;
        l = std::clamp(l, 0.0f, 1.0f);
        const float y0 = std::exp2(logl[i]) - 1e-4f;
        const float ratio = y0 > 1e-5f ? l / y0 : 1.0f;
        for (int c = 0; c < 3; ++c) {
          filtered[c] = std::clamp(srgb(table[orig[c]] * ratio), 0.0f, 1.0f);
        }
        filtered[3] = unorm8(orig[3]);
      });
  if (hdr.vibrance != 0.0 || hdr.saturation != 0.0) {
    CameraRawParams color;
    color.vibrance = hdr.vibrance;
    color.saturation = hdr.saturation;
    apply_filter(raster, FilterParams(FilterKind::CameraRaw, color), pool, selection);
  }
  return region;
}

IRect apply_oil_paint(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const OilPaintParams &oil = params.as<OilPaintParams>();
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const IRect canvas = raster.canvas();
  const int w = canvas.w;
  const int h = canvas.h;
  Raster base = raster;
  if (oil.cleanliness > 0.0) {
    apply_filter(base, FilterParams(FilterKind::GaussianBlur, RadiusParams{oil.cleanliness * 0.3}), pool, nullptr);
  }
  const std::vector<std::uint8_t> px = canvas_rgba(base, pool);
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  std::vector<float> planes[5];
  for (auto &p : planes) {
    p.resize(n);
  }
  for (std::size_t i = 0; i < n; ++i) {
    const float r = unorm8(px[i * 4]);
    const float g = unorm8(px[i * 4 + 1]);
    const float b = unorm8(px[i * 4 + 2]);
    const float l = luma601(r, g, b);
    planes[0][i] = r;
    planes[1][i] = g;
    planes[2][i] = b;
    planes[3][i] = l;
    planes[4][i] = l * l;
  }
  const int k = std::max(1, static_cast<int>(std::lround(oil.stylization * 1.5)));
  const int half = std::max(1, k / 2);
  std::vector<float> mean[5];
  for (int c = 0; c < 5; ++c) {
    mean[c] = plane_box(planes[c], w, h, half, pool);
  }
  std::vector<float> paint(n * 3);
  std::vector<float> lum(n);
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t yy) {
    const int y = static_cast<int>(yy);
    for (int x = 0; x < w; ++x) {
      float best = 1e9f;
      std::size_t pick = 0;
      for (int q = 0; q < 4; ++q) {
        const int qx = std::clamp(x + (q % 2 == 0 ? -half : half), 0, w - 1);
        const int qy = std::clamp(y + (q < 2 ? -half : half), 0, h - 1);
        const std::size_t j = static_cast<std::size_t>(qy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(qx);
        const float var = mean[4][j] - mean[3][j] * mean[3][j];
        if (var < best) {
          best = var;
          pick = j;
        }
      }
      const std::size_t i = yy * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
      for (int c = 0; c < 3; ++c) {
        paint[i * 3 + static_cast<std::size_t>(c)] = mean[c][pick];
      }
      lum[i] = mean[3][pick];
    }
  });
  const std::vector<float> relief = plane_box(lum, w, h, 1, pool);
  const float a = static_cast<float>(oil.angle) * kPiF / 180.0f;
  const float lx = std::cos(a);
  const float ly = -std::sin(a);
  const float shine = static_cast<float>(oil.shine) * 1.5f;
  const Raster source = raster;
  return run_pixel_filter(
      raster, source, region, pool, selection, [&](int x, int y, const std::uint8_t *orig, float *filtered) {
        const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
        const auto at = [&](int xx, int yy2) {
          return relief[static_cast<std::size_t>(std::clamp(yy2, 0, h - 1)) * static_cast<std::size_t>(w) +
                        static_cast<std::size_t>(std::clamp(xx, 0, w - 1))];
        };
        const float gx = at(x + 1, y) - at(x - 1, y);
        const float gy = at(x, y + 1) - at(x, y - 1);
        const float shade = (gx * lx + gy * ly) * shine;
        for (int c = 0; c < 3; ++c) {
          filtered[c] = std::clamp(paint[i * 3 + static_cast<std::size_t>(c)] + shade, 0.0f, 1.0f);
        }
        filtered[3] = unorm8(orig[3]);
      });
}

}
}
