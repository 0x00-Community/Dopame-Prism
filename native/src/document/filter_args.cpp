#include "editor/document/filter_args.hpp"

#include "editor/document/path.hpp"
#include "editor/operators/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace editor {

namespace {

struct ParseScope {
  IRect canvas;
  const Mask *selection;
};

using KindParser = void (*)(FilterParams &, const Json &, const ParseScope &);

struct KindParse {
  FilterKind kind;
  KindParser parse;
};

void parse_nothing(FilterParams &, const Json &, const ParseScope &) {}

void parse_gaussian(FilterParams &p, const Json &args, const ParseScope &) {
  p.args = RadiusParams{get_number_in(args, "radius", 0.1, kMaxFilterRadius)};
}

void parse_unsharp_mask(FilterParams &p, const Json &args, const ParseScope &) {
  UnsharpMaskParams &u = p.args.emplace<UnsharpMaskParams>();
  u.radius = get_number_in(args, "radius", 0.1, kMaxFilterRadius);
  u.amount = get_number_in(args, "amount", 0.0, 5.0);
  const std::int64_t threshold = get_int_or(args, "threshold", 0);
  if (threshold < 0 || threshold > 255) {
    fail(StatusCode::InvalidArgument, "threshold must be between 0 and 255");
  }
  u.threshold = static_cast<int>(threshold);
}

void parse_box_blur(FilterParams &p, const Json &args, const ParseScope &) {
  p.args = RadiusParams{static_cast<double>(get_int_in(args, "radius", 1, 2000))};
}

void parse_motion_blur(FilterParams &p, const Json &args, const ParseScope &) {
  MotionBlurParams &m = p.args.emplace<MotionBlurParams>();
  m.angle = get_number_in(args, "angle", -360.0, 360.0);
  m.distance = static_cast<int>(get_int_in(args, "distance", 1, 2000));
}

void parse_surface_blur(FilterParams &p, const Json &args, const ParseScope &) {
  SurfaceBlurParams &b = p.args.emplace<SurfaceBlurParams>();
  b.radius = static_cast<double>(get_int_in(args, "radius", 1, 100));
  b.threshold = static_cast<int>(get_int_in(args, "threshold", 2, 255));
}

void parse_smart_blur(FilterParams &p, const Json &args, const ParseScope &) {
  SmartBlurParams &b = p.args.emplace<SmartBlurParams>();
  b.radius = has_field(args, "radius") ? get_number_in(args, "radius", 0.1, 100.0) : 3.0;
  b.threshold = has_field(args, "threshold") ? get_number_in(args, "threshold", 0.1, 100.0) : 25.0;
  const std::string quality = get_string_or(args, "quality", "high");
  const std::string mode = get_string_or(args, "mode", "normal");
  if (quality != "low" && quality != "medium" && quality != "high") {
    fail(StatusCode::InvalidArgument, "quality must be low, medium or high");
  }
  if (mode != "normal" && mode != "edge_only" && mode != "overlay_edge") {
    fail(StatusCode::InvalidArgument, "mode must be normal, edge_only or overlay_edge");
  }
  b.quality = quality == "low" ? 0 : quality == "medium" ? 1 : 2;
  b.mode = mode == "normal" ? 0 : mode == "edge_only" ? 1 : 2;
}

void parse_tilt_shift(FilterParams &p, const Json &args, const ParseScope &) {
  TiltShiftParams &t = p.args.emplace<TiltShiftParams>();
  t.x = get_number_in(args, "x", -1.0e5, 1.0e5);
  t.y = get_number_in(args, "y", -1.0e5, 1.0e5);
  t.angle = get_number_in(args, "angle", -360.0, 360.0);
  t.focus = get_number_in(args, "focus", 0.0, 1.0e5);
  t.transition = get_number_in(args, "transition", 1.0, 1.0e5);
  t.blur = get_number_in(args, "blur", 0.0, 500.0);
}

void parse_iris_blur(FilterParams &p, const Json &args, const ParseScope &) {
  IrisBlurParams &i = p.args.emplace<IrisBlurParams>();
  i.x = get_number_in(args, "x", -1.0e5, 1.0e5);
  i.y = get_number_in(args, "y", -1.0e5, 1.0e5);
  i.angle = get_number_in(args, "angle", -360.0, 360.0);
  i.radius_x = get_number_in(args, "rx", 1.0, 1.0e5);
  i.radius_y = get_number_in(args, "ry", 1.0, 1.0e5);
  i.focus = get_number_in(args, "focus", 0.0, 0.99);
  i.blur = get_number_in(args, "blur", 0.0, 500.0);
}

void parse_field_blur(FilterParams &p, const Json &args, const ParseScope &) {
  FieldBlurParams &f = p.args.emplace<FieldBlurParams>();
  const Json &pins = require_field(args, "pins");
  if (!pins.is_array() || pins.empty() || pins.size() > 64) {
    fail(StatusCode::InvalidArgument, "pins must be 1..64 entries [x, y, blur]");
  }
  for (const Json &pin : pins) {
    if (!pin.is_array() || pin.size() != 3 || !pin[0].is_number() || !pin[1].is_number() || !pin[2].is_number()) {
      fail(StatusCode::InvalidArgument, "each pin is [x, y, blur]");
    }
    const double b = pin[2].get<double>();
    if (!(b >= 0.0 && b <= 500.0) || !std::isfinite(pin[0].get<double>()) || !std::isfinite(pin[1].get<double>())) {
      fail(StatusCode::InvalidArgument, "pin blur must be 0..500 and positions finite");
    }
    f.pins.push_back({pin[0].get<double>(), pin[1].get<double>(), b});
    f.blur = std::max(f.blur, b);
  }
}

void parse_lens_blur(FilterParams &p, const Json &args, const ParseScope &) {
  LensBlurParams &l = p.args.emplace<LensBlurParams>();
  static const char *kKeys[8] = {"radius", "blades", "curvature", "rotation", "brightness", "threshold", "noise", "focal"};
  static double LensBlurParams::*const kFields[8] = {
      &LensBlurParams::radius,     &LensBlurParams::blades,    &LensBlurParams::curvature, &LensBlurParams::rotation,
      &LensBlurParams::brightness, &LensBlurParams::threshold, &LensBlurParams::noise,     &LensBlurParams::focal};
  static const double kLo[8] = {0, 3, 0, 0, 0, 0, 0, 0};
  static const double kHi[8] = {100, 8, 100, 360, 100, 255, 100, 255};
  for (std::size_t i = 0; i < 8; ++i) {
    if (has_field(args, kKeys[i])) {
      l.*kFields[i] = get_number_in(args, kKeys[i], kLo[i], kHi[i]);
    }
  }
  l.invert = get_bool_or(args, "invert", false);
  const std::string depth = get_string_or(args, "depth", "none");
  if (depth != "none" && depth != "transparency" && depth != "mask") {
    fail(StatusCode::InvalidArgument, "depth must be none, transparency or mask");
  }
  l.depth = depth == "none" ? 0 : depth == "transparency" ? 1 : 2;
}

void parse_radial_blur(FilterParams &p, const Json &args, const ParseScope &) {
  RadialBlurParams &r = p.args.emplace<RadialBlurParams>();
  r.amount = has_field(args, "amount") ? get_number_in(args, "amount", 1, 100) : 10.0;
  const std::string method = get_string_or(args, "method", "spin");
  if (method != "spin" && method != "zoom") {
    fail(StatusCode::InvalidArgument, "method must be spin or zoom");
  }
  r.zoom = method == "zoom";
  const std::string quality = get_string_or(args, "quality", "good");
  if (quality != "draft" && quality != "good" && quality != "best") {
    fail(StatusCode::InvalidArgument, "quality must be draft, good or best");
  }
  r.quality = quality == "draft" ? 0 : quality == "good" ? 1 : 2;
  r.center_x = has_field(args, "center_x") ? get_number_in(args, "center_x", 0, 1) : 0.5;
  r.center_y = has_field(args, "center_y") ? get_number_in(args, "center_y", 0, 1) : 0.5;
}

void parse_shape_blur(FilterParams &p, const Json &args, const ParseScope &) {
  ShapeBlurParams &s = p.args.emplace<ShapeBlurParams>();
  s.radius = static_cast<int>(get_int_in(args, "radius", 1, 1000));
  const int d = 2 * s.radius + 1;
  ThreadPool local(1);
  const SelectionPtr area = path_area(parse_subpaths(require_field(args, "shape")), true, d, d, local);
  for (int y = 0; area && y < d; ++y) {
    int start = -1;
    for (int x = 0; x <= d; ++x) {
      const bool in = x < d && area->at(x, y) >= 128;
      if (in && start < 0) {
        start = x;
      } else if (!in && start >= 0) {
        s.runs.push_back({y, start, x - 1});
        s.area += x - start;
        start = -1;
      }
    }
  }
  if (s.area == 0) {
    fail(StatusCode::InvalidArgument, "shape covers no pixels at this radius");
  }
}

void parse_smart_sharpen(FilterParams &p, const Json &args, const ParseScope &) {
  SmartSharpenParams &s = p.args.emplace<SmartSharpenParams>();
  s.amount = get_number_in(args, "amount", 0.0, 500.0) / 100.0;
  s.radius = get_number_in(args, "radius", 0.1, 64.0);
  s.reduce_noise = static_cast<int>(get_int_in(args, "reduce_noise", 0, 100));
  static const NameEntry<int> kRemove[] = {{"gaussian", 0}, {"lens", 1}, {"motion", 2}};
  s.remove = get_enum_or(args, "remove", kRemove, 0);
  s.angle = has_field(args, "angle") ? get_number_in(args, "angle", -360.0, 360.0) : 0.0;
}

void parse_add_noise(FilterParams &p, const Json &args, const ParseScope &) {
  AddNoiseParams &n = p.args.emplace<AddNoiseParams>();
  n.amount = get_number(args, "amount");
  if (!(n.amount >= 0.001 && n.amount <= 4.0)) {
    fail(StatusCode::InvalidArgument, "amount must be between 0.001 and 4 (0.1 % to 400 %)");
  }
  static const NameEntry<bool> kDistributions[] = {{"uniform", false}, {"gaussian", true}};
  n.gaussian = get_enum_or(args, "distribution", kDistributions, false);
  n.monochromatic = get_bool_or(args, "monochromatic", false);
  n.seed = static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0xffffffffLL));
}

