#include "editor/operators/filter/filter.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include "filter_internal.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace editor {

namespace filter_internal {

namespace {

std::vector<std::uint8_t> blurred_luma(const Raster &raster, double radius, ThreadPool &pool) {
  const IRect canvas = raster.canvas();
  const std::size_t stride = static_cast<std::size_t>(canvas.w) * 4;
  std::vector<std::uint8_t> px(stride * static_cast<std::size_t>(canvas.h));
  read_pixels(raster, canvas, px.data(), stride, pool);
  for (std::size_t i = 0; i < px.size(); i += 4) {
    const std::uint8_t l =
        static_cast<std::uint8_t>(std::lround(luma601_double(px[i], px[i + 1], px[i + 2])));
    px[i] = px[i + 1] = px[i + 2] = l;
    px[i + 3] = 255;
  }
  if (radius > 0.0) {
    Raster gray(canvas.w, canvas.h);
    write_pixels(gray, 0, 0, px.data(), canvas.w, canvas.h, stride, pool);
    apply_filter(gray, FilterParams(FilterKind::GaussianBlur, RadiusParams{std::min(radius, kMaxFilterRadius)}), pool,
                 nullptr);
    read_pixels(gray, canvas, px.data(), stride, pool);
  }
  std::vector<std::uint8_t> out(static_cast<std::size_t>(canvas.w) * static_cast<std::size_t>(canvas.h));
  for (std::size_t i = 0; i < out.size(); ++i) {
    out[i] = px[i * 4];
  }
  return out;
}

float ramp(float t) {
  const float c = std::clamp(t, 0.0f, 1.0f);
  return c * (2.0f - c);
}

}

namespace {

std::vector<std::uint8_t> canvas_pixels(const Raster &r, ThreadPool &pool) {
  const IRect canvas = r.canvas();
  std::vector<std::uint8_t> px(static_cast<std::size_t>(canvas.w) * canvas.h * 4);
  read_pixels(r, canvas, px.data(), static_cast<std::size_t>(canvas.w) * 4, pool);
  return px;
}

Raster raster_from(const std::vector<std::uint8_t> &px, int w, int h, ThreadPool &pool) {
  Raster r(w, h);
  write_pixels(r, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  return r;
}

}

IRect apply_smart_sharpen(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const SmartSharpenParams &sharpen = params.as<SmartSharpenParams>();
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty() || sharpen.amount <= 0.0) {
    return {};
  }
  const int width = raster.canvas().w;
  Raster base = raster;
  if (sharpen.reduce_noise > 0) {
    const FilterParams denoise(FilterKind::SurfaceBlur,
                               SurfaceBlurParams{2.0, 2 + static_cast<int>(sharpen.reduce_noise * 0.3)});
    apply_filter(base, denoise, pool, nullptr);
  }
  Raster blurred = base;
  FilterParams blur;
  if (sharpen.remove == 1) {
    blur = FilterParams(FilterKind::BoxBlur, RadiusParams{std::max(1.0, std::round(sharpen.radius))});
  } else if (sharpen.remove == 2) {
    const int distance = std::max(1, static_cast<int>(std::lround(sharpen.radius * 2.0)));
    blur = FilterParams(FilterKind::MotionBlur, MotionBlurParams{sharpen.angle, distance});
  } else {
    blur = FilterParams(FilterKind::GaussianBlur, RadiusParams{sharpen.radius});
  }
  apply_filter(blurred, blur, pool, nullptr);
  const std::vector<std::uint8_t> b = canvas_pixels(base, pool);
  const std::vector<std::uint8_t> bl = canvas_pixels(blurred, pool);
  const float k = static_cast<float>(sharpen.amount);
  const Raster source = raster;
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *orig, float *filtered) {
                            const std::size_t at = (static_cast<std::size_t>(y) * width + x) * 4;
                            for (int c = 0; c < 3; ++c) {
                              const float v = unorm8(b[at + c]);
                              filtered[c] = std::clamp(v + k * (v - unorm8(bl[at + c])), 0.0f, 1.0f);
                            }
                            filtered[3] = unorm8(orig[3]);
                          });
}

