#include "op_context_internal.hpp"

#include "editor/document/args/adjust_args.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/args/filter_args.hpp"
#include "editor/document/args/gradient_args.hpp"
#include "editor/operators/adjust/adjust.hpp"
#include "editor/operators/adjust/match_color.hpp"
#include "editor/operators/composite/composite.hpp"
#include "editor/operators/composite/plane.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/filter/filter.hpp"
#include "editor/operators/geometry/liquify.hpp"
#include "editor/operators/paint/brush.hpp"
#include "editor/operators/paint/content_aware.hpp"
#include "editor/operators/paint/erase.hpp"
#include "editor/operators/paint/flood.hpp"
#include "editor/operators/paint/gradient.hpp"
#include "editor/operators/paint/move_pixels.hpp"
#include "editor/operators/paint/retouch.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/mask_lut.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/operators/selection/selection_modify.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace editor {

namespace ops {

namespace {

constexpr NameEntry<ToneRange> kToneRanges[] = {
    {"shadows", ToneRange::Shadows}, {"midtones", ToneRange::Midtones}, {"highlights", ToneRange::Highlights}};

constexpr NameEntry<ToneTool> kSpongeModes[] = {{"saturate", ToneTool::Saturate}, {"desaturate", ToneTool::Desaturate}};

constexpr NameEntry<bool> kTextureModes[] = {{"multiply", false}, {"subtract", true}};

constexpr NameEntry<bool> kContentAwareOutputs[] = {{"current", false}, {"new_layer", true}};

enum class PatchMode : std::uint8_t { Source, Destination, ContentAware };

constexpr NameEntry<PatchMode> kPatchModes[] = {
    {"source", PatchMode::Source}, {"destination", PatchMode::Destination}, {"content_aware", PatchMode::ContentAware}};

constexpr NameEntry<int> kRotationAdaptations[] = {
    {"none", 0}, {"low", 15}, {"medium", 45}, {"high", 90}, {"full", 180}};

enum class ColorAdaptation : std::uint8_t { None, Default, High, VeryHigh };

constexpr NameEntry<ColorAdaptation> kColorAdaptations[] = {{"none", ColorAdaptation::None},
                                                            {"default", ColorAdaptation::Default},
                                                            {"high", ColorAdaptation::High},
                                                            {"very_high", ColorAdaptation::VeryHigh}};

enum class Matting : std::uint8_t { Defringe, RemoveBlack, RemoveWhite };

constexpr NameEntry<Matting> kMattingModes[] = {
    {"defringe", Matting::Defringe}, {"remove_black", Matting::RemoveBlack}, {"remove_white", Matting::RemoveWhite}};


bool parse_clip(const Json &args, const IRect &canvas, IRect &out) {
  if (!has_field(args, "clip")) {
    return false;
  }
  const Json &clip = args["clip"];
  if (!clip.is_object()) {
    fail(StatusCode::InvalidArgument, "clip must be an object or null");
  }
  double x = get_number(clip, "x");
  double y = get_number(clip, "y");
  double w = get_number(clip, "w");
  double h = get_number(clip, "h");
  if (w < 0.0 || h < 0.0) {
    fail(StatusCode::InvalidArgument, "clip: w and h must be >= 0");
  }
  double lim = static_cast<double>(kMaxCanvas) * 4.0;
  auto edge = [&](double v) { return std::clamp(std::ceil(v - 0.5), -lim, lim); };
  double x0 = edge(x);
  double y0 = edge(y);
  double x1 = edge(x + w);
  double y1 = edge(y + h);
  out = clip_rect64(static_cast<std::int64_t>(x0), static_cast<std::int64_t>(y0), static_cast<std::int64_t>(x1 - x0),
                    static_cast<std::int64_t>(y1 - y0), canvas);
  return true;
}

StrokeParams parse_stroke(const Json &args, const IRect &canvas) {
  StrokeParams p;
  std::string tool = get_string(args, "tool");
  if (tool == "eraser") {
    p.eraser = true;
  } else if (tool == "clone" || tool == "heal") {
    const Json &source = require_object(args, "source");
    p.clone = true;
    p.heal = tool == "heal";
    p.clone_dx = static_cast<int>(get_int_in(source, "dx", -kMaxCanvas, kMaxCanvas));
    p.clone_dy = static_cast<int>(get_int_in(source, "dy", -kMaxCanvas, kMaxCanvas));
    if (has_field(source, "transform")) {
      const Json &m = source["transform"];
      if (!m.is_array() || m.size() != 6) {
        fail(StatusCode::InvalidArgument, "source.transform must be [a, b, c, d, tx, ty] (destination to source)");
      }
      for (std::size_t i = 0; i < 6; ++i) {
        const double v = as_number(m[i], "source.transform");
        if (!std::isfinite(v) || std::fabs(v) > 1.0e6) {
          fail(StatusCode::InvalidArgument, "source.transform values must be finite");
        }
        p.clone_m[i] = static_cast<float>(v);
      }
      const double det = static_cast<double>(p.clone_m[0]) * p.clone_m[3] - static_cast<double>(p.clone_m[1]) * p.clone_m[2];
      if (std::fabs(det) < 1.0e-4) {
        fail(StatusCode::InvalidArgument, "source.transform must be invertible");
      }
      p.clone_xf = true;
    }
  } else if (tool == "spot_heal") {
    p.clone = true;
    p.heal = true;
    p.spot = true;
    static const NameEntry<SpotType> kSpotTypes[] = {{"proximity", SpotType::Proximity},
                                                     {"texture", SpotType::Texture},
                                                     {"content_aware", SpotType::ContentAware}};
    p.spot_type = get_enum_or(args, "type", kSpotTypes, SpotType::Proximity);
  } else if (tool == "dodge" || tool == "burn") {
    p.tone = tool == "dodge" ? ToneTool::Dodge : ToneTool::Burn;
    p.range = name_to_enum(get_string_or(args, "range", "midtones"), kToneRanges, "range", true);
  } else if (tool == "sponge") {
    p.tone = name_to_enum(get_string_or(args, "mode", "desaturate"), kSpongeModes, "mode", true);
  } else if (tool == "history") {
    p.clone = true;
  } else if (tool == "smudge") {
    p.smudge = true;
    p.finger = get_bool_or(args, "finger", false);
    p.mixer_load = static_cast<float>(get_unit(args, "load", 1.0, false));
  } else if (tool == "blur" || tool == "sharpen") {
    p.focus = tool == "blur" ? FocusTool::Blur : FocusTool::Sharpen;
    p.protect_detail = p.focus == FocusTool::Sharpen && get_bool_or(args, "protect_detail", false);
  } else if (tool == "pattern") {
    p.clone = true;
  } else if (tool == "pencil") {
    p.aliased = true;
  } else if (tool == "color_replace") {
    p.replace = true;
    static const NameEntry<ReplaceMode> kModes[] = {{"hue", ReplaceMode::Hue},
                                                    {"saturation", ReplaceMode::Saturation},
                                                    {"color", ReplaceMode::Color},
                                                    {"luminosity", ReplaceMode::Luminosity}};
    p.replace_mode = get_enum_or(args, "mode", kModes, ReplaceMode::Color);
    static const NameEntry<ReplaceSampling> kSampling[] = {{"continuous", ReplaceSampling::Continuous},
                                                           {"once", ReplaceSampling::Once},
                                                           {"swatch", ReplaceSampling::Swatch}};
    p.sampling = get_enum_or(args, "sampling", kSampling, ReplaceSampling::Continuous);
    if (p.sampling == ReplaceSampling::Swatch) {
      Rgba8 s = parse_color(require_field(args, "sample"), 3, "sample");
      p.sample = {{s[0], s[1], s[2]}};
    }
    p.contiguous = get_string_or(args, "limits", "contiguous") != "discontiguous";
    p.tolerance =
        static_cast<float>(has_field(args, "tolerance") ? get_number_in(args, "tolerance", 0, 100) : 30) / 100.0f;
  } else if (tool != "brush") {
    fail(StatusCode::InvalidArgument,
         "tool must be \"brush\", \"pencil\", \"eraser\", \"clone\", \"heal\", \"spot_heal\", "
         "\"dodge\", \"burn\", \"sponge\", \"blur\", \"sharpen\", \"smudge\", \"color_replace\", \"pattern\" or "
         "\"history\"");
  }
  if ((!p.eraser && !p.clone && p.tone == ToneTool::None && p.focus == FocusTool::None && !p.smudge) || p.finger ||
      has_field(args, "color")) {
    Rgba8 color = parse_color(require_field(args, "color"), 3, "color");
    p.color = {{color[0], color[1], color[2]}};
  }
  double size = get_number(args, "size");
  if (size <= 0.0 || size > 65536.0) {
    fail(StatusCode::InvalidArgument, "size must be in (0, 65536]");
  }
  p.size = static_cast<float>(size);
  p.hardness = static_cast<float>(get_unit(args, "hardness", 1.0, false));
  if (has_field(args, "angle")) {
    p.angle = static_cast<float>(get_number_in(args, "angle", -360.0, 360.0));
  }
  if (has_field(args, "roundness")) {
    p.roundness = static_cast<float>(get_number_in(args, "roundness", 0.01, 1.0));
  }
  p.opacity = static_cast<float>(get_unit(args, "opacity", 1.0, false));
  p.flow = static_cast<float>(get_unit(args, "flow", 1.0, false));
  p.has_clip = parse_clip(args, canvas, p.clip);
  const Json &dabs = require_field(args, "dabs");
  if (!dabs.is_array() || dabs.size() % 2 != 0) {
    fail(StatusCode::InvalidArgument, "dabs must be a flat array [x0, y0, x1, y1, ...]");
  }
  p.dabs.resize(dabs.size());
  for (std::size_t i = 0; i < dabs.size(); ++i) {
    const Json &v = dabs[i];
    if (!v.is_number()) {
      fail(StatusCode::InvalidArgument, "dabs must contain numbers");
    }
    double d = v.get<double>();
    if (!std::isfinite(d) || std::fabs(d) > 1.0e7) {
      fail(StatusCode::InvalidArgument, "dab coordinates must be finite and within +-1e7");
    }
    p.dabs[i] = static_cast<float>(d);
  }
  if (has_field(args, "dab_shapes")) {
    const Json &shapes = args.at("dab_shapes");
    if (!shapes.is_array() || shapes.size() != dabs.size() * 2) {
      fail(StatusCode::InvalidArgument, "dab_shapes must hold 4 numbers per dab [size, flow, angle, roundness, ...]");
    }
    static const double lo[4] = {0.01, 0.0, -360.0, 0.01};
    static const double hi[4] = {1.0, 1.0, 360.0, 1.0};
    p.shapes.resize(shapes.size());
    for (std::size_t i = 0; i < shapes.size(); ++i) {
      const Json &v = shapes[i];
      const double d = v.is_number() ? v.get<double>() : -1.0e9;
      const double m = i % 4 == 3 ? std::fabs(d) : d;
      if (!(m >= lo[i % 4] && m <= hi[i % 4])) {
        fail(StatusCode::InvalidArgument,
             "dab_shapes: size in 0.01..1, flow in 0..1, angle in -360..360, roundness in 0.01..1 or -1..-0.01 (mirrored)");
      }
      p.shapes[i] = static_cast<float>(d);
    }
  }
  if (has_field(args, "blend")) {
    const std::string name = get_string_or(args, "blend", "normal");
    if (name == "behind") {
      p.behind = true;
    } else if (name == "clear") {
      p.clear = true;
    } else if (!parse_blend_mode(name, p.blend)) {
      fail(StatusCode::InvalidArgument, "blend must be a layer blend mode, \"behind\" or \"clear\"");
    }
  }
  if (has_field(args, "dab_colors")) {
    const Json &colors = args.at("dab_colors");
    if (!colors.is_array() || colors.size() != dabs.size() / 2 * 3) {
      fail(StatusCode::InvalidArgument, "dab_colors must hold 3 numbers (0..255) per dab");
    }
    p.dab_colors.resize(colors.size());
    for (std::size_t i = 0; i < colors.size(); ++i) {
      const double v = colors[i].is_number() ? colors[i].get<double>() : -1.0;
      if (!(v >= 0.0 && v <= 255.0)) {
        fail(StatusCode::InvalidArgument, "dab_colors must hold 3 numbers (0..255) per dab");
      }
      p.dab_colors[i] = static_cast<float>(v / 255.0);
    }
  }
  if (has_field(args, "dab_opacity")) {
    const Json &opacity = args.at("dab_opacity");
    if (!opacity.is_array() || opacity.size() * 2 != dabs.size()) {
      fail(StatusCode::InvalidArgument, "dab_opacity must hold 1 number per dab");
    }
    p.opacities.resize(opacity.size());
    for (std::size_t i = 0; i < opacity.size(); ++i) {
      const Json &v = opacity[i];
      const double d = v.is_number() ? v.get<double>() : -1.0;
      if (!(d >= 0.0 && d <= 1.0)) {
        fail(StatusCode::InvalidArgument, "dab_opacity values must be in 0..1");
      }
      p.opacities[i] = static_cast<float>(d);
    }
  }
  return p;
}

namespace {

IRect spot_heal_all_layers(OpContext &c, std::size_t idx, const StrokeParams &params) {
  const IRect canvas = canvas_of(c.state);
  IRect box;
  std::vector<std::uint8_t> foot = stroke_footprint(params, canvas, selection_of(c.state), box);
  if (box.empty() || std::all_of(foot.begin(), foot.end(), [](std::uint8_t v) { return v == 0; })) {
    return {};
  }
  const int margin = std::max(64, static_cast<int>(std::ceil(params.size * 3.0f))) + 8;
  const IRect area = intersect(expand(box, margin), canvas);
  Raster merged(c.state.width, c.state.height);
  std::vector<std::uint8_t> pixels(static_cast<std::size_t>(area.w) * static_cast<std::size_t>(area.h) * 4);
  composite_region(composite_layers(c.state), area, pixels.data(), static_cast<std::size_t>(area.w) * 4, c.pool);
  write_pixels(merged, area.x, area.y, pixels.data(), area.w, area.h, static_cast<std::size_t>(area.w) * 4, c.pool);
  apply_stroke(merged, params, c.pool, selection_of(c.state));
  MaskPtr hole =
      mask_from_bytes(c.state.width, c.state.height, 0, box, foot.data(), static_cast<std::size_t>(box.w), c.pool);
  return with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    return merge_onto(c.state.layers[idx].raster, merged, 1.0f, BlendMode::Normal, c.pool, hole.get(), 0);
  });
}

}

