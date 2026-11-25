#include "editor/operators/filter.hpp"

#include "editor/operators/blend.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/operators/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>

#include "filter_internal.hpp"

namespace editor {

using namespace filter_internal;

namespace {

constexpr double kBoxSigma = 2.0;

std::vector<Box> box_plan(double sigma) {
  const int d = static_cast<int>(std::floor(sigma * 3.0 * std::sqrt(2.0 * 3.14159265358979323846) / 4.0 + 0.5));
  if (d % 2 == 1) {
    return {{(d - 1) / 2, (d - 1) / 2}, {(d - 1) / 2, (d - 1) / 2}, {(d - 1) / 2, (d - 1) / 2}};
  }
  return {{d / 2, d / 2 - 1}, {d / 2 - 1, d / 2}, {d / 2, d / 2}};
}

void box_row(const float *in, float *out, int n, const Box &b) {
  const float inv = 1.0f / static_cast<float>(b.left + b.right + 1);
  float sum[4] = {0, 0, 0, 0};
  for (int j = -b.left; j <= b.right; ++j) {
    const float *p = in + static_cast<std::size_t>(std::min(std::max(j, 0), n - 1)) * 4;
    for (int c = 0; c < 4; ++c) {
      sum[c] += p[c];
    }
  }
  auto step = [&](int i, const float *add, const float *sub) {
    for (int c = 0; c < 4; ++c) {
      out[static_cast<std::size_t>(i) * 4 + c] = sum[c] * inv;
    }
    for (int c = 0; c < 4; ++c) {
      sum[c] += add[c] - sub[c];
    }
  };
  auto clamped = [&](int i) {
    step(i, in + static_cast<std::size_t>(std::min(i + b.right + 1, n - 1)) * 4,
         in + static_cast<std::size_t>(std::max(i - b.left, 0)) * 4);
  };
  const int head = std::min(b.left, n);
  const int tail = std::max(head, n - b.right - 1);
  int i = 0;
  for (; i < head; ++i) {
    clamped(i);
  }
  for (; i < tail; ++i) {
    step(i, in + static_cast<std::size_t>(i + b.right + 1) * 4, in + static_cast<std::size_t>(i - b.left) * 4);
  }
  for (; i < n; ++i) {
    clamped(i);
  }
}

void box_columns(const float *in, float *out, int width, int rows, const Box &b, ThreadPool &pool) {
  const std::size_t row = static_cast<std::size_t>(width) * 4;
  const float inv = 1.0f / static_cast<float>(b.left + b.right + 1);
  constexpr int kStrip = 256;
  const int strips = (width + kStrip - 1) / kStrip;
  pool.parallel_for(static_cast<std::size_t>(strips), [&](std::size_t s) {
    const std::size_t x0 = s * kStrip * 4;
    const std::size_t x1 = std::min(row, x0 + kStrip * 4);
    std::vector<float> sum(x1 - x0, 0.0f);
    for (int j = -b.left; j <= b.right; ++j) {
      const float *p = in + static_cast<std::size_t>(std::min(std::max(j, 0), rows - 1)) * row;
      for (std::size_t k = x0; k < x1; ++k) {
        sum[k - x0] += p[k];
      }
    }
    for (int i = 0; i < rows; ++i) {
      float *o = out + static_cast<std::size_t>(i) * row;
      const float *add = in + static_cast<std::size_t>(std::min(i + b.right + 1, rows - 1)) * row;
      const float *sub = in + static_cast<std::size_t>(std::max(i - b.left, 0)) * row;
      for (std::size_t k = x0; k < x1; ++k) {
        o[k] = sum[k - x0] * inv;
        sum[k - x0] += add[k] - sub[k];
      }
    }
  });
}

}

const NameEntry<FilterKind> kFilterKindNames[117] = {
    {"gaussian_blur", FilterKind::GaussianBlur},
    {"unsharp_mask", FilterKind::UnsharpMask},
    {"add_noise", FilterKind::AddNoise},
    {"box_blur", FilterKind::BoxBlur},
    {"motion_blur", FilterKind::MotionBlur},
    {"high_pass", FilterKind::HighPass},
    {"minimum", FilterKind::Minimum},
    {"maximum", FilterKind::Maximum},
    {"emboss", FilterKind::Emboss},
    {"find_edges", FilterKind::FindEdges},
    {"twirl", FilterKind::Twirl},
    {"pinch", FilterKind::Pinch},
    {"spherize", FilterKind::Spherize},
    {"polar", FilterKind::Polar},
    {"ripple", FilterKind::Ripple},
    {"clouds", FilterKind::Clouds},
    {"difference_clouds", FilterKind::DifferenceClouds},
    {"mosaic", FilterKind::Mosaic},
    {"solarize", FilterKind::Solarize},
    {"wave", FilterKind::Wave},
    {"zigzag", FilterKind::ZigZag},
    {"crystallize", FilterKind::Crystallize},
    {"pointillize", FilterKind::Pointillize},
    {"blur", FilterKind::Blur},
    {"blur_more", FilterKind::BlurMore},
    {"sharpen", FilterKind::Sharpen},
    {"sharpen_more", FilterKind::SharpenMore},
    {"average", FilterKind::Average},
    {"median", FilterKind::Median},
    {"diffuse", FilterKind::Diffuse},
    {"wind", FilterKind::Wind},
    {"offset", FilterKind::Offset},
    {"dust_scratches", FilterKind::DustScratches},
    {"trace_contour", FilterKind::TraceContour},
    {"tiles", FilterKind::Tiles},
    {"custom", FilterKind::Custom},
    {"fibers", FilterKind::Fibers},
    {"despeckle", FilterKind::Despeckle},
    {"hsb_hsl", FilterKind::HsbHsl},
    {"surface_blur", FilterKind::SurfaceBlur},
    {"shadows_highlights", FilterKind::ShadowsHighlights},
    {"lens_flare", FilterKind::LensFlare},
    {"tilt_shift", FilterKind::TiltShift},
    {"iris_blur", FilterKind::IrisBlur},
    {"field_blur", FilterKind::FieldBlur},
    {"camera_raw", FilterKind::CameraRaw},
    {"smart_sharpen", FilterKind::SmartSharpen},
    {"reduce_noise", FilterKind::ReduceNoise},
    {"color_halftone", FilterKind::ColorHalftone},
    {"oil_paint", FilterKind::OilPaint},
    {"hdr_toning", FilterKind::HdrToning},
    {"lens_correction", FilterKind::LensCorrection},
    {"cutout", FilterKind::Cutout},
    {"poster_edges", FilterKind::PosterEdges},
    {"glowing_edges", FilterKind::GlowingEdges},
    {"photocopy", FilterKind::Photocopy},
    {"grain", FilterKind::Grain},
    {"ink_outlines", FilterKind::InkOutlines},
    {"radial_blur", FilterKind::RadialBlur},
    {"facet", FilterKind::Facet},
    {"fragment", FilterKind::Fragment},
    {"mezzotint", FilterKind::Mezzotint},
    {"smart_blur", FilterKind::SmartBlur},
    {"glass", FilterKind::Glass},
    {"ocean_ripple", FilterKind::OceanRipple},
    {"diffuse_glow", FilterKind::DiffuseGlow},
    {"color_lookup", FilterKind::ColorLookup},
    {"stamp", FilterKind::Stamp},
    {"torn_edges", FilterKind::TornEdges},
    {"reticulation", FilterKind::Reticulation},
    {"note_paper", FilterKind::NotePaper},
    {"film_grain", FilterKind::FilmGrain},
    {"dry_brush", FilterKind::DryBrush},
    {"plastic_wrap", FilterKind::PlasticWrap},
    {"watercolor", FilterKind::Watercolor},
    {"accented_edges", FilterKind::AccentedEdges},
    {"dark_strokes", FilterKind::DarkStrokes},
    {"spatter", FilterKind::Spatter},
    {"crosshatch", FilterKind::Crosshatch},
    {"stained_glass", FilterKind::StainedGlass},
    {"craquelure", FilterKind::Craquelure},
    {"mosaic_tiles", FilterKind::MosaicTiles},
    {"patchwork", FilterKind::Patchwork},
    {"charcoal", FilterKind::Charcoal},
    {"chalk_charcoal", FilterKind::ChalkCharcoal},
    {"bas_relief", FilterKind::BasRelief},
    {"chrome", FilterKind::Chrome},
    {"paint_daubs", FilterKind::PaintDaubs},
    {"palette_knife", FilterKind::PaletteKnife},
    {"sponge", FilterKind::Sponge},
    {"neon_glow", FilterKind::NeonGlow},
    {"graphic_pen", FilterKind::GraphicPen},
    {"halftone_pattern", FilterKind::HalftonePattern},
    {"plaster", FilterKind::Plaster},
    {"water_paper", FilterKind::WaterPaper},
    {"conte_crayon", FilterKind::ConteCrayon},
    {"angled_strokes", FilterKind::AngledStrokes},
    {"sprayed_strokes", FilterKind::SprayedStrokes},
    {"sumi_e", FilterKind::SumiE},
    {"colored_pencil", FilterKind::ColoredPencil},
    {"fresco", FilterKind::Fresco},
    {"rough_pastels", FilterKind::RoughPastels},
    {"smudge_stick", FilterKind::SmudgeStick},
    {"underpainting", FilterKind::Underpainting},
    {"texturizer", FilterKind::Texturizer},
    {"lens_blur", FilterKind::LensBlur},
    {"sharpen_edges", FilterKind::SharpenEdges},
    {"de_interlace", FilterKind::DeInterlace},
    {"ntsc_colors", FilterKind::NtscColors},
    {"shear", FilterKind::Shear},
    {"lighting_effects", FilterKind::LightingEffects},
    {"displace", FilterKind::Displace},
    {"shape_blur", FilterKind::ShapeBlur},
    {"extrude", FilterKind::Extrude},
    {"tree", FilterKind::Tree},
    {"picture_frame", FilterKind::PictureFrame},
    {"flame", FilterKind::Flame},
};

bool parse_filter_kind(const std::string &name, FilterKind &kind) { return find_name(kFilterKindNames, name, kind); }

int blur_taps(double radius) { return std::max(1, static_cast<int>(std::ceil(3.0 * radius))); }

std::vector<float> blur_weights(double radius) {
  const int r = blur_taps(radius);
  std::vector<float> w(static_cast<std::size_t>(2 * r + 1));
  const double s2 = 2.0 * radius * radius;
  double sum = 0.0;
  for (int i = -r; i <= r; ++i) {
    const double v = std::exp(-static_cast<double>(i) * i / s2);
    w[static_cast<std::size_t>(i + r)] = static_cast<float>(v);
    sum += v;
  }
  for (float &v : w) {
    v = static_cast<float>(v / sum);
  }
  return w;
}

IRect apply_filter(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  if (params.kind == FilterKind::AddNoise) {
    return apply_noise(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::MotionBlur) {
    return apply_motion(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Emboss || params.kind == FilterKind::FindEdges) {
    return apply_local(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Minimum || params.kind == FilterKind::Maximum) {
    return apply_extreme(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Twirl || params.kind == FilterKind::Pinch || params.kind == FilterKind::Spherize ||
      params.kind == FilterKind::Polar || params.kind == FilterKind::Ripple || params.kind == FilterKind::Wave ||
      params.kind == FilterKind::ZigZag) {
    return apply_distort(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Clouds || params.kind == FilterKind::DifferenceClouds ||
      params.kind == FilterKind::Fibers) {
    return apply_clouds(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Mosaic || params.kind == FilterKind::Solarize) {
    return apply_mosaic_solarize(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Crystallize || params.kind == FilterKind::Pointillize) {
    return apply_crystallize(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Blur || params.kind == FilterKind::BlurMore || params.kind == FilterKind::Sharpen ||
      params.kind == FilterKind::SharpenMore || params.kind == FilterKind::Despeckle) {
    return apply_small_kernel(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::ColorLookup) {
    return apply_color_lookup(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Average) {
    return apply_average(raster, pool, selection);
  }
  if (params.kind == FilterKind::Median || params.kind == FilterKind::DustScratches) {
    return apply_median(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::SurfaceBlur || params.kind == FilterKind::SmartBlur) {
    return apply_surface_blur(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::TiltShift || params.kind == FilterKind::IrisBlur ||
      params.kind == FilterKind::FieldBlur) {
    return apply_tilt_shift(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::LensFlare) {
    return apply_lens_flare(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::SmartSharpen) {
    return apply_smart_sharpen(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::ReduceNoise) {
    return apply_reduce_noise(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::ColorHalftone) {
    return apply_color_halftone(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::OilPaint) {
    return apply_oil_paint(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Cutout || params.kind == FilterKind::PosterEdges ||
      params.kind == FilterKind::GlowingEdges || params.kind == FilterKind::Photocopy ||
      params.kind == FilterKind::Grain || params.kind == FilterKind::InkOutlines || params.kind == FilterKind::Glass ||
      params.kind == FilterKind::OceanRipple || params.kind == FilterKind::DiffuseGlow ||
      params.kind == FilterKind::Stamp || params.kind == FilterKind::TornEdges ||
      params.kind == FilterKind::Reticulation || params.kind == FilterKind::NotePaper ||
      params.kind == FilterKind::FilmGrain || params.kind == FilterKind::DryBrush ||
      params.kind == FilterKind::PlasticWrap || params.kind == FilterKind::Watercolor ||
      params.kind == FilterKind::AccentedEdges || params.kind == FilterKind::DarkStrokes ||
      params.kind == FilterKind::Spatter || params.kind == FilterKind::Crosshatch ||
      params.kind == FilterKind::StainedGlass || params.kind == FilterKind::Craquelure ||
      params.kind == FilterKind::MosaicTiles || params.kind == FilterKind::Patchwork ||
      params.kind == FilterKind::Charcoal || params.kind == FilterKind::ChalkCharcoal ||
      params.kind == FilterKind::BasRelief || params.kind == FilterKind::Chrome ||
      params.kind == FilterKind::PaintDaubs || params.kind == FilterKind::PaletteKnife ||
      params.kind == FilterKind::Sponge || params.kind == FilterKind::NeonGlow ||
      params.kind == FilterKind::GraphicPen || params.kind == FilterKind::HalftonePattern ||
      params.kind == FilterKind::Plaster || params.kind == FilterKind::WaterPaper ||
      params.kind == FilterKind::ConteCrayon || params.kind == FilterKind::AngledStrokes ||
      params.kind == FilterKind::SprayedStrokes || params.kind == FilterKind::SumiE ||
      params.kind == FilterKind::ColoredPencil || params.kind == FilterKind::Fresco ||
      params.kind == FilterKind::RoughPastels || params.kind == FilterKind::SmudgeStick ||
      params.kind == FilterKind::Underpainting || params.kind == FilterKind::Texturizer) {
    return apply_gallery(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::LensCorrection) {
    return apply_lens_correction(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::SharpenEdges || params.kind == FilterKind::DeInterlace ||
      params.kind == FilterKind::NtscColors || params.kind == FilterKind::Shear) {
    return apply_video(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::LightingEffects) {
    return apply_lighting(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Tree) {
    return apply_tree(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::PictureFrame) {
    return apply_frame(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Flame) {
    return apply_flame(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Displace || params.kind == FilterKind::ShapeBlur || params.kind == FilterKind::Extrude) {
    return apply_extra(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Facet || params.kind == FilterKind::Fragment || params.kind == FilterKind::Mezzotint) {
    return apply_pixelate(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::LensBlur) {
    return apply_lens_blur(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::RadialBlur) {
    return apply_radial_blur(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::HdrToning) {
    return apply_hdr_toning(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::CameraRaw) {
    return apply_camera_raw(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::ShadowsHighlights) {
    return apply_shadows_highlights(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Diffuse || params.kind == FilterKind::Wind) {
    return apply_diffuse_wind(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Offset) {
    return apply_offset(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::TraceContour) {
    return apply_trace_contour(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Tiles) {
    return apply_tiles(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::Custom) {
    return apply_custom(raster, params, pool, selection);
  }
  if (params.kind == FilterKind::HsbHsl) {
    return apply_hsb_hsl(raster, params, pool, selection);
  }
  const IRect canvas = raster.canvas();
  const bool box_kind = params.kind == FilterKind::BoxBlur;
  const int box_r = static_cast<int>(std::lround(params.radius));
  const int r = box_kind ? box_r : blur_taps(params.radius);
  const std::vector<float> w = blur_weights(params.radius);
  const bool blur = params.kind == FilterKind::GaussianBlur || box_kind;
  IRect region = intersect(blur ? expand(raster.bounds(), r) : raster.bounds(), canvas);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  const IRect src_cols = intersect({region.x - r, region.y, region.w + 2 * r, region.h}, canvas);
  const int sw = src_cols.w;
  const std::size_t out_stride = static_cast<std::size_t>(region.w) * 4;
  for (int y0 = region.y; y0 < region.bottom(); y0 += kBandRows) {
    const int rows = std::min(kBandRows, region.bottom() - y0);
    const IRect src = intersect({src_cols.x, y0 - r, sw, rows + 2 * r}, canvas);
    std::vector<std::uint8_t> in(static_cast<std::size_t>(src.w) * static_cast<std::size_t>(src.h) * 4);
    read_pixels(source, src, in.data(), static_cast<std::size_t>(src.w) * 4, pool);
    std::vector<float> h(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(src.h) * 4);
    const bool boxes = box_kind || params.radius >= kBoxSigma;
    const std::vector<Box> plan = box_kind ? std::vector<Box>{Box{box_r, box_r}}
                                  : boxes  ? box_plan(params.radius)
                                           : std::vector<Box>{};
    pool.parallel_for(static_cast<std::size_t>(src.h), [&](std::size_t sy) {
      const std::uint8_t *row = in.data() + sy * static_cast<std::size_t>(src.w) * 4;
      float *out = h.data() + sy * static_cast<std::size_t>(region.w) * 4;
      if (boxes) {
        std::vector<float> a(static_cast<std::size_t>(src.w) * 4);
        std::vector<float> b(a.size());
        for (int x = 0; x < src.w; ++x) {
          const std::uint8_t *p = row + static_cast<std::size_t>(x) * 4;
          const float al = unorm8(p[3]);
          a[static_cast<std::size_t>(x) * 4] = unorm8(p[0]) * al;
          a[static_cast<std::size_t>(x) * 4 + 1] = unorm8(p[1]) * al;
          a[static_cast<std::size_t>(x) * 4 + 2] = unorm8(p[2]) * al;
          a[static_cast<std::size_t>(x) * 4 + 3] = al;
        }
        for (const Box &box : plan) {
          box_row(a.data(), b.data(), src.w, box);
          a.swap(b);
        }
        std::copy(a.begin() + static_cast<std::ptrdiff_t>(region.x - src.x) * 4,
                  a.begin() + static_cast<std::ptrdiff_t>(region.x - src.x + region.w) * 4, out);
        return;
      }
      for (int x = 0; x < region.w; ++x) {
        float acc[4] = {0, 0, 0, 0};
        const int cx = region.x + x - src.x;
        for (int i = -r; i <= r; ++i) {
          const int sx = std::min(std::max(cx + i, 0), src.w - 1);
          const std::uint8_t *p = row + static_cast<std::size_t>(sx) * 4;
          const float a = unorm8(p[3]);
          const float wt = w[static_cast<std::size_t>(i + r)];
          acc[0] += wt * unorm8(p[0]) * a;
          acc[1] += wt * unorm8(p[1]) * a;
          acc[2] += wt * unorm8(p[2]) * a;
          acc[3] += wt * a;
        }
        std::copy(acc, acc + 4, out + static_cast<std::size_t>(x) * 4);
      }
    });
    if (boxes) {
      std::vector<float> t(h.size());
      for (const Box &box : plan) {
        box_columns(h.data(), t.data(), region.w, src.h, box, pool);
        h.swap(t);
      }
    }
    std::vector<std::uint8_t> out(out_stride * static_cast<std::size_t>(rows));
    std::vector<std::uint8_t> sel;
    if (selection) {
      sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(rows), 0);
      read_selection(*selection, {region.x, y0, region.w, rows}, sel.data(), static_cast<std::size_t>(region.w), pool);
    }
    pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t ry) {
      const int y = y0 + static_cast<int>(ry);
      const int cy = y - src.y;
      for (int x = 0; x < region.w; ++x) {
        float acc[4] = {0, 0, 0, 0};
        if (boxes) {
          const float *p = h.data() + (static_cast<std::size_t>(cy) * region.w + x) * 4;
          std::copy(p, p + 4, acc);
        } else {
          for (int i = -r; i <= r; ++i) {
            const int sy = std::min(std::max(cy + i, 0), src.h - 1);
            const float *p = h.data() + (static_cast<std::size_t>(sy) * region.w + x) * 4;
            const float wt = w[static_cast<std::size_t>(i + r)];
            acc[0] += wt * p[0];
            acc[1] += wt * p[1];
            acc[2] += wt * p[2];
            acc[3] += wt * p[3];
          }
        }
        const std::uint8_t *orig =
            in.data() + (static_cast<std::size_t>(cy) * src.w + static_cast<std::size_t>(region.x + x - src.x)) * 4;
        float filtered[4];
        if (acc[3] > 0.0f) {
          filtered[0] = std::min(1.0f, acc[0] / acc[3]);
          filtered[1] = std::min(1.0f, acc[1] / acc[3]);
          filtered[2] = std::min(1.0f, acc[2] / acc[3]);
        } else {
          filtered[0] = filtered[1] = filtered[2] = 0.0f;
        }
        filtered[3] = acc[3];
        if (!blur) {
          for (int c = 0; c < 3; ++c) {
            const float o = unorm8(orig[c]) * 255.0f;
            const float b = std::floor(filtered[c] * 255.0f + 0.5f);
            const float d = o - b;
            const float v = params.kind == FilterKind::HighPass ? 128.0f + d
                            : std::fabs(d) >= static_cast<float>(params.threshold)
                                ? o + static_cast<float>(params.amount) * d
                                : o;
            filtered[c] = std::min(255.0f, std::max(0.0f, v)) / 255.0f;
          }
          filtered[3] = unorm8(orig[3]);
        }
        const float k = selection ? unorm8(sel[ry * static_cast<std::size_t>(region.w) + x]) : 1.0f;
        mix_straight(orig, filtered, k, out.data() + ry * out_stride + static_cast<std::size_t>(x) * 4);
      }
    });
    write_pixels(raster, region.x, y0, out.data(), region.w, rows, out_stride, pool);
  }
  return region;
}

}