void parse_median(FilterParams &p, const Json &args, const ParseScope &) {
  p.args = MedianParams{static_cast<double>(get_int_in(args, "radius", 1, 100)), 0};
}

void parse_dust_scratches(FilterParams &p, const Json &args, const ParseScope &) {
  MedianParams &m = p.args.emplace<MedianParams>();
  m.radius = static_cast<double>(get_int_in(args, "radius", 1, 100));
  m.threshold = static_cast<int>(get_int_in(args, "threshold", 0, 255));
}

void parse_reduce_noise(FilterParams &p, const Json &args, const ParseScope &) {
  ReduceNoiseParams &r = p.args.emplace<ReduceNoiseParams>();
  r.strength = get_number_in(args, "strength", 0.0, 10.0);
  r.preserve = static_cast<int>(get_int_in(args, "preserve", 0, 100));
  r.color = static_cast<int>(get_int_in(args, "color", 0, 100));
  r.sharpen = static_cast<int>(get_int_in(args, "sharpen", 0, 100));
}

void parse_distort(FilterParams &p, const Json &args, const ParseScope &scope) {
  DistortParams &d = p.args.emplace<DistortParams>();
  d.box = scope.selection ? intersect(scope.selection->bounds(), scope.canvas) : scope.canvas;
  if (p.kind == FilterKind::Twirl) {
    d.angle = get_number_in(args, "angle", -999.0, 999.0);
  } else if (p.kind == FilterKind::Polar) {
    static const NameEntry<int> kModes[] = {{"rect_to_polar", 0}, {"polar_to_rect", 1}};
    d.polar_mode = get_enum_or(args, "mode", kModes, 0);
  } else if (p.kind == FilterKind::Wave) {
    d.wavelength = static_cast<int>(get_int_in(args, "wavelength", 1, 999));
    d.amplitude = static_cast<double>(get_int_in(args, "amplitude", 0, 999));
    static const NameEntry<int> kTypes[] = {{"sine", 0}, {"triangle", 1}, {"square", 2}};
    d.wave_type = get_enum_or(args, "type", kTypes, 0);
  } else if (p.kind == FilterKind::ZigZag) {
    d.amount = get_number_in(args, "amount", -1.0, 1.0);
    d.ridges = static_cast<int>(get_int_in(args, "ridges", 0, 20));
    static const NameEntry<int> kStyles[] = {{"around_center", 0}, {"out_from_center", 1}, {"pond_ripples", 2}};
    d.zigzag_style = get_enum_or(args, "style", kStyles, 2);
  } else if (p.kind == FilterKind::Ripple) {
    d.amount = get_number_in(args, "amount", -2.0, 2.0);
    d.wavelength = static_cast<int>(get_int_in(args, "wavelength", 2, 1000));
  } else {
    d.amount = get_number_in(args, "amount", -1.0, 1.0);
  }
}

void parse_shear(FilterParams &p, const Json &args, const ParseScope &) {
  ShearParams &s = p.args.emplace<ShearParams>();
  const Json &points = require_field(args, "points");
  if (!points.is_array() || points.size() < 2 || points.size() > 32) {
    fail(StatusCode::InvalidArgument, "points must be 2 to 32 [y, offset] pairs");
  }
  for (const Json &pt : points) {
    if (!pt.is_array() || pt.size() != 2 || !pt[0].is_number() || !pt[1].is_number()) {
      fail(StatusCode::InvalidArgument, "points must be [y, offset] number pairs");
    }
    const double y = pt[0].get<double>();
    const double dx = pt[1].get<double>();
    if (!(y >= 0.0 && y <= 1.0) || !(dx >= -0.5 && dx <= 0.5)) {
      fail(StatusCode::InvalidArgument, "point y must be in [0, 1] and offset in [-0.5, 0.5]");
    }
    s.curve.push_back({y, dx});
  }
  std::sort(s.curve.begin(), s.curve.end(), [](const auto &a, const auto &b) { return a[0] < b[0]; });
  const std::string undefined = get_string_or(args, "undefined", "wrap");
  if (undefined != "wrap" && undefined != "repeat") {
    fail(StatusCode::InvalidArgument, "undefined must be wrap or repeat");
  }
  s.wrap = undefined == "wrap";
}