void op_stroke_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  AlphaChannel *alpha = alpha_target(c, args);
  bool on_mask = !alpha && mask_channel(args);
  StrokeParams params = parse_stroke(args, canvas_of(c.state));
  if (has_field(args, "tip")) {
    const Json &tip = args.at("tip");
    if (!tip.is_object()) {
      fail(StatusCode::InvalidArgument, "tip must be {w, h, binary_index}");
    }
    params.tip_w = static_cast<int>(get_int_in(tip, "w", 1, 2500));
    params.tip_h = static_cast<int>(get_int_in(tip, "h", 1, 2500));
    const BinarySlice &bytes = request_binary(c, tip, "tip binary_index");
    const std::size_t offset = static_cast<std::size_t>(get_int_or(tip, "offset", 0));
    const std::size_t need = static_cast<std::size_t>(params.tip_w) * static_cast<std::size_t>(params.tip_h);
    if (offset > bytes.size || bytes.size - offset < need) {
      fail(StatusCode::InvalidArgument, "tip binary must hold w * h coverage bytes after offset");
    }
    params.tip.assign(bytes.data + offset, bytes.data + offset + need);
  }
  params.noise = get_bool_or(args, "noise", false);
  params.wet_edges = get_bool_or(args, "wet_edges", false);
  if (has_field(args, "dual")) {
    const Json &dual = args.at("dual");
    if (!dual.is_object()) {
      fail(StatusCode::InvalidArgument, "dual must be {size, hardness, mode, dabs, tip?}");
    }
    params.has_dual = true;
    params.dual.size = static_cast<float>(get_number_in(dual, "size", 1.0, 65536.0));
    params.dual.hardness = static_cast<float>(get_unit(dual, "hardness", 1.0, false));
    const std::string mode = get_string_or(dual, "mode", "multiply");
    static const std::pair<const char *, DualMode> modes[] = {
        {"multiply", DualMode::Multiply},      {"darken", DualMode::Darken},
        {"overlay", DualMode::Overlay},        {"color_dodge", DualMode::ColorDodge},
        {"color_burn", DualMode::ColorBurn},   {"linear_burn", DualMode::LinearBurn}};
    bool known = false;
    for (const auto &m : modes) {
      if (mode == m.first) {
        params.dual.mode = m.second;
        known = true;
      }
    }
    if (!known) {
      fail(StatusCode::InvalidArgument, "dual mode must be multiply, darken, overlay, color_dodge, color_burn or linear_burn");
    }
    const Json &dabs = require_field(dual, "dabs");
    if (!dabs.is_array() || dabs.size() % 2 != 0) {
      fail(StatusCode::InvalidArgument, "dual dabs must be a flat array [x0, y0, x1, y1, ...]");
    }
    params.dual.dabs.resize(dabs.size());
    for (std::size_t i = 0; i < dabs.size(); ++i) {
      const double d = dabs[i].is_number() ? dabs[i].get<double>() : std::nan("");
      if (!std::isfinite(d) || std::fabs(d) > 1.0e7) {
        fail(StatusCode::InvalidArgument, "dual dab coordinates must be finite and within +-1e7");
      }
      params.dual.dabs[i] = static_cast<float>(d);
    }
    if (has_field(dual, "tip")) {
      const Json &tip = dual.at("tip");
      if (!tip.is_object()) {
        fail(StatusCode::InvalidArgument, "dual tip must be {w, h, binary_index, offset}");
      }
      params.dual.tip_w = static_cast<int>(get_int_in(tip, "w", 1, 2500));
      params.dual.tip_h = static_cast<int>(get_int_in(tip, "h", 1, 2500));
      const BinarySlice &bytes = request_binary(c, tip, "dual tip binary_index");
      const std::size_t offset = static_cast<std::size_t>(get_int_or(tip, "offset", 0));
      const std::size_t need = static_cast<std::size_t>(params.dual.tip_w) * static_cast<std::size_t>(params.dual.tip_h);
      if (offset > bytes.size || bytes.size - offset < need) {
        fail(StatusCode::InvalidArgument, "dual tip binary must hold w * h coverage bytes after offset");
      }
      params.dual.tip.assign(bytes.data + offset, bytes.data + offset + need);
    }
  }
  if (has_field(args, "texture")) {
    const Json &tex = args.at("texture");
    if (!tex.is_object()) {
      fail(StatusCode::InvalidArgument, "texture must be {w, h, binary_index, offset, scale, depth, mode}");
    }
    params.tex_w = static_cast<int>(get_int_in(tex, "w", 1, 4096));
    params.tex_h = static_cast<int>(get_int_in(tex, "h", 1, 4096));
    const BinarySlice &bytes = request_binary(c, tex, "texture binary_index");
    const std::size_t offset = static_cast<std::size_t>(get_int_or(tex, "offset", 0));
    const std::size_t need = static_cast<std::size_t>(params.tex_w) * static_cast<std::size_t>(params.tex_h);
    if (offset > bytes.size || bytes.size - offset < need) {
      fail(StatusCode::InvalidArgument, "texture binary must hold w * h bytes after offset");
    }
    params.texture.assign(bytes.data + offset, bytes.data + offset + need);
    const double scale = get_number(tex, "scale");
    const double depth = get_number(tex, "depth");
    if (!(scale >= 0.01 && scale <= 10.0) || !(depth >= 0.0 && depth <= 1.0)) {
      fail(StatusCode::InvalidArgument, "texture scale must be in [0.01, 10] and depth in [0, 1]");
    }
    params.tex_scale = static_cast<float>(scale);
    params.tex_depth = static_cast<float>(depth);
    params.tex_subtract = name_to_enum(get_string_or(tex, "mode", "multiply"), kTextureModes, "texture mode", true);
    params.tex_each = get_bool_or(tex, "each_tip", true);
  }
  Layer &layer = c.state.layers[idx];
  Raster pattern;
  if (get_string(args, "tool") == "pattern") {
    const int w = static_cast<int>(get_int_in(args, "w", 1, 4096));
    const int h = static_cast<int>(get_int_in(args, "h", 1, 4096));
    const BinarySlice &tile = request_binary(c, args);
    if (tile.size != static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4) {
      fail(StatusCode::InvalidArgument, "binary must hold w * h * 4 bytes");
    }
    int ox = 0;
    int oy = 0;
    if (!get_bool_or(args, "aligned", true) && params.dabs.size() >= 2) {
      ox = static_cast<int>(std::floor(params.dabs[0]));
      oy = static_cast<int>(std::floor(params.dabs[1]));
    }
    const int sx = ((ox % w) + w) % w;
    const int sy = ((oy % h) + h) % h;
    std::vector<std::uint8_t> rolled(tile.size);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const int fx = ((x - sx) % w + w) % w;
        const int fy = ((y - sy) % h + h) % h;
        std::memcpy(rolled.data() +
                        (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4,
                    tile.data +
                        (static_cast<std::size_t>(fy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(fx)) * 4,
                    4);
      }
    }
    pattern = tile_pattern(rolled.data(), w, h, c.state.width, c.state.height,
                           stroke_bounds(params, canvas_of(c.state)), c.pool);
    params.source = &pattern;
  }
  if (get_string(args, "tool") == "history") {
    const DocState &then = history_source(c.doc, args, "source_step");
    const int at = find_layer(then, layer.id);
    if (at < 0) {
      fail(StatusCode::InvalidArgument,
           "Could not use the history brush because the history state does not contain a corresponding layer.");
    }
    if (canvas_changed(then, c.state)) {
      fail(StatusCode::InvalidArgument,
           "Could not use the history brush because the canvas size of the history state is different.");
    }
    params.source = &then.layers[static_cast<std::size_t>(at)].raster;
  }
  Raster merged;
  if ((params.focus != FocusTool::None || params.smudge) && get_bool_or(args, "sample_all", false)) {
    const IRect canvas = canvas_of(c.state);
    const int margin = static_cast<int>(std::ceil(params.size / 2.0f)) + 4;
    IRect r = stroke_bounds(params, canvas);
    r = intersect(IRect{r.x - margin, r.y - margin, r.w + 2 * margin, r.h + 2 * margin}, canvas);
    merged = Raster(c.state.width, c.state.height);
    if (!r.empty()) {
      std::vector<std::uint8_t> pixels(static_cast<std::size_t>(r.w) * static_cast<std::size_t>(r.h) * 4);
      composite_region(composite_layers(c.state), r, pixels.data(), static_cast<std::size_t>(r.w) * 4, c.pool);
      write_pixels(merged, r.x, r.y, pixels.data(), r.w, r.h, static_cast<std::size_t>(r.w) * 4, c.pool);
    }
    params.source = &merged;
  }
  if ((params.clone || params.tone != ToneTool::None || params.focus != FocusTool::None || params.smudge) &&
      (alpha || on_mask)) {
    fail(StatusCode::Unsupported, "this tool paints layer pixels only");
  }
  if (alpha) {
    if (params.eraser && !has_field(args, "color")) {
      fail(StatusCode::InvalidArgument, "color is required for the eraser on a channel");
    }
    add_channel_rect(c, alpha->id, apply_stroke_mask(alpha->mask, params, c.pool, selection_of(c.state)));
    return;
  }
  if (on_mask) {
    LayerMask &mask = mask_for(c, idx, args);
    if (params.eraser && !has_field(args, "color")) {
      fail(StatusCode::InvalidArgument, "color is required for the eraser on the mask");
    }
    add_mask_rect(c, layer.id, apply_stroke_mask(mask, params, c.pool, selection_of(c.state)));
    return;
  }
  require_paintable(c, idx);
  if (params.eraser && layer_locked(c, idx, kLockTransparent)) {
    fail(StatusCode::InvalidArgument, "the layer's transparent pixels are locked");
  }
  if (params.spot && get_bool_or(args, "sample_all", false)) {
    add_rect(c, layer.id, spot_heal_all_layers(c, idx, params));
    return;
  }
  const IRect rect = with_alpha_lock(c, idx, AlphaLock::Mode::Paint,
                                     [&] { return apply_stroke(layer.raster, params, c.pool, selection_of(c.state)); });
  add_rect(c, layer.id, rect);
}

