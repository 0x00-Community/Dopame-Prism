#include "editor/document/psd/psd_document.hpp"
#include "editor/document/kernel/transaction.hpp"

#include "../../assets/psd/psd_descriptor_internal.hpp"
#include "psd_text_internal.hpp"

#include "editor/base/endian.hpp"
#include "editor/document/args/blend_if_args.hpp"
#include "editor/document/args/style_args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/psd/psd_layers.hpp"
#include "editor/document/psd/psd_smart.hpp"
#include "editor/document/psd/psd_text.hpp"
#include "editor/operators/composite/overflow.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/operators/style/fill_layer.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cstring>
#include <cmath>
#include <map>
#include <set>
#include <string>

namespace editor {

namespace {

constexpr std::uint32_t kProtectAll = 0x80000000u;

std::uint8_t locks_from_protect(std::uint32_t p) {
  if (p & kProtectAll) {
    return kLockAll;
  }
  return static_cast<std::uint8_t>((p & 1 ? kLockTransparent : 0) | (p & 2 ? kLockPixels : 0) |
                                   (p & 4 ? kLockPosition : 0));
}

std::uint32_t protect_from_locks(std::uint8_t locks) {
  return (locks & kLockTransparent ? 1u : 0u) | (locks & kLockPixels ? 2u : 0u) | (locks & kLockPosition ? 4u : 0u) |
         (locks & kLockAll ? kProtectAll : 0u);
}

std::uint8_t density_byte(double density) {
  return static_cast<std::uint8_t>(std::lround(std::clamp(density, 0.0, 1.0) * 255.0));
}

double density_from_byte(std::uint8_t byte) {
  const long percent = std::lround(byte * 100.0 / 255.0);
  return (percent * 255 + 50) / 100 == byte ? percent / 100.0 : byte / 255.0;
}

double feather_from_psd(double feather) { return std::isfinite(feather) ? std::clamp(feather, 0.0, 1000.0) : 0.0; }

bool density_kept(double density) { return density_from_byte(density_byte(density)) == density; }

constexpr std::size_t kMaxReportLines = 40;

struct BlendKey {
  const char *key;
  BlendMode mode;
};

constexpr BlendKey kBlendKeys[] = {
    {"norm", BlendMode::Normal},     {"mul ", BlendMode::Multiply},   {"scrn", BlendMode::Screen},
    {"over", BlendMode::Overlay},    {"dark", BlendMode::Darken},     {"lite", BlendMode::Lighten},
    {"div ", BlendMode::ColorDodge}, {"idiv", BlendMode::ColorBurn},  {"hLit", BlendMode::HardLight},
    {"sLit", BlendMode::SoftLight},  {"diff", BlendMode::Difference}, {"smud", BlendMode::Exclusion},
    {"lddg", BlendMode::LinearDodge}, {"diss", BlendMode::Dissolve},  {"lbrn", BlendMode::LinearBurn},
    {"dkCl", BlendMode::DarkerColor}, {"lgCl", BlendMode::LighterColor}, {"vLit", BlendMode::VividLight},
    {"lLit", BlendMode::LinearLight}, {"pLit", BlendMode::PinLight},  {"hMix", BlendMode::HardMix},
    {"fsub", BlendMode::Subtract},    {"fdiv", BlendMode::Divide},    {"hue ", BlendMode::Hue},
    {"sat ", BlendMode::Saturation},  {"colr", BlendMode::Color},     {"lum ", BlendMode::Luminosity}};

bool blend_from_key(const std::string &key, BlendMode &mode) {
  for (const BlendKey &b : kBlendKeys) {
    if (key == b.key) {
      mode = b.mode;
      return true;
    }
  }
  return false;
}

const char *key_from_blend(BlendMode mode) {
  for (const BlendKey &b : kBlendKeys) {
    if (b.mode == mode) {
      return b.key;
    }
  }
  return "norm";
}

class Report {
public:
  void preserved(const std::string &line) { add(preserved_, line); }
  void degraded(const std::string &line) { add(degraded_, line); }
  void lost(const std::string &line) { add(lost_, line); }

  Json json() const {
    return Json{{"preserved", lines(preserved_)}, {"degraded", lines(degraded_)}, {"lost", lines(lost_)}};
  }

private:
  struct Bucket {
    std::vector<std::string> items;
    std::size_t extra = 0;
  };

  static void add(Bucket &b, const std::string &line) {
    if (b.items.size() < kMaxReportLines) {
      b.items.push_back(line);
    } else {
      ++b.extra;
    }
  }

  static Json lines(const Bucket &b) {
    Json out = b.items;
    if (b.extra > 0) {
      out.push_back("… and " + std::to_string(b.extra) + " more");
    }
    return out;
  }

  Bucket preserved_;
  Bucket degraded_;
  Bucket lost_;
};

bool has_block(const PsdLayer &layer, std::initializer_list<const char *> keys) {
  for (const std::string &k : layer.blocks) {
    for (const char *key : keys) {
      if (k == key) {
        return true;
      }
    }
  }
  return false;
}

std::string adjustment_kind(const PsdLayer &layer) {
  static const std::pair<const char *, const char *> kKinds[] = {
      {"levl", "Levels"},          {"curv", "Curves"},         {"brit", "Brightness/Contrast"},
      {"hue2", "Hue/Saturation"},  {"hue ", "Hue/Saturation"}, {"blnc", "Color Balance"},
      {"vibA", "Vibrance"},        {"expA", "Exposure"},       {"mixr", "Channel Mixer"},
      {"selc", "Selective Color"}, {"thrs", "Threshold"},      {"post", "Posterize"},
      {"nvrt", "Invert"},          {"phfl", "Photo Filter"},   {"grdm", "Gradient Map"},
      {"blwh", "Black & White"},   {"clrL", "Color Lookup"}};
  for (const std::string &k : layer.blocks) {
    for (const auto &kind : kKinds) {
      if (k == kind.first) {
        return kind.second;
      }
    }
  }
  return "";
}

std::string quoted(const std::string &name) { return "'" + name + "'"; }

using Out = ByteWriter<std::vector<std::uint8_t>>;

void put_fixed(Out &out, double v) { out.i32(static_cast<std::int32_t>(std::lround(v * 16777216.0))); }

std::int16_t subpath_operation(const Json &sp, bool invert) {
  const std::string op = sp.value("op", std::string("add"));
  if (op == "subtract") {
    return invert ? 1 : 2;
  }
  if (op == "intersect") {
    return 3;
  }
  if (op == "exclude") {
    return 0;
  }
  return invert ? 2 : 1;
}

std::vector<std::uint8_t> path_records(const Json &subpaths, int width, int height, bool fill_all = false,
                                       bool operations = false) {
  std::vector<std::uint8_t> bytes;
  Out out(bytes);
  auto blank = [&](std::uint16_t selector) {
    out.u16(selector);
    out.zeros(24);
  };
  blank(6);
  out.u16(8);
  out.u16(fill_all ? 1 : 0);
  out.zeros(22);
  for (const Json &sp : subpaths) {
    const bool closed = sp.value("closed", false);
    const Json &anchors = sp["anchors"];
    out.u16(closed ? 0 : 3);
    out.u16(static_cast<std::uint16_t>(anchors.size()));
    out.u16(static_cast<std::uint16_t>(operations ? subpath_operation(sp, fill_all) : 0));
    out.zeros(20);
    for (const Json &a : anchors) {
      const double x = a[0], y = a[1], ix = a[2], iy = a[3], ox = a[4], oy = a[5];
      const double cross = (ix - x) * (oy - y) - (iy - y) * (ox - x);
      const double dot = (ix - x) * (ox - x) + (iy - y) * (oy - y);
      const bool linked = std::fabs(cross) < 1e-3 && dot <= 0.0;
      out.u16(closed ? (linked ? 1 : 2) : (linked ? 4 : 5));
      put_fixed(out, iy / height);
      put_fixed(out, ix / width);
      put_fixed(out, y / height);
      put_fixed(out, x / width);
      put_fixed(out, oy / height);
      put_fixed(out, ox / width);
    }
  }
  return bytes;
}

std::vector<std::uint8_t> guide_records(const Guides &guides) {
  std::vector<std::uint8_t> out(16);
  store_be32(out.data(), 1);
  store_be32(out.data() + 4, 576);
  store_be32(out.data() + 8, 576);
  store_be32(out.data() + 12, static_cast<std::uint32_t>(guides.h.size() + guides.v.size()));
  auto put = [&](double at, std::uint8_t direction) {
    std::uint8_t rec[5];
    store_be32(rec, static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(at * 32.0))));
    rec[4] = direction;
    out.insert(out.end(), rec, rec + 5);
  };
  for (double x : guides.v) {
    put(x, 0);
  }
  for (double y : guides.h) {
    put(y, 1);
  }
  return out;
}

Guides guides_from_records(const std::vector<std::uint8_t> &data) {
  Guides out;
  if (data.size() < 16) {
    return out;
  }
  const std::size_t count = load_be32(data.data() + 12);
  for (std::size_t i = 0; i < count && 16 + i * 5 + 5 <= data.size() && i < 1000; ++i) {
    const std::uint8_t *rec = data.data() + 16 + i * 5;
    const double at = static_cast<std::int32_t>(load_be32(rec)) / 32.0;
    (rec[4] == 0 ? out.v : out.h).push_back(std::round(at * 100.0) / 100.0);
  }
  return out;
}

Json subpaths_from_records(const std::vector<std::uint8_t> &data, int width, int height) {
  Json subpaths = Json::array();
  auto u16 = [&](std::size_t p) { return load_be16(data.data() + p); };
  auto fixed = [&](std::size_t p) {
    const std::uint32_t u = load_be32(data.data() + p);
    return static_cast<double>(static_cast<std::int32_t>(u)) / 16777216.0;
  };
  auto r2 = [](double v) { return std::round(v * 100.0) / 100.0; };
  Json current;
  std::size_t left = 0;
  for (std::size_t p = 0; p + 26 <= data.size(); p += 26) {
    const std::uint16_t sel = u16(p);
    if (sel == 0 || sel == 3) {
      if (!current.is_null() && !current["anchors"].empty()) {
        subpaths.push_back(current);
      }
      current = Json{{"closed", sel == 0}, {"anchors", Json::array()}};
      left = u16(p + 2);
    } else if (sel == 1 || sel == 2 || sel == 4 || sel == 5) {
      if (current.is_null() || left == 0) {
        continue;
      }
      const double iy = fixed(p + 2) * height, ix = fixed(p + 6) * width;
      const double y = fixed(p + 10) * height, x = fixed(p + 14) * width;
      const double oy = fixed(p + 18) * height, ox = fixed(p + 22) * width;
      current["anchors"].push_back(Json::array({r2(x), r2(y), r2(ix), r2(iy), r2(ox), r2(oy)}));
      --left;
    }
  }
  if (!current.is_null() && !current["anchors"].empty()) {
    subpaths.push_back(current);
  }
  return subpaths;
}

