#include "editor/adjust_args.hpp"

#include <cmath>
#include <vector>

namespace editor {

namespace {

int adjust_int(const Json &args, const char *key, std::int64_t lo, std::int64_t hi, int fallback) {
  return static_cast<int>(has_field(args, key) ? get_int_in(args, key, lo, hi) : fallback);
}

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
  case AdjustKind::Invert:
  case AdjustKind::Desaturate:
    break;
  }
  return out;
}

}