void op_stroke_pattern(OpContext &c, const Json &op, const Json &args) {
  Json with = args;
  with["tool"] = "pattern";
  op_stroke_apply(c, op, with);
}

void op_fill_content_aware(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  const Mask *selection = selection_of(c.state);
  if (!selection) {
    fail(StatusCode::InvalidArgument, "content-aware fill needs a selection");
  }
  require_paintable(c, idx);
  ContentAwareParams params;
  params.seed = static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0x7FFFFFFF));
  params.patch = static_cast<int>(has_field(args, "patch") ? get_int_in(args, "patch", 3, 15) : 7) | 1;
  params.context = static_cast<int>(has_field(args, "context") ? get_int_in(args, "context", 8, kMaxCanvas) : 0);
  const int degrees = get_enum_or(args, "rotation", kRotationAdaptations, 0, true);
  params.rotation = static_cast<float>(degrees) * 3.14159265f / 180.0f;
  params.scale = get_bool_or(args, "scale", false);
  params.mirror = get_bool_or(args, "mirror", false);
  switch (get_enum_or(args, "color", kColorAdaptations, ColorAdaptation::Default, true)) {
  case ColorAdaptation::None:
    params.adapt = false;
    break;
  case ColorAdaptation::Default:
    break;
  case ColorAdaptation::High:
    params.gain = 1.15f;
    params.bias = 16.0f;
    params.seamless = true;
    break;
  case ColorAdaptation::VeryHigh:
    params.gain = 1.4f;
    params.bias = 40.0f;
    params.seamless = true;
    break;
  }
  MaskPtr sample;
  if (has_field(args, "sample")) {
    const Json &s = require_object(args, "sample");
    const BinarySlice &slice = request_binary(c, s, "sample.binary_index");
    const std::size_t want = static_cast<std::size_t>(c.state.width) * static_cast<std::size_t>(c.state.height);
    if (slice.size != want) {
      fail(StatusCode::InvalidArgument, "sample must hold one byte per canvas pixel");
    }
    sample = mask_from_bytes(c.state.width, c.state.height, 0, canvas_of(c.state), slice.data,
                             static_cast<std::size_t>(c.state.width), c.pool);
    params.sample = sample.get();
  }
  const bool to_new_layer = name_to_enum(get_string_or(args, "output", "current"), kContentAwareOutputs, "output");
  std::string error;
  ContentAwareStats stats;
  if (to_new_layer) {
    Raster work = c.state.layers[idx].raster;
    content_aware_fill(work, *selection, params, c.pool, &stats, error);
    if (!error.empty()) {
      fail(StatusCode::InvalidArgument, error);
    }
    Raster only(c.state.width, c.state.height);
    merge_onto(only, work, 1.0f, BlendMode::Normal, c.pool, selection, 0);
    Layer layer;
    layer.id = new_layer_id(c);
    layer.name = c.state.layers[idx].name + " Content-Aware Fill";
    layer.parent = c.state.layers[idx].parent;
    layer.raster = std::move(only);
    c.touched.insert(layer.id);
    c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(idx) + 1, std::move(layer));
    c.warnings.push_back(c.prefix + "content-aware: " + std::to_string(stats.hole_pixels) + " px into a new layer");
    return;
  }
  Layer &layer = c.state.layers[idx];
  const IRect filled = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    return content_aware_fill(layer.raster, *selection, params, c.pool, &stats, error);
  });
  if (!error.empty()) {
    fail(StatusCode::InvalidArgument, error);
  }
  c.warnings.push_back(c.prefix + "content-aware: " + std::to_string(stats.hole_pixels) + " px, " +
                       std::to_string(stats.levels) + " levels, " + std::to_string(static_cast<int>(stats.ms)) + " ms");
  add_rect(c, layer.id, filled);
}