void parse_displace(FilterParams &p, const Json &args, const ParseScope &) {
  DisplaceParams &d = p.args.emplace<DisplaceParams>();
  d.horizontal = get_number_in(args, "horizontal", -999, 999);
  d.vertical = get_number_in(args, "vertical", -999, 999);
  const std::string map = get_string_or(args, "map", "stretch");
  const std::string undefined = get_string_or(args, "undefined", "repeat");
  if ((map != "stretch" && map != "tile") || (undefined != "wrap" && undefined != "repeat")) {
    fail(StatusCode::InvalidArgument, "map must be stretch or tile and undefined wrap or repeat");
  }
  d.tile = map == "tile";
  d.wrap = undefined == "wrap";
  get_string(args, "map_id");
}

void parse_lens_correction(FilterParams &p, const Json &args, const ParseScope &) {
  LensCorrectionParams &l = p.args.emplace<LensCorrectionParams>();
  static const char *kKeys[6] = {"distortion", "red_cyan", "blue_yellow", "vignette", "midpoint", "scale"};
  static double LensCorrectionParams::*const kFields[6] = {
      &LensCorrectionParams::distortion, &LensCorrectionParams::red_cyan, &LensCorrectionParams::blue_yellow,
      &LensCorrectionParams::vignette,   &LensCorrectionParams::midpoint, &LensCorrectionParams::scale};
  static const double kLo[6] = {-100, -100, -100, -100, 0, 50};
  static const double kHi[6] = {100, 100, 100, 100, 100, 150};
  for (std::size_t i = 0; i < 6; ++i) {
    if (has_field(args, kKeys[i])) {
      l.*kFields[i] = get_number_in(args, kKeys[i], kLo[i], kHi[i]);
    }
  }
  l.angle = has_field(args, "angle") ? get_number_in(args, "angle", -360, 360) : 0.0;
}

void parse_offset(FilterParams &p, const Json &args, const ParseScope &) {
  OffsetParams &o = p.args.emplace<OffsetParams>();
  o.horizontal = static_cast<int>(get_int_in(args, "horizontal", -30000, 30000));
  o.vertical = static_cast<int>(get_int_in(args, "vertical", -30000, 30000));
  static const NameEntry<int> kUndefined[] = {{"transparent", 0}, {"repeat", 1}, {"wrap", 2}};
  o.undefined = get_enum_or(args, "undefined", kUndefined, 2);
}

void parse_emboss(FilterParams &p, const Json &args, const ParseScope &) {
  EmbossParams &e = p.args.emplace<EmbossParams>();
  e.angle = get_number_in(args, "angle", -360.0, 360.0);
  e.height = static_cast<int>(get_int_in(args, "height", 1, 10));
  e.amount = get_number(args, "amount");
  if (!(e.amount >= 0.01 && e.amount <= 5.0)) {
    fail(StatusCode::InvalidArgument, "amount must be between 0.01 and 5 (1 % to 500 %)");
  }
}

void parse_wind(FilterParams &p, const Json &args, const ParseScope &) {
  WindParams &w = p.args.emplace<WindParams>();
  const std::string method = get_string_or(args, "method", "wind");
  const std::string from = get_string_or(args, "direction", "right");
  if ((method != "wind" && method != "blast") || (from != "left" && from != "right")) {
    fail(StatusCode::InvalidArgument, "method must be wind or blast and direction left or right");
  }
  w.length = method == "wind" ? 8 : 24;
  w.direction = from == "left" ? 1 : -1;
}

void parse_trace_contour(FilterParams &p, const Json &args, const ParseScope &) {
  TraceContourParams &t = p.args.emplace<TraceContourParams>();
  t.level = static_cast<int>(get_int_in(args, "level", 0, 255));
  static const NameEntry<bool> kEdges[] = {{"lower", false}, {"upper", true}};
  t.upper = get_enum_or(args, "edge", kEdges, false);
}

void parse_tiles(FilterParams &p, const Json &args, const ParseScope &scope) {
  TilesParams &t = p.args.emplace<TilesParams>();
  const int count = static_cast<int>(get_int_in(args, "count", 1, 99));
  t.size = std::max(1, std::min(scope.canvas.w, scope.canvas.h) / count);
  t.max_offset = static_cast<double>(get_int_in(args, "max_offset", 1, 99)) / 100.0;
  const Rgba8 bg = parse_color(require_field(args, "background"), 3, "background");
  t.background = {bg[0], bg[1], bg[2]};
}

void parse_extrude(FilterParams &p, const Json &args, const ParseScope &) {
  ExtrudeParams &e = p.args.emplace<ExtrudeParams>();
  const std::string type = get_string_or(args, "type", "blocks");
  const std::string depth = get_string_or(args, "depth_mode", "random");
  if ((type != "blocks" && type != "pyramids") || (depth != "random" && depth != "level")) {
    fail(StatusCode::InvalidArgument, "type must be blocks or pyramids and depth_mode random or level");
  }
  e.pyramids = type == "pyramids";
  e.level = depth == "level";
  e.size = static_cast<int>(get_int_in(args, "size", 2, 255));
  e.depth = static_cast<int>(get_int_in(args, "depth", 1, 255));
  e.solid = get_bool_or(args, "solid", false);
  e.mask_incomplete = get_bool_or(args, "mask_incomplete", false);
  e.seed = has_field(args, "seed") ? static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0xffffffffLL)) : 0u;
}

void parse_mosaic(FilterParams &p, const Json &args, const ParseScope &) {
  p.args = MosaicParams{static_cast<int>(get_int_in(args, "cell", 2, 200))};
}

void parse_crystallize(FilterParams &p, const Json &args, const ParseScope &) {
  CrystallizeParams &c = p.args.emplace<CrystallizeParams>();
  c.cell = static_cast<int>(get_int_in(args, "cell", 3, 300));
  if (p.kind == FilterKind::Pointillize) {
    const Rgba8 bg = parse_color(require_field(args, "background"), 3, "background");
    c.background = {bg[0], bg[1], bg[2]};
  }
}

void parse_mezzotint(FilterParams &p, const Json &args, const ParseScope &) {
  MezzotintParams &m = p.args.emplace<MezzotintParams>();
  static const char *kTypes[10] = {"fine_dots",    "medium_dots", "grainy_dots",   "coarse_dots",    "short_lines",
                                   "medium_lines", "long_lines",  "short_strokes", "medium_strokes", "long_strokes"};
  const std::string type = get_string_or(args, "type", "fine_dots");
  const auto *it = std::find(std::begin(kTypes), std::end(kTypes), type);
  if (it == std::end(kTypes)) {
    fail(StatusCode::InvalidArgument, "type must be a mezzotint type such as fine_dots or long_strokes");
  }
  m.type = static_cast<int>(it - std::begin(kTypes));
  m.seed = has_field(args, "seed") ? static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0xffffffffLL)) : 0u;
}

void parse_color_halftone(FilterParams &p, const Json &args, const ParseScope &) {
  ColorHalftoneParams &h = p.args.emplace<ColorHalftoneParams>();
  h.radius = static_cast<double>(get_int_in(args, "radius", 4, 127));
  static const char *kKeys[4] = {"channel1", "channel2", "channel3", "channel4"};
  for (std::size_t i = 0; i < 4; ++i) {
    if (has_field(args, kKeys[i])) {
      h.angles[i] = get_number_in(args, kKeys[i], -360.0, 360.0);
    }
  }
}

