#include "editor/document/precision.hpp"

#include "editor/operators/adjust/curve.hpp"

#include <string>
#include <unordered_map>
#include <utility>

namespace editor {

namespace {

constexpr const char *kEightBit = "computed at 8 bits per channel";
constexpr const char *kResampled = "resampled at 8 bits per channel";
constexpr const char *kRendered = "rendered at 8 bits per channel";
constexpr const char *kDecoded = "the source is decoded at 8 bits per channel";
constexpr const char *kReadsEight = "reads the colors at 8 bits per channel";
constexpr const char *kDerived = "derived ±(255g + 129) LSB16";
constexpr const char *kQuantized = "derived ±129 LSB16";
constexpr const char *kSourceLoss = "derived ±255 LSB16";
constexpr const char *kExact = "0";

PrecisionPath path(int depth, const char *when, PathMatch match, Bits in, Bits compute, Bits mid, Bits out, LowBytes low,
                   const char *bound, const char *loss, const char *verified) {
  PrecisionPath p;
  p.depth = depth;
  p.when = when;
  p.match = match;
  p.input = in;
  p.compute = compute;
  p.intermediate = mid;
  p.output = out;
  p.low = low;
  p.bound = bound;
  p.loss = loss;
  p.verified_by = verified;
  return p;
}

PrecisionPath plain8(Bits compute, Bits mid = Bits::None, Bits in = Bits::U8) {
  return path(8, "", nullptr, in, compute, mid, Bits::U8, LowBytes::None, "", "", "");
}

OpPrecision nothing(const char *op) { return OpPrecision{op, Writes::Nothing, {}}; }

OpPrecision eight(const char *op, Bits compute, Bits mid = Bits::None, const char *verified = "") {
  return OpPrecision{op, Writes::Pixels,
                     {path(16, "", nullptr, Bits::High8, compute, mid, Bits::U8x257, LowBytes::FromHigh, kDerived,
                           kEightBit, verified),
                      plain8(compute, mid)}};
}

OpPrecision warped(const char *op, LowBytes low) {
  return OpPrecision{op, Writes::Pixels,
                     {path(16, "", nullptr, Bits::High8, Bits::F32, Bits::U8, Bits::U8x257, low, kDerived, kResampled, ""),
                      plain8(Bits::F32, Bits::U8)}};
}

OpPrecision rebuilt_eight(const char *op, Bits in) {
  return OpPrecision{op, Writes::Pixels,
                     {path(16, "", nullptr, in, Bits::F32, Bits::U8, Bits::U8x257, LowBytes::Rebuilt, kDerived, kEightBit, ""),
                      plain8(Bits::F32, Bits::U8)}};
}

OpPrecision rendered(const char *op, LowBytes low, Bits in = Bits::Vector) {
  return OpPrecision{op, Writes::Pixels,
                     {path(16, "", nullptr, in, Bits::F32, Bits::U8, Bits::U8x257, low, kQuantized, kRendered, ""),
                      plain8(Bits::F32, Bits::U8, in)}};
}

OpPrecision decoded(const char *op, LowBytes low, Bits compute) {
  return OpPrecision{op, Writes::Pixels,
                     {path(16, "", nullptr, Bits::U8, compute, Bits::U8, Bits::U8x257, low, kSourceLoss, kDecoded, ""),
                      plain8(compute, Bits::U8)}};
}

OpPrecision moved(const char *op, const char *verified, Bits compute = Bits::Copy) {
  return OpPrecision{op, Writes::Pixels,
                     {path(16, "", nullptr, Bits::U16, compute, Bits::None, Bits::U16, LowBytes::Moved, kExact, "", verified),
                      plain8(compute)}};
}

OpPrecision deep(const char *op, const char *bound, const char *verified, Bits mid = Bits::None) {
  return OpPrecision{op, Writes::Pixels,
                     {path(16, "", nullptr, Bits::U16, Bits::F32, mid, Bits::U16, LowBytes::Computed, bound, "", verified),
                      plain8(Bits::F32, mid)}};
}

OpPrecision masks(const char *op, Bits compute = Bits::U8) {
  return OpPrecision{op, Writes::Masks, {path(0, "", nullptr, Bits::U8, compute, Bits::None, Bits::U8, LowBytes::None, "", "", "")}};
}

OpPrecision masks_from_pixels(const char *op, Bits compute) {
  return OpPrecision{op, Writes::Masks,
                     {path(16, "", nullptr, Bits::High8, compute, Bits::None, Bits::U8, LowBytes::None, "", kReadsEight, ""),
                      path(8, "", nullptr, Bits::U8, compute, Bits::None, Bits::U8, LowBytes::None, "", "", "")}};
}

std::string kind_of(const Json &args) {
  const auto it = args.find("kind");
  return it != args.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool gradient_map(const Json &args) { return kind_of(args) == "gradient_map"; }
bool color_balance(const Json &args) { return kind_of(args) == "color_balance"; }
bool photo_filter(const Json &args) { return kind_of(args) == "photo_filter"; }
bool replace_color(const Json &args) { return kind_of(args) == "replace_color"; }
bool posterize(const Json &args) { return kind_of(args) == "posterize"; }
bool threshold(const Json &args) { return kind_of(args) == "threshold"; }
bool curves(const Json &args) { return kind_of(args) == "curves"; }

bool deep_blur(const Json &args) {
  const std::string kind = kind_of(args);
  return kind == "gaussian_blur" || kind == "box_blur";
}

bool arbitrary_angle(const Json &args) {
  const auto it = args.find("rotation");
  return it != args.end() && it->is_string() && it->get<std::string>() == "arbitrary";
}

int depth_arg(const Json &args) {
  const auto it = args.find("depth");
  return it != args.end() && it->is_number_integer() ? it->get<int>() : 0;
}

bool to_eight(const Json &args) { return depth_arg(args) == 8; }
bool to_sixteen(const Json &args) { return depth_arg(args) == 16; }

bool deep_paste(const Json &args) { return depth_arg(args) == 16; }

bool curve_reproduces(const Json &args, const std::string &suffix) {
  const auto lut = args.find("lut" + suffix);
  if (lut == args.end()) {
    return true;
  }
  const auto points = args.find("points" + suffix);
  if (points == args.end() || !points->is_array() || points->size() < 2 || !lut->is_array() || lut->size() != 256) {
    return false;
  }
  std::vector<std::array<int, 2>> pts;
  for (const Json &pt : *points) {
    if (!pt.is_array() || pt.size() != 2 || !pt[0].is_number_integer() || !pt[1].is_number_integer()) {
      return false;
    }
    pts.push_back({pt[0].get<int>(), pt[1].get<int>()});
  }
  const std::array<std::uint8_t, 256> table = curve_lut(pts);
  for (std::size_t i = 0; i < 256; ++i) {
    if (!(*lut)[i].is_number_integer() || (*lut)[i].get<int>() != table[i]) {
      return false;
    }
  }
  return true;
}

bool curve_points(const Json &args) {
  return curves(args) && args.contains("points") && curve_reproduces(args, "") && curve_reproduces(args, "_red") &&
         curve_reproduces(args, "_green") && curve_reproduces(args, "_blue");
}

OpPrecision adjust_apply() {
  OpPrecision d{"adjust.apply", Writes::Pixels, {}};
  const auto measured = [](const char *when, PathMatch m, const char *bound) {
    return path(16, when, m, Bits::U16, Bits::F32, Bits::None, Bits::U16, LowBytes::Computed, bound, "",
                "precision_sixteen_bit_adjustments_read_both_planes");
  };
  d.paths = {
      measured("gradient map", gradient_map, "measured 0.507 LSB16"),
      measured("color balance", color_balance, "measured 0.528 LSB16"),
      measured("photo filter", photo_filter, "measured 0.521 LSB16"),
      measured("replace color", replace_color, "measured 0.510 LSB16"),
      path(16, "posterize", posterize, Bits::U16, Bits::F32, Bits::None, Bits::U16, LowBytes::Computed, "", "",
           "precision_sixteen_bit_posterize_matches_photoshop_on_sixteen_bit_values"),
      path(16, "threshold", threshold, Bits::U16, Bits::F32, Bits::None, Bits::U16, LowBytes::Computed, "",
           "Threshold compares 15-bit values (Photoshop's 16-bit rule); the output is black or white",
           "precision_sixteen_bit_threshold_matches_photoshop_on_fifteen_bit_values"),
      path(16, "curves from points", curve_points, Bits::U16, Bits::F32, Bits::F32, Bits::U16, LowBytes::Computed,
           "measured 0.507 LSB16", "", "precision_sixteen_bit_adjustments_read_both_planes"),
      path(16, "curves from a table", curves, Bits::U16, Bits::F32, Bits::U8, Bits::U16, LowBytes::Computed, "", "",
           "depth_property_identity_adjustments_keep_16_bit_values"),
      path(16, "", nullptr, Bits::U16, Bits::F32, Bits::None, Bits::U16, LowBytes::Computed, "measured 0.505 LSB16",
           "", "precision_adjust_invert_and_levels_match_float64"),
      plain8(Bits::U8, Bits::U8),
  };
  return d;
}

OpPrecision filter_apply() {
  OpPrecision d = eight("filter.apply", Bits::F32, Bits::U8, "deep_eight_bit_operators_keep_low_bytes_outside_their_write_mask");
  d.paths.insert(d.paths.begin(), path(16, "gaussian or box blur", deep_blur, Bits::U16, Bits::F32, Bits::F32, Bits::U16,
                                       LowBytes::Computed, "measured 0.512 LSB16", "",
                                       "precision_gaussian_and_box_blur_match_float64"));
  return d;
}

OpPrecision locked_variant(OpPrecision d, const char *when) {
  d.paths.insert(d.paths.end() - 1, path(16, when, nullptr, Bits::High8, Bits::F32, Bits::None, Bits::U8x257,
                                         LowBytes::FromHigh, kDerived, kEightBit, ""));
  return d;
}

OpPrecision image_rotate() {
  OpPrecision d{"image.rotate", Writes::Pixels, {}};
  d.paths = {
      path(16, "arbitrary angle", arbitrary_angle, Bits::High8, Bits::F32, Bits::U8, Bits::U8x257, LowBytes::Rebuilt,
           kDerived, kResampled, ""),
      path(16, "", nullptr, Bits::U16, Bits::Copy, Bits::None, Bits::U16, LowBytes::Moved, kExact, "", ""),
      plain8(Bits::Copy),
  };
  return d;
}

OpPrecision image_mode() {
  OpPrecision d{"image.mode", Writes::Pixels, {}};
  d.paths = {
      path(16, "to 8 bits", to_eight, Bits::U16, Bits::U16, Bits::None, Bits::U8, LowBytes::Dropped,
           "measured 0.498 LSB8", "", "precision_mode_sixteen_to_eight_rounds"),
      path(16, "", nullptr, Bits::U16, Bits::F32, Bits::None, Bits::U16, LowBytes::Computed, "", "", ""),
      path(8, "to 16 bits", to_sixteen, Bits::U8, Bits::Copy, Bits::None, Bits::U16, LowBytes::Moved, kExact, "",
           "deep_document_keeps_low_bytes"),
      plain8(Bits::F32),
  };
  return d;
}

OpPrecision pixels_paste() {
  OpPrecision d{"pixels.paste", Writes::Pixels, {}};
  d.paths = {
      path(16, "16-bit payload", deep_paste, Bits::U16, Bits::Copy, Bits::None, Bits::U16, LowBytes::Moved, kExact, "",
           "deep_reads_and_paste_carry_both_planes"),
      path(16, "", nullptr, Bits::U8, Bits::Copy, Bits::None, Bits::U8x257, LowBytes::Fresh, kSourceLoss,
           "pasted at 8 bits per channel", ""),
      plain8(Bits::Copy),
  };
  return d;
}

OpPrecision merge_down() {
  return OpPrecision{"layer.merge_down", Writes::Pixels,
                     {path(16, "", nullptr, Bits::U16, Bits::F32, Bits::F32, Bits::U16, LowBytes::Computed,
                           "measured 0.509 LSB16", "", "precision_merge_down_matches_float64"),
                      plain8(Bits::F32)}};
}
std::vector<OpPrecision> build_table() {
  std::vector<OpPrecision> t;
  for (const char *op :
       {"layer.delete", "layer.rename", "layer.color.set", "layer.link", "layer.unlink", "layer.reorder", "layer.move",
        "layer.group", "layer.ungroup", "artboard.create", "artboard.set", "layer.opacity.set", "layer.fill.set",
        "layer.blend.set", "layer.blend_if.set", "layer.clip.set", "layer.locks.set", "layer.visibility.set",
        "layer.style.set", "layer.effects.visible", "adjustment.create", "adjustment.update", "document.comps.set",
        "document.guides.set", "document.info.set", "document.global_light.set", "annotations.set",
        "image.assign_profile", "path.set", "path.rename", "path.delete", "path.from_selection", "vector_mask.add",
        "vector_mask.delete", "vector_mask.enable", "vector_mask.link", "vector_mask.properties", "mask.enable",
        "mask.link", "mask.properties", "mask.delete", "channel.delete", "channel.rename", "channel.options"}) {
    t.push_back(nothing(op));
  }
  for (const char *op :
       {"selection.from_mask", "selection.from_bitmap", "selection.translate", "selection.invert", "selection.clear",
        "selection.reselect", "selection.load", "mask.add", "layer.smart.mask.add", "layer.smart.mask.delete",
        "layer.smart.mask.set", "channel.save", "channel.create", "channel.duplicate", "quickmask.enter",
        "quickmask.exit"}) {
    t.push_back(masks(op));
  }
  for (const char *op : {"selection.set", "selection.from_path", "selection.feather", "selection.modify",
                         "selection.transform", "vector_mask.rasterize"}) {
    t.push_back(masks(op, Bits::F32));
  }
  for (const char *op : {"selection.wand", "selection.grow", "selection.quick", "selection.color_range",
                         "selection.focus_area", "selection.object", "selection.subject", "selection.refine",
                         "selection.from_alpha"}) {
    t.push_back(masks_from_pixels(op, Bits::F32));
  }
  t.push_back(masks_from_pixels("image.calculations", Bits::F32));
  for (const char *op : {"stroke.apply", "stroke.pattern", "stroke.remove", "patch.apply", "stroke.selection",
                         "filter.liquify", "fill.content_aware"}) {
    t.push_back(eight(op, Bits::F32, Bits::U8));
  }
  for (const char *op : {"red_eye.apply", "pixels.background_erase", "path.fill", "adjust.match_color", "image.apply",
                         "history.fade", "layer.matting", "fill.pattern", "mask.apply"}) {
    t.push_back(eight(op, Bits::F32));
  }
  t.push_back(eight("pixels.magic_erase", Bits::U8, Bits::U8));
  t.push_back(eight("fill.flood", Bits::F32, Bits::U8));
  t.push_back(eight("adjust.auto", Bits::U8, Bits::U8));
  t.push_back(filter_apply());
  t.push_back(eight("image.convert_profile", Bits::F32, Bits::F32));
  t.push_back(merge_down());
  for (const char *op : {"layer.transform", "layer.warp", "layer.perspective_warp", "layer.content_aware_scale"}) {
    t.push_back(warped(op, LowBytes::FromHigh));
  }
  for (const char *op : {"image.resize", "canvas.perspective_crop", "layers.auto_align", "layers.photomerge"}) {
    t.push_back(warped(op, LowBytes::Rebuilt));
  }
  t.push_back(rebuilt_eight("layers.auto_blend", Bits::High8));
  t.push_back(rebuilt_eight("layer.smart.filter.set", Bits::U8));
  t.push_back(rebuilt_eight("layer.smart.filter.delete", Bits::U8));
  t.push_back(image_rotate());
  for (const char *op : {"text.update", "shape.update", "fill_layer.update", "layer.rasterize"}) {
    t.push_back(rendered(op, LowBytes::Rebuilt));
  }
  for (const char *op : {"text.create", "shape.create", "fill_layer.create"}) {
    t.push_back(rendered(op, LowBytes::Fresh));
  }
  t.push_back(rendered("layer.effects.create_layers", LowBytes::Fresh, Bits::U8));
  t.push_back(decoded("layer.smart.convert", LowBytes::Rebuilt, Bits::Copy));
  t.push_back(decoded("layer.smart.replace", LowBytes::Rebuilt, Bits::Copy));
  t.push_back(decoded("image.place", LowBytes::Fresh, Bits::F32));
  t.push_back(decoded("layers.stack", LowBytes::Fresh, Bits::F32));
  t.push_back(OpPrecision{"layer.create", Writes::Pixels,
                          {path(16, "", nullptr, Bits::U8, Bits::None, Bits::None, Bits::U8x257, LowBytes::Fresh, kExact,
                                "", ""),
                           plain8(Bits::None)}});
  t.push_back(pixels_paste());
  t.push_back(moved("layer.translate", "deep_document_keeps_low_bytes"));
  t.push_back(moved("canvas.resize", "deep_document_keeps_low_bytes"));
  t.push_back(moved("canvas.crop", ""));
  t.push_back(moved("canvas.trim", "deep_trim_and_reveal_all_keep_both_bytes"));
  t.push_back(moved("canvas.reveal_all", "deep_trim_and_reveal_all_keep_both_bytes"));
  t.push_back(moved("layer.duplicate", ""));
  t.push_back(moved("history.snapshot.restore", ""));
  t.push_back(moved("pixels.move", "deep_pixels_move_carries_both_bytes", Bits::F32));
  t.push_back(moved("layer.via_copy", "deep_layer_via_copy_and_cut_keep_both_bytes", Bits::F32));
  t.push_back(locked_variant(deep("fill.apply", kExact, "deep_fill_changes_only_samples_inside_the_write_mask"),
                             "locked transparency"));
  t.push_back(locked_variant(deep("gradient.apply", "", "deep_gradient_renders_low_bytes", Bits::F32),
                             "locked transparency"));
  t.push_back(deep("pixels.clear", kExact, "deep_clear_with_a_feathered_selection_scales_alpha_only_inside_it"));
  t.push_back(deep("layer.merge", "measured 0.508 LSB16", "precision_merge_matches_float64", Bits::F32));
  t.push_back(deep("layer.stamp", "", "", Bits::F32));
  t.push_back(adjust_apply());
  t.push_back(image_mode());
  return t;
}

struct PrecisionTable {
  std::vector<OpPrecision> ops = build_table();
  std::unordered_map<std::string, const OpPrecision *> by_name;

  PrecisionTable() {
    for (const OpPrecision &d : ops) {
      by_name.emplace(d.op, &d);
    }
  }
};

const PrecisionTable &table() {
  static const PrecisionTable t;
  return t;
}

Json path_json(const PrecisionPath &p, Writes writes) {
  const bool pixels = writes == Writes::Pixels;
  const Bits storage = writes == Writes::Masks ? Bits::U8 : pixels ? (p.depth == 8 ? Bits::U8 : Bits::U16) : Bits::None;
  return Json{{"depth", p.depth},
              {"when", p.when},
              {"selectable", p.match != nullptr || p.when[0] == '\0'},
              {"storage", bits_name(storage)},
              {"input", bits_name(p.input)},
              {"compute", bits_name(p.compute)},
              {"intermediate", bits_name(p.intermediate)},
              {"output", bits_name(p.output)},
              {"low", low_bytes_name(p.low)},
              {"bound", p.bound},
              {"loss", p.loss},
              {"verified_by", p.verified_by}};
}

}

const std::vector<OpPrecision> &op_precision_table() { return table().ops; }

const OpPrecision *find_op_precision(const std::string &op) {
  const auto &by_name = table().by_name;
  const auto it = by_name.find(op);
  return it == by_name.end() ? nullptr : it->second;
}

const PrecisionPath *select_precision_path(const OpPrecision &decl, const Json &args, int depth) {
  for (const PrecisionPath &p : decl.paths) {
    if (p.depth != 0 && p.depth != depth) {
      continue;
    }
    if (p.match ? p.match(args) : p.when[0] == '\0') {
      return &p;
    }
  }
  return nullptr;
}

const PrecisionPath *fallback_precision_path(const OpPrecision &decl) {
  for (const PrecisionPath &p : decl.paths) {
    if (p.depth != 8 && low_from_high(p.low) && p.loss[0] != '\0') {
      return &p;
    }
  }
  return nullptr;
}

bool low_from_high(LowBytes low) { return low == LowBytes::FromHigh || low == LowBytes::Rebuilt; }

const char *writes_name(Writes writes) {
  switch (writes) {
  case Writes::Pixels:
    return "pixels";
  case Writes::Masks:
    return "masks";
  case Writes::Nothing:
    break;
  }
  return "nothing";
}

const char *bits_name(Bits bits) {
  switch (bits) {
  case Bits::U8:
    return "u8";
  case Bits::High8:
    return "high8";
  case Bits::U8x257:
    return "u8x257";
  case Bits::U16:
    return "u16";
  case Bits::F32:
    return "f32";
  case Bits::Copy:
    return "copy";
  case Bits::Vector:
    return "vector";
  case Bits::None:
    break;
  }
  return "none";
}

const char *low_bytes_name(LowBytes low) {
  switch (low) {
  case LowBytes::Moved:
    return "moved";
  case LowBytes::Computed:
    return "computed";
  case LowBytes::FromHigh:
    return "from_high";
  case LowBytes::Rebuilt:
    return "rebuilt";
  case LowBytes::Fresh:
    return "fresh";
  case LowBytes::Dropped:
    return "dropped";
  case LowBytes::None:
    break;
  }
  return "none";
}

Json op_precision_json() {
  Json ops = Json::array();
  for (const OpPrecision &d : op_precision_table()) {
    Json paths = Json::array();
    for (const PrecisionPath &p : d.paths) {
      paths.push_back(path_json(p, d.writes));
    }
    ops.push_back(Json{{"op", d.op}, {"writes", writes_name(d.writes)}, {"paths", std::move(paths)}});
  }
  return ops;
}

}
