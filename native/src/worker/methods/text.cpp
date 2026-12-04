#include "editor/worker/methods.hpp"

#include "editor/document/args/args.hpp"
#include "editor/document/kernel/transaction.hpp"
#include "editor/text/text_layout.hpp"

#include <algorithm>
#include <cmath>

namespace editor {
namespace methods {

namespace {

Json text_layout_json(const TextLayout &layout, const TextRaster *raster) {
  auto q = [](double v) { return std::round(v * 64.0) / 64.0; };
  Json lines = Json::array();
  double bx0 = 0.0;
  double by0 = 0.0;
  double bx1 = 0.0;
  double by1 = 0.0;
  bool first = true;
  for (const TextLine &l : layout.lines) {
    lines.push_back({{"start", l.start}, {"end", l.end}, {"x", q(l.x)}, {"baseline", q(l.baseline)},
                     {"ascent", q(l.ascent)}, {"descent", q(l.descent)}, {"width", q(l.width)}});
    const double lx0 = layout.vertical ? l.x - l.ascent : l.x;
    const double lx1 = layout.vertical ? l.x + l.descent : l.x + l.width;
    const double ly0 = layout.vertical ? l.baseline : l.baseline - l.ascent;
    const double ly1 = layout.vertical ? l.baseline + l.width : l.baseline + l.descent;
    if (first) {
      bx0 = lx0;
      by0 = ly0;
      bx1 = lx1;
      by1 = ly1;
      first = false;
    } else {
      bx0 = std::min(bx0, lx0);
      by0 = std::min(by0, ly0);
      bx1 = std::max(bx1, lx1);
      by1 = std::max(by1, ly1);
    }
  }
  if (layout.extent) {
    bx0 = layout.extent->x0;
    by0 = layout.extent->y0;
    bx1 = layout.extent->x1;
    by1 = layout.extent->y1;
  }
  Json carets = Json::array();
  for (double c : layout.carets) {
    carets.push_back(q(c));
  }
  static const char *const names[] = {"liga", "dlig", "calt", "swsh", "salt", "titl", "ordn", "frac", "onum", "smcp"};
  Json features = Json::array();
  for (std::uint32_t mask : layout.features) {
    Json list = Json::array();
    for (std::size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
      if (mask & (1u << i)) {
        list.push_back(names[i]);
      }
    }
    features.push_back(std::move(list));
  }
  Json out{{"vertical", layout.vertical},
           {"lines", std::move(lines)},
           {"carets", std::move(carets)},
           {"missing", layout.missing},
           {"glyph_count", layout.glyphs.size()},
           {"features", std::move(features)},
           {"bounds", {{"x", q(bx0)}, {"y", q(by0)}, {"w", q(bx1 - bx0)}, {"h", q(by1 - by0)}}}};
  out["overflow"] = layout.overflow;
  if (!layout.path_carets.empty()) {
    Json points = Json::array();
    for (const TextPathPoint &p : layout.path_carets) {
      points.push_back(q(p.x));
      points.push_back(q(p.y));
      points.push_back(std::round(p.angle * 1.0e4) / 1.0e4);
    }
    out["path_carets"] = std::move(points);
    out["path_length"] = q(layout.path_length);
  }
  if (raster) {
    out["rect"] = {{"x", raster->rect.x}, {"y", raster->rect.y}, {"w", raster->rect.w}, {"h", raster->rect.h}};
  }
  return out;
}

}


Reply text_layout(Kernel &k, const Json &payload, const InFrame &) {
  TextEngine &typeset = k.typeset();
  Json probe{{"text", payload.contains("text") ? payload["text"] : Json()}};
  const TextSpec text = parse_text_spec(probe);
  const double scale = has_field(payload, "scale") ? get_number_in(payload, "scale", 0.05, 16.0) : 1.0;
  const bool raster = has_field(payload, "raster") && get_bool(payload, "raster");
  TextLayout layout = typeset.layout(text, scale);
  if (!raster) {
    return Reply{text_layout_json(layout, nullptr), {}};
  }
  TextRect clip;
  const bool clipped = has_field(payload, "clip");
  if (clipped) {
    const Json &c = require_object(payload, "clip");
    const std::int64_t lim = std::int64_t{1} << 30;
    clip = {get_int_in(c, "x", -lim, lim), get_int_in(c, "y", -lim, lim), get_int_in(c, "w", 0, lim),
            get_int_in(c, "h", 0, lim)};
  }
  TextRaster r = typeset.rasterize(text, layout, clipped ? &clip : nullptr);
  Json result = text_layout_json(layout, &r);
  return Reply{std::move(result), blob_from(std::move(r.rgba))};
}

Reply text_fonts(Kernel &k, const Json &payload, const InFrame &) {
  bool cached = false;
  const std::shared_ptr<const FontCatalog> catalog = k.typeset().fonts(get_bool_or(payload, "refresh", false), cached);
  Json families = Json::array();
  for (const FontFamilyInfo &f : catalog->families) {
    Json styles = Json::array();
    for (const FontStyleInfo &s : f.styles) {
      Json style{{"style", s.style},     {"postscript", s.postscript}, {"weight", s.weight},
                 {"stretch", s.stretch}, {"italic", s.italic},         {"file", s.path}};
      if (s.index >= 0) {
        style["index"] = s.index;
      }
      styles.push_back(std::move(style));
    }
    families.push_back({{"family", f.family}, {"styles", std::move(styles)}});
  }
  return Reply{Json{{"source", catalog->source},
                    {"families", std::move(families)},
                    {"family_count", catalog->families.size()},
                    {"face_count", catalog->faces},
                    {"enumerate_ms", std::round(catalog->ms * 10.0) / 10.0},
                    {"cached", cached}},
               {}};
}

}
}