IRect apply_reduce_noise(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const ReduceNoiseParams &noise = params.as<ReduceNoiseParams>();
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty() || (noise.strength <= 0.0 && noise.color <= 0 && noise.sharpen <= 0)) {
    return {};
  }
  const IRect canvas = raster.canvas();
  const std::vector<std::uint8_t> px = canvas_pixels(raster, pool);
  std::vector<std::uint8_t> luma(px.size());
  std::vector<std::uint8_t> chroma(px.size());
  for (std::size_t i = 0; i < px.size(); i += 4) {
    const float r = px[i];
    const float g = px[i + 1];
    const float b = px[i + 2];
    const float yv = luma601(r, g, b);
    const auto q = [](float v) { return static_cast<std::uint8_t>(std::clamp(std::lround(v), 0L, 255L)); };
    luma[i] = luma[i + 1] = luma[i + 2] = q(yv);
    luma[i + 3] = 255;
    chroma[i] = q(128.0f + 0.5f * (b - yv) / (1.0f - 0.114f));
    chroma[i + 1] = q(128.0f + 0.5f * (r - yv) / (1.0f - 0.299f));
    chroma[i + 2] = 0;
    chroma[i + 3] = 255;
  }
  Raster ly = raster_from(luma, canvas.w, canvas.h, pool);
  if (noise.strength > 0.0) {
    const double radius = std::max(1.0, std::round(1.0 + noise.strength / 2.0));
    const int threshold =
        std::max(2, static_cast<int>(std::lround(noise.strength * (1.0 - noise.preserve / 100.0) * 6.0)));
    const FilterParams denoise(FilterKind::SurfaceBlur, SurfaceBlurParams{radius, threshold});
    apply_filter(ly, denoise, pool, nullptr);
  }
  if (noise.sharpen > 0) {
    Raster soft = ly;
    apply_filter(soft, FilterParams(FilterKind::GaussianBlur, RadiusParams{1.0}), pool, nullptr);
    std::vector<std::uint8_t> a = canvas_pixels(ly, pool);
    const std::vector<std::uint8_t> s = canvas_pixels(soft, pool);
    const float k = noise.sharpen / 100.0f;
    for (std::size_t i = 0; i < a.size(); i += 4) {
      const float v = a[i] + k * (static_cast<float>(a[i]) - s[i]);
      a[i] = a[i + 1] = a[i + 2] = static_cast<std::uint8_t>(std::clamp(std::lround(v), 0L, 255L));
    }
    ly = raster_from(a, canvas.w, canvas.h, pool);
  }
  Raster lc = raster_from(chroma, canvas.w, canvas.h, pool);
  if (noise.color > 0) {
    apply_filter(lc, FilterParams(FilterKind::GaussianBlur, RadiusParams{noise.color / 100.0 * 8.0}), pool, nullptr);
  }
  const std::vector<std::uint8_t> y2 = canvas_pixels(ly, pool);
  const std::vector<std::uint8_t> c2 = canvas_pixels(lc, pool);
  const int width = canvas.w;
  const Raster source = raster;
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *orig, float *filtered) {
                            const std::size_t at = (static_cast<std::size_t>(y) * width + x) * 4;
                            const float yv = y2[at];
                            const float cb = (c2[at] - 128.0f) * 2.0f * (1.0f - 0.114f);
                            const float cr = (c2[at + 1] - 128.0f) * 2.0f * (1.0f - 0.299f);
                            const float r = yv + cr;
                            const float b = yv + cb;
                            const float g = (yv - 0.299f * r - 0.114f * b) / 0.587f;
                            filtered[0] = std::clamp(r / 255.0f, 0.0f, 1.0f);
                            filtered[1] = std::clamp(g / 255.0f, 0.0f, 1.0f);
                            filtered[2] = std::clamp(b / 255.0f, 0.0f, 1.0f);
                            filtered[3] = unorm8(orig[3]);
                          });
}