void parse_flame(FilterParams &p, const Json &args, const ParseScope &) {
  FlameParams &f = p.args.emplace<FlameParams>();
  static const NameEntry<FlameStyle> kStyles[] = {{"along", FlameStyle::Along},
                                                 {"multiple", FlameStyle::Multiple},
                                                 {"directed", FlameStyle::Directed},
                                                 {"candle", FlameStyle::Candle}};
  f.style = get_enum_or(args, "style", kStyles, FlameStyle::Multiple, true);
  f.seed = static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0xffffffffLL));
  f.length = get_number_in(args, "length", 1.0, 5000.0);
  f.width = get_number_in(args, "width", 1.0, 2000.0);
  f.interval = get_number_in(args, "interval", 2.0, 5000.0);
  f.turbulence = get_number_in(args, "turbulence", 0.0, 100.0);
  f.angle = get_number_in(args, "angle", -360.0, 360.0);
  f.custom = has_field(args, "color");
  if (f.custom) {
    const Rgba8 c = parse_color(args["color"], 3, "color");
    f.color = {c[0], c[1], c[2]};
  }
  const Json subpaths = parse_subpaths(require_field(args, "subpaths"));
  f.path = flatten_path(subpaths);
  if (f.path.empty()) {
    fail(StatusCode::InvalidArgument, "Flame needs a path: subpaths is empty");
  }
}

void parse_picture_frame(FilterParams &p, const Json &args, const ParseScope &) {
  FrameParams &f = p.args.emplace<FrameParams>();
  static const NameEntry<FrameStyle> kStyles[] = {
      {"bevel", FrameStyle::Bevel}, {"vine", FrameStyle::Vine}, {"flowers", FrameStyle::Flowers}, {"dots", FrameStyle::Dots}};
  f.style = get_enum_or(args, "style", kStyles, FrameStyle::Vine, true);
  f.seed = static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0xffffffffLL));
  f.margin = get_number_in(args, "margin", 0.0, 25.0);
  f.size = get_number_in(args, "size", 25.0, 300.0);
  f.density = get_number_in(args, "density", 0.0, 100.0);
  const Rgba8 c = parse_color(require_field(args, "color"), 3, "color");
  const Rgba8 a = parse_color(require_field(args, "accent"), 3, "accent");
  f.color = {c[0], c[1], c[2]};
  f.accent = {a[0], a[1], a[2]};
}

void parse_tree(FilterParams &p, const Json &args, const ParseScope &) {
  TreeParams &t = p.args.emplace<TreeParams>();
  static const NameEntry<TreeKind> kTrees[] = {{"oak", TreeKind::Oak},     {"maple", TreeKind::Maple},
                                               {"birch", TreeKind::Birch}, {"pine", TreeKind::Pine},
                                               {"cherry", TreeKind::Cherry}, {"bare", TreeKind::Bare}};
  t.kind = get_enum_or(args, "tree", kTrees, TreeKind::Oak, true);
  t.seed = static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0xffffffffLL));
  t.light = get_number_in(args, "light", -360.0, 360.0);
  t.leaves = get_number_in(args, "leaves", 0.0, 100.0);
  t.leaf_size = get_number_in(args, "leaf_size", 25.0, 300.0);
  t.height = get_number_in(args, "height", 25.0, 300.0);
  t.thickness = get_number_in(args, "thickness", 25.0, 400.0);
}

void parse_lighting(FilterParams &p, const Json &args, const ParseScope &) {
  LightingParams &l = p.args.emplace<LightingParams>();
  static const NameEntry<LightType> kLights[] = {
      {"spot", LightType::Spot}, {"point", LightType::Point}, {"infinite", LightType::Infinite}};
  l.type = get_enum_or(args, "light", kLights, LightType::Spot, true);
  static const NameEntry<int> kTextures[] = {
      {"none", -1}, {"red", 0}, {"green", 1}, {"blue", 2}, {"transparency", 3}};
  l.texture = get_enum_or(args, "texture", kTextures, -1, true);
  auto num = [&](const char *key, double lo, double hi, double &into) {
    if (has_field(args, key)) {
      into = get_number_in(args, key, lo, hi);
    }
  };
  num("x", -1.0, 2.0, l.x);
  num("y", -1.0, 2.0, l.y);
  num("angle", -360.0, 360.0, l.angle);
  num("radius", 0.01, 2.0, l.radius);
  num("intensity", -100.0, 100.0, l.intensity);
  num("hotspot", 0.0, 100.0, l.hotspot);
  num("exposure", -100.0, 100.0, l.exposure);
  num("gloss", -100.0, 100.0, l.gloss);
  num("metallic", -100.0, 100.0, l.metallic);
  num("ambience", -100.0, 100.0, l.ambience);
  num("height", 0.0, 100.0, l.height);
  if (has_field(args, "color")) {
    const Rgba8 c = parse_color(args.at("color"), 3, "color");
    l.color = {c[0], c[1], c[2]};
  }
  if (has_field(args, "colorize")) {
    const Rgba8 c = parse_color(args.at("colorize"), 3, "colorize");
    l.colorize = {c[0], c[1], c[2]};
  }
}

void parse_clouds(FilterParams &p, const Json &args, const ParseScope &) {
  CloudsParams &c = p.args.emplace<CloudsParams>();
  c.seed = static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0xffffffffLL));
  const Rgba8 fg = parse_color(require_field(args, "foreground"), 3, "foreground");
  const Rgba8 bg = parse_color(require_field(args, "background"), 3, "background");
  c.foreground = {fg[0], fg[1], fg[2]};
  c.background = {bg[0], bg[1], bg[2]};
}

void parse_fibers(FilterParams &p, const Json &args, const ParseScope &) {
  FibersParams &f = p.args.emplace<FibersParams>();
  f.variance = static_cast<int>(get_int_in(args, "variance", 1, 64));
  f.strength = static_cast<int>(get_int_in(args, "strength", 1, 64));
  f.seed = static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0xffffffffLL));
  const Rgba8 fg = parse_color(require_field(args, "foreground"), 3, "foreground");
  const Rgba8 bg = parse_color(require_field(args, "background"), 3, "background");
  f.foreground = {fg[0], fg[1], fg[2]};
  f.background = {bg[0], bg[1], bg[2]};
}

void parse_lens_flare(FilterParams &p, const Json &args, const ParseScope &) {
  LensFlareParams &f = p.args.emplace<LensFlareParams>();
  f.brightness = get_number_in(args, "brightness", 10.0, 300.0) / 100.0;
  static const NameEntry<int> kLenses[] = {{"zoom", 0}, {"prime35", 1}, {"prime105", 2}, {"movie", 3}};
  f.lens = get_enum_or(args, "lens", kLenses, 0);
  f.x = get_number_in(args, "x", -1.0e5, 1.0e5);
  f.y = get_number_in(args, "y", -1.0e5, 1.0e5);
}