void op_stroke_remove(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_paintable(c, idx);
  const Json &list = require_field(args, "strokes");
  if (!list.is_array() || list.empty() || list.size() > 256) {
    fail(StatusCode::InvalidArgument, "strokes must be an array of 1 to 256 {size, dabs}");
  }
  std::vector<RemoveStroke> strokes;
  for (const Json &item : list) {
    if (!item.is_object()) {
      fail(StatusCode::InvalidArgument, "each stroke must be {size, dabs}");
    }
    RemoveStroke stroke;
    stroke.size = static_cast<float>(get_number_in(item, "size", 1.0, 5000.0));
    const Json &dabs = require_field(item, "dabs");
    if (!dabs.is_array() || dabs.empty() || dabs.size() % 2 != 0) {
      fail(StatusCode::InvalidArgument, "stroke dabs must be a flat array [x0, y0, x1, y1, ...]");
    }
    for (const Json &v : dabs) {
      const double d = v.is_number() ? v.get<double>() : std::nan("");
      if (!std::isfinite(d) || std::fabs(d) > 1.0e7) {
        fail(StatusCode::InvalidArgument, "stroke dab coordinates must be finite and within +-1e7");
      }
      stroke.dabs.push_back(static_cast<float>(d));
    }
    strokes.push_back(std::move(stroke));
  }
  ContentAwareParams params;
  params.patch = kRemovePatch;
  params.seed = has_field(args, "seed") ? static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0x7FFFFFFF)) : 1u;
  const bool sample_all = get_bool_or(args, "sample_all", false);
  const IRect canvas = canvas_of(c.state);
  IRect box;
  std::vector<std::uint8_t> bytes = remove_hole(strokes, canvas, box);
  if (box.empty()) {
    fail(StatusCode::InvalidArgument, "the strokes do not cover any pixels of the canvas");
  }
  if (const Mask *selection = selection_of(c.state)) {
    std::vector<std::uint8_t> sel(bytes.size());
    read_selection(*selection, box, sel.data(), static_cast<std::size_t>(box.w), c.pool);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
      bytes[i] = static_cast<std::uint8_t>((bytes[i] * sel[i] + 127) / 255);
    }
  }
  if (std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t v) { return v == 0; })) {
    fail(StatusCode::InvalidArgument, "the strokes are outside the selection");
  }
  MaskPtr hole = mask_from_bytes(c.state.width, c.state.height, 0, box, bytes.data(), static_cast<std::size_t>(box.w),
                                 c.pool);
  std::string error;
  ContentAwareStats stats;
  Layer &layer = c.state.layers[idx];
  IRect filled;
  if (sample_all) {
    const IRect area = intersect(expand(box, std::max({64, box.w, box.h})), canvas);
    Raster merged(c.state.width, c.state.height);
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(area.w) * static_cast<std::size_t>(area.h) * 4);
    composite_region(composite_layers(c.state), area, pixels.data(), static_cast<std::size_t>(area.w) * 4, c.pool);
    write_pixels(merged, area.x, area.y, pixels.data(), area.w, area.h, static_cast<std::size_t>(area.w) * 4, c.pool);
    params.context = std::max({64, box.w, box.h});
    content_aware_fill(merged, *hole, params, c.pool, &stats, error);
    if (!error.empty()) {
      fail(StatusCode::InvalidArgument, error);
    }
    filled = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
      return merge_onto(layer.raster, merged, 1.0f, BlendMode::Normal, c.pool, hole.get(), 0);
    });
  } else {
    filled = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
      return content_aware_fill(layer.raster, *hole, params, c.pool, &stats, error);
    });
    if (!error.empty()) {
      fail(StatusCode::InvalidArgument, error);
    }
  }
  c.warnings.push_back(c.prefix + "remove: " + std::to_string(stats.hole_pixels) + " px, " +
                       std::to_string(stats.levels) + " levels, " + std::to_string(static_cast<int>(stats.ms)) + " ms");
  add_rect(c, layer.id, filled);
}

