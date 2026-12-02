#include "editor/operators/filter/filter.hpp"

#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/kernels/box_blur.hpp"
#include "editor/operators/selection/selection.hpp"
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
  box_line<BoxClamp, BoxScale, float, 4>(in, 4, out, 4, n, b.left, b.right, nullptr);
}

void box_columns(const float *in, float *out, int width, int rows, const Box &b, ThreadPool &pool) {
  const std::size_t row = static_cast<std::size_t>(width) * 4;
  constexpr int kStrip = 256;
  const int strips = (width + kStrip - 1) / kStrip;
  pool.parallel_for(static_cast<std::size_t>(strips), [&](std::size_t s) {
    const std::size_t x0 = s * kStrip * 4;
    const std::size_t x1 = std::min(row, x0 + kStrip * 4);
    std::vector<float> sum(x1 - x0, 0.0f);
    box_line<BoxClamp, BoxScale, float>(in + x0, row, out + x0, row, rows, b.left, b.right, sum.data(),
                                        static_cast<int>(x1 - x0));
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

namespace {

IRect apply_separable(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const IRect canvas = raster.canvas();
  const UnsharpMaskParams *unsharp = std::get_if<UnsharpMaskParams>(&params.args);
  const double radius = unsharp ? unsharp->radius : params.as<RadiusParams>().radius;
  const double amount = unsharp ? unsharp->amount : 1.0;
  const int threshold = unsharp ? unsharp->threshold : 0;
  const bool box_kind = params.kind == FilterKind::BoxBlur;
  const int box_r = static_cast<int>(std::lround(radius));
  const int r = box_kind ? box_r : blur_taps(radius);
  const std::vector<float> w = blur_weights(radius);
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
    const bool boxes = box_kind || radius >= kBoxSigma;
    const std::vector<Box> plan = box_kind ? std::vector<Box>{Box{box_r, box_r}}
                                  : boxes  ? box_plan(radius)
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
                            : std::fabs(d) >= static_cast<float>(threshold)
                                ? o + static_cast<float>(amount) * d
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

IRect apply_average_filter(Raster &raster, const FilterParams &, ThreadPool &pool, const Mask *selection) {
  return apply_average(raster, pool, selection);
}

using FilterApply = IRect (*)(Raster &, const FilterParams &, ThreadPool &, const Mask *);

struct KindApply {
  FilterKind kind;
  FilterApply apply;
};

const KindApply kKindApply[] = {
    {FilterKind::AddNoise, apply_noise},
    {FilterKind::MotionBlur, apply_motion},
    {FilterKind::Emboss, apply_local},
    {FilterKind::FindEdges, apply_local},
    {FilterKind::Minimum, apply_extreme},
    {FilterKind::Maximum, apply_extreme},
    {FilterKind::Twirl, apply_distort},
    {FilterKind::Pinch, apply_distort},
    {FilterKind::Spherize, apply_distort},
    {FilterKind::Polar, apply_distort},
    {FilterKind::Ripple, apply_distort},
    {FilterKind::Wave, apply_distort},
    {FilterKind::ZigZag, apply_distort},
    {FilterKind::Clouds, apply_clouds},
    {FilterKind::DifferenceClouds, apply_clouds},
    {FilterKind::Fibers, apply_clouds},
    {FilterKind::Mosaic, apply_mosaic_solarize},
    {FilterKind::Solarize, apply_mosaic_solarize},
    {FilterKind::Crystallize, apply_crystallize},
    {FilterKind::Pointillize, apply_crystallize},
    {FilterKind::Blur, apply_small_kernel},
    {FilterKind::BlurMore, apply_small_kernel},
    {FilterKind::Sharpen, apply_small_kernel},
    {FilterKind::SharpenMore, apply_small_kernel},
    {FilterKind::Despeckle, apply_small_kernel},
    {FilterKind::ColorLookup, apply_color_lookup},
    {FilterKind::Average, apply_average_filter},
    {FilterKind::Median, apply_median},
    {FilterKind::DustScratches, apply_median},
    {FilterKind::SurfaceBlur, apply_surface_blur},
    {FilterKind::SmartBlur, apply_surface_blur},
    {FilterKind::TiltShift, apply_tilt_shift},
    {FilterKind::IrisBlur, apply_tilt_shift},
    {FilterKind::FieldBlur, apply_tilt_shift},
    {FilterKind::LensFlare, apply_lens_flare},
    {FilterKind::SmartSharpen, apply_smart_sharpen},
    {FilterKind::ReduceNoise, apply_reduce_noise},
    {FilterKind::ColorHalftone, apply_color_halftone},
    {FilterKind::OilPaint, apply_oil_paint},
    {FilterKind::Cutout, apply_gallery},
    {FilterKind::PosterEdges, apply_gallery},
    {FilterKind::GlowingEdges, apply_gallery},
    {FilterKind::Photocopy, apply_gallery},
    {FilterKind::Grain, apply_gallery},
    {FilterKind::InkOutlines, apply_gallery},
    {FilterKind::Glass, apply_gallery},
    {FilterKind::OceanRipple, apply_gallery},
    {FilterKind::DiffuseGlow, apply_gallery},
    {FilterKind::Stamp, apply_gallery},
    {FilterKind::TornEdges, apply_gallery},
    {FilterKind::Reticulation, apply_gallery},
    {FilterKind::NotePaper, apply_gallery},
    {FilterKind::FilmGrain, apply_gallery},
    {FilterKind::DryBrush, apply_gallery},
    {FilterKind::PlasticWrap, apply_gallery},
    {FilterKind::Watercolor, apply_gallery},
    {FilterKind::AccentedEdges, apply_gallery},
    {FilterKind::DarkStrokes, apply_gallery},
    {FilterKind::Spatter, apply_gallery},
    {FilterKind::Crosshatch, apply_gallery},
    {FilterKind::StainedGlass, apply_gallery},
    {FilterKind::Craquelure, apply_gallery},
    {FilterKind::MosaicTiles, apply_gallery},
    {FilterKind::Patchwork, apply_gallery},
    {FilterKind::Charcoal, apply_gallery},
    {FilterKind::ChalkCharcoal, apply_gallery},
    {FilterKind::BasRelief, apply_gallery},
    {FilterKind::Chrome, apply_gallery},
    {FilterKind::PaintDaubs, apply_gallery},
    {FilterKind::PaletteKnife, apply_gallery},
    {FilterKind::Sponge, apply_gallery},
    {FilterKind::NeonGlow, apply_gallery},
    {FilterKind::GraphicPen, apply_gallery},
    {FilterKind::HalftonePattern, apply_gallery},
    {FilterKind::Plaster, apply_gallery},
    {FilterKind::WaterPaper, apply_gallery},
    {FilterKind::ConteCrayon, apply_gallery},
    {FilterKind::AngledStrokes, apply_gallery},
    {FilterKind::SprayedStrokes, apply_gallery},
    {FilterKind::SumiE, apply_gallery},
    {FilterKind::ColoredPencil, apply_gallery},
    {FilterKind::Fresco, apply_gallery},
    {FilterKind::RoughPastels, apply_gallery},
    {FilterKind::SmudgeStick, apply_gallery},
    {FilterKind::Underpainting, apply_gallery},
    {FilterKind::Texturizer, apply_gallery},
    {FilterKind::LensCorrection, apply_lens_correction},
    {FilterKind::SharpenEdges, apply_video},
    {FilterKind::DeInterlace, apply_video},
    {FilterKind::NtscColors, apply_video},
    {FilterKind::Shear, apply_video},
    {FilterKind::LightingEffects, apply_lighting},
    {FilterKind::Tree, apply_tree},
    {FilterKind::PictureFrame, apply_frame},
    {FilterKind::Flame, apply_flame},
    {FilterKind::Displace, apply_extra},
    {FilterKind::ShapeBlur, apply_extra},
    {FilterKind::Extrude, apply_extra},
    {FilterKind::Facet, apply_pixelate},
    {FilterKind::Fragment, apply_pixelate},
    {FilterKind::Mezzotint, apply_pixelate},
    {FilterKind::LensBlur, apply_lens_blur},
    {FilterKind::RadialBlur, apply_radial_blur},
    {FilterKind::HdrToning, apply_hdr_toning},
    {FilterKind::CameraRaw, apply_camera_raw},
    {FilterKind::ShadowsHighlights, apply_shadows_highlights},
    {FilterKind::Diffuse, apply_diffuse_wind},
    {FilterKind::Wind, apply_diffuse_wind},
    {FilterKind::Offset, apply_offset},
    {FilterKind::TraceContour, apply_trace_contour},
    {FilterKind::Tiles, apply_tiles},
    {FilterKind::Custom, apply_custom},
    {FilterKind::HsbHsl, apply_hsb_hsl},
    {FilterKind::GaussianBlur, apply_separable},
    {FilterKind::BoxBlur, apply_separable},
    {FilterKind::HighPass, apply_separable},
    {FilterKind::UnsharpMask, apply_separable},
};

}

IRect apply_filter(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  for (const KindApply &entry : kKindApply) {
    if (entry.kind == params.kind) {
      return entry.apply(raster, params, pool, selection);
    }
  }
  return apply_separable(raster, params, pool, selection);
}

}