IRect apply_camera_raw(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  const CameraRawParams &raw = params.as<CameraRawParams>();
  const std::array<double, 11> r{raw.temperature, raw.tint,   raw.exposure, raw.contrast, raw.highlights, raw.shadows,
                                 raw.whites,      raw.blacks, raw.clarity,  raw.vibrance, raw.saturation};
  if (region.empty() || std::all_of(r.begin(), r.end(), [](double v) { return v == 0.0; })) {
    return {};
  }
  const int width = raster.canvas().w;
  const double clarity_radius = std::max(8.0, std::min(raster.canvas().w, raster.canvas().h) / 40.0);
  const std::vector<std::uint8_t> local =
      r[8] != 0.0 ? blurred_luma(raster, clarity_radius, pool) : std::vector<std::uint8_t>{};
  const float temp = static_cast<float>(r[0] / 100.0);
  const float tint = static_cast<float>(r[1] / 100.0);
  const float gain = static_cast<float>(std::pow(2.0, r[2]));
  const float contrast = static_cast<float>(r[3] / 100.0);
  const float highlights = static_cast<float>(r[4] / 100.0);
  const float shadows = static_cast<float>(r[5] / 100.0);
  const float whites = static_cast<float>(r[6] / 100.0);
  const float blacks = static_cast<float>(r[7] / 100.0);
  const float clarity = static_cast<float>(r[8] / 100.0);
  const float vibrance = static_cast<float>(r[9] / 100.0);
  const float saturation = static_cast<float>(r[10] / 100.0);
  auto to_linear = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
  auto to_srgb = [](float v) {
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(std::max(v, 0.0f), 1.0f / 2.4f) - 0.055f;
  };
  const Raster source = raster;
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *orig, float *filtered) {
                            float c[3] = {unorm8(orig[0]), unorm8(orig[1]), unorm8(orig[2])};
                            c[0] *= 1.0f + 0.2f * temp + 0.075f * tint;
                            c[1] *= 1.0f - 0.15f * tint;
                            c[2] *= 1.0f - 0.2f * temp + 0.075f * tint;
                            for (float &v : c) {
                              v = to_srgb(to_linear(std::clamp(v, 0.0f, 1.0f)) * gain);
                              v = std::clamp(v, 0.0f, 1.0f);
                              v = std::clamp(0.5f + (v - 0.5f) * (1.0f + contrast), 0.0f, 1.0f);
                            }
                            const float l = luma601(c[0], c[1], c[2]);
                            const float ws = (1.0f - l) * (1.0f - l);
                            const float wh = l * l;
                            const float ww = wh * wh;
                            const float wb = ws * ws;
                            float m = 0.0f;
                            if (clarity != 0.0f) {
                              const float b = unorm8(local[static_cast<std::size_t>(y) * width + x]);
                              m = clarity * 0.8f * (l - b) * 4.0f * l * (1.0f - l);
                            }
                            for (float &v : c) {
                              v += shadows * 0.5f * ws * (shadows > 0.0f ? 1.0f - v : v);
                              v += highlights * 0.5f * wh * (highlights > 0.0f ? 1.0f - v : v);
                              v += whites * 0.35f * ww;
                              v += blacks * 0.35f * wb;
                              v += m;
                              v = std::clamp(v, 0.0f, 1.0f);
                            }
                            const float g = luma601(c[0], c[1], c[2]);
                            const float mx = std::max(c[0], std::max(c[1], c[2]));
                            const float mn = std::min(c[0], std::min(c[1], c[2]));
                            const float sat = mx > 0.0f ? (mx - mn) / mx : 0.0f;
                            const float k = 1.0f + saturation + vibrance * (1.0f - sat);
                            for (int i = 0; i < 3; ++i) {
                              filtered[i] = std::clamp(g + (c[i] - g) * k, 0.0f, 1.0f);
                            }
                            filtered[3] = unorm8(orig[3]);
                          });
}

