#include "editor/psd_document.hpp"

#include "editor/layer_mask.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>

namespace editor {

namespace {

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
    {"lddg", BlendMode::LinearDodge}};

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

}

Json import_psd(const PsdDocument &psd, DocState &state, std::uint64_t &next_layer_id, std::uint64_t &generation_clock,
                ThreadPool &pool) {
  Report report;
  const int w = state.width;
  const int h = state.height;
  if (psd.version == 2) {
    report.preserved("large document format (PSB)");
  }
  if (psd.depth == 16) {
    report.degraded("16-bit channels converted to 8-bit");
  }
  if (psd.color_mode == 1) {
    report.degraded("Grayscale converted to RGB");
  }
  auto new_layer = [&](const std::string &name) {
    Layer layer;
    layer.id = "L" + std::to_string(++next_layer_id);
    layer.name = name;
    layer.generation = ++generation_clock;
    layer.raster = Raster(w, h);
    return layer;
  };
  if (psd.layers.empty()) {
    Layer layer = new_layer("Background");
    if (!psd.merged.empty()) {
      write_pixels(layer.raster, 0, 0, psd.merged.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
    }
    state.layers.push_back(std::move(layer));
    report.preserved("flattened image");
    return report.json();
  }
  struct Group {
    std::string name;
    bool visible;
    double opacity;
  };
  std::vector<bool> visible(psd.layers.size(), true);
  std::vector<double> factor(psd.layers.size(), 1.0);
  std::vector<Group> stack;
  for (std::size_t k = psd.layers.size(); k-- > 0;) {
    const PsdLayer &l = psd.layers[k];
    if (l.section == PsdSection::GroupOpen || l.section == PsdSection::GroupClosed) {
      stack.push_back({l.name, l.visible, l.opacity / 255.0});
      std::string why;
      if (l.opacity != 255) {
        why = "group opacity applied to each layer";
      }
      if (l.blend_key != "pass" && l.blend_key != "norm") {
        why += std::string(why.empty() ? "" : ", ") + "group blend mode dropped";
      }
      report.degraded("group " + quoted(l.name) + " flattened (layers kept" + (why.empty() ? "" : "; " + why) + ")");
      continue;
    }
    if (l.section == PsdSection::GroupEnd) {
      if (!stack.empty()) {
        stack.pop_back();
      }
      continue;
    }
    for (const Group &g : stack) {
      visible[k] = visible[k] && g.visible;
      factor[k] *= g.opacity;
    }
  }
  int pixel_layers = 0;
  int masks = 0;
  for (std::size_t k = 0; k < psd.layers.size(); ++k) {
    const PsdLayer &l = psd.layers[k];
    if (l.section != PsdSection::None) {
      continue;
    }
    const std::string name = quoted(l.name);
    const std::string adjustment = adjustment_kind(l);
    if (!adjustment.empty()) {
      report.lost("adjustment layer " + name + " (" + adjustment + ")");
      continue;
    }
    Layer layer = new_layer(l.name);
    layer.visible = l.visible && visible[k];
    layer.opacity = std::round(l.opacity * (l.fill / 255.0) * factor[k]) / 255.0;
    if (!blend_from_key(l.blend_key, layer.blend)) {
      report.degraded("layer " + name + ": blend mode '" + l.blend_key + "' replaced by Normal");
    }
    if (!l.pixels.empty()) {
      write_pixels(layer.raster, l.pixels.x, l.pixels.y, l.rgba.data(), l.pixels.w, l.pixels.h,
                   static_cast<std::size_t>(l.pixels.w) * 4, pool);
    }
    if (l.pixels.w * static_cast<std::int64_t>(l.pixels.h) != l.rect.w * static_cast<std::int64_t>(l.rect.h)) {
      report.degraded("layer " + name + ": pixels outside the canvas cropped");
    }
    if (l.has_mask) {
      LayerMask mask;
      mask.value = l.mask.default_color;
      mask.enabled = !l.mask.disabled;
      mask.generation = ++generation_clock;
      mask.grid = mask_from_bytes(w, h, mask.value, l.mask.rect, l.mask.bytes.data(),
                                  static_cast<std::size_t>(l.mask.rect.w), pool);
      layer.mask = std::move(mask);
      ++masks;
    }
    if (has_block(l, {"TySh", "tySh"})) {
      report.degraded("type layer " + name + " imported as pixels");
    }
    if (has_block(l, {"SoLd", "PlLd", "SoLE"})) {
      report.degraded("smart object " + name + " imported as pixels");
    }
    if (has_block(l, {"SoCo", "GdFl", "PtFl"})) {
      report.degraded("fill layer " + name + " imported as pixels");
    }
    if (has_block(l, {"vmsk", "vsms"})) {
      report.degraded("layer " + name + ": vector mask ignored");
    }
    if (has_block(l, {"lfx2", "lrFX", "lmfx"})) {
      report.lost("layer " + name + ": layer effects");
    }
    if (l.clipping) {
      report.degraded("layer " + name + ": clipping mask ignored");
    }
    state.layers.push_back(std::move(layer));
    ++pixel_layers;
  }
  if (state.layers.empty()) {
    state.layers.push_back(new_layer("Layer 1"));
  }
  report.preserved(std::to_string(pixel_layers) + " layers with names, positions, opacity, visibility and blend modes");
  if (masks > 0) {
    report.preserved(std::to_string(masks) + " layer masks");
  }
  return report.json();
}

Json export_psd(const DocState &state, const std::vector<CompositeLayer> &visible, const PsdSink &sink,
                ThreadPool &pool) {
  Report report;
  const IRect canvas{0, 0, state.width, state.height};
  std::vector<PsdOutLayer> out;
  int masks = 0;
  for (const Layer &layer : state.layers) {
    PsdOutLayer o;
    o.name = layer.name;
    o.rect = intersect(layer.raster.bounds(), canvas);
    o.visible = layer.visible;
    o.opacity = static_cast<std::uint8_t>(std::lround(std::clamp(layer.opacity, 0.0, 1.0) * 255.0));
    o.blend_key = key_from_blend(layer.blend);
    const Raster *raster = &layer.raster;
    const IRect rect = o.rect;
    o.rgba = [raster, rect, &pool](int y, int rows, std::uint8_t *dst, std::size_t stride) {
      read_pixels(*raster, IRect{rect.x, rect.y + y, rect.w, rows}, dst, stride, pool);
    };
    if (layer.mask) {
      const LayerMask *mask = &*layer.mask;
      o.has_mask = true;
      o.mask_rect = intersect(stored_bounds(*mask->grid), canvas);
      o.mask_default = mask->value;
      o.mask_disabled = !mask->enabled;
      const IRect mrect = o.mask_rect;
      o.mask = [mask, mrect, &pool](int y, int rows, std::uint8_t *dst, std::size_t stride) {
        read_layer_mask(*mask, IRect{mrect.x, mrect.y + y, mrect.w, rows}, dst, stride, pool);
      };
      ++masks;
    }
    if (layer.text) {
      report.degraded("type layer " + quoted(layer.name) + " saved as pixels");
    }
    out.push_back(std::move(o));
  }
  const int w = state.width;
  write_psd(
      state.width, state.height, out,
      [&](int y, int rows, std::uint8_t *dst, std::size_t stride) {
        composite_region(visible, IRect{0, y, w, rows}, dst, stride, pool);
      },
      sink, pool);
  report.preserved(std::to_string(out.size()) + " layers with names, positions, opacity, visibility and blend modes");
  if (masks > 0) {
    report.preserved(std::to_string(masks) + " layer masks");
  }
  if (state.selection) {
    report.lost("the selection (PSD alpha channels are not written)");
  }
  return report.json();
}

}