std::vector<std::uint8_t> vector_mask_block(const VectorMask &m, int width, int height) {
  std::vector<std::uint8_t> bytes;
  Out out(bytes);
  out.u16(0);
  out.u16(3);
  out.u16(0);
  out.u16(m.enabled ? 0 : 4);
  const std::vector<std::uint8_t> records = path_records(m.subpaths, width, height, m.invert, true);
  out.bytes(records.data(), records.size());
  return bytes;
}

std::uint8_t label_from_psd(const PsdLayer &l) {
  for (const PsdBlock &b : l.kept) {
    if (b.key == "lclr" && b.data.size() >= 2) {
      const std::uint16_t v = load_be16(b.data.data());
      return v < 8 ? static_cast<std::uint8_t>(v) : 0;
    }
  }
  return 0;
}

void put_blend_ranges(PsdOutLayer &out, const Layer &layer) {
  if (layer.blend_if.is_default()) {
    return;
  }
  out.blend_ranges.assign(40, 0);
  blend_if_to_psd(layer.blend_if, out.blend_ranges.data());
}

std::optional<Artboard> artboard_from_psd(const std::vector<PsdBlock> &blocks) {
  for (const char *key : {"artb", "artd", "abdd"}) {
    for (const PsdBlock &b : blocks) {
      if (b.key != key) {
        continue;
      }
      Descriptor d;
      std::string error;
      if (!read_versioned_descriptor(b.data, 0, d, error) || !d.contains("artboardRect")) {
        continue;
      }
      const Descriptor &r = d["artboardRect"];
      const double left = desc_number(r, "Left", 0.0);
      const double top = desc_number(r, "Top ", 0.0);
      const double right = desc_number(r, "Rght", 0.0);
      const double bottom = desc_number(r, "Btom", 0.0);
      Artboard a;
      a.rect = IRect{static_cast<int>(std::lround(left)), static_cast<int>(std::lround(top)),
                     static_cast<int>(std::lround(right - left)), static_cast<int>(std::lround(bottom - top))};
      if (a.rect.empty() || a.rect.w > kMaxCanvas || a.rect.h > kMaxCanvas) {
        continue;
      }
      const int kind = static_cast<int>(desc_number(d, "artboardBackgroundType", 1.0));
      a.background = kind >= 1 && kind <= 4 ? static_cast<ArtboardBackground>(kind) : ArtboardBackground::White;
      if (d.contains("Clr ")) {
        const Descriptor &c = d["Clr "];
        const char *keys[3] = {"Rd  ", "Grn ", "Bl  "};
        for (int k = 0; k < 3; ++k) {
          a.color[static_cast<std::size_t>(k)] =
              static_cast<std::uint8_t>(std::clamp(std::lround(desc_number(c, keys[k], 255.0)), 0L, 255L));
        }
      }
      if (d.contains("artboardPresetName") && d["artboardPresetName"].is_string()) {
        a.preset = d["artboardPresetName"].get<std::string>();
        while (!a.preset.empty() && a.preset.back() == '\0') {
          a.preset.pop_back();
        }
      }
      return a;
    }
  }
  return std::nullopt;
}

PsdBlock artboard_to_psd(const Artboard &a) {
  Descriptor d = desc_object("artboard");
  Descriptor rect = desc_object("classFloatRect");
  rect["Top "] = static_cast<double>(a.rect.y);
  rect["Left"] = static_cast<double>(a.rect.x);
  rect["Btom"] = static_cast<double>(a.rect.bottom());
  rect["Rght"] = static_cast<double>(a.rect.right());
  d["artboardRect"] = rect;
  d["guideIndeces"] = Descriptor::array();
  d["artboardPresetName"] = a.preset;
  Descriptor color = desc_object("RGBC");
  color["Rd  "] = static_cast<double>(a.color[0]);
  color["Grn "] = static_cast<double>(a.color[1]);
  color["Bl  "] = static_cast<double>(a.color[2]);
  d["Clr "] = color;
  d["artboardBackgroundType"] = static_cast<std::int64_t>(a.background);
  return PsdBlock{"artb", versioned_descriptor(d)};
}

void put_label(std::vector<PsdBlock> &blocks, std::uint8_t label) {
  if (label != 0) {
    blocks.push_back({"lclr", {0, label, 0, 0, 0, 0, 0, 0}});
  }
}

// `knko`: one byte (0 none, 1 shallow, 2 deep) and three bytes of padding (native.md §6.117).
void put_knockout(std::vector<PsdBlock> &blocks, std::uint8_t knockout) {
  if (knockout != kKnockoutNone) {
    blocks.push_back({"knko", {knockout, 0, 0, 0}});
  }
}

std::uint8_t knockout_from_psd(const PsdLayer &l) {
  for (const PsdBlock &b : l.kept) {
    if (b.key == "knko" && !b.data.empty()) {
      return b.data[0] == kKnockoutDeep ? kKnockoutDeep : b.data[0] == kKnockoutShallow ? kKnockoutShallow : kKnockoutNone;
    }
  }
  return kKnockoutNone;
}

// Every alpha sample of the layer inside the canvas is opaque (and its low byte too in a 16-bit layer), so the
// layer can be written without a transparency channel.
bool opaque_on_canvas(const Layer &layer, const IRect &canvas) {
  const bool deep = layer.low.width() == layer.raster.width() && layer.low.height() == layer.raster.height();
  for (int ty = 0; ty * kTileSize < canvas.bottom(); ++ty) {
    for (int tx = 0; tx * kTileSize < canvas.right(); ++tx) {
      const IRect cell = intersect(canvas, IRect{tx * kTileSize, ty * kTileSize, kTileSize, kTileSize});
      for (const Raster *plane : {&layer.raster, deep ? &layer.low : nullptr}) {
        if (!plane) {
          continue;
        }
        const Tile *t = plane->tile(tx, ty);
        if (!t) {
          if (plane == &layer.low) {
            continue;
          }
          return false;
        }
        for (int y = cell.y; y < cell.bottom(); ++y) {
          const std::uint8_t *row = t->px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride;
          for (int x = cell.x; x < cell.right(); ++x) {
            if (row[static_cast<std::size_t>(x - tx * kTileSize) * 4 + 3] != 255) {
              return false;
            }
          }
        }
      }
    }
  }
  return true;
}

bool key_in(const std::string &key, std::initializer_list<const char *> keys) {
  return std::any_of(keys.begin(), keys.end(), [&](const char *k) { return key == k; });
}

const std::set<std::string> kAdjustKeys = {"levl", "curv", "brit", "hue2", "blnc", "vibA", "expA", "mixr",
                                           "selc", "thrs", "post", "nvrt", "phfl", "blwh", "grdm", "CgEd"};

KeptGuard kept_guard(const std::string &key) {
  if (key_in(key, {"lyid", "shmd", "fxrp", "lyvr", "lnsr", "infx", "knko", "brst", "clbl", "tsly", "lmgm", "vmgm",
                   "cust", "artb", "artd", "abdd"})) {
    return KeptGuard::Free;
  }
  if (key_in(key, {"lfx2", "lrFX", "lmfx"})) {
    return KeptGuard::Style;
  }
  return KeptGuard::Pixels;
}

Json style_state(const Layer &layer) {
  return layer.style ? Json{{"style", style_json(*layer.style)}, {"hidden", layer.fx_hidden}} : Json();
}

Json link_state(const Layer &layer) {
  if (!layer.smart) {
    return Json();
  }
  const SmartObject &smart = *layer.smart;
  Json out{{"matrix", std::vector<double>(std::begin(smart.matrix.m), std::end(smart.matrix.m))}};
  if (const SmartFile *f = smart.file.get()) {
    out["file"] = Json{{"id", f->id}, {"name", f->name}, {"type", f->type}, {"sha256", to_hex(f->digest)},
                       {"embedded", f->data != nullptr}};
  }
  return out;
}

Json vector_mask_state(const Layer &layer) {
  if (!layer.vmask) {
    return Json();
  }
  Json out = vector_mask_json(*layer.vmask);
  out.erase("generation");
  return out;
}

int keep_blocks(Layer &layer, const PsdLayer &l, const std::set<std::string> &modelled) {
  auto kept = std::make_shared<LayerKept>();
  for (const PsdBlock &b : l.kept) {
    if (b.key != "lclr" && b.key != "knko" && modelled.count(b.key) == 0) {
      kept->blocks.push_back(make_kept(b.key, 0, "", kept_guard(b.key), b.data));
    }
  }
  if (kept->blocks.empty()) {
    return 0;
  }
  kept->layer_id = layer.id;
  kept->content = layer.content;
  kept->smart_version = layer.smart_version;
  kept->link = link_state(layer);
  kept->text = layer.text ? *layer.text : Json();
  kept->vector_mask = vector_mask_state(layer);
  kept->style = style_state(layer);
  layer.psd_kept = kept;
  return static_cast<int>(kept->blocks.size());
}

std::string key_list(const std::set<std::string> &keys) {
  std::string out;
  for (const std::string &k : keys) {
    out += (out.empty() ? "" : ", ") + k;
  }
  return out;
}

bool smart_key(const std::string &key) { return key == "SoLd" || key == "SoLE" || key == "PlLd"; }

constexpr std::int64_t kMaxTextIndex = 4096;

std::vector<PsdTextObject> dense_text_objects(const std::vector<std::pair<std::int64_t, PsdTextObject>> &slots) {
  std::int64_t count = 0;
  for (const auto &e : slots) {
    count = std::max(count, e.first + 1);
  }
  PsdTextObject blank;
  blank.text = "\r";
  blank.paragraphs = {1};
  blank.styles.emplace_back(Descriptor{{"FontSize", 12.0}}, 1);
  std::vector<PsdTextObject> out(static_cast<std::size_t>(count), blank);
  for (const auto &e : slots) {
    out[static_cast<std::size_t>(e.first)] = e.second;
  }
  return out;
}

struct KeptWriter {
  Report &report;
  int written = 0;
  std::set<std::string> keys;
  std::set<std::string> smart_ids;
  std::map<std::string, std::shared_ptr<const SmartFile>> smart_files;
  std::set<std::string> retired_ids{};
  std::set<std::string> placed_ids{};
  std::vector<std::vector<std::uint8_t>> effects{};
  bool effects_written = false;
  bool text_generated = false;
  bool text_rewrite = false;
  bool text_merge = false;
  std::vector<std::pair<std::int64_t, PsdTextObject>> merged_objects{};
  std::set<std::int64_t> text_indices_taken{};
  std::map<std::string, std::int64_t> text_index_of{};
  std::map<std::string, std::int64_t> kept_text_index{};
  std::int64_t text_next_index = 0;