IRect apply_tilt_shift(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const TiltShiftParams *tilt = std::get_if<TiltShiftParams>(&params.args);
  const IrisBlurParams *iris = std::get_if<IrisBlurParams>(&params.args);
  const FieldBlurParams *field = std::get_if<FieldBlurParams>(&params.args);
  const double blur = tilt ? tilt->blur : iris ? iris->blur : field->blur;
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty() || blur <= 0.0) {
    return {};
  }
  constexpr int kLevels = 6;
  const IRect canvas = raster.canvas();
  const std::size_t stride = static_cast<std::size_t>(canvas.w) * 4;
  std::vector<std::vector<std::uint8_t>> levels(kLevels);
  for (int k = 0; k < kLevels; ++k) {
    Raster copy = raster;
    if (k > 0) {
      const double radius = std::min(blur * k / (kLevels - 1), kMaxFilterRadius);
      apply_filter(copy, FilterParams(FilterKind::GaussianBlur, RadiusParams{radius}), pool, nullptr);
    }
    levels[static_cast<std::size_t>(k)].resize(stride * static_cast<std::size_t>(canvas.h));
    read_pixels(copy, canvas, levels[static_cast<std::size_t>(k)].data(), stride, pool);
  }
  const double angle = tilt ? tilt->angle : iris ? iris->angle : 0.0;
  const double a = angle * 3.14159265358979323846 / 180.0;
  const double cs = std::cos(a);
  const double sn = std::sin(a);
  auto amount = [&](double px, double py) {
    if (field) {
      double num = 0.0;
      double den = 0.0;
      for (const auto &pin : field->pins) {
        const double w = 1.0 / ((px - pin[0]) * (px - pin[0]) + (py - pin[1]) * (py - pin[1]) + 1.0);
        num += w * pin[2];
        den += w;
      }
      return std::clamp(num / den / blur, 0.0, 1.0);
    }
    if (iris) {
      const double dx = px - iris->x;
      const double dy = py - iris->y;
      const double u = (dx * cs + dy * sn) / iris->radius_x;
      const double v = (-dx * sn + dy * cs) / iris->radius_y;
      const double e = std::sqrt(u * u + v * v);
      return std::clamp((e - iris->focus) / (1.0 - iris->focus), 0.0, 1.0);
    }
    const double dx = px - tilt->x;
    const double dy = py - tilt->y;
    const double d = std::fabs(-dx * sn + dy * cs);
    return std::clamp((d - tilt->focus / 2.0) / tilt->transition, 0.0, 1.0);
  };
  const Raster source = raster;
  return run_pixel_filter(
      raster, source, region, pool, selection, [&](int x, int y, const std::uint8_t *orig, float *filtered) {
        const double t = amount(x + 0.5, y + 0.5);
        const double f = t * (kLevels - 1);
        const int k0 = std::min(static_cast<int>(f), kLevels - 1);
        const int k1 = std::min(k0 + 1, kLevels - 1);
        const float w = static_cast<float>(f - k0);
        if (t <= 0.0) {
          for (int c = 0; c < 4; ++c) {
            filtered[c] = unorm8(orig[c]);
          }
          return;
        }
        const std::size_t at = static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4;
        const std::uint8_t *p0 = levels[static_cast<std::size_t>(k0)].data() + at;
        const std::uint8_t *p1 = levels[static_cast<std::size_t>(k1)].data() + at;
        const float a0 = unorm8(p0[3]);
        const float a1 = unorm8(p1[3]);
        const float alpha = a0 + (a1 - a0) * w;
        for (int c = 0; c < 3; ++c) {
          const float v = unorm8(p0[c]) * a0 + (unorm8(p1[c]) * a1 - unorm8(p0[c]) * a0) * w;
          filtered[c] = alpha > 0.0f ? std::min(1.0f, v / alpha) : 0.0f;
        }
        filtered[3] = alpha;
      });
}

IRect apply_shadows_highlights(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  const ShadowsHighlightsParams &tones = params.as<ShadowsHighlightsParams>();
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty() || (tones.shadow_amount <= 0.0 && tones.highlight_amount <= 0.0)) {
    return {};
  }
  const int width = raster.canvas().w;
  const std::vector<std::uint8_t> shadow_base = blurred_luma(raster, tones.shadow_radius, pool);
  const std::vector<std::uint8_t> highlight_base = tones.highlight_radius == tones.shadow_radius
                                                       ? shadow_base
                                                       : blurred_luma(raster, tones.highlight_radius, pool);
  const float sa = static_cast<float>(tones.shadow_amount);
  const float st = static_cast<float>(tones.shadow_tone);
  const float ha = static_cast<float>(tones.highlight_amount);
  const float ht = static_cast<float>(tones.highlight_tone);
  const Raster source = raster;
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *orig, float *filtered) {
                            const std::size_t at = static_cast<std::size_t>(y) * width + x;
                            const float bs = unorm8(shadow_base[at]);
                            const float bh = unorm8(highlight_base[at]);
                            const float ws = st > 0.0f ? ramp(1.0f - bs / st) : 0.0f;
                            const float wh = ht > 0.0f ? ramp((bh - (1.0f - ht)) / ht) : 0.0f;
                            const float gs = 1.0f + 4.0f * sa * ws;
                            const float gh = 1.0f + 4.0f * ha * wh;
                            for (int c = 0; c < 3; ++c) {
                              float v = unorm8(orig[c]);
                              v = std::pow(v, 1.0f / gs);
                              v = 1.0f - std::pow(1.0f - v, 1.0f / gh);
                              filtered[c] = std::clamp(v, 0.0f, 1.0f);
                            }
                            filtered[3] = unorm8(orig[3]);
                          });
}

}

}
