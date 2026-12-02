#include "editor/model/adjust.hpp"

#include <utility>

namespace editor {

namespace {

constexpr std::pair<AdjustKind, const char *> kKindNames[] = {
    {AdjustKind::Invert, "invert"},
    {AdjustKind::Desaturate, "desaturate"},
    {AdjustKind::Threshold, "threshold"},
    {AdjustKind::Levels, "levels"},
    {AdjustKind::HueSaturation, "hue_saturation"},
    {AdjustKind::Curves, "curves"},
    {AdjustKind::BrightnessContrast, "brightness_contrast"},
    {AdjustKind::Posterize, "posterize"},
    {AdjustKind::Exposure, "exposure"},
    {AdjustKind::Vibrance, "vibrance"},
    {AdjustKind::ColorBalance, "color_balance"},
    {AdjustKind::BlackWhite, "black_white"},
    {AdjustKind::GradientMap, "gradient_map"},
    {AdjustKind::PhotoFilter, "photo_filter"},
    {AdjustKind::ChannelMixer, "channel_mixer"},
    {AdjustKind::SelectiveColor, "selective_color"},
    {AdjustKind::ReplaceColor, "replace_color"},
};

}

bool parse_adjust_kind(const std::string &name, AdjustKind &kind) {
  for (const auto &entry : kKindNames) {
    if (name == entry.second) {
      kind = entry.first;
      return true;
    }
  }
  return false;
}

const char *adjust_kind_name(AdjustKind kind) {
  for (const auto &entry : kKindNames) {
    if (kind == entry.first) {
      return entry.second;
    }
  }
  return "invert";
}

}