  static bool pixels_kept(const Layer &layer) {
    if (!layer.psd_kept || layer.psd_kept->layer_id != layer.id) {
      return false;
    }
    const LayerKept &k = *layer.psd_kept;
    return layer.content == k.content && layer.smart_version == k.smart_version && link_state(layer) == k.link &&
           (layer.text ? *layer.text : Json()) == k.text && vector_mask_state(layer) == k.vector_mask;
  }

  static const KeptBlock *kept_tysh(const Layer &layer) {
    if (!layer.psd_kept || layer.psd_kept->layer_id != layer.id) {
      return nullptr;
    }
    for (const KeptBlock &b : layer.psd_kept->blocks) {
      if (b.key == "TySh") {
        return &b;
      }
    }
    return nullptr;
  }

  static const KeptBlock *kept_txt2(const DocState &state) {
    if (!state.psd_kept) {
      return nullptr;
    }
    for (const KeptBlock &g : state.psd_kept->globals) {
      if (g.key == "Txt2") {
        return &g;
      }
    }
    return nullptr;
  }

  void plan_text(const DocState &state) {
    bool path = false;
    bool changed = false;
    for (const Layer &layer : state.layers) {
      if (layer.text) {
        path = path || layer.text->contains("path");
        changed = changed || !pixels_kept(layer);
      }
    }
    const KeptBlock *txt2 = kept_txt2(state);
    const std::int64_t objects = txt2 ? txt2_object_count(*txt2->data) : -1;
    text_merge = changed && objects >= 0;
    text_rewrite = !text_merge && path && changed;
    if (text_rewrite) {
      report.degraded("document text data (Txt2) rebuilt so it can hold type on a path or in a shape; "
                      "type layers that were not edited keep their Photoshop type data");
    }
    if (!text_merge && !text_rewrite) {
      return;
    }
    text_next_index = text_merge ? objects : 0;
    for (const Layer &layer : state.layers) {
      const KeptBlock *tysh = layer.text ? kept_tysh(layer) : nullptr;
      const std::int64_t index = tysh ? tysh_text_index(*tysh->data) : -1;
      if (index < 0 || (text_merge && index >= objects) || index >= kMaxTextIndex) {
        continue;
      }
      if (pixels_kept(layer)) {
        text_indices_taken.insert(index);
        kept_text_index[layer.id] = index;
      } else {
        text_index_of[layer.id] = index;
      }
      if (text_rewrite) {
        text_next_index = std::max(text_next_index, index + 1);
      }
    }
  }

  bool text_object_free(std::int64_t index) const {
    return std::none_of(merged_objects.begin(), merged_objects.end(), [&](const auto &e) { return e.first == index; });
  }

  std::int64_t text_slot(const Layer &layer) {
    auto it = text_index_of.find(layer.id);
    if (it != text_index_of.end() && text_indices_taken.insert(it->second).second) {
      return it->second;
    }
    return text_next_index++;
  }

  bool attach(PsdOutLayer &o, const Layer &layer) {
    if (!layer.psd_kept || layer.psd_kept->layer_id != layer.id) {
      return false;
    }
    const LayerKept &k = *layer.psd_kept;
    const bool pixels = pixels_kept(layer);
    const bool style = style_state(layer) == k.style;
    std::set<std::string> dropped;
    bool style_kept = false;
    for (const KeptBlock &b : k.blocks) {
      const bool ok = b.guard == KeptGuard::Free || (b.guard == KeptGuard::Pixels && pixels) ||
                      (b.guard == KeptGuard::Style && style);
      if (!ok) {
        const bool rasterized = smart_key(b.key) && !layer.smart && layer.smart_version != k.smart_version;
        if (smart_key(b.key)) {
          retired_ids.insert(psd_smart_id(b.key, *b.data));
        }
        if (!(layer.smart && smart_key(b.key)) && !rasterized && !(layer.text && b.key == "TySh")) {
          dropped.insert(b.key);
        }
        continue;
      }
      o.kept.push_back({b.key, *b.data});
      keys.insert(b.key);
      ++written;
      style_kept = style_kept || b.guard == KeptGuard::Style;
      if (smart_key(b.key)) {
        const std::string id = psd_smart_id(b.key, *b.data);
        if (!id.empty()) {
          smart_ids.insert(id);
        }
        if (b.key == "SoLd") {
          placed_ids.insert(psd_placed_id(*b.data));
        }
      }
    }
    if (!dropped.empty()) {
      report.degraded("layer " + quoted(layer.name) + ": Photoshop data not written because the layer changed since it was opened (" +
                      key_list(dropped) + ")");
    }
    return style_kept;
  }

  void documents(const DocState &state, std::vector<PsdResource> &resources, std::vector<PsdBlock> *globals) {
    std::vector<std::uint8_t> linked;
    std::set<std::string> placed;
    if (state.psd_kept) {
      kept_documents(*state.psd_kept, state, resources, globals, linked, placed);
    }
    if (!globals) {
      return;
    }
    if (text_rewrite && !merged_objects.empty()) {
      globals->push_back({"Txt2", build_txt2(dense_text_objects(merged_objects))});
    }
    for (const auto &entry : smart_files) {
      const std::vector<std::uint8_t> bytes = psd_linked_entry(*entry.second);
      append_linked_entry(linked, bytes.data(), bytes.size());
    }
    if (!linked.empty()) {
      globals->push_back({"lnk2", std::move(linked)});
    }
    if (!effects.empty() && !effects_written) {
      std::vector<std::uint8_t> block = psd_filter_effects_block();
      for (const std::vector<std::uint8_t> &e : effects) {
        append_filter_effect(block, e.data(), e.size());
      }
      globals->push_back({"FEid", std::move(block)});
      ++written;
    }
  }

  std::vector<std::uint8_t> merged_effects(const std::vector<std::uint8_t> &kept_block) {
    std::vector<std::uint8_t> block(kept_block.begin(), kept_block.begin() + std::min<std::size_t>(4, kept_block.size()));
    for (const PsdFilterEffect &e : psd_filter_effects(kept_block, false)) {
      if (placed_ids.count(e.id) != 0) {
        append_filter_effect(block, kept_block.data() + e.entry, e.entry_size);
      }
    }
    for (const std::vector<std::uint8_t> &e : effects) {
      append_filter_effect(block, e.data(), e.size());
    }
    effects_written = true;
    return block;
  }

  void kept_documents(const DocKept &k, const DocState &state, std::vector<PsdResource> &resources,
                      std::vector<PsdBlock> *globals, std::vector<std::uint8_t> &linked, std::set<std::string> &placed) {
    const bool resized = k.width != state.width || k.height != state.height;
    std::set<std::string> dropped;
    for (const KeptBlock &r : k.resources) {
      if (resized && (r.id == 1025 || r.id == 1050 || r.id == 1080)) {
        dropped.insert("resource " + std::to_string(r.id));
        continue;
      }
      resources.push_back({r.id, r.name, *r.data});
      ++written;
    }
    const bool type = keys.count("TySh") != 0 || keys.count("tySh") != 0;
    const bool smart = keys.count("SoLd") != 0 || keys.count("PlLd") != 0 || keys.count("SoLE") != 0;
    const auto retired = [&](const PsdLinkedFile &f) { return retired_ids.count(f.id) != 0 && smart_ids.count(f.id) == 0; };
    for (const KeptBlock &g : k.globals) {
      if (globals && ((psd_linked_key(g.key) && smart_files.empty()) || g.key == "lnkE")) {
        const std::vector<PsdLinkedFile> files = psd_linked_files(*g.data);
        if (!smart || (!files.empty() && std::all_of(files.begin(), files.end(), retired))) {
          continue;
        }
        if (std::none_of(files.begin(), files.end(), retired)) {
          globals->push_back({g.key, *g.data});
        } else {
          std::vector<std::uint8_t> block;
          for (const PsdLinkedFile &f : files) {
            if (!retired(f)) {
              append_linked_entry(block, g.data->data() + f.entry, f.entry_size);
            }
          }
          globals->push_back({g.key, std::move(block)});
        }
        ++written;
        continue;
      }
      if (globals && psd_linked_key(g.key)) {
        bool used = false;
        for (const PsdLinkedFile &f : psd_linked_files(*g.data)) {
          if (!f.kind.empty() && smart_ids.count(f.id) != 0 && smart_files.count(f.id) == 0 &&
              placed.insert(f.id).second) {
            append_linked_entry(linked, g.data->data() + f.entry, f.entry_size);
            used = true;
          }
        }
        written += used ? 1 : 0;
        continue;
      }
      if (globals && (g.key == "FEid" || g.key == "FXid") && !effects.empty()) {
        if (!effects_written) {
          globals->push_back({g.key, merged_effects(*g.data)});
          ++written;
        }
        continue;
      }
      if (g.key == "Txt2" && text_rewrite) {
        continue;
      }
      if (globals && g.key == "Txt2" && text_merge) {
        globals->push_back({g.key, merged_objects.empty() ? *g.data : merge_txt2(*g.data, merged_objects)});
        ++written;
        continue;
      }
      if (globals && g.key == "Txt2" && text_generated) {
        report.degraded("Photoshop's document text data (Txt2) not written because type layers changed; "
                        "Photoshop rebuilds it from the layers");
        continue;
      }
      if (!globals || (g.key == "Txt2" && !type)) {
        continue;
      }
      globals->push_back({g.key, *g.data});
      ++written;
    }
    if (!dropped.empty()) {
      report.degraded("Photoshop data that depends on the canvas size not written (" + key_list(dropped) + ")");
    }
  }
};

std::optional<VectorMask> vector_mask_from_psd(const PsdLayer &l, int width, int height, bool &approximated) {
  for (const PsdBlock &b : l.kept) {
    if ((b.key != "vmsk" && b.key != "vsms") || b.data.size() < 8) {
      continue;
    }
    const std::uint32_t flags = load_be32(b.data.data() + 4);
    const std::vector<std::uint8_t> records(b.data.begin() + 8, b.data.end());
    bool fill_all = false;
    std::vector<std::int16_t> ops;
    for (std::size_t p = 0; p + 26 <= records.size(); p += 26) {
      const std::uint16_t selector = load_be16(records.data() + p);
      if (selector == 8) {
        fill_all = load_be16(records.data() + p + 2) == 1;
      } else if (selector == 0 || selector == 3) {
        ops.push_back(static_cast<std::int16_t>(load_be16(records.data() + p + 4)));
      }
    }
    VectorMask m;
    m.subpaths = subpaths_from_records(records, width, height);
    const bool all_subtract =
        !ops.empty() && std::all_of(ops.begin(), ops.end(), [](std::int16_t o) { return o == 2 || o == -1; });
    m.invert = ((flags & 1u) != 0) != (ops.empty() ? fill_all : all_subtract);
    if (!all_subtract) {
      for (std::size_t i = 0; i < ops.size() && i < m.subpaths.size(); ++i) {
        const std::int16_t o = ops[i] == -1 && i > 0 ? ops[i - 1] : ops[i];
        if (o == 2) {
          m.subpaths[i]["op"] = "subtract";
        } else if (o == 3) {
          m.subpaths[i]["op"] = "intersect";
        } else if (o == 0 && i > 0) {
          m.subpaths[i]["op"] = "exclude";
        } else if (o != 1 && o != 0 && o != -1) {
          approximated = true;
        }
      }
    }
    m.enabled = (flags & 4u) == 0;
    return m;
  }
  return std::nullopt;
}

