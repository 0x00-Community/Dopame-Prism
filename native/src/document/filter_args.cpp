#include "editor/filter_args.hpp"

#include "editor/selection.hpp"

#include <algorithm>
#include <string>

namespace editor {

FilterParams parse_filter(const Json &args, const IRect &canvas, const Mask *selection) {
  FilterParams p;
  if (!parse_filter_kind(get_string(args, "kind"), p.kind)) {
    fail(StatusCode::InvalidArgument, "kind must be gaussian_blur, unsharp_mask, add_noise, box_blur, motion_blur, "
                                      "high_pass, minimum, maximum, emboss, find_edges, twirl, pinch, spherize, "
                                      "polar, ripple, wave, zigzag, clouds, difference_clouds, mosaic, "
                                      "solarize, crystallize, pointillize, blur, blur_more, sharpen, "
                                      "sharpen_more, average, median, dust_scratches, diffuse, wind, offset or "
                                      "trace_contour, tiles, custom, fibers, despeckle or hsb_hsl");
  }
  if (p.kind == FilterKind::Mosaic) {
    p.distance = static_cast<int>(get_int_in(args, "cell", 2, 200));
  }
  if (p.kind == FilterKind::Median || p.kind == FilterKind::DustScratches) {
    p.radius = static_cast<double>(get_int_in(args, "radius", 1, 100));
  }
  if (p.kind == FilterKind::Custom) {
    const Json &kernel = require_field(args, "kernel");
    if (!kernel.is_array() || kernel.size() != 25) {
      fail(StatusCode::InvalidArgument, "kernel must be 25 integers (5x5, row-major)");
    }
    for (std::size_t i = 0; i < 25; ++i) {
      const std::int64_t v = as_int(kernel[i], "kernel");
      if (v < -999 || v > 999) {
        fail(StatusCode::InvalidArgument, "kernel values must be between -999 and 999");
      }
      p.kernel[i] = static_cast<int>(v);
    }
    p.scale = static_cast<int>(get_int_in(args, "scale", 1, 9999));
    p.offset = static_cast<int>(get_int_in(args, "offset", -9999, 9999));
  }
  if (p.kind == FilterKind::HsbHsl) {
    const std::string mode = get_string_or(args, "mode", "hsb");
    if (mode != "hsb" && mode != "hsl") {
      fail(StatusCode::InvalidArgument, "mode must be hsb or hsl");
    }
    p.angle = mode == "hsl" ? 1.0 : 0.0;
  }
  if (p.kind == FilterKind::Tiles) {
    // Number of Tiles across the shorter side, Maximum Offset in %.
    const int count = static_cast<int>(get_int_in(args, "count", 1, 99));
    p.distance = std::max(1, std::min(canvas.w, canvas.h) / count);
    p.amount = static_cast<double>(get_int_in(args, "max_offset", 1, 99)) / 100.0;
    const Rgba8 bg = parse_color(require_field(args, "background"), 3, "background");
    p.background = {bg[0], bg[1], bg[2]};
  }
  if (p.kind == FilterKind::TraceContour) {
    p.threshold = static_cast<int>(get_int_in(args, "level", 0, 255));
    const std::string edge = get_string_or(args, "edge", "lower");
    if (edge != "lower" && edge != "upper") {
      fail(StatusCode::InvalidArgument, "edge must be lower or upper");
    }
    p.angle = edge == "upper" ? 1.0 : 0.0;
  }
  if (p.kind == FilterKind::DustScratches) {
    p.threshold = static_cast<int>(get_int_in(args, "threshold", 0, 255));
  }
  if (p.kind == FilterKind::Offset) {
    p.distance = static_cast<int>(get_int_in(args, "horizontal", -30000, 30000));
    p.threshold = static_cast<int>(get_int_in(args, "vertical", -30000, 30000));
    const std::string undefined = get_string_or(args, "undefined", "wrap");
    if (undefined != "transparent" && undefined != "repeat" && undefined != "wrap") {
      fail(StatusCode::InvalidArgument, "undefined must be transparent, repeat or wrap");
    }
    p.angle = undefined == "transparent" ? 0.0 : undefined == "repeat" ? 1.0 : 2.0;
  }
  if (p.kind == FilterKind::Wind) {
    const std::string method = get_string_or(args, "method", "wind");
    const std::string from = get_string_or(args, "direction", "right");
    if ((method != "wind" && method != "blast") || (from != "left" && from != "right")) {
      fail(StatusCode::InvalidArgument, "method must be wind or blast and direction left or right");
    }
    p.distance = method == "wind" ? 8 : 24;
    p.angle = from == "left" ? 1.0 : -1.0;
  }
  if (p.kind == FilterKind::Crystallize || p.kind == FilterKind::Pointillize) {
    p.distance = static_cast<int>(get_int_in(args, "cell", 3, 300));
    if (p.kind == FilterKind::Pointillize) {
      const Rgba8 bg = parse_color(require_field(args, "background"), 3, "background");
      p.background = {bg[0], bg[1], bg[2]};
    }
  }
  if (p.kind == FilterKind::Mosaic || p.kind == FilterKind::Solarize || p.kind == FilterKind::Crystallize ||
      p.kind == FilterKind::Pointillize || p.kind == FilterKind::Blur || p.kind == FilterKind::BlurMore ||
      p.kind == FilterKind::Sharpen || p.kind == FilterKind::SharpenMore || p.kind == FilterKind::Average ||
      p.kind == FilterKind::Median || p.kind == FilterKind::Diffuse || p.kind == FilterKind::Wind ||
      p.kind == FilterKind::Offset || p.kind == FilterKind::DustScratches || p.kind == FilterKind::TraceContour ||
      p.kind == FilterKind::Tiles || p.kind == FilterKind::Custom || p.kind == FilterKind::Despeckle ||
      p.kind == FilterKind::HsbHsl) {
  } else if (p.kind == FilterKind::Clouds || p.kind == FilterKind::DifferenceClouds || p.kind == FilterKind::Fibers) {
    if (p.kind == FilterKind::Fibers) {
      p.distance = static_cast<int>(get_int_in(args, "variance", 1, 64));
      p.threshold = static_cast<int>(get_int_in(args, "strength", 1, 64));
    }
    p.seed = static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0xffffffffLL));
    const Rgba8 fg = parse_color(require_field(args, "foreground"), 3, "foreground");
    const Rgba8 bg = parse_color(require_field(args, "background"), 3, "background");
    p.foreground = {fg[0], fg[1], fg[2]};
    p.background = {bg[0], bg[1], bg[2]};
  } else if (p.kind == FilterKind::Emboss) {
    p.angle = get_number(args, "angle");
    if (!(p.angle >= -360.0 && p.angle <= 360.0)) {
      fail(StatusCode::InvalidArgument, "angle must be between -360 and 360");
    }
    p.distance = static_cast<int>(get_int_in(args, "height", 1, 10));
    p.amount = get_number(args, "amount");
    if (!(p.amount >= 0.01 && p.amount <= 5.0)) {
      fail(StatusCode::InvalidArgument, "amount must be between 0.01 and 5 (1 % to 500 %)");
    }
  } else if (p.kind == FilterKind::Twirl || p.kind == FilterKind::Pinch || p.kind == FilterKind::Spherize ||
             p.kind == FilterKind::Polar || p.kind == FilterKind::Ripple || p.kind == FilterKind::Wave ||
             p.kind == FilterKind::ZigZag) {
    // The effect's box: the selection's bounds, else the canvas (as Photoshop).
    p.box = selection ? intersect(selection->bounds(), canvas) : canvas;
    if (p.kind == FilterKind::Twirl) {
      p.angle = get_number(args, "angle");
      if (!(p.angle >= -999.0 && p.angle <= 999.0)) {
        fail(StatusCode::InvalidArgument, "angle must be between -999 and 999");
      }
    } else if (p.kind == FilterKind::Polar) {
      const std::string mode = get_string_or(args, "mode", "rect_to_polar");
      if (mode != "rect_to_polar" && mode != "polar_to_rect") {
        fail(StatusCode::InvalidArgument, "mode must be rect_to_polar or polar_to_rect");
      }
      p.distance = mode == "rect_to_polar" ? 0 : 1;
    } else if (p.kind == FilterKind::Wave) {
      p.distance = static_cast<int>(get_int_in(args, "wavelength", 1, 999));
      p.amount = static_cast<double>(get_int_in(args, "amplitude", 0, 999));
      const std::string type = get_string_or(args, "type", "sine");
      if (type != "sine" && type != "triangle" && type != "square") {
        fail(StatusCode::InvalidArgument, "type must be sine, triangle or square");
      }
      p.angle = type == "sine" ? 0.0 : type == "triangle" ? 1.0 : 2.0;
    } else if (p.kind == FilterKind::ZigZag) {
      p.amount = get_number(args, "amount");
      if (!(p.amount >= -1.0 && p.amount <= 1.0)) {
        fail(StatusCode::InvalidArgument, "amount must be between -1 and 1");
      }
      p.distance = static_cast<int>(get_int_in(args, "ridges", 0, 20));
      const std::string style = get_string_or(args, "style", "pond_ripples");
      if (style != "around_center" && style != "out_from_center" && style != "pond_ripples") {
        fail(StatusCode::InvalidArgument, "style must be around_center, out_from_center or pond_ripples");
      }
      p.angle = style == "around_center" ? 0.0 : style == "out_from_center" ? 1.0 : 2.0;
    } else if (p.kind == FilterKind::Ripple) {
      p.amount = get_number(args, "amount");
      if (!(p.amount >= -2.0 && p.amount <= 2.0)) {
        fail(StatusCode::InvalidArgument, "amount must be between -2 and 2");
      }
      p.distance = static_cast<int>(get_int_in(args, "wavelength", 2, 1000));
    } else {
      p.amount = get_number(args, "amount");
      if (!(p.amount >= -1.0 && p.amount <= 1.0)) {
        fail(StatusCode::InvalidArgument, "amount must be between -1 and 1");
      }
    }
  } else if (p.kind == FilterKind::FindEdges) {
  } else if (p.kind == FilterKind::Minimum || p.kind == FilterKind::Maximum) {
    p.radius = static_cast<double>(get_int_in(args, "radius", 1, 500));
  } else if (p.kind == FilterKind::MotionBlur) {
    p.angle = get_number(args, "angle");
    if (!(p.angle >= -360.0 && p.angle <= 360.0)) {
      fail(StatusCode::InvalidArgument, "angle must be between -360 and 360");
    }
    p.distance = static_cast<int>(get_int_in(args, "distance", 1, 2000));
  } else if (p.kind == FilterKind::BoxBlur) {
    p.radius = static_cast<double>(get_int_in(args, "radius", 1, 2000));
  } else if (p.kind == FilterKind::AddNoise) {
    p.amount = get_number(args, "amount");
    if (!(p.amount >= 0.001 && p.amount <= 4.0)) {
      fail(StatusCode::InvalidArgument, "amount must be between 0.001 and 4 (0.1 % to 400 %)");
    }
    const std::string distribution = get_string_or(args, "distribution", "uniform");
    if (distribution != "uniform" && distribution != "gaussian") {
      fail(StatusCode::InvalidArgument, "distribution must be uniform or gaussian");
    }
    p.gaussian = distribution == "gaussian";
    p.monochromatic = get_bool_or(args, "monochromatic", false);
    p.seed = static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0xffffffffLL));
  } else {
    p.radius = get_number(args, "radius");
    if (!(p.radius >= 0.1 && p.radius <= kMaxFilterRadius)) {
      fail(StatusCode::InvalidArgument, "radius must be between 0.1 and 250");
    }
  }
  if (p.kind == FilterKind::UnsharpMask) {
    p.amount = get_number(args, "amount");
    if (!(p.amount >= 0.0 && p.amount <= 5.0)) {
      fail(StatusCode::InvalidArgument, "amount must be between 0 and 5");
    }
    std::int64_t threshold = get_int_or(args, "threshold", 0);
    if (threshold < 0 || threshold > 255) {
      fail(StatusCode::InvalidArgument, "threshold must be between 0 and 255");
    }
    p.threshold = static_cast<int>(threshold);
  }
  return p;
}

}
