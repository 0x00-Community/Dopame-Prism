#include "editor/document/args/adjust_args.hpp"

#include "editor/document/args/gradient_args.hpp"

#include <cmath>
#include <vector>

namespace editor {

namespace {

int adjust_int(const Json &args, const char *key, std::int64_t lo, std::int64_t hi, int fallback) {
  return static_cast<int>(has_field(args, key) ? get_int_in(args, key, lo, hi) : fallback);
}

float adjust_float(const Json &args, const char *key, double lo, double hi, double fallback) {
  const double v = get_number_or(args, key, fallback);
  if (!(v >= lo && v <= hi)) {
    fail(StatusCode::InvalidArgument,
         std::string(key) + ": must be in [" + Json(lo).dump() + ", " + Json(hi).dump() + "]");
  }
  return static_cast<float>(v);
}

constexpr const char *kBalanceKeys[9] = {"shadow_r", "shadow_g", "shadow_b", "mid_r", "mid_g",
                                         "mid_b",    "high_r",   "high_g",   "high_b"};
constexpr const char *kSelectiveRanges[9] = {"reds",     "yellows", "greens",   "cyans", "blues",
                                             "magentas", "whites",  "neutrals", "blacks"};
constexpr const char *kInks[4] = {"c", "m", "y", "k"};
constexpr const char *kBwKeys[6] = {"reds", "yellows", "greens", "cyans", "blues", "magentas"};
constexpr const char *kFromKeys[3] = {"from_r", "from_g", "from_b"};
constexpr const char *kToKeys[3] = {"to_r", "to_g", "to_b"};
constexpr const char *kPhotoKeys[3] = {"filter_r", "filter_g", "filter_b"};
constexpr const char *kChannels[3] = {"red", "green", "blue"};
constexpr const char *kRangeEnds[4] = {"from", "start", "end", "to"};
constexpr const char *kTintKeys[3] = {"tint_r", "tint_g", "tint_b"};

std::string key_of(const char *prefix, const char *name) { return std::string(prefix) + "_" + name; }

std::array<std::uint8_t, 256> parse_lut(const Json &args, const std::string &key) {
  const Json &lut = require_field(args, key.c_str());
  if (!lut.is_array() || lut.size() != 256) {
    fail(StatusCode::InvalidArgument, key + ": must be an array of 256 integers 0..255");
  }
  std::array<std::uint8_t, 256> out{};
  for (std::size_t i = 0; i < 256; ++i) {
    std::int64_t v = as_int(lut[i], key.c_str());
    if (v < 0 || v > 255) {
      fail(StatusCode::InvalidArgument, key + ": must be an array of 256 integers 0..255");
    }
    out[i] = static_cast<std::uint8_t>(v);
  }
  return out;
}

std::vector<std::array<int, 2>> parse_points(const Json &args, const std::string &key) {
  std::vector<std::array<int, 2>> out;
  if (!has_field(args, key.c_str())) {
    return out;
  }
  const Json &points = args[key];
  if (!points.is_array() || points.size() < 2 || points.size() > 16) {
    fail(StatusCode::InvalidArgument, key + ": must be 2 to 16 [x, y] pairs");
  }
  for (const Json &pt : points) {
    if (!pt.is_array() || pt.size() != 2) {
      fail(StatusCode::InvalidArgument, key + ": must be 2 to 16 [x, y] pairs");
    }
    const std::int64_t x = as_int(pt[0], key.c_str());
    const std::int64_t y = as_int(pt[1], key.c_str());
    if (x < 0 || x > 255 || y < 0 || y > 255) {
      fail(StatusCode::InvalidArgument, key + ": coordinates must be 0..255");
    }
    out.push_back({static_cast<int>(x), static_cast<int>(y)});
  }
  return out;
}

LevelsRecord parse_levels_record(const Json &args, const char *prefix) {
  LevelsRecord l;
  const auto key = [&](const char *name) { return prefix ? key_of(prefix, name) : std::string(name); };
  l.in_black = adjust_int(args, key("in_black").c_str(), 0, 253, 0);
  l.in_white = adjust_int(args, key("in_white").c_str(), 2, 255, 255);
  if (l.in_white <= l.in_black + 1) {
    fail(StatusCode::InvalidArgument, key("in_white") + ": must be greater than in_black + 1");
  }
  const double gamma = get_number_or(args, key("gamma").c_str(), 1.0);
  if (gamma < 0.1 || gamma > 9.99) {
    fail(StatusCode::InvalidArgument, key("gamma") + ": must be in [0.1, 9.99]");
  }
  l.gamma = static_cast<float>(gamma);
  l.out_black = adjust_int(args, key("out_black").c_str(), 0, 255, 0);
  l.out_white = adjust_int(args, key("out_white").c_str(), 0, 255, 255);
  return l;
}

void put_levels_record(Json &out, const LevelsRecord &l, const char *prefix) {
  const auto key = [&](const char *name) { return prefix ? key_of(prefix, name) : std::string(name); };
  out[key("in_black")] = l.in_black;
  out[key("in_white")] = l.in_white;
  out[key("gamma")] = std::round(static_cast<double>(l.gamma) * 100.0) / 100.0;
  out[key("out_black")] = l.out_black;
  out[key("out_white")] = l.out_white;
}

constexpr const char *kMixerKeys[12] = {"red_r",   "red_g",   "red_b",  "red_c",  "green_r", "green_g",
                                        "green_b", "green_c", "blue_r", "blue_g", "blue_b",  "blue_c"};

}

AdjustParams parse_adjust(const Json &args) {
  AdjustParams p;
  std::string kind = get_string(args, "kind");
  if (!parse_adjust_kind(kind, p.kind)) {
    fail(StatusCode::InvalidArgument, "kind: unknown adjustment " + kind);
  }
  if (p.kind == AdjustKind::Threshold) {
    p.level = static_cast<int>(get_int_in(args, "level", 1, 255));
  } else if (p.kind == AdjustKind::Levels) {
    const LevelsRecord master = parse_levels_record(args, nullptr);
    p.in_black = master.in_black;
    p.in_white = master.in_white;
    p.gamma = master.gamma;
    p.out_black = master.out_black;
    p.out_white = master.out_white;
    for (std::size_t c = 0; c < 3; ++c) {
      p.channel_levels[c] = parse_levels_record(args, kChannels[c]);
    }
  } else if (p.kind == AdjustKind::HueSaturation) {
    p.colorize = adjust_int(args, "colorize", 0, 1, 0) == 1;
    p.hue = p.colorize ? adjust_int(args, "hue", 0, 360, 0) : adjust_int(args, "hue", -180, 180, 0);
    p.saturation = p.colorize ? adjust_int(args, "saturation", 0, 100, 25) : adjust_int(args, "saturation", -100, 100, 0);
    p.lightness = adjust_int(args, "lightness", -100, 100, 0);
    for (std::size_t i = 0; i < 6; ++i) {
      HueRange &r = p.ranges[i];
      const char *name = kBwKeys[i];
      r.hue = adjust_int(args, key_of(name, "hue").c_str(), -180, 180, 0);
      r.saturation = adjust_int(args, key_of(name, "saturation").c_str(), -100, 100, 0);
      r.lightness = adjust_int(args, key_of(name, "lightness").c_str(), -100, 100, 0);
      for (std::size_t k = 0; k < 4; ++k) {
        r.bounds[k] = adjust_int(args, key_of(name, kRangeEnds[k]).c_str(), 0, 359, r.bounds[k]);
      }
    }
  } else if (p.kind == AdjustKind::Curves) {
    p.lut = parse_lut(args, "lut");
    p.points = parse_points(args, "points");
    for (std::size_t c = 0; c < 3; ++c) {
      const std::string lut = key_of("lut", kChannels[c]);
      const std::string points = key_of("points", kChannels[c]);
      if (has_field(args, lut.c_str())) {
        p.curves[c].on = true;
        p.curves[c].lut = parse_lut(args, lut);
        p.curves[c].points = parse_points(args, points);
      } else if (has_field(args, points.c_str())) {
        fail(StatusCode::InvalidArgument, points + ": needs " + lut);
      }
    }
  } else if (p.kind == AdjustKind::BrightnessContrast) {
    p.brightness = adjust_int(args, "brightness", -150, 150, 0);
    p.contrast = adjust_int(args, "contrast", -50, 100, 0);
  } else if (p.kind == AdjustKind::Posterize) {
    p.posterize = static_cast<int>(get_int_in(args, "levels", 2, 255));
  } else if (p.kind == AdjustKind::Exposure) {
    p.exposure = adjust_float(args, "exposure", -20.0, 20.0, 0.0);
    p.offset = adjust_float(args, "offset", -0.5, 0.5, 0.0);
    p.exposure_gamma = adjust_float(args, "gamma", 0.01, 9.99, 1.0);
  } else if (p.kind == AdjustKind::Vibrance) {
    p.vibrance = adjust_int(args, "vibrance", -100, 100, 0);
    p.saturation = adjust_int(args, "saturation", -100, 100, 0);
  } else if (p.kind == AdjustKind::ColorBalance) {
    for (std::size_t i = 0; i < 9; ++i) {
      p.balance[i] = adjust_int(args, kBalanceKeys[i], -100, 100, 0);
    }
    p.preserve_luminosity = adjust_int(args, "preserve", 0, 1, 1) == 1;
  } else if (p.kind == AdjustKind::BlackWhite) {
    for (std::size_t i = 0; i < 6; ++i) {
      p.bw[i] = adjust_int(args, kBwKeys[i], -200, 300, p.bw[i]);
    }
    p.tint = adjust_int(args, "tint", 0, 1, 0) == 1;
    for (std::size_t i = 0; i < 3; ++i) {
      p.tint_color[i] = adjust_int(args, kTintKeys[i], 0, 255, p.tint_color[i]);
    }
  } else if (p.kind == AdjustKind::GradientMap) {
    for (std::size_t i = 0; i < 3; ++i) {
      p.gradient_from[i] = adjust_int(args, kFromKeys[i], 0, 255, p.gradient_from[i]);
      p.gradient_to[i] = adjust_int(args, kToKeys[i], 0, 255, p.gradient_to[i]);
    }
    if (has_field(args, "stops")) {
      p.gradient_stops = parse_color_stops(args["stops"], "stops");
    }
  } else if (p.kind == AdjustKind::PhotoFilter) {
    for (std::size_t i = 0; i < 3; ++i) {
      p.photo[i] = adjust_int(args, kPhotoKeys[i], 0, 255, p.photo[i]);
    }
    p.density = adjust_int(args, "density", 1, 100, 25);
    p.preserve_luminosity = adjust_int(args, "preserve", 0, 1, 1) == 1;
  } else if (p.kind == AdjustKind::ChannelMixer) {
    for (std::size_t i = 0; i < 12; ++i) {
      p.mixer[i] = adjust_int(args, kMixerKeys[i], -200, 200, p.mixer[i]);
    }
    p.monochrome = adjust_int(args, "monochrome", 0, 1, 0) == 1;
  } else if (p.kind == AdjustKind::SelectiveColor) {
    for (std::size_t i = 0; i < 36; ++i) {
      const std::string key = std::string(kSelectiveRanges[i / 4]) + "_" + kInks[i % 4];
      p.selective[i] = adjust_int(args, key.c_str(), -100, 100, 0);
    }
    p.relative = adjust_int(args, "relative", 0, 1, 1) == 1;
  } else if (p.kind == AdjustKind::ReplaceColor) {
    p.replace = {adjust_int(args, "color_r", 0, 255, 0), adjust_int(args, "color_g", 0, 255, 0),
                 adjust_int(args, "color_b", 0, 255, 0)};
    p.fuzziness = adjust_int(args, "fuzziness", 0, 200, 40);
    p.hue = adjust_int(args, "hue", -180, 180, 0);
    p.saturation = adjust_int(args, "saturation", -100, 100, 0);
    p.lightness = adjust_int(args, "lightness", -100, 100, 0);
  }
  return p;
}

Json adjust_json(const AdjustParams &p) {
  Json out{{"kind", adjust_kind_name(p.kind)}};
  switch (p.kind) {
  case AdjustKind::Threshold:
    out["level"] = p.level;
    break;
  case AdjustKind::Levels:
    put_levels_record(out, LevelsRecord{p.in_black, p.in_white, p.gamma, p.out_black, p.out_white}, nullptr);
    for (std::size_t c = 0; c < 3; ++c) {
      if (!p.channel_levels[c].identity()) {
        put_levels_record(out, p.channel_levels[c], kChannels[c]);
      }
    }
    break;
  case AdjustKind::HueSaturation: {
    out["hue"] = p.hue;
    out["saturation"] = p.saturation;
    out["lightness"] = p.lightness;
    if (p.colorize) {
      out["colorize"] = 1;
    }
    const auto defaults = default_hue_ranges();
    for (std::size_t i = 0; i < 6; ++i) {
      const HueRange &r = p.ranges[i];
      if (r.neutral() && r.bounds == defaults[i].bounds) {
        continue;
      }
      const char *name = kBwKeys[i];
      out[key_of(name, "hue")] = r.hue;
      out[key_of(name, "saturation")] = r.saturation;
      out[key_of(name, "lightness")] = r.lightness;
      for (std::size_t k = 0; k < 4; ++k) {
        out[key_of(name, kRangeEnds[k])] = r.bounds[k];
      }
    }
    break;
  }
  case AdjustKind::Curves:
    out["lut"] = Json(std::vector<int>(p.lut.begin(), p.lut.end()));
    if (!p.points.empty()) {
      out["points"] = Json(p.points);
    }
    for (std::size_t c = 0; c < 3; ++c) {
      const ChannelCurve &curve = p.curves[c];
      if (!curve.on) {
        continue;
      }
      out[key_of("lut", kChannels[c])] = Json(std::vector<int>(curve.lut.begin(), curve.lut.end()));
      if (!curve.points.empty()) {
        out[key_of("points", kChannels[c])] = Json(curve.points);
      }
    }
    break;
  case AdjustKind::BrightnessContrast:
    out["brightness"] = p.brightness;
    out["contrast"] = p.contrast;
    break;
  case AdjustKind::Posterize:
    out["levels"] = p.posterize;
    break;
  case AdjustKind::Exposure:
    out["exposure"] = std::round(static_cast<double>(p.exposure) * 100.0) / 100.0;
    out["offset"] = std::round(static_cast<double>(p.offset) * 10000.0) / 10000.0;
    out["gamma"] = std::round(static_cast<double>(p.exposure_gamma) * 100.0) / 100.0;
    break;
  case AdjustKind::Vibrance:
    out["vibrance"] = p.vibrance;
    out["saturation"] = p.saturation;
    break;
  case AdjustKind::ColorBalance:
    for (std::size_t i = 0; i < 9; ++i) {
      out[kBalanceKeys[i]] = p.balance[i];
    }
    out["preserve"] = p.preserve_luminosity ? 1 : 0;
    break;
  case AdjustKind::BlackWhite:
    for (std::size_t i = 0; i < 6; ++i) {
      out[kBwKeys[i]] = p.bw[i];
    }
    if (p.tint) {
      out["tint"] = 1;
      for (std::size_t i = 0; i < 3; ++i) {
        out[kTintKeys[i]] = p.tint_color[i];
      }
    }
    break;
  case AdjustKind::GradientMap:
    for (std::size_t i = 0; i < 3; ++i) {
      out[kFromKeys[i]] = p.gradient_from[i];
      out[kToKeys[i]] = p.gradient_to[i];
    }
    if (!p.gradient_stops.empty()) {
      out["stops"] = color_stops_json(p.gradient_stops);
    }
    break;
  case AdjustKind::PhotoFilter:
    for (std::size_t i = 0; i < 3; ++i) {
      out[kPhotoKeys[i]] = p.photo[i];
    }
    out["density"] = p.density;
    out["preserve"] = p.preserve_luminosity ? 1 : 0;
    break;
  case AdjustKind::ChannelMixer:
    for (std::size_t i = 0; i < 12; ++i) {
      out[kMixerKeys[i]] = p.mixer[i];
    }
    out["monochrome"] = p.monochrome ? 1 : 0;
    break;
  case AdjustKind::SelectiveColor:
    for (std::size_t i = 0; i < 36; ++i) {
      out[std::string(kSelectiveRanges[i / 4]) + "_" + kInks[i % 4]] = p.selective[i];
    }
    out["relative"] = p.relative ? 1 : 0;
    break;
  case AdjustKind::ReplaceColor:
    out["color_r"] = p.replace[0];
    out["color_g"] = p.replace[1];
    out["color_b"] = p.replace[2];
    out["fuzziness"] = p.fuzziness;
    out["hue"] = p.hue;
    out["saturation"] = p.saturation;
    out["lightness"] = p.lightness;
    break;
  case AdjustKind::Invert:
  case AdjustKind::Desaturate:
    break;
  }
  return out;
}

const std::vector<const char *> &adjust_arg_keys() {
  static const std::vector<const char *> kKeys = {"blacks_c", "blacks_k", "blacks_m", "blacks_y", "blue_b", "blue_c",
      "blue_g", "blue_r", "blues", "blues_c", "blues_k", "blues_m", "blues_y", "brightness", "color_b", "color_g",
      "color_r", "contrast", "cyans", "cyans_c", "cyans_k", "cyans_m", "cyans_y", "density", "exposure", "filter_b",
      "filter_g", "filter_r", "from_b", "from_g", "from_r", "fuzziness", "gamma", "green_b", "green_c", "green_g",
      "green_r", "greens", "greens_c", "greens_k", "greens_m", "greens_y", "high_b", "high_g", "high_r", "hue",
      "in_black", "in_white", "kind", "level", "levels", "lightness", "lut", "magentas", "magentas_c", "magentas_k",
      "magentas_m", "magentas_y", "mid_b", "mid_g", "mid_r", "monochrome", "neutrals_c", "neutrals_k", "neutrals_m",
      "neutrals_y", "offset", "out_black", "out_white", "points", "preserve", "red_b", "red_c", "red_g", "red_r",
      "reds", "reds_c", "reds_k", "reds_m", "reds_y", "relative", "saturation", "shadow_b", "shadow_g", "shadow_r",
      "stops", "to_b", "to_g", "to_r", "vibrance", "whites_c", "whites_k", "whites_m", "whites_y", "yellows",
      "yellows_c", "yellows_k", "yellows_m", "yellows_y", "colorize", "tint", "tint_r", "tint_g", "tint_b", "lut_red",
      "lut_green", "lut_blue", "points_red", "points_green", "points_blue", "red_in_black", "red_in_white", "red_gamma",
      "red_out_black", "red_out_white", "green_in_black", "green_in_white", "green_gamma", "green_out_black",
      "green_out_white", "blue_in_black", "blue_in_white", "blue_gamma", "blue_out_black", "blue_out_white", "reds_hue",
      "reds_saturation", "reds_lightness", "reds_from", "reds_start", "reds_end", "reds_to", "yellows_hue",
      "yellows_saturation", "yellows_lightness", "yellows_from", "yellows_start", "yellows_end", "yellows_to",
      "greens_hue", "greens_saturation", "greens_lightness", "greens_from", "greens_start", "greens_end", "greens_to",
      "cyans_hue", "cyans_saturation", "cyans_lightness", "cyans_from", "cyans_start", "cyans_end", "cyans_to",
      "blues_hue", "blues_saturation", "blues_lightness", "blues_from", "blues_start", "blues_end", "blues_to",
      "magentas_hue", "magentas_saturation", "magentas_lightness", "magentas_from", "magentas_start", "magentas_end",
      "magentas_to"};
  return kKeys;
}

}
