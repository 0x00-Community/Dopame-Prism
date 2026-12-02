#include "editor/document/transaction.hpp"

#include <initializer_list>
#include <string>
#include <unordered_map>
#include <vector>

namespace editor {

namespace {

using KeyList = std::vector<const char *>;
using KeyMap = std::unordered_map<std::string, KeyList>;

KeyList with(KeyList base, std::initializer_list<const char *> more) {
  base.insert(base.end(), more.begin(), more.end());
  return base;
}

const KeyList kAdjustKeys = {"blacks_c", "blacks_k", "blacks_m", "blacks_y", "blue_b", "blue_c", "blue_g", "blue_r",
    "blues", "blues_c", "blues_k", "blues_m", "blues_y", "brightness", "color_b", "color_g", "color_r", "contrast",
    "cyans", "cyans_c", "cyans_k", "cyans_m", "cyans_y", "density", "exposure", "filter_b", "filter_g", "filter_r",
    "from_b", "from_g", "from_r", "fuzziness", "gamma", "green_b", "green_c", "green_g", "green_r", "greens",
    "greens_c", "greens_k", "greens_m", "greens_y", "high_b", "high_g", "high_r", "hue", "in_black", "in_white",
    "kind", "level", "levels", "lightness", "lut", "magentas", "magentas_c", "magentas_k", "magentas_m",
    "magentas_y", "mid_b", "mid_g", "mid_r", "monochrome", "neutrals_c", "neutrals_k", "neutrals_m", "neutrals_y",
    "offset", "out_black", "out_white", "points", "preserve", "red_b", "red_c", "red_g", "red_r", "reds", "reds_c",
    "reds_k", "reds_m", "reds_y", "relative", "saturation", "shadow_b", "shadow_g", "shadow_r", "stops", "to_b",
    "to_g", "to_r", "vibrance", "whites_c", "whites_k", "whites_m", "whites_y", "yellows", "yellows_c", "yellows_k",
    "yellows_m", "yellows_y", "colorize", "tint", "tint_r", "tint_g", "tint_b", "lut_red", "lut_green", "lut_blue", "points_red", "points_green", "points_blue", "red_in_black", "red_in_white", "red_gamma", "red_out_black", "red_out_white", "green_in_black", "green_in_white", "green_gamma", "green_out_black", "green_out_white", "blue_in_black", "blue_in_white", "blue_gamma", "blue_out_black", "blue_out_white", "reds_hue", "reds_saturation", "reds_lightness", "reds_from", "reds_start", "reds_end", "reds_to", "yellows_hue", "yellows_saturation", "yellows_lightness", "yellows_from", "yellows_start", "yellows_end", "yellows_to", "greens_hue", "greens_saturation", "greens_lightness", "greens_from", "greens_start", "greens_end", "greens_to", "cyans_hue", "cyans_saturation", "cyans_lightness", "cyans_from", "cyans_start", "cyans_end", "cyans_to", "blues_hue", "blues_saturation", "blues_lightness", "blues_from", "blues_start", "blues_end", "blues_to", "magentas_hue", "magentas_saturation", "magentas_lightness", "magentas_from", "magentas_start", "magentas_end", "magentas_to"};

const KeyList kFilterKeys = {"accent", "ambience", "amount", "amplitude", "angle", "background", "background_level",
    "balance", "black_intensity", "blacks", "blades", "blue_yellow", "blur", "border_thickness", "brightness",
    "brush_detail", "brush_size", "brush_type", "cell", "cell_size", "center_x", "center_y", "chalk_area", "channel",
    "channel1", "channel2", "channel3", "channel4", "channel_id", "charcoal_area", "clarity", "cleanliness",
    "clear_amount", "color", "colorize", "contrast", "count", "crack_brightness", "crack_depth", "crack_spacing",
    "create", "curvature", "dark", "darkness", "definition", "density", "depth", "depth_mode", "detail", "direction",
    "direction_balance", "distance", "distortion", "distribution", "domain_max", "domain_min", "edge",
    "edge_brightness", "edge_width", "eliminate", "exposure", "fiber_length", "fidelity", "focal", "focus",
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

const KeyList kStrokeKeys = {"aligned", "angle", "binary_index", "blend", "channel", "channel_id", "clip", "color",
    "dab_colors", "dab_opacity", "dab_shapes", "dabs", "dual", "finger", "flow", "h", "hardness", "limits", "load",
    "mode", "noise", "opacity", "protect_detail", "range", "roundness", "sample", "sample_all", "sampling", "size",
    "source", "source_snapshot", "source_step", "texture", "tip", "tolerance", "tool", "type", "w", "wet_edges"};

const KeyMap &arg_keys() {
  static const KeyMap kKeys = {
      {"adjust.apply", with(kAdjustKeys, {"channel", "channel_id"})},
      {"adjust.auto", {"channel", "channel_id", "mode"}},
      {"adjust.match_color", {"fade", "intensity", "luminance", "neutralize", "source_id"}},
      {"adjustment.create", with(kAdjustKeys, {"index", "name"})},
      {"adjustment.update", kAdjustKeys},
      {"annotations.set", {"counts", "notes"}},
      {"canvas.crop", {"delete_cropped", "h", "w", "x", "y"}},
      {"canvas.perspective_crop", {"height", "matrix", "resample", "width"}},
      {"canvas.resize", {"anchor", "fill", "height", "width"}},
      {"canvas.reveal_all", {"fill"}},
      {"canvas.trim", {"based_on", "bottom", "left", "right", "top"}},
      {"channel.create", {"fill", "name"}},
      {"artboard.create", {"background", "color", "group", "layers", "name", "preset", "rect"}},
      {"artboard.set", {"background", "color", "preset", "rect"}},
      {"channel.delete", {"channel_id"}},
      {"channel.duplicate", {"channel_id", "name"}},
      {"channel.options", {"channel_id", "color", "name", "opacity", "selected_areas"}},
      {"channel.rename", {"channel_id", "name"}},
      {"channel.save", {"channel_id", "mode", "name"}},
      {"document.comps.set", {"comps"}},
      {"document.global_light.set", {"altitude", "angle"}},
      {"document.guides.set", {"h", "v"}},
      {"document.info.set", {"info"}},
      {"fill.apply", {"channel", "channel_id", "color", "rect"}},
      {"fill.content_aware", {"context", "output", "patch", "sample", "seed"}},
      {"fill.flood", {"antialias", "blend", "channel", "channel_id", "clip", "color", "contiguous", "sample",
          "tolerance", "x", "y"}},
      {"fill.pattern", {"binary_index", "channel", "channel_id", "h", "opacity", "w"}},
      {"fill_layer.create", {"fill", "index", "name", "vector_mask"}},
      {"fill_layer.update", {"fill"}},
      {"filter.apply", kFilterKeys},
      {"filter.liquify", {"binary_index", "gh", "gw"}},
      {"gradient.apply", {"blend", "channel", "channel_id", "clip", "dither", "from", "interpolation", "kind", "opacity",
          "opacity_stops", "stops", "to", "x0", "x1", "y0", "y1"}},
      {"history.fade", {"mode", "opacity", "step"}},
      {"history.snapshot.restore", {"index"}},
      {"image.apply", {"channel", "channel_id", "invert", "mask", "mode", "offset", "opacity", "scale", "source_id"}},
      {"image.assign_profile", {"profile"}},
      {"image.calculations", {"mask", "mode", "name", "offset", "opacity", "result", "scale", "source1", "source2"}},
      {"image.convert_profile", {"profile"}},
      {"image.mode", {"angle", "color", "colors", "depth", "dither", "frequency", "inks", "method", "palette", "shape"}},
      {"image.place", {"asset_id", "binary_index", "index", "name", "x", "y"}},
      {"image.resize", {"height", "resample", "width"}},
      {"image.rotate", {"angle", "fill", "rotation"}},
      {"layer.blend.set", {"mode"}},
      {"layer.blend_if.set", {"blend_if"}},
      {"layer.clip.set", {"clipped"}},
      {"layer.color.set", {"color"}},
      {"layer.content_aware_scale", {"box", "target"}},
      {"layer.create", {"fill", "index", "name"}},
      {"layer.delete", {}},
      {"layer.duplicate", {"name"}},
      {"layer.effects.create_layers", {}},
      {"layer.effects.visible", {"visible"}},
      {"layer.fill.set", {"fill"}},
      {"layer.group", {"empty", "name", "with"}},
      {"layer.link", {"ids"}},
      {"layer.locks.set", {"all", "pixels", "position", "transparent"}},
      {"layer.matting", {"mode", "width"}},
      {"layer.merge", {"background", "name", "with"}},
      {"layer.merge_down", {"keep"}},
      {"layer.move", {"index", "parent"}},
      {"layer.opacity.set", {"opacity"}},
      {"layer.perspective_warp", {"planes"}},
      {"layer.rasterize", {}},
      {"layer.rename", {"name"}},
      {"layer.reorder", {"index"}},
      {"layer.smart.convert", {}},
      {"layer.smart.filter.delete", {"index"}},
      {"layer.smart.filter.set", {"args", "enabled", "index"}},
      {"layer.smart.replace", {"binary_index", "h", "w"}},
      {"layer.stamp", {"name", "with"}},
      {"layer.style.set", {"style"}},
      {"layer.transform", {"fill", "matrix", "resample"}},
      {"layer.translate", {"dx", "dy", "part"}},
      {"layer.ungroup", {}},
      {"layer.unlink", {"ids"}},
      {"layer.via_copy", {"cut", "fill", "name"}},
      {"layer.visibility.set", {"visible"}},
      {"layer.warp", {"box", "points"}},
      {"layers.auto_align", {"chain", "ids", "reference_id"}},
      {"layers.auto_blend", {"ids"}},
      {"layers.stack", {"ids", "mode", "name"}},
      {"mask.add", {"from"}},
      {"mask.apply", {}},
      {"mask.delete", {}},
      {"mask.enable", {"enabled"}},
      {"mask.link", {"linked"}},
      {"mask.properties", {"density", "feather"}},
      {"patch.apply", {"dx", "dy", "mode"}},
      {"path.delete", {"path_id"}},
      {"path.fill", {"antialias", "channel", "channel_id", "color", "path_id"}},
      {"path.from_selection", {"name", "tolerance"}},
      {"path.rename", {"name", "path_id"}},
      {"path.set", {"name", "path_id", "subpaths"}},
      {"pixels.background_erase", {"channel", "channel_id", "dabs", "hardness", "limits", "protect", "sampling",
          "size", "tolerance"}},
      {"pixels.clear", {"channel", "channel_id", "rect"}},
      {"pixels.magic_erase", {"antialias", "channel", "channel_id", "contiguous", "opacity", "sample", "tolerance",
          "x", "y"}},
      {"pixels.move", {"channel", "channel_id", "dx", "dy", "fill"}},
      {"pixels.paste", {"binary_index", "index", "mask", "name", "pasted", "rect"}},
      {"quickmask.enter", {"color", "opacity", "selected_areas"}},
      {"quickmask.exit", {}},
      {"red_eye.apply", {"darken", "pupil", "x", "y"}},
      {"selection.clear", {}},
      {"selection.color_range", {"colors", "fuzziness", "mode", "range", "sample"}},
      {"selection.feather", {"radius"}},
      {"selection.focus_area", {"mode", "noise", "range", "soften"}},
      {"selection.from_alpha", {"mode"}},
      {"selection.from_bitmap", {"binary_index", "mode", "rect"}},
      {"selection.from_mask", {"mode"}},
      {"selection.from_path", {"antialias", "feather", "mode", "path_id"}},
      {"selection.grow", {"sample", "similar", "tolerance"}},
      {"selection.invert", {}},
      {"selection.load", {"channel_id", "invert", "mode"}},
      {"selection.modify", {"kind", "radius"}},
      {"selection.object", {"hard_edge", "mode", "object_subtract", "sample", "shape"}},
      {"selection.quick", {"dabs", "enhance_edge", "mode", "sample", "size"}},
      {"selection.refine", {"contrast", "decontaminate", "feather", "name", "output", "radius", "shift", "show_edge",
          "smart_radius", "smooth", "strokes"}},
      {"selection.reselect", {}},
      {"selection.set", {"angle", "antialias", "feather", "fill", "h", "kind", "mode", "radius", "shape", "sides",
          "star", "stroke", "w", "weight", "x", "y"}},
      {"selection.subject", {"backend", "hard_edge", "mode", "sample"}},
      {"selection.transform", {"matrix", "resample"}},
      {"selection.translate", {"dx", "dy"}},
      {"selection.wand", {"contiguous", "mode", "sample", "tolerance", "x", "y"}},
      {"shape.create", {"index", "name", "shape"}},
      {"shape.update", {"shape"}},
      {"stroke.apply", kStrokeKeys},
      {"stroke.remove", {"sample_all", "seed", "strokes"}},
      {"stroke.pattern", kStrokeKeys},
      {"stroke.selection", {"channel", "channel_id", "color", "location", "opacity", "width"}},
      {"text.create", {"binary_index", "index", "name", "parent", "rect", "text"}},
      {"text.update", {"binary_index", "rect", "text"}},
      {"vector_mask.add", {"from", "path_id", "subpaths"}},
      {"vector_mask.delete", {}},
      {"vector_mask.enable", {"enabled"}},
      {"vector_mask.link", {"linked"}},
      {"vector_mask.properties", {"density", "feather", "invert"}},
      {"vector_mask.rasterize", {}},
  };
  return kKeys;
}

}

const std::vector<std::string> &incomplete_arg_ops() {
  static const std::vector<std::string> kIncomplete = {};
  return kIncomplete;
}

const std::vector<const char *> *op_arg_keys(const std::string &op) {
  const KeyMap &map = arg_keys();
  auto it = map.find(op);
  return it == map.end() ? nullptr : &it->second;
}

}
