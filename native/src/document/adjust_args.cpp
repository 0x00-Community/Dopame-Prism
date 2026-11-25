#include "editor/document/adjust_args.hpp"

#include "editor/document/gradient_args.hpp"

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
    p.in_black = adjust_int(args, "in_black", 0, 253, 0);
    p.in_white = adjust_int(args, "in_white", 2, 255, 255);
    if (p.in_white <= p.in_black + 1) {
      fail(StatusCode::InvalidArgument, "in_white: must be greater than in_black + 1");
    }
    double gamma = get_number_or(args, "gamma", 1.0);
    if (gamma < 0.1 || gamma > 9.99) {
      fail(StatusCode::InvalidArgument, "gamma: must be in [0.1, 9.99]");
    }
    p.gamma = static_cast<float>(gamma);
    p.out_black = adjust_int(args, "out_black", 0, 255, 0);
    p.out_white = adjust_int(args, "out_white", 0, 255, 255);
  } else if (p.kind == AdjustKind::HueSaturation) {
    p.hue = adjust_int(args, "hue", -180, 180, 0);
    p.saturation = adjust_int(args, "saturation", -100, 100, 0);
    p.lightness = adjust_int(args, "lightness", -100, 100, 0);
  } else if (p.kind == AdjustKind::Curves) {
    const Json &lut = require_field(args, "lut");
    if (!lut.is_array() || lut.size() != 256) {
      fail(StatusCode::InvalidArgument, "lut: must be an array of 256 integers 0..255");
    }
    for (std::size_t i = 0; i < 256; ++i) {
      std::int64_t v = as_int(lut[i], "lut");
      if (v < 0 || v > 255) {
        fail(StatusCode::InvalidArgument, "lut: must be an array of 256 integers 0..255");
      }
      p.lut[i] = static_cast<std::uint8_t>(v);
    }
    if (has_field(args, "points")) {
      const Json &points = args["points"];
      if (!points.is_array() || points.size() < 2 || points.size() > 16) {
        fail(StatusCode::InvalidArgument, "points: must be 2 to 16 [x, y] pairs");
      }
      for (const Json &pt : points) {
        if (!pt.is_array() || pt.size() != 2) {
          fail(StatusCode::InvalidArgument, "points: must be 2 to 16 [x, y] pairs");
        }
        const std::int64_t x = as_int(pt[0], "points");
        const std::int64_t y = as_int(pt[1], "points");
        if (x < 0 || x > 255 || y < 0 || y > 255) {
          fail(StatusCode::InvalidArgument, "points: coordinates must be 0..255");
        }
        p.points.push_back({static_cast<int>(x), static_cast<int>(y)});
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
    out["in_black"] = p.in_black;
    out["in_white"] = p.in_white;
    out["gamma"] = std::round(static_cast<double>(p.gamma) * 100.0) / 100.0;
    out["out_black"] = p.out_black;
    out["out_white"] = p.out_white;
    break;
  case AdjustKind::HueSaturation:
    out["hue"] = p.hue;
    out["saturation"] = p.saturation;
    out["lightness"] = p.lightness;
    break;
  case AdjustKind::Curves:
    out["lut"] = Json(std::vector<int>(p.lut.begin(), p.lut.end()));
    if (!p.points.empty()) {
      out["points"] = Json(p.points);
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

}