void import_extras(const PsdDocument &psd, DocState &state, Report &report, ThreadPool &pool) {
  const int w = state.width;
  const int h = state.height;
  const std::size_t alphas = std::max(psd.alpha_planes.size(), psd.alpha_sources.size());
  for (std::size_t i = 0; i < alphas && i < psd.alpha_names.size(); ++i) {
    std::vector<std::uint8_t> decoded;
    if (i < psd.alpha_sources.size()) {
      std::string error;
      if (!psd_alpha_bytes(psd, i, decoded, error)) {
        throw PsdDecodeError(StatusCode::InvalidArgument, error);
      }
    }
    const std::vector<std::uint8_t> &plane = i < psd.alpha_sources.size() ? decoded : psd.alpha_planes[i];
    if (plane.size() != static_cast<std::size_t>(w) * static_cast<std::size_t>(h)) {
      continue;
    }
    AlphaChannel ch;
    ch.id = "C" + std::to_string(state.channels.size() + 1);
    ch.name = psd.alpha_names[i];
    ch.mask.value = 0;
    ch.mask.grid = mask_from_bytes(w, h, 0, IRect{0, 0, w, h}, plane.data(), static_cast<std::size_t>(w), pool);
    state.channels.push_back(std::move(ch));
  }
  if (!state.channels.empty()) {
    report.preserved(std::to_string(state.channels.size()) + " alpha channels");
  }
  int paths = 0;
  for (const PsdResource &res : psd.paths) {
    Json subpaths = subpaths_from_records(res.data, w, h);
    if (subpaths.empty()) {
      continue;
    }
    PathItem item;
    item.id = "P" + std::to_string(state.paths.size() + 1);
    item.name = res.name.empty() ? "Path " + std::to_string(state.paths.size() + 1) : res.name;
    try {
      item.subpaths = parse_subpaths(subpaths);
    } catch (const Error &) {
      report.degraded("path '" + item.name + "' could not be read");
      continue;
    } catch (const Json::exception &) {
      report.degraded("path '" + item.name + "' could not be read");
      continue;
    }
    state.paths.push_back(std::move(item));
    ++paths;
  }
  if (paths > 0) {
    report.preserved(std::to_string(paths) + " paths");
  }
  state.guides = guides_from_records(psd.guides);
  if (!psd.xmp.empty()) {
    state.info = info_from_xmp(std::string(psd.xmp.begin(), psd.xmp.end()));
    if (!state.info.empty()) {
      report.preserved("file info (XMP)");
    }
  }
  if (!state.guides.h.empty() || !state.guides.v.empty()) {
    report.preserved(std::to_string(state.guides.h.size() + state.guides.v.size()) + " guides");
  }
  if (!psd.resources.empty() || !psd.globals.empty()) {
    auto kept = std::make_shared<DocKept>();
    kept->width = w;
    kept->height = h;
    for (const PsdResource &r : psd.resources) {
      kept->resources.push_back(make_kept("", r.id, r.name, KeptGuard::Free, r.data));
    }
    for (const PsdBlock &g : psd.globals) {
      kept->globals.push_back(make_kept(g.key, 0, "", KeptGuard::Free, g.data));
    }
    state.psd_kept = kept;
    report.preserved(std::to_string(psd.resources.size()) + " image resources and " + std::to_string(psd.globals.size()) +
                     " document data blocks the editor does not model, written back on PSD export");
  }
}

void import_streamed_pixels(const PsdDocument &psd, const PsdLayer &l, Layer &layer, bool deep, ThreadPool &pool) {
  const IRect px = l.pixels;
  const bool inside = !px.empty() && intersect(px, IRect{0, 0, layer.raster.width(), layer.raster.height()}) == px;
  Raster full;
  Raster full_low;
  if (!inside && !px.empty()) {
    full = Raster(px.w, px.h);
    if (deep) {
      full_low = Raster(px.w, px.h);
    }
  }
  Raster &target = inside ? layer.raster : full;
  Raster &target_low = inside ? layer.low : full_low;
  const int ox = inside ? px.x : 0;
  const int oy = inside ? px.y : 0;
  const RowSink low = [&](int y, int rows, const std::uint8_t *src, std::size_t stride) {
    write_plane(target_low, ox, oy + y, src, px.w, rows, stride, pool);
  };
  std::string error;
  if (!psd_layer_rows(
          psd, l,
          [&](int y, int rows, const std::uint8_t *src, std::size_t stride) {
            write_pixels(target, ox, oy + y, src, px.w, rows, stride, pool);
          },
          deep ? &low : nullptr, error, pool)) {
    throw PsdDecodeError(StatusCode::InvalidArgument, error);
  }
  if (inside || px.empty()) {
    return;
  }
  if (deep) {
    scatter_content_deep(full, full_low, px, layer.raster, layer.low, layer.outside, layer.low_outside, pool);
  } else {
    layer.outside = scatter_content(full, px, layer.raster, pool);
  }
}

}

namespace {

struct PsdImporter {
  PsdImporter(const PsdDocument &document, DocState &doc_state, std::uint64_t &layer_ids, std::uint64_t &clock,
              ThreadPool &threads, TextEngine &text_engine)
      : psd(document), state(doc_state), next_layer_id(layer_ids), generation_clock(clock), pool(threads),
        engine(text_engine), w(doc_state.width), h(doc_state.height), streamed(document.pixels == PsdPixels::Streamed) {}

  void report_format() {
    if (psd.version == 2) {
      report.preserved("large document format (PSB)");
    }
    if (psd.depth == 16) {
      report.preserved("16 bits per channel");
    }
    if (psd.color_mode == 1) {
      report.preserved("Grayscale mode");
    }
    if (psd.color_mode == 0) {
      report.preserved("Bitmap mode");
    }
    if (psd.color_mode == 2) {
      report.preserved("Indexed Color mode (" + std::to_string(psd.palette.size()) + " colors)");
    }
  }

  BlendIf ranges_of(const PsdLayer &l) {
    BlendIf bi = blend_if_from_psd(l.blend_ranges.data(), l.blend_ranges.size());
    if (psd.color_mode == 3 || bi.is_default()) {
      return bi;
    }
    if (psd.color_mode == 1) {
      BlendIf gray;
      gray.ranges[kBlendIfGray] = bi.ranges[kBlendIfRed];
      return gray;
    }
    report.degraded("layer " + quoted(l.name) + ": Blend If ranges of this color mode are not applied");
    return BlendIf{};
  }

  Layer new_layer(const std::string &name) {
    Layer layer;
    layer.id = "L" + std::to_string(++next_layer_id);
    layer.name = name;
    layer.generation = ++generation_clock;
    layer.content = layer.generation;
    layer.raster = Raster(w, h);
    return layer;
  }

  const std::vector<std::uint8_t> &mask_bytes(const PsdMask &m, std::vector<std::uint8_t> &bytes) {
    if (!m.deferred) {
      return m.bytes;
    }
    decoded.insert(&m);
    std::string error;
    if (!psd_mask_bytes(psd, m, bytes, error)) {
      throw PsdDecodeError(StatusCode::InvalidArgument, error);
    }
    return bytes;
  }

  LayerMask pixel_mask(const PsdMask &m) {
    LayerMask mask;
    mask.value = m.default_color;
    mask.enabled = !m.disabled;
    mask.generation = ++generation_clock;
    std::vector<std::uint8_t> scratch;
    const std::vector<std::uint8_t> &bytes = mask_bytes(m, scratch);
    mask.grid = mask_from_bytes(w, h, mask.value, m.rect, bytes.data(), static_cast<std::size_t>(m.rect.w), pool);
    return mask;
  }

  bool import_masks(Layer &layer, const PsdLayer &l, const std::string &what) {
    bool approximated = false;
    if (std::optional<VectorMask> vm = vector_mask_from_psd(l, w, h, approximated)) {
      vm->density = density_from_byte(l.mask_params.vector_density);
      vm->feather = feather_from_psd(l.mask_params.vector_feather);
      layer.vmask = std::move(*vm);
      ++vector_masks;
      if (approximated) {
        report.degraded(what + ": vector mask shape operations combined as one area");
      }
    } else if (has_block(l, {"vmsk", "vsms"})) {
      report.degraded(what + ": vector mask ignored");
    }
    const PsdMask *pixel = l.has_real_mask                                  ? &l.real_mask
                           : l.has_mask && !(l.mask.from_render && layer.vmask) ? &l.mask
                                                                                : nullptr;
    if (!pixel) {
      return false;
    }
    layer.mask = pixel_mask(*pixel);
    layer.mask->density = density_from_byte(l.mask_params.user_density);
    layer.mask->feather = feather_from_psd(l.mask_params.user_feather);
    return true;
  }

  static std::set<std::string> modelled_masks(const Layer &layer, std::set<std::string> keys) {
    if (layer.vmask) {
      keys.insert({"vmsk", "vsms"});
    }
    return keys;
  }