void parse_gallery(FilterParams &p, const Json &args, const ParseScope &) {
  GalleryParams &g = p.args.emplace<GalleryParams>();
  struct Spec {
    FilterKind kind;
    const char *keys[3];
    double lo[3];
    double hi[3];
    double def[3];
  };
  static const Spec kSpecs[] = {
      {FilterKind::Cutout, {"levels", "simplicity", "fidelity"}, {2, 0, 1}, {8, 10, 3}, {4, 4, 2}},
      {FilterKind::PosterEdges, {"thickness", "intensity", "posterization"}, {0, 0, 0}, {10, 10, 6}, {2, 1, 2}},
      {FilterKind::GlowingEdges, {"width", "brightness", "smoothness"}, {1, 0, 1}, {14, 20, 15}, {2, 6, 5}},
      {FilterKind::Photocopy, {"detail", "darkness", "unused"}, {1, 1, 0}, {24, 50, 0}, {7, 8, 0}},
      {FilterKind::Grain, {"intensity", "contrast", "unused"}, {0, 0, 0}, {100, 100, 0}, {40, 50, 0}},
      {FilterKind::InkOutlines, {"stroke_length", "dark", "light"}, {1, 0, 0}, {50, 50, 50}, {4, 20, 10}},
      {FilterKind::Glass, {"distortion", "smoothness", "scaling"}, {0, 1, 50}, {20, 15, 200}, {5, 3, 100}},
      {FilterKind::OceanRipple, {"ripple_size", "ripple_magnitude", "unused"}, {1, 0, 0}, {15, 20, 0}, {9, 9, 0}},
      {FilterKind::DiffuseGlow, {"graininess", "glow_amount", "clear_amount"}, {0, 0, 0}, {10, 20, 20}, {6, 10, 15}},
      {FilterKind::Stamp, {"light_dark_balance", "smoothness", "unused"}, {0, 1, 0}, {50, 50, 0}, {25, 5, 0}},
      {FilterKind::TornEdges, {"image_balance", "smoothness", "contrast"}, {0, 1, 1}, {50, 15, 25}, {25, 11, 17}},
      {FilterKind::Reticulation,
       {"density", "foreground_level", "background_level"},
       {0, 0, 0},
       {50, 50, 50},
       {12, 40, 5}},
      {FilterKind::NotePaper, {"image_balance", "graininess", "relief"}, {0, 0, 0}, {50, 20, 25}, {25, 10, 11}},
      {FilterKind::FilmGrain, {"grain", "highlight_area", "intensity"}, {0, 0, 0}, {20, 20, 10}, {4, 0, 10}},
      {FilterKind::DryBrush, {"brush_size", "brush_detail", "texture"}, {0, 0, 1}, {10, 10, 3}, {2, 8, 1}},
      {FilterKind::PlasticWrap, {"highlight_strength", "detail", "smoothness"}, {0, 1, 1}, {20, 15, 15}, {15, 9, 7}},
      {FilterKind::Watercolor, {"brush_detail", "shadow_intensity", "texture"}, {1, 0, 1}, {14, 10, 3}, {9, 1, 1}},
      {FilterKind::AccentedEdges,
       {"edge_width", "edge_brightness", "smoothness"},
       {1, 0, 1},
       {14, 50, 15},
       {2, 38, 5}},
      {FilterKind::DarkStrokes,
       {"balance", "black_intensity", "white_intensity"},
       {0, 0, 0},
       {10, 10, 10},
       {5, 6, 2}},
      {FilterKind::Spatter, {"spray_radius", "smoothness", "unused"}, {0, 1, 0}, {25, 15, 0}, {10, 5, 0}},
      {FilterKind::Crosshatch, {"stroke_length", "sharpness", "strength"}, {3, 0, 1}, {50, 20, 3}, {9, 6, 1}},
      {FilterKind::StainedGlass,
       {"cell_size", "border_thickness", "light_intensity"},
       {2, 1, 0},
       {50, 20, 10},
       {10, 4, 3}},
      {FilterKind::Craquelure,
       {"crack_spacing", "crack_depth", "crack_brightness"},
       {2, 0, 0},
       {100, 10, 10},
       {15, 6, 9}},
      {FilterKind::MosaicTiles, {"tile_size", "grout_width", "lighten_grout"}, {2, 1, 0}, {100, 15, 10}, {12, 3, 9}},
      {FilterKind::Patchwork, {"square_size", "relief", "unused"}, {0, 0, 0}, {10, 25, 0}, {4, 8, 0}},
      {FilterKind::Charcoal, {"thickness", "detail", "balance"}, {1, 0, 0}, {7, 5, 100}, {1, 5, 50}},
      {FilterKind::ChalkCharcoal, {"charcoal_area", "chalk_area", "pressure"}, {0, 0, 0}, {20, 20, 5}, {6, 6, 1}},
      {FilterKind::BasRelief, {"detail", "smoothness", "light"}, {1, 1, 0}, {15, 15, 7}, {13, 3, 0}},
      {FilterKind::Chrome, {"detail", "smoothness", "unused"}, {0, 0, 0}, {10, 10, 0}, {4, 7, 0}},
      {FilterKind::PaintDaubs, {"brush_size", "sharpness", "brush_type"}, {1, 0, 0}, {50, 40, 5}, {8, 7, 0}},
      {FilterKind::PaletteKnife, {"stroke_size", "stroke_detail", "softness"}, {1, 1, 0}, {50, 3, 10}, {25, 3, 0}},
      {FilterKind::Sponge, {"brush_size", "definition", "smoothness"}, {0, 0, 1}, {10, 25, 15}, {2, 12, 5}},
      {FilterKind::NeonGlow, {"glow_size", "glow_brightness", "unused"}, {-24, 0, 0}, {24, 50, 0}, {5, 15, 0}},
      {FilterKind::GraphicPen, {"stroke_length", "balance", "direction"}, {1, 0, 0}, {15, 100, 3}, {15, 50, 0}},
      {FilterKind::HalftonePattern, {"size", "contrast", "pattern"}, {1, 0, 0}, {12, 50, 2}, {1, 5, 0}},
      {FilterKind::Plaster, {"image_balance", "smoothness", "light"}, {0, 1, 0}, {50, 15, 7}, {20, 2, 4}},
      {FilterKind::WaterPaper, {"fiber_length", "brightness", "contrast"}, {3, 0, 0}, {50, 100, 100}, {15, 60, 80}},
      {FilterKind::ConteCrayon,
       {"foreground_level", "background_level", "unused"},
       {1, 1, 0},
       {15, 15, 0},
       {11, 7, 0}},
      {FilterKind::AngledStrokes,
       {"direction_balance", "stroke_length", "sharpness"},
       {0, 3, 0},
       {100, 50, 10},
       {50, 15, 3}},
      {FilterKind::SprayedStrokes,
       {"stroke_length", "spray_radius", "direction"},
       {0, 0, 0},
       {20, 25, 3},
       {12, 7, 0}},
      {FilterKind::SumiE, {"stroke_width", "stroke_pressure", "contrast"}, {3, 0, 0}, {15, 15, 40}, {10, 2, 16}},
      {FilterKind::ColoredPencil,
       {"pencil_width", "stroke_pressure", "paper_brightness"},
       {1, 0, 0},
       {24, 15, 50},
       {4, 8, 25}},
      {FilterKind::Fresco, {"brush_size", "brush_detail", "texture"}, {0, 0, 1}, {10, 10, 3}, {2, 8, 1}},
      {FilterKind::RoughPastels, {"stroke_length", "stroke_detail", "relief"}, {0, 1, 0}, {40, 20, 50}, {6, 4, 20}},
      {FilterKind::SmudgeStick,
       {"stroke_length", "highlight_area", "intensity"},
       {0, 0, 0},
       {10, 20, 10},
       {2, 0, 10}},
      {FilterKind::Underpainting, {"brush_size", "texture_coverage", "relief"}, {0, 0, 0}, {40, 40, 50}, {6, 16, 4}},
      {FilterKind::Texturizer, {"scaling", "relief", "texture"}, {50, 0, 0}, {200, 50, 3}, {100, 4, 2}},
  };
  for (const Spec &spec : kSpecs) {
    if (spec.kind != p.kind) {
      continue;
    }
    for (std::size_t i = 0; i < 3; ++i) {
      g.sliders[i] =
          has_field(args, spec.keys[i]) ? get_number_in(args, spec.keys[i], spec.lo[i], spec.hi[i]) : spec.def[i];
    }
  }
  const bool sketch =
      p.kind == FilterKind::Stamp || p.kind == FilterKind::TornEdges || p.kind == FilterKind::Charcoal ||
      p.kind == FilterKind::ChalkCharcoal || p.kind == FilterKind::BasRelief || p.kind == FilterKind::Reticulation ||
      p.kind == FilterKind::NotePaper || p.kind == FilterKind::GraphicPen || p.kind == FilterKind::HalftonePattern ||
      p.kind == FilterKind::Plaster || p.kind == FilterKind::ConteCrayon;
  if ((p.kind == FilterKind::DiffuseGlow || sketch) && has_field(args, "background")) {
    const Rgba8 bg = parse_color(args["background"], 3, "background");
    g.background = {bg[0], bg[1], bg[2]};
  }
  if (p.kind == FilterKind::NeonGlow) {
    const Rgba8 glow = has_field(args, "color") ? parse_color(args["color"], 3, "color") : Rgba8{37, 116, 255, 255};
    g.foreground = {glow[0], glow[1], glow[2]};
  }
  if (p.kind == FilterKind::ColoredPencil && has_field(args, "background")) {
    const Rgba8 bg = parse_color(args["background"], 3, "background");
    g.background = {bg[0], bg[1], bg[2]};
  }
  if ((sketch || p.kind == FilterKind::StainedGlass) && has_field(args, "foreground")) {
    const Rgba8 fg = parse_color(args["foreground"], 3, "foreground");
    g.foreground = {fg[0], fg[1], fg[2]};
  }
}