void op_patch_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  const Mask *selection = selection_of(c.state);
  if (!selection) {
    fail(StatusCode::InvalidArgument, "the patch tool needs a selection");
  }
  require_paintable(c, idx);
  const int dx = static_cast<int>(get_int_in(args, "dx", -kMaxCanvas, kMaxCanvas));
  const int dy = static_cast<int>(get_int_in(args, "dy", -kMaxCanvas, kMaxCanvas));
  const PatchMode mode = name_to_enum(get_string_or(args, "mode", "source"), kPatchModes, "mode", true);
  Layer &layer = c.state.layers[idx];
  if (mode != PatchMode::ContentAware) {
    if (has_field(args, "structure") || has_field(args, "color") || has_field(args, "seed")) {
      fail(StatusCode::InvalidArgument, "structure, color and seed apply only to mode \"content_aware\"");
    }
    const IRect patched = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
      return apply_patch(layer.raster, *selection, dx, dy, mode == PatchMode::Destination, c.pool);
    });
    add_rect(c, layer.id, patched);
    return;
  }
  ContentAwarePatch patch;
  patch.dx = dx;
  patch.dy = dy;
  patch.structure = static_cast<int>(has_field(args, "structure") ? get_int_in(args, "structure", 1, 7) : 4);
  patch.color = static_cast<int>(has_field(args, "color") ? get_int_in(args, "color", 0, 10) : 0);
  patch.seed = has_field(args, "seed") ? static_cast<std::uint32_t>(get_int_in(args, "seed", 0, 0x7FFFFFFF)) : 1u;
  std::string error;
  ContentAwareStats stats;
  const IRect patched = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    return content_aware_patch(layer.raster, *selection, patch, c.pool, &stats, error);
  });
  if (!error.empty()) {
    fail(StatusCode::InvalidArgument, error);
  }
  c.warnings.push_back(c.prefix + "content-aware patch: " + std::to_string(stats.hole_pixels) + " px, " +
                       std::to_string(static_cast<int>(stats.ms)) + " ms");
  add_rect(c, layer.id, patched);
}

void op_match_color(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_paintable(c, idx);
  const std::string source_id = get_string(args, "source_id");
  const Layer *source = nullptr;
  for (const Layer &l : c.state.layers) {
    if (l.id == source_id) {
      source = &l;
    }
  }
  if (!source || source->group || source->adjust) {
    fail(StatusCode::InvalidArgument, "source_id must name a layer with pixels");
  }
  MatchColorParams p;
  p.luminance = get_number_in(args, "luminance", 1, 200) / 100.0;
  p.intensity = get_number_in(args, "intensity", 1, 200) / 100.0;
  p.fade = (has_field(args, "fade") ? get_number_in(args, "fade", 0, 100) : 0.0) / 100.0;
  p.neutralize = get_bool_or(args, "neutralize", false);
  const Raster src = source->raster;
  Layer &layer = c.state.layers[idx];
  const IRect changed = with_alpha_lock(
      c, idx, AlphaLock::Mode::Paint, [&] { return match_color(layer.raster, src, p, c.pool, selection_of(c.state)); });
  add_rect(c, layer.id, changed);
}

void op_layer_matting(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_paintable(c, idx);
  const Matting mode = get_enum(args, "mode", kMattingModes, true);
  const int width = static_cast<int>(has_field(args, "width") ? get_int_in(args, "width", 1, 200) : 1);
  Layer &layer = c.state.layers[idx];
  const int w = c.state.width;
  const int h = c.state.height;
  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  std::vector<std::uint8_t> px(n * 4);
  read_pixels(layer.raster, IRect{0, 0, w, h}, px.data(), static_cast<std::size_t>(w) * 4, c.pool);
  if (mode == Matting::Defringe) {
    std::vector<int> from(n, -1);
    std::vector<int> frontier;
    for (std::size_t i = 0; i < n; ++i) {
      if (px[i * 4 + 3] == 255) {
        from[i] = static_cast<int>(i);
        frontier.push_back(static_cast<int>(i));
      }
    }
    for (int step = 0; step < width && !frontier.empty(); ++step) {
      std::vector<int> next;
      for (int i : frontier) {
        const int x = i % w;
        const int y = i / w;
        for (int oy = -1; oy <= 1; ++oy) {
          for (int ox = -1; ox <= 1; ++ox) {
            const int nx = x + ox;
            const int ny = y + oy;
            if (nx < 0 || ny < 0 || nx >= w || ny >= h) {
              continue;
            }
            const std::size_t j =
                static_cast<std::size_t>(ny) * static_cast<std::size_t>(w) + static_cast<std::size_t>(nx);
            if (from[j] >= 0 || px[j * 4 + 3] == 0) {
              continue;
            }
            from[j] = from[static_cast<std::size_t>(i)];
            next.push_back(static_cast<int>(j));
          }
        }
      }
      frontier.swap(next);
    }
    for (std::size_t i = 0; i < n; ++i) {
      const std::uint8_t a = px[i * 4 + 3];
      if (a == 0 || a == 255 || from[i] < 0) {
        continue;
      }
      const std::size_t s = static_cast<std::size_t>(from[i]) * 4;
      px[i * 4] = px[s];
      px[i * 4 + 1] = px[s + 1];
      px[i * 4 + 2] = px[s + 2];
    }
  } else {
    const bool white = mode == Matting::RemoveWhite;
    for (std::size_t i = 0; i < n; ++i) {
      const std::uint8_t a8 = px[i * 4 + 3];
      if (a8 == 0 || a8 == 255) {
        continue;
      }
      const float a = unorm8(a8);
      for (int k = 0; k < 3; ++k) {
        const float v = unorm8(px[i * 4 + static_cast<std::size_t>(k)]);
        const float out = white ? (v - (1.0f - a)) / a : v / a;
        px[i * 4 + static_cast<std::size_t>(k)] = quantize8(std::clamp(out, 0.0f, 1.0f));
      }
    }
  }
  const IRect changed = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    write_pixels(layer.raster, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, c.pool);
    return layer.raster.bounds();
  });
  add_rect(c, layer.id, changed);
}

void op_red_eye_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_paintable(c, idx);
  const int x = static_cast<int>(get_int_in(args, "x", 0, kMaxCanvas));
  const int y = static_cast<int>(get_int_in(args, "y", 0, kMaxCanvas));
  const double pupil = (has_field(args, "pupil") ? get_number_in(args, "pupil", 1, 100) : 50.0) / 100.0;
  const double darken = (has_field(args, "darken") ? get_number_in(args, "darken", 1, 100) : 50.0) / 100.0;
  Layer &layer = c.state.layers[idx];
  const IRect fixed = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    return apply_red_eye(layer.raster, x, y, pupil, darken, c.pool, selection_of(c.state));
  });
  if (fixed.empty()) {
    c.warnings.push_back(c.prefix + "red eye: no red pupil found near the click");
  }
  add_rect(c, layer.id, fixed);
}