  Json import_flat() {
    Layer layer = new_layer("Background");
    if (streamed) {
      if (psd.composite.present && psd.composite.low) {
        layer.low = Raster(w, h);
      }
      const RowSink low = [&](int y, int rows, const std::uint8_t *src, std::size_t stride) {
        write_plane(layer.low, 0, y, src, w, rows, stride, pool);
      };
      std::string error;
      if (!psd_composite_rows(
              psd,
              [&](int y, int rows, const std::uint8_t *src, std::size_t stride) {
                write_pixels(layer.raster, 0, y, src, w, rows, stride, pool);
              },
              &low, error, pool)) {
        throw PsdDecodeError(StatusCode::InvalidArgument, error);
      }
    }
    if (!psd.merged.empty()) {
      write_pixels(layer.raster, 0, 0, psd.merged.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
    }
    if (!psd.merged_low.empty()) {
      layer.low = Raster(w, h);
      write_plane(layer.low, 0, 0, psd.merged_low.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
    }
    state.layers.push_back(std::move(layer));
    report.preserved("flattened image");
    import_extras(psd, state, report, pool);
    return report.json();
  }

  void collect_linked() {
    for (const PsdBlock &g : psd.globals) {
      if (psd_linked_key(g.key) || g.key == "lnkE") {
        const std::vector<PsdLinkedFile> files = psd_linked_files(g.data);
        linked.insert(linked.end(), files.begin(), files.end());
      }
      if (g.key == "Txt2") {
        text_frames = text_frames_from_psd(g.data);
      }
      if (g.key == "FEid" || g.key == "FXid") {
        std::vector<PsdFilterEffect> found = psd_filter_effects(g.data, true);
        effects.insert(effects.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
      }
    }
  }

  void import_group(const PsdLayer &l) {
    Layer group;
    group.id = open.empty() ? "L" + std::to_string(++next_layer_id) : open.back();
    if (!open.empty()) {
      open.pop_back();
    }
    group.group = true;
    group.name = l.name;
    group.color_label = label_from_psd(l);
    group.visible = l.visible;
    group.opacity = l.opacity / 255.0;
    group.fill = l.fill / 255.0;
    group.blend_if = ranges_of(l);
    group.locks = locks_from_protect(l.protect);
    group.clipped = l.clipping;
    group.knockout = knockout_from_psd(l);
    group.generation = ++generation_clock;
    group.content = group.generation;
    group.raster = Raster(w, h);
    group.parent = open.empty() ? "" : open.back();
    if (import_masks(group, l, "group " + quoted(l.name))) {
      ++masks;
    }
    if (l.blend_key == "pass") {
      group.pass_through = true;
    } else {
      group.pass_through = false;
      if (!blend_from_key(l.blend_key, group.blend)) {
        report.degraded("group " + quoted(l.name) + ": blend mode '" + l.blend_key + "' replaced by Normal");
      }
    }
    std::set<std::string> modelled = modelled_masks(group, {});
    if (open.empty()) {
      group.artboard = artboard_from_psd(l.kept);
    }
    if (group.artboard) {
      modelled.insert({"artb", "artd", "abdd"});
      ++artboards;
    }
    kept_blocks += keep_blocks(group, l, modelled);
    state.layers.push_back(std::move(group));
    ++groups;
  }

  void import_adjustment(const PsdLayer &l, const std::string &name, const PsdAdjustImport &adj) {
    Layer layer = new_layer(l.name);
    layer.color_label = label_from_psd(l);
    layer.parent = open.empty() ? "" : open.back();
    layer.visible = l.visible;
    layer.opacity = l.opacity / 255.0;
    layer.blend_if = ranges_of(l);
    layer.locks = locks_from_protect(l.protect);
    layer.clipped = l.clipping;
    layer.knockout = knockout_from_psd(l);
    layer.adjust = adj.params;
    if (psd.color_mode == 1) {
      AdjustParams &p = *layer.adjust;
      p.channel_levels[1] = p.channel_levels[2] = p.channel_levels[0];
      p.curves[1] = p.curves[2] = p.curves[0];
    }
    if (!blend_from_key(l.blend_key, layer.blend)) {
      report.degraded("adjustment layer " + name + ": blend mode '" + l.blend_key + "' replaced by Normal");
    }
    if (!import_masks(layer, l, "adjustment layer " + name)) {
      layer.mask = make_layer_mask(MaskSource::RevealAll, nullptr, w, h, pool);
    }
    for (const std::string &note : adj.notes) {
      report.degraded("adjustment layer " + name + " (" + adj.name + "): " + note);
    }
    kept_blocks += keep_blocks(layer, l, modelled_masks(layer, kAdjustKeys));
    state.layers.push_back(std::move(layer));
    ++adjustments;
  }

  void import_layer_pixels(const PsdLayer &l, Layer &layer, bool deep) {
    if (streamed) {
      import_streamed_pixels(psd, l, layer, deep, pool);
    } else if (!l.pixels.empty() && intersect(l.pixels, IRect{0, 0, w, h}) == l.pixels) {
      write_pixels(layer.raster, l.pixels.x, l.pixels.y, l.rgba.data(), l.pixels.w, l.pixels.h,
                   static_cast<std::size_t>(l.pixels.w) * 4, pool);
      if (deep) {
        write_plane(layer.low, l.pixels.x, l.pixels.y, l.rgba_low.data(), l.pixels.w, l.pixels.h,
                    static_cast<std::size_t>(l.pixels.w) * 4, pool);
      }
    } else if (!l.pixels.empty()) {
      Raster full(l.pixels.w, l.pixels.h);
      write_pixels(full, 0, 0, l.rgba.data(), l.pixels.w, l.pixels.h, static_cast<std::size_t>(l.pixels.w) * 4, pool);
      if (deep) {
        Raster low(l.pixels.w, l.pixels.h);
        write_plane(low, 0, 0, l.rgba_low.data(), l.pixels.w, l.pixels.h, static_cast<std::size_t>(l.pixels.w) * 4,
                    pool);
        scatter_content_deep(full, low, l.pixels, layer.raster, layer.low, layer.outside, layer.low_outside, pool);
      } else {
        layer.outside = scatter_content(full, l.pixels, layer.raster, pool);
      }
    }
  }

  void import_text(const PsdLayer &l, Layer &layer, const std::string &name) {
    const PsdTextImport text = text_from_psd(l, engine, &text_frames);
    if (text.ok) {
      layer.text = text.spec;
      ++layer.text_version;
      ++type_layers;
      for (const std::string &note : text.notes) {
        report.degraded("type layer " + name + ": " + note);
      }
    } else if (text.found) {
      report.degraded("type layer " + name + " imported as pixels (" + text.why + ")");
    }
  }

  void import_smart(const PsdLayer &l, Layer &layer, const std::string &name) {
    const PsdSmartImport smart = smart_from_psd(l, PsdSmartContext{linked, effects, w, h}, smart_cache, pool, engine);
    if (smart.smart) {
      if (smart.smart->mask) {
        auto stamped = std::make_shared<SmartObject>(*smart.smart);
        stamped->mask->generation = ++generation_clock;
        layer.smart = std::move(stamped);
      } else {
        layer.smart = smart.smart;
      }
      ++layer.smart_version;
      ++smart_objects;
      smart_filters += static_cast<int>(layer.smart->filters.size());
      filter_masks += layer.smart->mask ? 1 : 0;
      for (const std::string &note : smart.notes) {
        report.degraded("smart object " + name + ": " + note);
      }
    } else if (smart.link && !layer.outside) {
      auto cached = std::make_shared<SmartObject>();
      cached->source = layer.raster;
      cached->file = smart.link;
      layer.smart = std::move(cached);
      ++layer.smart_version;
      ++linked_objects;
      report.degraded("smart object " + name + " links to " +
                      quoted(smart.link->name.empty() ? smart.link->id : smart.link->name) +
                      ", which is not in the file; its cached pixels are kept with the link and can be transformed, "
                      "but its contents cannot be edited or updated");
    } else if (smart.found) {
      report.degraded("smart object " + name + " imported as pixels (" + smart.why + ")");
    }
  }

  bool shape_in_pixels(const PsdLayer &l, const Layer &layer) const {
    return l.irrelevant && psd.depth == 8 && layer.vmask && layer.vmask->enabled && layer.vmask->density == 1.0 &&
           layer.vmask->feather == 0.0 && !intersect(l.pixels, IRect{0, 0, w, h}).empty();
  }

  void import_fill(const PsdLayer &l, Layer &layer, const std::string &name) {
    const PsdFillImport fill = fill_from_psd(l.kept);
    if (fill.found && fill.ok) {
      layer.fill_layer = fill.spec;
      const IRect stored = intersect(l.pixels, IRect{0, 0, w, h});
      if (shape_in_pixels(l, layer)) {
        layer.vmask->in_pixels = true;
        layer.outside.reset();
        layer.low_outside.reset();
        ++fills;
        ++shapes_in_pixels;
        return;
      }
      Raster rendered = render_fill_layer(fill.spec, w, h, pool);
      if (!stored.empty() && !layer.vmask) {
        const std::size_t stride = static_cast<std::size_t>(stored.w) * 4;
        std::vector<std::uint8_t> kept(stride * static_cast<std::size_t>(stored.h));
        read_pixels(layer.raster, stored, kept.data(), stride, pool);
        write_pixels(rendered, stored.x, stored.y, kept.data(), stored.w, stored.h, stride, pool);
      }
      layer.raster = std::move(rendered);
      layer.outside.reset();
      layer.low_outside.reset();
      for (const std::string &note : fill.notes) {
        report.degraded("fill layer " + name + ": " + note);
      }
      ++fills;
    } else if (has_block(l, {"SoCo", "GdFl", "PtFl"})) {
      report.degraded("fill layer " + name + " imported as pixels" +
                      (fill.notes.empty() ? std::string() : " (" + fill.notes.front() + ")"));
    }
  }

  void import_style(const PsdLayer &l, Layer &layer, const std::string &name) {
    const PsdStyleImport fx = style_from_psd(l.kept);
    if (fx.found && fx.ok) {
      if (fx.style.any_enabled()) {
        layer.style = fx.style;
        layer.fx_hidden = fx.hidden;
        ++layer.style_version;
        ++styled;
      }
      for (const std::string &note : fx.notes) {
        report.degraded("layer " + name + " effects: " + note);
      }
    } else if (has_block(l, {"lfx2", "lrFX", "lmfx"})) {
      report.lost("layer " + name + ": layer effects" +
                  (fx.notes.empty() ? std::string() : " (" + fx.notes.front() + ")"));
    }
  }

  void import_pixel_layer(const PsdLayer &l, const std::string &name) {
    Layer layer = new_layer(l.name);
    layer.color_label = label_from_psd(l);
    layer.parent = open.empty() ? "" : open.back();
    layer.visible = l.visible;
    layer.opacity = l.opacity / 255.0;
    layer.fill = l.fill / 255.0;
    layer.blend_if = ranges_of(l);
    layer.locks = locks_from_protect(l.protect);
    if (!blend_from_key(l.blend_key, layer.blend)) {
      report.degraded("layer " + name + ": blend mode '" + l.blend_key + "' replaced by Normal");
    }
    const bool deep = streamed ? psd.depth == 16 && !l.pixels.empty() : !l.rgba_low.empty();
    if (deep) {
      layer.low = Raster(w, h);
    }
    import_layer_pixels(l, layer, deep);
    if (l.pixels.w * static_cast<std::int64_t>(l.pixels.h) != l.rect.w * static_cast<std::int64_t>(l.rect.h)) {
      report.degraded("layer " + name + ": pixels outside the canvas cropped");
    }
    if (import_masks(layer, l, "layer " + name)) {
      ++masks;
    }
    import_text(l, layer, name);
    import_smart(l, layer, name);
    import_fill(l, layer, name);
    import_style(l, layer, name);
    if (!layer.fill_layer && !layer.text && !layer.smart && shape_in_pixels(l, layer)) {
      layer.vmask->in_pixels = true;
      ++shapes_in_pixels;
    }
    layer.clipped = l.clipping;
    layer.knockout = knockout_from_psd(l);
    layer.background = !l.transparency && open.empty() && state.layers.empty() && !layer.text && !layer.smart &&
                       !layer.fill_layer;
    std::set<std::string> modelled = modelled_masks(layer, {});
    if (layer.fill_layer) {
      modelled.insert({"SoCo", "GdFl"});
    }
    kept_blocks += keep_blocks(layer, l, modelled);
    state.layers.push_back(std::move(layer));
    ++pixel_layers;
  }

  void import_layers() {
    for (std::size_t k = 0; k < psd.layers.size(); ++k) {
      const PsdLayer &l = psd.layers[k];
      if (l.section == PsdSection::GroupEnd) {
        open.push_back("L" + std::to_string(++next_layer_id));
        continue;
      }
      if (l.section == PsdSection::GroupOpen || l.section == PsdSection::GroupClosed) {
        import_group(l);
        continue;
      }
      const std::string name = quoted(l.name);
      const PsdAdjustImport adj = adjust_from_psd(l.kept);
      if (adj.found && adj.ok) {
        import_adjustment(l, name, adj);
        continue;
      }
      const std::string adjustment = adj.found ? adj.name : adjustment_kind(l);
      if (!adjustment.empty()) {
        report.lost("adjustment layer " + name + " (" + adjustment + (adj.notes.empty() ? "" : ", " + adj.notes.front()) +
                    ")");
        continue;
      }
      import_pixel_layer(l, name);
    }
  }

  void close_open_groups() {
    while (!open.empty()) {
      Layer group = new_layer("Group");
      group.id = open.back();
      open.pop_back();
      group.group = true;
      group.parent = open.empty() ? "" : open.back();
      state.layers.push_back(std::move(group));
      report.degraded("an unterminated group was closed at the top of the layer stack");
    }
    if (std::none_of(state.layers.begin(), state.layers.end(), [](const Layer &l) { return !l.group; })) {
      state.layers.insert(state.layers.begin(), new_layer("Layer 1"));
    }
  }

  void report_counts() {
    report.preserved(std::to_string(pixel_layers) + " layers with names, positions, opacity, visibility and blend modes");
    if (adjustments > 0) {
      report.preserved(std::to_string(adjustments) + " adjustment layers");
    }
    if (fills > 0) {
      report.preserved(std::to_string(fills) + " fill layers, showing the pixels stored in the file until they are edited");
    }
    if (shapes_in_pixels > 0) {
      report.preserved(std::to_string(shapes_in_pixels) +
                       " shape layers with the edges stored in the file until their path or fill is edited");
    }
    if (styled > 0) {
      report.preserved(std::to_string(styled) + " layer styles");
    }
    if (masks > 0) {
      report.preserved(std::to_string(masks) + " layer masks");
    }
    if (psd.depth == 16 && (masks > 0 || !state.channels.empty())) {
      report.degraded("16-bit layer masks and alpha channels rounded to 8 bits per channel (the editor keeps them at 8 bits)");
    }
    if (vector_masks > 0) {
      report.preserved(std::to_string(vector_masks) + " vector masks");
    }
    if (artboards > 0) {
      report.preserved(std::to_string(artboards) + " artboards");
    }
    if (groups > 0) {
      report.preserved(std::to_string(groups) + " layer groups");
    }
    if (type_layers > 0) {
      report.preserved(std::to_string(type_layers) + " type layers with their text, character runs and paragraph settings");
    }
    if (smart_objects > 0) {
      report.preserved(std::to_string(smart_objects) + " smart objects with their embedded contents and transforms");
    }
    if (linked_objects > 0) {
      report.preserved(std::to_string(linked_objects) + " linked smart objects with their links and cached pixels");
    }
    if (smart_filters > 0) {
      report.preserved(std::to_string(smart_filters) + " smart filters with their blending options" +
                       (filter_masks > 0 ? " and " + std::to_string(filter_masks) + " filter masks" : std::string()));
    }
    if (kept_blocks > 0) {
      report.preserved(std::to_string(kept_blocks) +
                       " layer data blocks the editor does not model, written back on PSD export while their layers are unchanged");
    }
  }

  void decode_remaining_masks() {
    for (const PsdLayer &l : psd.layers) {
      for (const PsdMask *m : {&l.mask, &l.real_mask}) {
        if (m->deferred && !decoded.count(m)) {
          std::vector<std::uint8_t> scratch;
          mask_bytes(*m, scratch);
        }
      }
    }
  }

  const PsdDocument &psd;
  DocState &state;
  std::uint64_t &next_layer_id;
  std::uint64_t &generation_clock;
  ThreadPool &pool;
  TextEngine &engine;
  Report report;
  const int w;
  const int h;
  const bool streamed;
  std::set<const PsdMask *> decoded;
  std::vector<PsdLinkedFile> linked;
  std::vector<PsdFilterEffect> effects;
  PsdTextFrames text_frames;
  PsdSmartCache smart_cache;
  std::vector<std::string> open;
  int vector_masks = 0;
  int smart_objects = 0;
  int linked_objects = 0;
  int smart_filters = 0;
  int filter_masks = 0;
  int type_layers = 0;
  int pixel_layers = 0;
  int adjustments = 0;
  int fills = 0;
  int shapes_in_pixels = 0;
  int styled = 0;
  int masks = 0;
  int groups = 0;
  int artboards = 0;
  int kept_blocks = 0;
};

}

Json import_psd(const PsdDocument &psd, DocState &state, std::uint64_t &next_layer_id, std::uint64_t &generation_clock,
                ThreadPool &pool, TextEngine &engine) {
  PsdImporter in(psd, state, next_layer_id, generation_clock, pool, engine);
  in.report_format();
  if (psd.layers.empty()) {
    return in.import_flat();
  }
  in.collect_linked();
  in.import_layers();
  in.close_open_groups();
  in.report_counts();
  in.decode_remaining_masks();
  import_extras(psd, state, in.report, pool);
  refresh_effects(state, pool);
  return in.report.json();
}

namespace {

bool flat_pixel_image(const DocState &state) {
  if (state.layers.size() != 1) {
    return false;
  }
  const Layer &l = state.layers.front();
  return !l.group && !l.adjust && !l.text && !l.shape && !l.fill_layer && !l.smart && !l.mask && !l.vmask && !l.style &&
         l.visible && l.opacity >= 1.0 && l.blend == BlendMode::Normal;
}

bool keep_profile(std::vector<PsdResource> &resources, bool embed) {
  if (!embed) {
    resources.erase(std::remove_if(resources.begin(), resources.end(), [](const PsdResource &r) { return r.id == 1039; }),
                    resources.end());
  }
  return std::any_of(resources.begin(), resources.end(), [](const PsdResource &r) { return r.id == 1039; });
}

Json export_flat(const DocState &state, const std::vector<CompositeLayer> &visible, const PsdSink &sink,
                 ThreadPool &pool, bool indexed, PsdVersion version, bool embed_profile, bool &profile_written) {
  Report report;
  std::vector<PsdResource> resources;
  if (state.profile && indexed) {
    resources.push_back({1039, "", state.profile->icc});
  }
  if (!state.guides.h.empty() || !state.guides.v.empty()) {
    resources.push_back({1032, "", guide_records(state.guides)});
  }
  if (!state.info.empty()) {
    const std::string xmp = info_xmp(state.info);
    resources.push_back({1060, "", std::vector<std::uint8_t>(xmp.begin(), xmp.end())});
  }
  for (std::size_t i = 0; i < state.paths.size() && i < 998; ++i) {
    const PathItem &p = state.paths[i];
    resources.push_back(
        {static_cast<std::uint16_t>(2000 + i), p.name, path_records(p.subpaths, state.width, state.height)});
  }
  KeptWriter flat_kept{report, 0, {}, {}, {}};
  flat_kept.documents(state, resources, nullptr);
  profile_written = keep_profile(resources, embed_profile);
  std::vector<std::array<std::uint8_t, 3>> palette(state.palette.begin(), state.palette.end());
  const int w = state.width;
  write_psd_flat(
      state.width, state.height, state.bitmap ? 0 : 2, palette,
      [&](int y, int rows, std::uint8_t *dst, std::size_t stride) {
        composite_region(visible, IRect{0, y, w, rows}, dst, stride, pool);
      },
      sink, pool, resources, version);
  report.preserved(state.bitmap ? std::string("Bitmap mode (1 bit per pixel)")
                                : "Indexed Color mode (" + std::to_string(palette.size()) + " colors)");
  if (state.layers.size() > 1) {
    report.degraded("Bitmap images have no layers: the image was saved flattened");
  }
  if (!state.channels.empty()) {
    report.lost("alpha channels (" + std::string(state.bitmap ? "Bitmap" : "Indexed Color") + " files have none)");
  }
  return report.json();
}

struct PsdExporter {
  PsdExporter(const DocState &doc_state, const std::vector<CompositeLayer> &layers, const PsdSink &psd_sink,
              ThreadPool &threads, TextEngine &text_engine)
      : state(doc_state), visible(layers), sink(psd_sink), pool(threads), engine(text_engine),
        canvas{0, 0, doc_state.width, doc_state.height} {}

  void report_conversions() {
    if (!state.palette.empty()) {
      report.degraded("Indexed Color saved as RGB because the document has layers, masks or effects");
    }
    if (!state.duotone.empty()) {
      report.lost("duotone inks (saved as Grayscale)");
    }
  }

  void count_dividers() {
    for (std::size_t i = 0; i < state.layers.size(); ++i) {
      if (state.layers[i].group) {
        ++dividers[subtree_start(state, i)];
      }
    }
  }

  void attach_mask(PsdOutLayer &o, const Layer &layer) {
    ThreadPool &pool = this->pool;
    if (layer.vmask) {
      o.blocks.push_back({"vmsk", vector_mask_block(*layer.vmask, state.width, state.height)});
      ++vector_masks;
      o.mask_params.vector_density = density_byte(layer.vmask->density);
      o.mask_params.vector_feather = layer.vmask->feather;
      if (!density_kept(layer.vmask->density)) {
        report.degraded("layer " + quoted(layer.name) + ": vector mask density saved as " +
                        std::to_string(o.mask_params.vector_density) + "/255");
      }
    }
    if (!layer.mask) {
      return;
    }
    const LayerMask *mask = &*layer.mask;
    o.mask_params.user_density = density_byte(mask->density);
    o.mask_params.user_feather = mask->feather;
    if (!density_kept(mask->density)) {
      report.degraded("layer " + quoted(layer.name) + ": mask density saved as " +
                      std::to_string(o.mask_params.user_density) + "/255");
    }
    o.has_mask = true;
    o.mask_rect = intersect(stored_bounds(*mask->grid), canvas);
    o.mask_default = mask->value;
    o.mask_disabled = !mask->enabled;
    const IRect mrect = o.mask_rect;
    o.mask = [mask, mrect, &pool](int y, int rows, std::uint8_t *dst, std::size_t stride) {
      read_layer_mask(*mask, IRect{mrect.x, mrect.y + y, mrect.w, rows}, dst, stride, pool);
    };
    ++masks;
    painted_masks += mrect.w > 0 && mrect.h > 0 ? 1 : 0;
  }

  void push_dividers(std::size_t li) {
      for (int n = dividers.count(li) ? dividers[li] : 0; n > 0; --n) {
        PsdOutLayer divider;
        divider.name = "</Layer group>";
        divider.section = PsdSection::GroupEnd;
        divider.visible = true;
        divider.blend_key = "pass";
        out.push_back(std::move(divider));
      }
  }

  void export_group(const Layer &layer) {
    PsdOutLayer folder;
    folder.name = layer.name;
    folder.section = PsdSection::GroupOpen;
    folder.visible = layer.visible;
    folder.opacity = static_cast<std::uint8_t>(std::lround(std::clamp(layer.opacity, 0.0, 1.0) * 255.0));
    folder.fill = static_cast<std::uint8_t>(std::lround(std::clamp(layer.fill, 0.0, 1.0) * 255.0));
    folder.blend_key = layer.pass_through ? "pass" : key_from_blend(layer.blend);
    folder.clipping = layer.clipped;
    folder.protect = protect_from_locks(layer.locks);
    put_blend_ranges(folder, layer);
    attach_mask(folder, layer);
    put_label(folder.blocks, layer.color_label);
    put_knockout(folder.blocks, layer.knockout);
    if (layer.artboard) {
      folder.blocks.push_back(artboard_to_psd(*layer.artboard));
    }
    kept.attach(folder, layer);
    out.push_back(std::move(folder));
    ++groups;
  }

  void export_adjustment(const Layer &layer) {
    std::vector<std::string> notes;
    std::vector<PsdBlock> blocks = adjust_to_psd(*layer.adjust, notes);
    if (blocks.empty()) {
      report.lost("adjustment layer " + quoted(layer.name) + " (" + (notes.empty() ? "" : notes.front()) +
                  "; its effect is in the merged image)");
      return;
    }
    PsdOutLayer a;
    a.name = layer.name;
    a.visible = layer.visible;
    a.opacity = static_cast<std::uint8_t>(std::lround(std::clamp(layer.opacity, 0.0, 1.0) * 255.0));
    a.blend_key = key_from_blend(layer.blend);
    a.clipping = layer.clipped;
    a.protect = protect_from_locks(layer.locks);
    put_blend_ranges(a, layer);
    a.blocks = std::move(blocks);
    attach_mask(a, layer);
    for (const std::string &note : notes) {
      report.degraded("adjustment layer " + quoted(layer.name) + ": " + note);
    }
    put_label(a.blocks, layer.color_label);
    put_knockout(a.blocks, layer.knockout);
    kept.attach(a, layer);
    out.push_back(std::move(a));
    ++adjust_layers;
  }

  void put_style(PsdOutLayer &o, const Layer &layer, bool style_kept) {
    if (layer.style && layer.style->any_enabled()) {
      if (!style_kept) {
        const std::vector<PsdBlock> fx = style_to_psd(*layer.style, layer.fx_hidden);
        o.blocks.insert(o.blocks.end(), fx.begin(), fx.end());
        if (layer.style->stroke.enabled && layer.style->stroke.fill == StrokeFill::Pattern) {
          report.degraded("pattern stroke of " + quoted(layer.name) + " saved as a colour stroke");
        }
        if (layer.style->bevel.enabled && layer.style->bevel.texture_enabled) {
          report.degraded("bevel texture of " + quoted(layer.name) + " not saved");
        }
      }
      ++styled_layers;
    }
  }

  void put_pixels(PsdOutLayer &o, const Layer &layer, const IRect &rect) {
    ThreadPool &pool = this->pool;
    if (state.depth == 16 && layer.low.width() == layer.raster.width()) {
      auto hi = std::make_shared<Raster>();
      auto lo = std::make_shared<Raster>();
      gather_content_deep(layer.raster, layer.outside, layer.low, layer.low_outside, rect, *hi, *lo, pool);
      o.rgba = [hi, lo, rect, &pool](int y, int rows, std::uint8_t *dst, std::size_t stride) {
        const std::size_t line = static_cast<std::size_t>(rect.w) * 4;
        std::vector<std::uint8_t> a(line * static_cast<std::size_t>(rows));
        std::vector<std::uint8_t> b(a.size());
        read_pixels(*hi, IRect{0, y, rect.w, rows}, a.data(), line, pool);
        read_pixels(*lo, IRect{0, y, rect.w, rows}, b.data(), line, pool);
        for (int r = 0; r < rows; ++r) {
          std::uint8_t *out = dst + static_cast<std::size_t>(r) * stride;
          const std::uint8_t *ha = a.data() + static_cast<std::size_t>(r) * line;
          const std::uint8_t *la = b.data() + static_cast<std::size_t>(r) * line;
          for (int x = 0; x < rect.w; ++x) {
            std::memcpy(out + static_cast<std::size_t>(x) * 8, ha + static_cast<std::size_t>(x) * 4, 4);
            std::memcpy(out + static_cast<std::size_t>(x) * 8 + 4, la + static_cast<std::size_t>(x) * 4, 4);
          }
        }
      };
    } else if (layer.outside) {
      auto full = std::make_shared<Raster>(gather_content(layer.raster, layer.outside, rect, pool));
      o.rgba = [full, rect, &pool](int y, int rows, std::uint8_t *dst, std::size_t stride) {
        read_pixels(*full, IRect{0, y, rect.w, rows}, dst, stride, pool);
      };
    } else {
      const Raster *raster = &layer.raster;
      o.rgba = [raster, rect, &pool](int y, int rows, std::uint8_t *dst, std::size_t stride) {
        read_pixels(*raster, IRect{rect.x, rect.y + y, rect.w, rows}, dst, stride, pool);
      };
    }
  }

  void put_shape_pixels(PsdOutLayer &o, const Layer &layer) {
    if (!layer.vmask || state.depth != 8) {
      return;
    }
    const VectorMask &v = *layer.vmask;
    if (v.in_pixels) {
      o.irrelevant = true;
      return;
    }
    if (!layer.fill_layer) {
      return;
    }
    if (!v.enabled) {
      o.irrelevant = true;
      return;
    }
    if (!v.coverage) {
      return;
    }
    o.irrelevant = true;
    IRect covered;
    for (int ty = 0; ty < v.coverage->tiles_y(); ++ty) {
      for (int tx = 0; tx < v.coverage->tiles_x(); ++tx) {
        if (const MaskTile *t = v.coverage->tile(tx, ty)) {
          covered = unite(covered, mask_tile_bounds(*t, tx, ty));
        }
      }
    }
    o.rect = intersect(o.rect, v.coverage_value == 0 ? covered : canvas);
    ThreadPool &pool = this->pool;
    const Raster *raster = &layer.raster;
    const LayerMask cover(v.coverage, v.coverage_value, true, 0);
    const IRect rect = o.rect;
    o.rgba = [raster, cover, rect, &pool](int y, int rows, std::uint8_t *dst, std::size_t stride) {
      const IRect part{rect.x, rect.y + y, rect.w, rows};
      read_pixels(*raster, part, dst, stride, pool);
      std::vector<std::uint8_t> m(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rows));
      read_layer_mask(cover, part, m.data(), static_cast<std::size_t>(rect.w), pool);
      for (int r = 0; r < rows; ++r) {
        std::uint8_t *p = dst + static_cast<std::size_t>(r) * stride;
        const std::uint8_t *c = m.data() + static_cast<std::size_t>(r) * static_cast<std::size_t>(rect.w);
        for (int x = 0; x < rect.w; ++x) {
          std::uint8_t &a = p[static_cast<std::size_t>(x) * 4 + 3];
          a = static_cast<std::uint8_t>((static_cast<unsigned>(a) * c[x] + 127u) / 255u);
        }
      }
    };
  }

  void put_gray(PsdOutLayer &o, const Layer &layer, const IRect &rect) {
    if (state.gray) {
      const bool deep = state.depth == 16 && layer.low.width() == layer.raster.width();
      o.rgba = [inner = std::move(o.rgba), rect, deep](int y, int rows, std::uint8_t *dst, std::size_t stride) {
        inner(y, rows, dst, stride);
        for (int r = 0; r < rows; ++r) {
          std::uint8_t *p = dst + static_cast<std::size_t>(r) * stride;
          for (int x = 0; x < rect.w; ++x) {
            if (deep) {
              std::uint8_t *q = p + static_cast<std::size_t>(x) * 8;
              const unsigned v = (30u * (q[0] * 256u + q[4]) + 59u * (q[1] * 256u + q[5]) + 11u * (q[2] * 256u + q[6]) + 50u) / 100u;
              q[0] = q[1] = q[2] = static_cast<std::uint8_t>(v >> 8);
              q[4] = q[5] = q[6] = static_cast<std::uint8_t>(v & 255u);
            } else {
              std::uint8_t *q = p + static_cast<std::size_t>(x) * 4;
              q[0] = q[1] = q[2] = static_cast<std::uint8_t>((30u * q[0] + 59u * q[1] + 11u * q[2] + 50u) / 100u);
            }
          }
        }
      };
    }
  }

  void put_text(PsdOutLayer &o, const Layer &layer, const IRect &rect) {
    if (layer.text) {
      const bool original = std::any_of(o.kept.begin(), o.kept.end(), [](const PsdBlock &b) { return b.key == "TySh"; });
      if (!original && (kept.text_merge || kept.text_rewrite)) {
        const std::int64_t slot = kept.text_slot(layer);
        PsdTextOut made = text_to_psd_object(*layer.text, rect, engine, slot);
        o.blocks.push_back(std::move(made.block));
        kept.merged_objects.emplace_back(slot, std::move(made.object));
        kept.text_generated = true;
        for (const std::string &note : text_export_notes(*layer.text)) {
          report.degraded("type layer " + quoted(layer.name) + ": " + note);
        }
      } else if (original && kept.text_rewrite) {
        auto it = kept.kept_text_index.find(layer.id);
        if (it != kept.kept_text_index.end() && kept.text_object_free(it->second)) {
          kept.merged_objects.emplace_back(it->second, text_to_psd_object(*layer.text, rect, engine, it->second).object);
        }
      } else if (!original) {
        o.blocks.push_back(text_to_psd(*layer.text, rect, engine));
        kept.text_generated = true;
        for (const std::string &note : text_export_notes(*layer.text)) {
          report.degraded("type layer " + quoted(layer.name) + ": " + note);
        }
      }
      ++type_layers;
    }
  }

  void put_smart(PsdOutLayer &o, const Layer &layer) {
    if (layer.smart) {
      const bool original = std::any_of(o.kept.begin(), o.kept.end(), [](const PsdBlock &b) { return smart_key(b.key); });
      const SmartFile *link = layer.smart->file && !layer.smart->file->data ? layer.smart->file.get() : nullptr;
      if (link && original) {
        ++linked_layers;
        return;
      }
      if (link) {
        report.degraded("smart object " + quoted(layer.name) + ": the link to " +
                        quoted(link->name.empty() ? link->id : link->name) +
                        " not written because the layer changed since it was opened; saved as an embedded smart "
                        "object of its cached pixels");
      }
      if (!original) {
        std::shared_ptr<const SmartFile> file = smart_file_for(*layer.smart, layer.name, pool);
        PsdSmartExport made = smart_to_psd(*layer.smart, *file, layer.id, canvas.w, canvas.h, pool);
        o.blocks.insert(o.blocks.end(), made.blocks.begin(), made.blocks.end());
        kept.smart_files.emplace(file->id, file);
        if (!made.effect.empty()) {
          kept.effects.push_back(std::move(made.effect));
        }
        for (const std::string &note : made.notes) {
          report.degraded("smart object " + quoted(layer.name) + ": " + note);
        }
      }
      ++smart_layers;
    }
  }

  void put_fill(PsdOutLayer &o, const Layer &layer) {
    if (layer.fill_layer && layer.fill_layer->kind == FillLayerKind::Pattern) {
      report.degraded("pattern fill layer " + quoted(layer.name) + " saved as pixels");
    } else if (layer.fill_layer) {
      const std::vector<PsdBlock> fill = fill_to_psd(*layer.fill_layer);
      o.blocks.insert(o.blocks.begin(), fill.begin(), fill.end());
      ++fill_layers;
    }
  }

  void export_pixel_layer(const Layer &layer) {
    PsdOutLayer o;
    o.name = layer.name;
    o.rect = layer.outside ? content_bounds(layer.raster, layer.outside) : intersect(layer.raster.bounds(), canvas);
    if (state.depth == 16 && layer.low.width() == layer.raster.width()) {
      o.rect = unite(o.rect, layer.outside || layer.low_outside ? content_bounds(layer.low, layer.low_outside)
                                                                : intersect(layer.low.bounds(), canvas));
    }
    o.visible = layer.visible;
    o.opacity = static_cast<std::uint8_t>(std::lround(std::clamp(layer.opacity, 0.0, 1.0) * 255.0));
    o.blend_key = key_from_blend(layer.blend);
    o.clipping = layer.clipped;
    o.fill = static_cast<std::uint8_t>(std::lround(std::clamp(layer.fill, 0.0, 1.0) * 255.0));
    o.protect = protect_from_locks(layer.locks);
    put_blend_ranges(o, layer);
    put_label(o.blocks, layer.color_label);
    put_knockout(o.blocks, layer.knockout);
    o.background = layer.background && &layer == &state.layers.front() && layer.parent.empty() && !layer.outside &&
                   !layer.text && !layer.smart && !layer.fill_layer && !layer.shape && !layer.mask && !layer.vmask &&
                   layer.opacity == 1.0 && layer.fill == 1.0 && layer.blend == BlendMode::Normal && o.rect == canvas &&
                   opaque_on_canvas(layer, canvas);
    if (layer.background && !o.background &&
        std::any_of(state.layers.begin(), state.layers.end(),
                    [](const Layer &l) { return l.knockout != kKnockoutNone; })) {
      report.degraded("Background layer " + quoted(layer.name) +
                      " saved as a normal layer (it is no longer an opaque, plain bottom layer); knockouts that reach "
                      "it knock out to transparency after reopening");
    }
    const bool style_kept = kept.attach(o, layer);
    put_style(o, layer, style_kept);
    const IRect rect = o.rect;
    put_pixels(o, layer, rect);
    put_shape_pixels(o, layer);
    put_gray(o, layer, o.rect);
    attach_mask(o, layer);
    put_text(o, layer, rect);
    if (layer.shape) {
      report.degraded("shape layer " + quoted(layer.name) + " saved as pixels");
    }
    put_smart(o, layer);
    put_fill(o, layer);
    out.push_back(std::move(o));
  }

  void export_layers() {
    for (std::size_t li = 0; li < state.layers.size(); ++li) {
      const Layer &layer = state.layers[li];
      push_dividers(li);
      if (layer.group) {
        export_group(layer);
        continue;
      }
      if (layer.adjust) {
        export_adjustment(layer);
        continue;
      }
      export_pixel_layer(layer);
    }
  }

  std::vector<PsdOutChannel> alpha_channels() {
    ThreadPool &pool = this->pool;
    const int w = state.width;
    std::vector<PsdOutChannel> channels;
    for (const AlphaChannel &ch : state.channels) {
      if (ch.id == kQuickMaskId) {
        continue;
      }
      const LayerMask *m = &ch.mask;
      channels.push_back({ch.name, [m, &pool, w](int y, int rows, std::uint8_t *dst, std::size_t stride) {
                            read_layer_mask(*m, IRect{0, y, w, rows}, dst, stride, pool);
                          }});
    }
    return channels;
  }

  std::vector<PsdResource> document_resources() {
    std::vector<PsdResource> resources;
    if (state.profile) {
      resources.push_back({1039, "", state.profile->icc});
    }
    if (!state.guides.h.empty() || !state.guides.v.empty()) {
      resources.push_back({1032, "", guide_records(state.guides)});
    }
    if (!state.info.empty()) {
      const std::string xmp = info_xmp(state.info);
      resources.push_back({1060, "", std::vector<std::uint8_t>(xmp.begin(), xmp.end())});
    }
    for (std::size_t i = 0; i < state.paths.size() && i < 998; ++i) {
      const PathItem &p = state.paths[i];
      resources.push_back(
          {static_cast<std::uint16_t>(2000 + i), p.name, path_records(p.subpaths, state.width, state.height)});
    }
    return resources;
  }

  void write(const std::vector<PsdOutChannel> &channels, const std::vector<PsdResource> &resources,
             const std::vector<PsdBlock> &globals, PsdVersion version) {
    const int w = state.width;
    write_psd(
        state.width, state.height, out,
        [&](int y, int rows, std::uint8_t *dst, std::size_t stride) {
          if (state.depth == 16) {
            composite_region_deep(visible, IRect{0, y, w, rows}, dst, stride, pool);
          } else {
            composite_region(visible, IRect{0, y, w, rows}, dst, stride, pool);
          }
        },
        sink, pool, channels, resources, state.depth == 16 ? 16 : 8, state.gray, globals, version);
  }

  void report_counts(const std::vector<PsdOutChannel> &channels, bool profile_written) {
    report.preserved(std::to_string(out.size() - static_cast<std::size_t>(groups) * 2) +
                     " layers with names, positions, opacity, visibility and blend modes");
    if (masks > 0) {
      report.preserved(std::to_string(masks) + " layer masks");
    }
    if (vector_masks > 0) {
      report.preserved(std::to_string(vector_masks) + " vector masks");
    }
    if (groups > 0) {
      report.preserved(std::to_string(groups) + " layer groups");
    }
    if (state.selection) {
      report.lost("the selection (PSD alpha channels are not written)");
    }
    if (!channels.empty()) {
      report.preserved(std::to_string(channels.size()) + " alpha channels");
    }
    if (state.depth == 16 && (painted_masks > 0 || !channels.empty())) {
      report.degraded("layer masks and alpha channels written at 16 bits from 8-bit values (the editor keeps them at 8 bits)");
    }
    if (state.profile && profile_written) {
      report.preserved("the color profile " + state.profile->name);
    }
    if (adjust_layers > 0) {
      report.preserved(std::to_string(adjust_layers) + " adjustment layers");
    }
    if (fill_layers > 0) {
      report.preserved(std::to_string(fill_layers) + " fill layers");
    }
    if (styled_layers > 0) {
      report.preserved(std::to_string(styled_layers) + " layer styles");
    }
    if (type_layers > 0) {
      report.preserved(std::to_string(type_layers) + " type layers with their text and character runs");
    }
    if (smart_layers > 0) {
      report.preserved(std::to_string(smart_layers) + " smart objects with their embedded contents and transforms");
    }
    if (linked_layers > 0) {
      report.preserved(std::to_string(linked_layers) + " linked smart objects with their links");
    }
    if (state.paths.size() > 0) {
      report.preserved(std::to_string(std::min<std::size_t>(state.paths.size(), 998)) + " paths");
    }
    if (!state.guides.h.empty() || !state.guides.v.empty()) {
      report.preserved(std::to_string(state.guides.h.size() + state.guides.v.size()) + " guides");
    }
    if (kept.written > 0) {
      report.preserved(std::to_string(kept.written) + " Photoshop data blocks from the opened file, unchanged");
    }
  }

  const DocState &state;
  const std::vector<CompositeLayer> &visible;
  const PsdSink &sink;
  ThreadPool &pool;
  TextEngine &engine;
  Report report;
  const IRect canvas;
  std::vector<PsdOutLayer> out;
  std::map<std::size_t, int> dividers;
  int masks = 0;
  int painted_masks = 0;
  int groups = 0;
  int adjust_layers = 0;
  int fill_layers = 0;
  int styled_layers = 0;
  int vector_masks = 0;
  int smart_layers = 0;
  int linked_layers = 0;
  int type_layers = 0;
  KeptWriter kept{report, 0, {}, {}, {}};
};

}

Json export_psd(const DocState &state, const std::vector<CompositeLayer> &visible, const PsdSink &sink,
                ThreadPool &pool, TextEngine &engine, PsdVersion version, bool embed_profile, bool *profile_written) {
  bool written = false;
  bool &wrote_profile = profile_written ? *profile_written : written;
  const bool indexed = !state.palette.empty() && state.depth == 8 && flat_pixel_image(state);
  if (state.bitmap || indexed) {
    return export_flat(state, visible, sink, pool, indexed, version, embed_profile, wrote_profile);
  }
  PsdExporter ex(state, visible, sink, pool, engine);
  ex.report_conversions();
  ex.count_dividers();
  ex.kept.plan_text(state);
  ex.export_layers();
  const std::vector<PsdOutChannel> channels = ex.alpha_channels();
  std::vector<PsdResource> resources = ex.document_resources();
  std::vector<PsdBlock> globals;
  ex.kept.documents(state, resources, &globals);
  wrote_profile = keep_profile(resources, embed_profile);
  ex.write(channels, resources, globals, version);
  ex.report_counts(channels, wrote_profile);
  return ex.report.json();
}

}