void parse_oil_paint(FilterParams &p, const Json &args, const ParseScope &) {
  OilPaintParams &o = p.args.emplace<OilPaintParams>();
  o.stylization = get_number_in(args, "stylization", 0.1, 10.0);
  o.cleanliness = get_number_in(args, "cleanliness", 0.0, 10.0);
  o.shine = get_number_in(args, "shine", 0.0, 10.0);
  o.angle = has_field(args, "angle") ? get_number_in(args, "angle", -180.0, 180.0) : -60.0;
}

void parse_hdr_toning(FilterParams &p, const Json &args, const ParseScope &) {
  HdrToningParams &h = p.args.emplace<HdrToningParams>();
  static const char *kKeys[7] = {"radius", "strength", "gamma", "exposure", "detail", "shadow", "highlight"};
  static double HdrToningParams::*const kFields[7] = {&HdrToningParams::radius,   &HdrToningParams::strength,
                                                      &HdrToningParams::gamma,    &HdrToningParams::exposure,
                                                      &HdrToningParams::detail,   &HdrToningParams::shadow,
                                                      &HdrToningParams::highlight};
  static const double kLo[7] = {1, 0.1, 0.1, -5, -100, -100, -100};
  static const double kHi[7] = {500, 4, 2, 5, 300, 100, 100};
  for (std::size_t i = 0; i < 7; ++i) {
    if (has_field(args, kKeys[i])) {
      h.*kFields[i] = get_number_in(args, kKeys[i], kLo[i], kHi[i]);
    }
  }
  h.vibrance = has_field(args, "vibrance") ? get_number_in(args, "vibrance", -100, 100) : 0.0;
  h.saturation = has_field(args, "saturation") ? get_number_in(args, "saturation", -100, 100) : 20.0;
}

const KindParse kKindParse[] = {
    {FilterKind::GaussianBlur, parse_gaussian},
    {FilterKind::HighPass, parse_gaussian},
    {FilterKind::UnsharpMask, parse_unsharp_mask},
    {FilterKind::BoxBlur, parse_box_blur},
    {FilterKind::MotionBlur, parse_motion_blur},
    {FilterKind::Blur, parse_nothing},
    {FilterKind::BlurMore, parse_nothing},
    {FilterKind::Average, parse_nothing},
    {FilterKind::SurfaceBlur, parse_surface_blur},
    {FilterKind::SmartBlur, parse_smart_blur},
    {FilterKind::TiltShift, parse_tilt_shift},
    {FilterKind::IrisBlur, parse_iris_blur},
    {FilterKind::FieldBlur, parse_field_blur},
    {FilterKind::LensBlur, parse_lens_blur},
    {FilterKind::RadialBlur, parse_radial_blur},
    {FilterKind::ShapeBlur, parse_shape_blur},
    {FilterKind::Sharpen, parse_nothing},
    {FilterKind::SharpenMore, parse_nothing},
    {FilterKind::SharpenEdges, parse_nothing},
    {FilterKind::SmartSharpen, parse_smart_sharpen},
    {FilterKind::AddNoise, parse_add_noise},
    {FilterKind::Despeckle, parse_nothing},
    {FilterKind::Median, parse_median},
    {FilterKind::DustScratches, parse_dust_scratches},
    {FilterKind::ReduceNoise, parse_reduce_noise},
    {FilterKind::Twirl, parse_distort},
    {FilterKind::Pinch, parse_distort},
    {FilterKind::Spherize, parse_distort},
    {FilterKind::Polar, parse_distort},
    {FilterKind::Ripple, parse_distort},
    {FilterKind::Wave, parse_distort},
    {FilterKind::ZigZag, parse_distort},
    {FilterKind::Shear, parse_shear},
    {FilterKind::Displace, parse_displace},
    {FilterKind::LensCorrection, parse_lens_correction},
    {FilterKind::Offset, parse_offset},
    {FilterKind::Emboss, parse_emboss},
    {FilterKind::FindEdges, parse_nothing},
    {FilterKind::Solarize, parse_nothing},
    {FilterKind::Diffuse, parse_nothing},
    {FilterKind::Wind, parse_wind},
    {FilterKind::TraceContour, parse_trace_contour},
    {FilterKind::Tiles, parse_tiles},
    {FilterKind::Extrude, parse_extrude},
    {FilterKind::Mosaic, parse_mosaic},
    {FilterKind::Crystallize, parse_crystallize},
    {FilterKind::Pointillize, parse_crystallize},
    {FilterKind::Facet, parse_nothing},
    {FilterKind::Fragment, parse_nothing},
    {FilterKind::Mezzotint, parse_mezzotint},
    {FilterKind::ColorHalftone, parse_color_halftone},
    {FilterKind::Clouds, parse_clouds},
    {FilterKind::DifferenceClouds, parse_clouds},
    {FilterKind::Fibers, parse_fibers},
    {FilterKind::LensFlare, parse_lens_flare},
    {FilterKind::LightingEffects, parse_lighting},
    {FilterKind::Tree, parse_tree},
    {FilterKind::PictureFrame, parse_picture_frame},
    {FilterKind::Flame, parse_flame},
    {FilterKind::Cutout, parse_gallery},
    {FilterKind::PosterEdges, parse_gallery},
    {FilterKind::GlowingEdges, parse_gallery},
    {FilterKind::Photocopy, parse_gallery},
    {FilterKind::Grain, parse_gallery},
    {FilterKind::InkOutlines, parse_gallery},
    {FilterKind::Glass, parse_gallery},
    {FilterKind::OceanRipple, parse_gallery},
    {FilterKind::DiffuseGlow, parse_gallery},
    {FilterKind::Stamp, parse_gallery},
    {FilterKind::TornEdges, parse_gallery},
    {FilterKind::Reticulation, parse_gallery},
    {FilterKind::NotePaper, parse_gallery},
    {FilterKind::FilmGrain, parse_gallery},
    {FilterKind::DryBrush, parse_gallery},
    {FilterKind::PlasticWrap, parse_gallery},
    {FilterKind::Watercolor, parse_gallery},
    {FilterKind::AccentedEdges, parse_gallery},
    {FilterKind::DarkStrokes, parse_gallery},
    {FilterKind::Spatter, parse_gallery},
    {FilterKind::Crosshatch, parse_gallery},
    {FilterKind::StainedGlass, parse_gallery},
    {FilterKind::Craquelure, parse_gallery},
    {FilterKind::MosaicTiles, parse_gallery},
    {FilterKind::Patchwork, parse_gallery},
    {FilterKind::Charcoal, parse_gallery},
    {FilterKind::ChalkCharcoal, parse_gallery},
    {FilterKind::BasRelief, parse_gallery},
    {FilterKind::Chrome, parse_gallery},
    {FilterKind::PaintDaubs, parse_gallery},
    {FilterKind::PaletteKnife, parse_gallery},
    {FilterKind::Sponge, parse_gallery},
    {FilterKind::NeonGlow, parse_gallery},
    {FilterKind::GraphicPen, parse_gallery},
    {FilterKind::HalftonePattern, parse_gallery},
    {FilterKind::Plaster, parse_gallery},
    {FilterKind::WaterPaper, parse_gallery},
    {FilterKind::ConteCrayon, parse_gallery},
    {FilterKind::AngledStrokes, parse_gallery},
    {FilterKind::SprayedStrokes, parse_gallery},
    {FilterKind::SumiE, parse_gallery},
    {FilterKind::ColoredPencil, parse_gallery},
    {FilterKind::Fresco, parse_gallery},
    {FilterKind::RoughPastels, parse_gallery},
    {FilterKind::SmudgeStick, parse_gallery},
    {FilterKind::Underpainting, parse_gallery},
    {FilterKind::Texturizer, parse_gallery},
    {FilterKind::OilPaint, parse_oil_paint},
    {FilterKind::HdrToning, parse_hdr_toning},
};