void op_fill_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  AlphaChannel *alpha = alpha_target(c, args);
  bool on_mask = !alpha && mask_channel(args);
  Rgba8 color = parse_color(require_field(args, "color"), 4, "color");
  IRect rect = has_field(args, "rect") ? parse_rect(args["rect"], canvas_of(c.state), "rect") : canvas_of(c.state);
  Layer &layer = c.state.layers[idx];
  if (alpha) {
    if (color[3] == 0) {
      add_channel_rect(c, alpha->id, {});
      return;
    }
    const Mask *selection = selection_of(c.state);
    bool whole = !selection && rect == canvas_of(c.state);
    add_channel_rect(c, alpha->id, apply_mask_lut(alpha->mask, rect, fill_mask_lut(color), selection, whole, c.pool));
    return;
  }
  if (on_mask) {
    LayerMask &mask = mask_for(c, idx, args);
    if (color[3] == 0) {
      add_mask_rect(c, layer.id, {});
      return;
    }
    const Mask *selection = selection_of(c.state);
    bool whole = !selection && rect == canvas_of(c.state);
    add_mask_rect(c, layer.id, apply_mask_lut(mask, rect, fill_mask_lut(color), selection, whole, c.pool));
    return;
  }
  require_paintable(c, idx);
  if (deep_layer(c, layer)) {
    add_rect(c, layer.id, with_alpha_lock_deep(c, idx, AlphaLock::Mode::Paint, [&] {
               return fill_over_deep(layer.raster, layer.low, rect, color, c.pool, selection_of(c.state));
             }));
    return;
  }
  const IRect filled = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    return fill_over(layer.raster, rect, color, c.pool, selection_of(c.state));
  });
  add_rect(c, layer.id, filled);
}

void op_fill_flood(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_paintable(c, idx);
  const IRect canvas = canvas_of(c.state);
  FloodParams p;
  std::int64_t x = get_int(args, "x");
  std::int64_t y = get_int(args, "y");
  if (x < 0 || y < 0 || x >= canvas.w || y >= canvas.h) {
    fail(StatusCode::InvalidArgument, "seed (x, y) lies outside the canvas");
  }
  p.x = static_cast<int>(x);
  p.y = static_cast<int>(y);
  p.color = parse_color(require_field(args, "color"), 4, "color");
  p.tolerance = static_cast<int>(has_field(args, "tolerance") ? get_int_in(args, "tolerance", 0, 255) : 0);
  p.contiguous = get_bool_or(args, "contiguous", true);
  if (has_field(args, "blend") && !parse_blend_mode(get_string(args, "blend"), p.blend)) {
    fail(StatusCode::InvalidArgument, "blend must be a layer blend mode");
  }
  const bool composite_source = composite_sample(args, "layer");
  p.has_clip = parse_clip(args, canvas, p.clip);
  p.antialias = get_bool_or(args, "antialias", false);
  Layer &layer = c.state.layers[idx];
  const IRect rect = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    std::vector<CompositeLayer> layers;
    const std::vector<CompositeLayer> *composite = nullptr;
    if (composite_source) {
      layers = composite_layers(c.state);
      composite = &layers;
    }
    return flood_fill(layer.raster, p, composite, c.pool, selection_of(c.state));
  });
  add_rect(c, layer.id, rect);
}

void op_filter_liquify(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  require_paintable(c, idx);
  const int gw = static_cast<int>(get_int_in(args, "gw", 2, 4096));
  const int gh = static_cast<int>(get_int_in(args, "gh", 2, 4096));
  const BinarySlice &slice = request_binary(c, args);
  const std::size_t need = static_cast<std::size_t>(gw) * static_cast<std::size_t>(gh) * 2 * sizeof(float);
  if (slice.size != need) {
    fail(StatusCode::InvalidArgument, "binary must hold gw * gh * 2 float32 values");
  }
  std::vector<float> field(static_cast<std::size_t>(gw) * gh * 2);
  std::memcpy(field.data(), slice.data, need);
  for (float v : field) {
    if (!std::isfinite(v) || std::fabs(v) > 1.0e5f) {
      fail(StatusCode::InvalidArgument, "displacements must be finite and within +-1e5");
    }
  }
  Layer &layer = c.state.layers[idx];
  const IRect before = layer.raster.bounds();
  const IRect changed = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    layer.raster = liquify_raster(layer.raster, field.data(), gw, gh, c.pool);
    return unite(before, layer.raster.bounds());
  });
  add_rect(c, layer.id, changed);
}

void op_fill_pattern(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_paintable(c, idx);
  const int w = static_cast<int>(get_int_in(args, "w", 1, 4096));
  const int h = static_cast<int>(get_int_in(args, "h", 1, 4096));
  const float opacity = static_cast<float>(get_unit(args, "opacity", 1.0, false));
  const BinarySlice &tile = request_binary(c, args);
  if (tile.size != static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4) {
    fail(StatusCode::InvalidArgument, "binary must hold w * h * 4 bytes");
  }
  const Mask *selection = selection_of(c.state);
  IRect region = canvas_of(c.state);
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  Layer &layer = c.state.layers[idx];
  if (region.empty() || opacity == 0.0f) {
    add_rect(c, layer.id, {});
    return;
  }
  const Raster src = tile_pattern(tile.data, w, h, c.state.width, c.state.height, region, c.pool);
  const IRect painted = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    return merge_onto(layer.raster, src, opacity, BlendMode::Normal, c.pool, selection, 0);
  });
  add_rect(c, layer.id, painted);
}

void op_pixels_background_erase(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_paintable(c, idx);
  if (layer_locked(c, idx, kLockTransparent)) {
    fail(StatusCode::InvalidArgument, "the layer's transparent pixels are locked");
  }
  BackgroundEraseParams p;
  p.size = get_number(args, "size");
  if (!(p.size > 0.0 && p.size <= 5000.0)) {
    fail(StatusCode::InvalidArgument, "size must be in (0, 5000]");
  }
  p.hardness = static_cast<float>(get_unit(args, "hardness", 1.0, false));
  p.tolerance = static_cast<int>(has_field(args, "tolerance") ? get_int_in(args, "tolerance", 0, 255) : 128);
  p.once = get_string_or(args, "sampling", "continuous") == "once";
  const std::string limits = get_string_or(args, "limits", "contiguous");
  if (limits != "contiguous" && limits != "discontiguous") {
    fail(StatusCode::InvalidArgument, "limits must be contiguous or discontiguous");
  }
  p.contiguous = limits == "contiguous";
  p.protect = has_field(args, "protect");
  p.keep = p.protect ? parse_color(args["protect"], 3, "protect") : Rgba8{};
  const Json &dabs = require_field(args, "dabs");
  if (!dabs.is_array() || dabs.empty() || dabs.size() % 2 != 0) {
    fail(StatusCode::InvalidArgument, "dabs must be a flat array [x0, y0, x1, y1, ...]");
  }
  p.dabs.reserve(dabs.size());
  for (const Json &d : dabs) {
    p.dabs.push_back(d.get<double>());
  }
  Layer &layer = c.state.layers[idx];
  add_rect(c, layer.id, background_erase(layer.raster, p, c.pool, selection_of(c.state)));
}

void op_pixels_magic_erase(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_paintable(c, idx);
  if (layer_locked(c, idx, kLockTransparent)) {
    fail(StatusCode::InvalidArgument, "the layer's transparent pixels are locked");
  }
  const IRect canvas = canvas_of(c.state);
  FloodParams p;
  std::int64_t x = get_int(args, "x");
  std::int64_t y = get_int(args, "y");
  if (x < 0 || y < 0 || x >= canvas.w || y >= canvas.h) {
    fail(StatusCode::InvalidArgument, "seed (x, y) lies outside the canvas");
  }
  p.x = static_cast<int>(x);
  p.y = static_cast<int>(y);
  p.tolerance = static_cast<int>(has_field(args, "tolerance") ? get_int_in(args, "tolerance", 0, 255) : 32);
  p.contiguous = get_bool_or(args, "contiguous", true);
  const bool antialias = get_bool_or(args, "antialias", true);
  const float opacity = static_cast<float>(get_unit(args, "opacity", 1.0, false));
  const bool composite_source = composite_sample(args, "layer");
  Layer &layer = c.state.layers[idx];
  Mask region;
  if (composite_source) {
    std::vector<CompositeLayer> layers = composite_layers(c.state);
    region = flood_select(layer.raster, p, &layers, c.pool);
  } else {
    region = flood_select(layer.raster, p, nullptr, c.pool);
  }
  MagicEraseParams m;
  m.antialias = antialias;
  m.opacity = opacity;
  add_rect(c, layer.id, magic_erase(layer.raster, region, m, c.pool, selection_of(c.state)));
}

