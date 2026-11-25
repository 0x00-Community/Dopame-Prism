#include "editor/operators/blend.hpp"

namespace editor {

namespace {

struct ModeName {
  BlendMode mode;
  const char *name;
};

constexpr ModeName kModes[] = {{BlendMode::Normal, "normal"},           {BlendMode::Multiply, "multiply"},
                               {BlendMode::Screen, "screen"},           {BlendMode::Overlay, "overlay"},
                               {BlendMode::Darken, "darken"},           {BlendMode::Lighten, "lighten"},
                               {BlendMode::ColorDodge, "color-dodge"},  {BlendMode::ColorBurn, "color-burn"},
                               {BlendMode::HardLight, "hard-light"},    {BlendMode::SoftLight, "soft-light"},
                               {BlendMode::Difference, "difference"},   {BlendMode::Exclusion, "exclusion"},
                               {BlendMode::LinearDodge, "linear-dodge"}};

}

bool parse_blend_mode(const std::string &name, BlendMode &mode) {
  for (const auto &m : kModes) {
    if (name == m.name) {
      mode = m.mode;
      return true;
    }
  }
  return false;
}

const char *blend_mode_name(BlendMode mode) {
  for (const auto &m : kModes) {
    if (m.mode == mode) {
      return m.name;
    }
  }
  return "normal";
}

const std::vector<std::string> &blend_mode_names() {
  static const std::vector<std::string> names = [] {
    std::vector<std::string> out;
    for (const auto &m : kModes) {
      out.emplace_back(m.name);
    }
    return out;
  }();
  return names;
}

float blend_channel(BlendMode mode, float cb, float cs) {
  switch (mode) {
  case BlendMode::Normal:
    return blend_channel_t<BlendMode::Normal>(cb, cs);
  case BlendMode::Multiply:
    return blend_channel_t<BlendMode::Multiply>(cb, cs);
  case BlendMode::Screen:
    return blend_channel_t<BlendMode::Screen>(cb, cs);
  case BlendMode::Overlay:
    return blend_channel_t<BlendMode::Overlay>(cb, cs);
  case BlendMode::Darken:
    return blend_channel_t<BlendMode::Darken>(cb, cs);
  case BlendMode::Lighten:
    return blend_channel_t<BlendMode::Lighten>(cb, cs);
  case BlendMode::ColorDodge:
    return blend_channel_t<BlendMode::ColorDodge>(cb, cs);
  case BlendMode::ColorBurn:
    return blend_channel_t<BlendMode::ColorBurn>(cb, cs);
  case BlendMode::HardLight:
    return blend_channel_t<BlendMode::HardLight>(cb, cs);
  case BlendMode::SoftLight:
    return blend_channel_t<BlendMode::SoftLight>(cb, cs);
  case BlendMode::Difference:
    return blend_channel_t<BlendMode::Difference>(cb, cs);
  case BlendMode::Exclusion:
    return blend_channel_t<BlendMode::Exclusion>(cb, cs);
  case BlendMode::LinearDodge:
    return blend_channel_t<BlendMode::LinearDodge>(cb, cs);
  }
  return cs;
}

void composite_pixel(BlendMode mode, float *dst_rgb, float &dst_a, const float *src_rgb, float src_a) {
  switch (mode) {
  case BlendMode::Normal:
    return composite_pixel_t<BlendMode::Normal>(dst_rgb, dst_a, src_rgb, src_a);
  case BlendMode::Multiply:
    return composite_pixel_t<BlendMode::Multiply>(dst_rgb, dst_a, src_rgb, src_a);
  case BlendMode::Screen:
    return composite_pixel_t<BlendMode::Screen>(dst_rgb, dst_a, src_rgb, src_a);
  case BlendMode::Overlay:
    return composite_pixel_t<BlendMode::Overlay>(dst_rgb, dst_a, src_rgb, src_a);
  case BlendMode::Darken:
    return composite_pixel_t<BlendMode::Darken>(dst_rgb, dst_a, src_rgb, src_a);
  case BlendMode::Lighten:
    return composite_pixel_t<BlendMode::Lighten>(dst_rgb, dst_a, src_rgb, src_a);
  case BlendMode::ColorDodge:
    return composite_pixel_t<BlendMode::ColorDodge>(dst_rgb, dst_a, src_rgb, src_a);
  case BlendMode::ColorBurn:
    return composite_pixel_t<BlendMode::ColorBurn>(dst_rgb, dst_a, src_rgb, src_a);
  case BlendMode::HardLight:
    return composite_pixel_t<BlendMode::HardLight>(dst_rgb, dst_a, src_rgb, src_a);
  case BlendMode::SoftLight:
    return composite_pixel_t<BlendMode::SoftLight>(dst_rgb, dst_a, src_rgb, src_a);
  case BlendMode::Difference:
    return composite_pixel_t<BlendMode::Difference>(dst_rgb, dst_a, src_rgb, src_a);
  case BlendMode::Exclusion:
    return composite_pixel_t<BlendMode::Exclusion>(dst_rgb, dst_a, src_rgb, src_a);
  case BlendMode::LinearDodge:
    return composite_pixel_t<BlendMode::LinearDodge>(dst_rgb, dst_a, src_rgb, src_a);
  }
}

}