void parse_legacy(FilterParams &p, const Json &args, const ParseScope &) {
  if (p.kind == FilterKind::CameraRaw) {
    static const char *const kNames[11] = {"temperature", "tint",   "exposure", "contrast", "highlights", "shadows",
                                           "whites",      "blacks", "clarity",  "vibrance", "saturation"};
    for (int i = 0; i < 11; ++i) {
      const double lo = i == 2 ? -5.0 : -100.0;
      const double hi = i == 2 ? 5.0 : 100.0;
      p.raw[static_cast<std::size_t>(i)] = has_field(args, kNames[i]) ? get_number_in(args, kNames[i], lo, hi) : 0.0;
    }
  }
  if (p.kind == FilterKind::ShadowsHighlights) {
    p.shadow_amount = get_number_in(args, "shadows_amount", 0.0, 100.0) / 100.0;
    p.shadow_tone = get_number_in(args, "shadows_tone", 0.0, 100.0) / 100.0;
    p.shadow_radius = get_number_in(args, "shadows_radius", 0.0, 250.0);
    p.highlight_amount = get_number_in(args, "highlights_amount", 0.0, 100.0) / 100.0;
    p.highlight_tone = get_number_in(args, "highlights_tone", 0.0, 100.0) / 100.0;
    p.highlight_radius = get_number_in(args, "highlights_radius", 0.0, 250.0);
  }
  if (p.kind == FilterKind::ColorLookup) {
    p.lut_size = static_cast<int>(get_int_in(args, "size", 2, 65));
    const Json &table = require_field(args, "table");
    const std::size_t count = static_cast<std::size_t>(p.lut_size) * p.lut_size * p.lut_size * 3;
    if (!table.is_array() || table.size() != count) {
      fail(StatusCode::InvalidArgument,
           "table must hold size^3 [r, g, b] triples (" + std::to_string(count) + " numbers)");
    }
    p.lut.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
      if (!table[i].is_number()) {
        fail(StatusCode::InvalidArgument, "table values must be numbers");
      }
      p.lut[i] = std::clamp(table[i].get<float>(), 0.0f, 1.0f);
    }
    for (const char *key : {"domain_min", "domain_max"}) {
      if (has_field(args, key)) {
        const Json &d = args[key];
        if (!d.is_array() || d.size() != 3 || !d[0].is_number() || !d[1].is_number() || !d[2].is_number()) {
          fail(StatusCode::InvalidArgument, std::string(key) + " must be [r, g, b]");
        }
        const std::size_t at = std::string(key) == "domain_min" ? 0 : 3;
        for (std::size_t c = 0; c < 3; ++c) {
          p.lut_domain[at + c] = d[c].get<float>();
        }
      }
    }
    for (std::size_t c = 0; c < 3; ++c) {
      if (!(p.lut_domain[c + 3] > p.lut_domain[c])) {
        fail(StatusCode::InvalidArgument, "domain_max must be greater than domain_min");
      }
    }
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
    static const NameEntry<double> kModes[] = {{"hsb", 0.0}, {"hsl", 1.0}};
    p.angle = get_enum_or(args, "mode", kModes, 0.0);
  }
  if (p.kind == FilterKind::DeInterlace) {
    const std::string eliminate = get_string_or(args, "eliminate", "odd");
    const std::string create = get_string_or(args, "create", "interpolation");
    if ((eliminate != "odd" && eliminate != "even") || (create != "duplication" && create != "interpolation")) {
      fail(StatusCode::InvalidArgument, "eliminate must be odd or even and create duplication or interpolation");
    }
    p.odd_field = eliminate == "odd";
    p.interpolate = create == "interpolation";
  }
  if (p.kind == FilterKind::Mosaic || p.kind == FilterKind::Solarize || p.kind == FilterKind::Crystallize ||
      p.kind == FilterKind::Pointillize || p.kind == FilterKind::Blur || p.kind == FilterKind::BlurMore ||
      p.kind == FilterKind::Sharpen || p.kind == FilterKind::SharpenMore || p.kind == FilterKind::Average ||
      p.kind == FilterKind::Median || p.kind == FilterKind::Diffuse || p.kind == FilterKind::Wind ||
      p.kind == FilterKind::Offset || p.kind == FilterKind::DustScratches || p.kind == FilterKind::TraceContour ||
      p.kind == FilterKind::Tiles || p.kind == FilterKind::Custom || p.kind == FilterKind::Despeckle ||
      p.kind == FilterKind::HsbHsl || p.kind == FilterKind::SurfaceBlur || p.kind == FilterKind::ShadowsHighlights ||
      p.kind == FilterKind::LensFlare || p.kind == FilterKind::TiltShift || p.kind == FilterKind::IrisBlur ||
      p.kind == FilterKind::FieldBlur || p.kind == FilterKind::CameraRaw || p.kind == FilterKind::SmartSharpen ||
      p.kind == FilterKind::ReduceNoise || p.kind == FilterKind::ColorHalftone || p.kind == FilterKind::OilPaint ||
      p.kind == FilterKind::HdrToning || p.kind == FilterKind::LensCorrection || p.kind == FilterKind::Cutout ||
      p.kind == FilterKind::PosterEdges || p.kind == FilterKind::GlowingEdges || p.kind == FilterKind::Photocopy ||
      p.kind == FilterKind::Grain || p.kind == FilterKind::InkOutlines || p.kind == FilterKind::RadialBlur ||
      p.kind == FilterKind::LensBlur || p.kind == FilterKind::Facet || p.kind == FilterKind::Fragment ||
      p.kind == FilterKind::Mezzotint || p.kind == FilterKind::SmartBlur || p.kind == FilterKind::Glass ||
      p.kind == FilterKind::OceanRipple || p.kind == FilterKind::DiffuseGlow || p.kind == FilterKind::ColorLookup ||
      p.kind == FilterKind::Stamp || p.kind == FilterKind::TornEdges || p.kind == FilterKind::Reticulation ||
      p.kind == FilterKind::NotePaper || p.kind == FilterKind::FilmGrain || p.kind == FilterKind::DryBrush ||
      p.kind == FilterKind::PlasticWrap || p.kind == FilterKind::Watercolor || p.kind == FilterKind::AccentedEdges ||
      p.kind == FilterKind::DarkStrokes || p.kind == FilterKind::Spatter || p.kind == FilterKind::Crosshatch ||
      p.kind == FilterKind::StainedGlass || p.kind == FilterKind::Craquelure || p.kind == FilterKind::MosaicTiles ||
      p.kind == FilterKind::Patchwork || p.kind == FilterKind::Charcoal || p.kind == FilterKind::ChalkCharcoal ||
      p.kind == FilterKind::BasRelief || p.kind == FilterKind::Chrome || p.kind == FilterKind::PaintDaubs ||
      p.kind == FilterKind::PaletteKnife || p.kind == FilterKind::Sponge || p.kind == FilterKind::NeonGlow ||
      p.kind == FilterKind::GraphicPen || p.kind == FilterKind::HalftonePattern || p.kind == FilterKind::Plaster ||
      p.kind == FilterKind::WaterPaper || p.kind == FilterKind::ConteCrayon || p.kind == FilterKind::AngledStrokes ||
      p.kind == FilterKind::SprayedStrokes || p.kind == FilterKind::SumiE || p.kind == FilterKind::ColoredPencil ||
      p.kind == FilterKind::Fresco || p.kind == FilterKind::RoughPastels || p.kind == FilterKind::SmudgeStick ||
      p.kind == FilterKind::Underpainting || p.kind == FilterKind::Texturizer || p.kind == FilterKind::SharpenEdges ||
      p.kind == FilterKind::DeInterlace || p.kind == FilterKind::NtscColors || p.kind == FilterKind::Shear ||
      p.kind == FilterKind::LightingEffects || p.kind == FilterKind::Displace || p.kind == FilterKind::ShapeBlur ||
      p.kind == FilterKind::Extrude || p.kind == FilterKind::Tree || p.kind == FilterKind::PictureFrame ||
      p.kind == FilterKind::Flame) {
  } else if (p.kind == FilterKind::FindEdges) {
  } else if (p.kind == FilterKind::Minimum || p.kind == FilterKind::Maximum) {
    p.radius = static_cast<double>(get_int_in(args, "radius", 1, 500));
  } else {
    p.radius = get_number_in(args, "radius", 0.1, kMaxFilterRadius);
  }
}

}