void parse_gradient_stops(const Json &args, GradientParams &p) {
  p.color_stops = parse_color_stops(args["stops"], "stops");
  if (has_field(args, "opacity_stops")) {
    p.alpha_stops = parse_alpha_stops(args["opacity_stops"], "opacity_stops");
  } else {
    p.alpha_stops.push_back({});
  }
}

void op_gradient_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  AlphaChannel *alpha = alpha_target(c, args);
  bool on_mask = !alpha && mask_channel(args);
  GradientParams p;
  if (!parse_gradient_kind(get_string(args, "kind"), p.kind)) {
    fail(StatusCode::InvalidArgument, "kind must be linear, radial, angle, reflected or diamond");
  }
  p.x0 = static_cast<float>(finite_coordinate(require_field(args, "x0"), "x0"));
  p.y0 = static_cast<float>(finite_coordinate(require_field(args, "y0"), "y0"));
  p.x1 = static_cast<float>(finite_coordinate(require_field(args, "x1"), "x1"));
  p.y1 = static_cast<float>(finite_coordinate(require_field(args, "y1"), "y1"));
  if (gradient_degenerate(p)) {
    fail(StatusCode::InvalidArgument, "gradient has zero length (|b - a| = 0)");
  }
  if (has_field(args, "stops")) {
    parse_gradient_stops(args, p);
  } else {
    p.from = parse_color(require_field(args, "from"), 4, "from");
    p.to = parse_color(require_field(args, "to"), 4, "to");
  }
  p.opacity = static_cast<float>(get_unit(args, "opacity", 1.0, false));
  if (has_field(args, "blend") && !parse_blend_mode(get_string(args, "blend"), p.blend)) {
    fail(StatusCode::InvalidArgument, "blend must be a layer blend mode");
  }
  p.dither = get_bool_or(args, "dither", false);
  p.interpolation = read_interpolation(args, "gradient");
  p.has_clip = parse_clip(args, canvas_of(c.state), p.clip);
  Layer &layer = c.state.layers[idx];
  if (alpha) {
    add_channel_rect(c, alpha->id, apply_gradient_mask(alpha->mask, p, c.pool, selection_of(c.state)));
    return;
  }
  if (on_mask) {
    LayerMask &mask = mask_for(c, idx, args);
    add_mask_rect(c, layer.id, apply_gradient_mask(mask, p, c.pool, selection_of(c.state)));
    return;
  }
  require_paintable(c, idx);
  if (deep_layer(c, layer)) {
    add_rect(c, layer.id, with_alpha_lock_deep(c, idx, AlphaLock::Mode::Paint, [&] {
               return apply_gradient_deep(layer.raster, layer.low, p, c.pool, selection_of(c.state));
             }));
    return;
  }
  const IRect painted = with_alpha_lock(c, idx, AlphaLock::Mode::Paint,
                                        [&] { return apply_gradient(layer.raster, p, c.pool, selection_of(c.state)); });
  add_rect(c, layer.id, painted);
}

void op_stroke_selection(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  const int width = static_cast<int>(get_int_in(args, "width", 1, 250));
  const Rgba8 color = parse_color(require_field(args, "color"), 3, "color");
  const std::string where = get_string_or(args, "location", "center");
  const int location = where == "inside" ? 0 : where == "center" ? 1 : where == "outside" ? 2 : -1;
  if (location < 0) {
    fail(StatusCode::InvalidArgument, "location must be \"inside\", \"center\" or \"outside\"");
  }
  const double opacity = get_unit(args, "opacity", 1.0, false);
  const Mask *selection = selection_of(c.state);
  if (!selection) {
    fail(StatusCode::InvalidArgument, "there is no selection to stroke");
  }
  require_paintable(c, idx);
  MaskPtr band = selection_stroke(*selection, width, location, opacity, c.pool);
  if (!band) {
    c.warnings.push_back(c.prefix + "the stroke covers no pixels");
    return;
  }
  Layer &layer = c.state.layers[idx];
  const IRect painted = with_alpha_lock(c, idx, AlphaLock::Mode::Paint, [&] {
    return fill_over(layer.raster, band->bounds(), Rgba8{color[0], color[1], color[2], 255}, c.pool, band.get());
  });
  add_rect(c, layer.id, painted);
}

void op_pixels_clear(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_paintable(c, idx);
  if (layer_locked(c, idx, kLockTransparent)) {
    fail(StatusCode::InvalidArgument, "the layer's transparent pixels are locked");
  }
  IRect rect = has_field(args, "rect") ? parse_rect(args["rect"], canvas_of(c.state), "rect") : canvas_of(c.state);
  Layer &layer = c.state.layers[idx];
  if (deep_layer(c, layer)) {
    add_rect(c, layer.id, clear_pixels_deep(layer.raster, layer.low, rect, c.pool, selection_of(c.state)));
    return;
  }
  add_rect(c, layer.id, clear_pixels(layer.raster, rect, c.pool, selection_of(c.state)));
}

void op_pixels_move(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  require_paintable(c, idx);
  require_movable(c, idx);
  if (layer_locked(c, idx, kLockTransparent)) {
    fail(StatusCode::InvalidArgument, "the layer's transparent pixels are locked");
  }
  std::int64_t dx = get_int(args, "dx");
  std::int64_t dy = get_int(args, "dy");
  bool has_fill = has_field(args, "fill") && !args["fill"].is_null();
  Rgba8 fill{};
  if (has_fill) {
    fill = parse_color(args["fill"], 4, "fill");
  }
  MaskPtr selection = selection_of(c.state) ? c.state.selection : nullptr;
  if (!selection) {
    fail(StatusCode::InvalidArgument, "pixels.move needs a selection (use layer.translate without one)");
  }
  Layer &layer = c.state.layers[idx];
  if (dx == 0 && dy == 0) {
    add_rect(c, layer.id, {});
    return;
  }
  dx = std::clamp<std::int64_t>(dx, -static_cast<std::int64_t>(c.state.width), c.state.width);
  dy = std::clamp<std::int64_t>(dy, -static_cast<std::int64_t>(c.state.height), c.state.height);
  IRect rect = move_pixels(layer.raster, *selection, static_cast<int>(dx), static_cast<int>(dy),
                           has_fill ? &fill : nullptr, c.pool, deep_layer(c, layer) ? &layer.low : nullptr);
  add_rect(c, layer.id, rect);
  c.state.selection = translate_selection(*selection, static_cast<int>(dx), static_cast<int>(dy), c.pool);
}

void op_adjust_auto(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  pixels_only(args);
  AutoMode mode;
  if (!parse_auto_mode(get_string(args, "mode"), mode)) {
    fail(StatusCode::InvalidArgument, "mode must be tone, contrast, color or equalize");
  }
  require_paintable(c, idx);
  Layer &layer = c.state.layers[idx];
  add_rect(c, layer.id, apply_auto(layer.raster, mode, c.pool, selection_of(c.state)));
}

void op_adjust_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  AlphaChannel *alpha = alpha_target(c, args);
  bool on_mask = !alpha && mask_channel(args);
  AdjustParams p = parse_adjust(args);
  Layer &layer = c.state.layers[idx];
  if (alpha) {
    const Mask *selection = selection_of(c.state);
    add_channel_rect(
        c, alpha->id,
        apply_mask_lut(alpha->mask, canvas_of(c.state), adjust_mask_lut(p, c.pool), selection, !selection, c.pool));
    return;
  }
  if (on_mask) {
    LayerMask &mask = mask_for(c, idx, args);
    const Mask *selection = selection_of(c.state);
    add_mask_rect(c, layer.id,
                  apply_mask_lut(mask, canvas_of(c.state), adjust_mask_lut(p, c.pool), selection, !selection, c.pool));
    return;
  }
  require_paintable(c, idx);
  if (deep_layer(c, layer)) {
    add_rect(c, layer.id, apply_adjustment_deep(layer.raster, layer.low, p, c.pool, selection_of(c.state)));
    return;
  }
  add_rect(c, layer.id, apply_adjustment(layer.raster, p, c.pool, selection_of(c.state)));
}

void load_displace_map(OpContext &c, FilterParams &p, const Json &args) {
  if (p.kind != FilterKind::Displace) {
    return;
  }
  DisplaceParams &d = p.as<DisplaceParams>();
  const std::string id = get_string(args, "map_id");
  const int at = find_layer(c.state, id);
  if (at < 0) {
    fail(StatusCode::NotFound, "map layer " + id + " not found");
  }
  const Layer &map = c.state.layers[static_cast<std::size_t>(at)];
  if (map.group || map.adjust) {
    fail(StatusCode::InvalidArgument, "the displacement map must be a layer with pixels");
  }
  const int w = c.state.width;
  const int h = c.state.height;
  const std::size_t stride = static_cast<std::size_t>(w) * 4;
  std::vector<std::uint8_t> px(stride * static_cast<std::size_t>(h));
  read_pixels(map.raster, canvas_of(c.state), px.data(), stride, c.pool);
  int x0 = w;
  int y0 = h;
  int x1 = -1;
  int y1 = -1;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      if (px[static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4 + 3] != 0) {
        x0 = std::min(x0, x);
        y0 = std::min(y0, y);
        x1 = std::max(x1, x);
        y1 = std::max(y1, y);
      }
    }
  }
  if (x1 < 0) {
    fail(StatusCode::InvalidArgument, "the displacement map layer is empty");
  }
  d.map_w = x1 - x0 + 1;
  d.map_h = y1 - y0 + 1;
  auto crop = std::make_shared<std::vector<std::uint8_t>>(static_cast<std::size_t>(d.map_w) * d.map_h * 4);
  for (int y = 0; y < d.map_h; ++y) {
    std::memcpy(crop->data() + static_cast<std::size_t>(y) * d.map_w * 4,
                px.data() + static_cast<std::size_t>(y + y0) * stride + static_cast<std::size_t>(x0) * 4,
                static_cast<std::size_t>(d.map_w) * 4);
  }
  d.map = std::move(crop);
}

void op_filter_apply(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  if (mask_channel(args)) {
    LayerMask &mask = mask_for(c, idx, args);
    FilterParams p = parse_filter(args, canvas_of(c.state), selection_of(c.state));
    load_displace_map(c, p, args);
    const IRect canvas = canvas_of(c.state);
    Raster image = mask_as_raster(*mask.grid, mask.value, c.pool);
    const IRect changed = apply_filter(image, p, c.pool, selection_of(c.state));
    mask.grid = std::make_shared<const Mask>(raster_as_mask(image, mask.grid.get(), mask.value, c.pool));
    add_mask_rect(c, c.state.layers[idx].id, changed.empty() ? canvas : changed);
    return;
  }
  if (c.state.layers[idx].smart) {
    FilterParams smart = parse_filter_params(args);
    if (smart.kind == FilterKind::Displace) {
      fail(StatusCode::InvalidArgument, "Displace cannot be a smart filter yet; rasterize the layer first");
    }
    add_smart_filter(c, idx, args, std::move(smart));
    return;
  }
  FilterParams p = parse_filter(args, canvas_of(c.state), selection_of(c.state));
  require_paintable(c, idx);
  load_displace_map(c, p, args);
  if (p.kind == FilterKind::LensBlur && p.as<LensBlurParams>().depth == 2) {
    const Layer &target = c.state.layers[idx];
    if (!target.mask) {
      fail(StatusCode::InvalidArgument, "the layer has no layer mask to use as the depth map");
    }
    auto depth = std::make_shared<std::vector<std::uint8_t>>(static_cast<std::size_t>(c.state.width) * c.state.height);
    read_layer_mask(*target.mask, canvas_of(c.state), depth->data(), static_cast<std::size_t>(c.state.width), c.pool);
    p.as<LensBlurParams>().depth_map = std::move(depth);
  }
  Layer &layer = c.state.layers[idx];
  if (deep_layer(c, layer) && filter_runs_deep(p)) {
    add_rect(c, layer.id, with_alpha_lock_deep(c, idx, AlphaLock::Mode::Restore, [&] {
               return apply_filter_deep(layer.raster, layer.low, p, c.pool, selection_of(c.state));
             }));
    return;
  }
  const IRect filtered = with_alpha_lock(c, idx, AlphaLock::Mode::Restore,
                                         [&] { return apply_filter(layer.raster, p, c.pool, selection_of(c.state)); });
  add_rect(c, layer.id, filtered);
}

const KeyList kStrokeKeys = {"aligned", "angle", "binary_index", "blend", "channel", "channel_id", "clip", "color",
    "dab_colors", "dab_opacity", "dab_shapes", "dabs", "dual", "finger", "flow", "h", "hardness", "limits", "load",
    "mode", "noise", "opacity", "protect_detail", "range", "roundness", "sample", "sample_all", "sampling", "size",
    "source", "source_snapshot", "source_step", "texture", "tip", "tolerance", "tool", "type", "w", "wet_edges"};

std::size_t stroke_binary_slots(const Json &args) {
  return args.contains("tip") || args.contains("texture") ||
                 (args.contains("dual") && args["dual"].is_object() && args["dual"].contains("tip"))
             ? 1
             : 0;
}

std::size_t content_aware_binary_slots(const Json &args) { return args.contains("sample") ? 1 : 0; }

}

void add_paint_ops(OpTable &table) {
  table.insert(table.end(), {
      {"stroke.apply", op_stroke_apply, kStrokeKeys, stroke_binary_slots},
      {"stroke.pattern", op_stroke_pattern, kStrokeKeys, one_binary},
      {"fill.apply", op_fill_apply, {"channel", "channel_id", "color", "rect"}, no_binary},
      {"fill.content_aware", op_fill_content_aware, {"color", "context", "mirror", "output", "patch", "rotation",
          "sample", "scale", "seed"}, content_aware_binary_slots},
      {"stroke.remove", op_stroke_remove, {"sample_all", "seed", "strokes"}, no_binary},
      {"patch.apply", op_patch_apply, {"color", "dx", "dy", "mode", "seed", "structure"}, no_binary},
      {"red_eye.apply", op_red_eye_apply, {"darken", "pupil", "x", "y"}, no_binary},
      {"adjust.match_color", op_match_color, {"fade", "intensity", "luminance", "neutralize", "source_id"}, no_binary},
      {"layer.matting", op_layer_matting, {"mode", "width"}, no_binary},
      {"pixels.clear", op_pixels_clear, {"channel", "channel_id", "rect"}, no_binary},
      {"stroke.selection", op_stroke_selection, {"channel", "channel_id", "color", "location", "opacity",
          "width"}, no_binary},
      {"filter.apply", op_filter_apply, filter_arg_keys(), no_binary},
      {"fill.flood", op_fill_flood, {"antialias", "blend", "channel", "channel_id", "clip", "color", "contiguous",
          "sample", "tolerance", "x", "y"}, no_binary},
      {"fill.pattern", op_fill_pattern, {"binary_index", "channel", "channel_id", "h", "opacity", "w"}, one_binary},
      {"filter.liquify", op_filter_liquify, {"binary_index", "gh", "gw"}, one_binary},
      {"pixels.background_erase", op_pixels_background_erase, {"channel", "channel_id", "dabs", "hardness", "limits",
          "protect", "sampling", "size", "tolerance"}, no_binary},
      {"pixels.magic_erase", op_pixels_magic_erase, {"antialias", "channel", "channel_id", "contiguous", "opacity",
          "sample", "tolerance", "x", "y"}, no_binary},
      {"gradient.apply", op_gradient_apply, {"blend", "channel", "channel_id", "clip", "dither", "from",
          "interpolation", "kind", "opacity", "opacity_stops", "stops", "to", "x0", "x1", "y0", "y1"}, no_binary},
      {"adjust.apply", op_adjust_apply, with_keys(adjust_arg_keys(), {"channel", "channel_id"}), no_binary},
      {"adjust.auto", op_adjust_auto, {"channel", "channel_id", "mode"}, no_binary},
      {"pixels.move", op_pixels_move, {"channel", "channel_id", "dx", "dy", "fill"}, no_binary},
  });
}

}

}