FilterParams parse_filter(const Json &args, const IRect &canvas, const Mask *selection) {
  FilterParams p;
  p.kind = get_enum(args, "kind", kFilterKindNames);
  const ParseScope scope{canvas, selection};
  for (const KindParse &entry : kKindParse) {
    if (entry.kind == p.kind) {
      entry.parse(p, args, scope);
      return p;
    }
  }
  parse_legacy(p, args, scope);
  return p;
}

const std::vector<const char *> &filter_arg_keys() {
  static const std::vector<const char *> kKeys = {"accent", "ambience", "amount", "amplitude", "angle", "background",
      "background_level", "balance", "black_intensity", "blacks", "blades", "blue_yellow", "blur", "border_thickness",
      "brightness", "brush_detail", "brush_size", "brush_type", "cell", "cell_size", "center_x", "center_y",
      "chalk_area", "channel", "channel1", "channel2", "channel3", "channel4", "channel_id", "charcoal_area", "clarity",
      "cleanliness", "clear_amount", "color", "colorize", "contrast", "count", "crack_brightness", "crack_depth",
      "crack_spacing", "create", "curvature", "dark", "darkness", "definition", "density", "depth", "depth_mode",
      "detail", "direction", "direction_balance", "distance", "distortion", "distribution", "domain_max", "domain_min",
      "edge", "edge_brightness", "edge_width", "eliminate", "exposure", "fiber_length", "fidelity", "focal", "focus",
      "foreground", "foreground_level", "gamma", "gloss", "glow_amount", "glow_brightness", "glow_size", "grain",
      "graininess", "grout_width", "height", "highlight", "highlight_area", "highlight_strength", "highlights",
      "highlights_amount", "highlights_radius", "highlights_tone", "horizontal", "hotspot", "image_balance",
      "intensity", "interval", "invert", "kernel", "kind", "leaf_size", "leaves", "length", "lens", "level", "levels",
      "light", "light_dark_balance", "light_intensity", "lighten_grout", "map", "map_id", "margin", "mask_incomplete",
      "max_offset", "metallic", "method", "midpoint", "mode", "monochromatic", "noise", "offset", "paper_brightness",
      "pattern", "pencil_width", "pins", "points", "posterization", "preserve", "pressure", "quality", "radius",
      "red_cyan", "reduce_noise", "relief", "remove", "ridges", "ripple_magnitude", "ripple_size", "rotation", "rx",
      "ry", "saturation", "scale", "scaling", "seed", "shadow", "shadow_intensity", "shadows", "shadows_amount",
      "shadows_radius", "shadows_tone", "shape", "sharpen", "sharpness", "shine", "simplicity", "size", "smoothness",
      "softness", "solid", "spray_radius", "square_size", "strength", "stroke_detail", "stroke_length",
      "stroke_pressure", "stroke_size", "stroke_width", "style", "stylization", "subpaths", "table", "temperature",
      "texture", "texture_coverage", "thickness", "threshold", "tile_size", "tint", "transition", "tree", "turbulence",
      "type", "ui", "undefined", "variance", "vertical", "vibrance", "vignette", "wavelength", "white_intensity",
      "whites", "width", "x", "y"};
  return kKeys;
}

}
