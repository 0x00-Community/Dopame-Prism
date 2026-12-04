#include "editor/document/psd/psd_text.hpp"

#include "psd_text_internal.hpp"

#include "editor/base/endian.hpp"
#include "editor/base/hex.hpp"
#include "editor/base/text_encoding.hpp"
#include "editor/text/text_layout.hpp"

#include <algorithm>
#include <cmath>


namespace editor {

Json text_effective_runs(const Json &spec) {
  RunStyle base;
  auto apply = [](const Json &o, RunStyle &s) {
    if (o.contains("font") && o["font"].is_string()) {
      s.font = o["font"].get<std::string>();
    }
    if (o.contains("size") && o["size"].is_number()) {
      s.size = o["size"].get<double>();
    }
    if (o.contains("color") && o["color"].is_array() && o["color"].size() >= 3) {
      for (int c = 0; c < 3; ++c) {
        const Json &v = o["color"][static_cast<std::size_t>(c)];
        s.color[c] = v.is_number() ? static_cast<int>(std::clamp(std::lround(v.get<double>()), 0L, 255L)) : 0;
      }
    }
    if (o.contains("tracking") && o["tracking"].is_number()) {
      s.tracking = o["tracking"].get<double>();
    }
    if (o.contains("baseline_shift") && o["baseline_shift"].is_number()) {
      s.shift = o["baseline_shift"].get<double>();
    }
    s.faux_bold = o.value("faux_bold", s.faux_bold);
    s.faux_italic = o.value("faux_italic", s.faux_italic);
    s.underline = o.value("underline", s.underline);
    s.strike = o.value("strike", s.strike);
    s.upright_roman = o.value("upright_roman", s.upright_roman);
    s.tcy = o.value("tcy", s.tcy);
    apply_character(o, s);
  };
  base.font = "\"Helvetica\"";
  apply(spec, base);
  base.shift = 0.0;
  base.faux_bold = base.faux_italic = base.underline = base.strike = false;
  const std::size_t total = utf16_length(spec.value("content", std::string()));
  Json out = Json::array();
  std::vector<std::pair<RunStyle, std::size_t>> list;
  if (spec.contains("runs") && spec["runs"].is_array() && !spec["runs"].empty()) {
    for (const Json &r : spec["runs"]) {
      RunStyle s = base;
      apply(r, s);
      list.emplace_back(s, r.value("length", std::size_t{0}));
    }
  } else {
    list.emplace_back(base, total);
  }
  for (const auto &item : list) {
    if (item.second == 0 && list.size() > 1) {
      continue;
    }
    const Json cur = run_json(item.first);
    if (!out.empty()) {
      Json prev = out.back();
      prev.erase("length");
      if (prev == cur) {
        out.back()["length"] = out.back()["length"].get<std::size_t>() + item.second;
        continue;
      }
    }
    Json r = Json{{"length", item.second}};
    r.update(cur);
    out.push_back(r);
  }
  return out;
}

std::vector<std::string> text_export_notes(const Json &spec) {
  std::vector<std::string> out;
  for (const Json &r : text_effective_runs(spec)) {
    if (r.value("kerning", Json("metrics")) == "optical") {
      out.push_back("optical kerning saved as Metrics kerning (Photoshop's optical setting is not written)");
      break;
    }
  }
  if (spec.contains("path") && spec["path"].is_object()) {
    out.push_back(std::string(spec["path"].value("mode", std::string("on")) == "in" ? "type in a shape" : "type on a path") +
                  " saved in a generated document text block (Txt2) that has not been checked in Photoshop");
  }
  return out;
}

PsdBlock text_to_psd(const Json &spec, const IRect &pixels, TextEngine &typeset) {
  return text_to_psd_object(spec, pixels, typeset, 0).block;
}

PsdTextOut text_to_psd_object(const Json &spec, const IRect &pixels, TextEngine &typeset, std::int64_t index) {
  std::vector<std::uint16_t> units = utf8_to_utf16(spec.value("content", std::string()));
  for (std::uint16_t &u : units) {
    if (u == '\n') {
      u = '\r';
    }
  }
  units.push_back('\r');
  const Json runs = text_effective_runs(spec);

  std::vector<std::string> fonts;
  auto font_index = [&](const std::string &font) {
    const FontName name = parse_font_name(font);
    std::string ps = typeset.font_postscript_name(name);
    if (ps.empty()) {
      ps = guess_postscript(name);
    }
    auto it = std::find(fonts.begin(), fonts.end(), ps);
    if (it != fonts.end()) {
      return static_cast<std::int64_t>(it - fonts.begin());
    }
    fonts.push_back(ps);
    return static_cast<std::int64_t>(fonts.size() - 1);
  };

  double max_size = 0.0;
  for (const Json &r : runs) {
    max_size = std::max(max_size, r["size"].get<double>());
  }
  const double leading = spec.contains("leading") && spec["leading"].is_number() ? spec["leading"].get<double>()
                                                                                 : 1.2 * max_size;
  const bool auto_leading = std::fabs(leading - 1.2 * max_size) < 1e-6;

  Descriptor style_runs = Descriptor::array();
  Descriptor style_lengths = Descriptor::array();
  for (std::size_t k = 0; k < runs.size(); ++k) {
    const Json &r = runs[k];
    const Json &c = r["color"];
    Descriptor data = Descriptor::object();
    data["Font"] = font_index(r["font"].get<std::string>());
    data["FontSize"] = r["size"].get<double>();
    data["FauxBold"] = r["faux_bold"].get<bool>();
    data["FauxItalic"] = r["faux_italic"].get<bool>();
    data["AutoLeading"] = auto_leading;
    data["Leading"] = leading;
    data["HorizontalScale"] = r.value("h_scale", 100.0) / 100.0;
    data["VerticalScale"] = r.value("v_scale", 100.0) / 100.0;
    data["Tracking"] = static_cast<std::int64_t>(std::lround(r["tracking"].get<double>()));
    const bool manual = r.contains("kerning") && r["kerning"].is_number();
    data["AutoKerning"] = !manual;
    data["Kerning"] = static_cast<std::int64_t>(manual ? std::lround(r["kerning"].get<double>()) : 0);
    data["BaselineShift"] = r["baseline_shift"].get<double>();
    const std::string caps = r.value("caps", std::string("normal"));
    const std::string position = r.value("position", std::string("normal"));
    data["FontCaps"] = std::int64_t{caps == "small" ? 1 : caps == "all" ? 2 : 0};
    data["FontBaseline"] = std::int64_t{position == "super" ? 1 : position == "sub" ? 2 : 0};
    data["Underline"] = r["underline"].get<bool>();
    data["Strikethrough"] = r["strike"].get<bool>();
    if (r.value("tcy", false)) {
      data["BaselineDirection"] = std::int64_t{3};
    } else if (r.value("upright_roman", false)) {
      data["BaselineDirection"] = std::int64_t{1};
    }
    data["Ligatures"] = r.value("ligatures", true);
    data["DLigatures"] = r.value("dligatures", false);
    if (r.contains("contextual")) {
      data["ContextualLigatures"] = r["contextual"].get<bool>();
    }
    const char *const flags[][2] = {{"swash", "Swash"},         {"stylistic", "StylisticAlternates"},
                                    {"titling", "Titling"},     {"ordinals", "Ordinals"},
                                    {"fractions", "Fractions"}, {"oldstyle", "OldStyle"}};
    for (const auto &f : flags) {
      if (r.value(f[0], false)) {
        data[f[1]] = true;
      }
    }
    data["FillColor"] = Descriptor{{"Type", std::int64_t{1}},
                                   {"Values", Descriptor::array({1.0, c[0].get<double>() / 255.0, c[1].get<double>() / 255.0,
                                                                c[2].get<double>() / 255.0})}};
    data["FillFlag"] = true;
    data["StrokeFlag"] = false;
    style_runs.push_back(Descriptor{{"StyleSheet", Descriptor{{"StyleSheetData", data}}}});
    std::size_t len = r["length"].get<std::size_t>();
    if (k + 1 == runs.size()) {
      len = units.size() - [&] {
        std::size_t sum = 0;
        for (std::size_t j = 0; j + 1 < runs.size(); ++j) {
          sum += runs[j]["length"].get<std::size_t>();
        }
        return sum;
      }();
    }
    style_lengths.push_back(static_cast<std::int64_t>(len));
  }

  const std::string align = spec.value("align", std::string("left"));
  const Json *path = spec.contains("path") && spec["path"].is_object() && spec["path"].contains("subpaths") &&
                             spec["path"]["subpaths"].is_array() && !spec["path"]["subpaths"].empty()
                         ? &spec["path"]
                         : nullptr;
  const bool area = path && path->value("mode", std::string("on")) == "in";
  const bool boxed = path || (spec.contains("box") && spec["box"].is_object());
  std::int64_t justification = align == "right" ? 1 : align == "center" ? 2 : 0;
  if ((area || (!path && boxed)) && spec.value("justify", false)) {
    justification += 3;
  }
  Descriptor para_props = Descriptor{{"Justification", justification},
                                     {"FirstLineIndent", spec.value("indent_first", 0.0)},
                                     {"StartIndent", spec.value("indent_left", 0.0)},
                                     {"EndIndent", spec.value("indent_right", 0.0)},
                                     {"SpaceBefore", spec.value("space_before", 0.0)},
                                     {"SpaceAfter", spec.value("space_after", 0.0)},
                                     {"AutoHyphenate", false},
                                     {"AutoLeading", 1.2},
                                     {"LeadingType", std::int64_t{0}},
                                     {"Hanging", false},
                                     {"Burasagari", false},
                                     {"EveryLineComposer", false}};
  const Descriptor adjustments{{"Axis", Descriptor::array({1.0, 0.0, 1.0})}, {"XY", Descriptor::array({0.0, 0.0})}};
  Descriptor para_runs = Descriptor::array();
  Descriptor para_lengths = Descriptor::array();
  std::size_t start = 0;
  for (std::size_t k = 0; k < units.size(); ++k) {
    if (units[k] == '\r') {
      para_runs.push_back(Descriptor{
          {"ParagraphSheet", Descriptor{{"DefaultStyleSheet", std::int64_t{0}}, {"Properties", para_props}}},
          {"Adjustments", adjustments}});
      para_lengths.push_back(static_cast<std::int64_t>(k + 1 - start));
      start = k + 1;
    }
  }

  const bool vertical = spec.value("vertical", false);
  double x = spec.value("x", 0.0);
  double y = spec.value("y", 0.0);
  double bw = boxed && !path ? spec["box"].value("w", 0.0) : 0.0;
  double bh = boxed && !path ? spec["box"].value("h", 0.0) : 0.0;
  if (path) {
    double x0 = INFINITY;
    double y0 = INFINITY;
    double x1 = -INFINITY;
    double y1 = -INFINITY;
    for (const Json &sp : (*path)["subpaths"]) {
      for (const Json &a : sp.value("anchors", Json::array())) {
        for (std::size_t k = 0; k + 1 < a.size() && k < 6; k += 2) {
          const double px = a[k].is_number() ? a[k].get<double>() : 0.0;
          const double py = a[k + 1].is_number() ? a[k + 1].get<double>() : 0.0;
          x0 = std::min(x0, px);
          y0 = std::min(y0, py);
          x1 = std::max(x1, px);
          y1 = std::max(y1, py);
        }
      }
    }
    if (x1 >= x0 && y1 >= y0) {
      x = x0;
      y = y0;
      bw = x1 - x0;
      bh = y1 - y0;
    }
  }
  Descriptor photoshop = Descriptor{{"ShapeType", std::int64_t{boxed ? 1 : 0}}};
  if (boxed) {
    photoshop["BoxBounds"] = Descriptor::array({0.0, 0.0, bw, bh});
  } else {
    photoshop["PointBase"] = Descriptor::array({0.0, 0.0});
  }
  photoshop["Base"] = Descriptor{{"ShapeType", std::int64_t{boxed ? 1 : 0}},
                                 {"TransformPoint0", Descriptor::array({1.0, 0.0})},
                                 {"TransformPoint1", Descriptor::array({0.0, 1.0})},
                                 {"TransformPoint2", Descriptor::array({0.0, 0.0})}};
  const std::int64_t direction = vertical ? 2 : 0;
  std::int64_t aa_index = 4;
  std::string aa_id = "AnSm";
  const std::string aa = spec.value("antialias", true) ? spec.value("aa", std::string("smooth")) : "none";
  if (aa == "none") {
    aa_index = 0;
    aa_id = "Anno";
  } else if (aa == "sharp") {
    aa_index = 1;
    aa_id = "antiAliasSharp";
  } else if (aa == "crisp") {
    aa_index = 2;
    aa_id = "AnCr";
  } else if (aa == "strong") {
    aa_index = 3;
    aa_id = "AnSt";
  }

  Descriptor font_set = Descriptor::array();
  for (const std::string &f : fonts) {
    font_set.push_back(Descriptor{{"Name", f}, {"Script", std::int64_t{0}}, {"FontType", std::int64_t{1}}, {"Synthetic", std::int64_t{0}}});
  }
  font_set.push_back(Descriptor{{"Name", "AdobeInvisFont"}, {"Script", std::int64_t{0}}, {"FontType", std::int64_t{0}}, {"Synthetic", std::int64_t{0}}});
  Descriptor normal_style = style_runs.empty() ? Descriptor::object() : style_runs[0]["StyleSheet"]["StyleSheetData"];
  normal_style["Font"] = std::int64_t{0};
  Descriptor resources = Descriptor{
      {"KinsokuSet", Descriptor::array()},
      {"MojiKumiSet", Descriptor::array()},
      {"TheNormalStyleSheet", std::int64_t{0}},
      {"TheNormalParagraphSheet", std::int64_t{0}},
      {"ParagraphSheetSet",
       Descriptor::array({Descriptor{{"Name", "Normal RGB"}, {"DefaultStyleSheet", std::int64_t{0}}, {"Properties", para_props}}})},
      {"StyleSheetSet", Descriptor::array({Descriptor{{"Name", "Normal RGB"}, {"StyleSheetData", normal_style}}})},
      {"FontSet", font_set},
      {"SuperscriptSize", 0.583},
      {"SuperscriptPosition", 0.333},
      {"SubscriptSize", 0.583},
      {"SubscriptPosition", 0.333},
      {"SmallCapSize", 0.7}};
  Descriptor root = Descriptor{
      {"EngineDict",
       Descriptor{
           {"Editor", Descriptor{{"Text", utf16_to_utf8(units)}}},
           {"ParagraphRun",
            Descriptor{{"DefaultRunData",
                        Descriptor{{"ParagraphSheet", Descriptor{{"DefaultStyleSheet", std::int64_t{0}}, {"Properties", Descriptor::object()}}},
                                   {"Adjustments", adjustments}}},
                       {"RunArray", para_runs},
                       {"RunLengthArray", para_lengths},
                       {"IsJoinable", std::int64_t{1}}}},
           {"StyleRun",
            Descriptor{{"DefaultRunData", Descriptor{{"StyleSheet", Descriptor{{"StyleSheetData", Descriptor::object()}}}}},
                       {"RunArray", style_runs},
                       {"RunLengthArray", style_lengths},
                       {"IsJoinable", std::int64_t{2}}}},
           {"GridInfo", Descriptor{{"GridIsOn", false},
                                   {"ShowGrid", false},
                                   {"GridSize", 18.0},
                                   {"GridLeading", 22.0},
                                   {"GridColor", Descriptor{{"Type", std::int64_t{1}}, {"Values", Descriptor::array({0.0, 0.0, 0.0, 1.0})}}},
                                   {"GridLeadingFillColor", Descriptor{{"Type", std::int64_t{1}}, {"Values", Descriptor::array({0.0, 0.0, 0.0, 1.0})}}},
                                   {"AlignLineHeightToGridFlags", false}}},
           {"AntiAlias", aa_index},
           {"UseFractionalGlyphWidths", true},
           {"Rendered",
            Descriptor{{"Version", std::int64_t{1}},
                       {"Shapes",
                        Descriptor{{"WritingDirection", direction},
                                   {"Children", Descriptor::array({Descriptor{
                                                    {"ShapeType", std::int64_t{boxed ? 1 : 0}},
                                                    {"Procession", std::int64_t{0}},
                                                    {"Lines", Descriptor{{"WritingDirection", direction}, {"Children", Descriptor::array()}}},
                                                    {"Cookie", Descriptor{{"Photoshop", photoshop}}}}})}}}}}}},
      {"ResourceDict", resources},
      {"DocumentResources", resources}};
  const std::vector<std::uint8_t> engine = write_engine_data(root);

  auto box = [](double l, double t, double r, double b) {
    Descriptor d = desc_object("bounds");
    d["Left"] = desc_unit("#Pnt", l);
    d["Top "] = desc_unit("#Pnt", t);
    d["Rght"] = desc_unit("#Pnt", r);
    d["Btom"] = desc_unit("#Pnt", b);
    return d;
  };
  const double il = pixels.w > 0 ? pixels.x - x : 0.0;
  const double it = pixels.h > 0 ? pixels.y - y : 0.0;
  const double ir = pixels.w > 0 ? pixels.x + pixels.w - x : 0.0;
  const double ib = pixels.h > 0 ? pixels.y + pixels.h - y : 0.0;
  std::string content_cr;
  {
    std::vector<std::uint16_t> body(units.begin(), units.end() - 1);
    content_cr = utf16_to_utf8(body);
  }
  Descriptor text = desc_object("TxLr");
  text["Txt "] = content_cr;
  text["textGridding"] = desc_enum("textGridding", "None");
  text["Ornt"] = desc_enum("Ornt", vertical ? "Vrtc" : "Hrzn");
  text["AntA"] = desc_enum("Annt", aa_id);
  text["bounds"] = boxed ? box(0.0, 0.0, bw, bh) : box(il, it, ir, ib);
  text["boundingBox"] = box(il, it, ir, ib);
  text["TextIndex"] = index;
  text["EngineData"] = Descriptor{{"_raw", "tdta"}, {"_hex", to_hex(engine.data(), engine.size())}};

  Descriptor warp = desc_object("warp");
  const Json w = spec.contains("warp") && spec["warp"].is_object() ? spec["warp"] : Json::object();
  std::string style = w.value("style", std::string("none"));
  if (style.empty()) {
    style = "none";
  }
  style[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(style[0])));
  warp["warpStyle"] = desc_enum("warpStyle", "warp" + style);
  warp["warpValue"] = w.value("bend", 0.0) * 100.0 * (style == "None" ? 0.0 : 1.0);
  warp["warpPerspective"] = w.value("horizontal", 0.0) * 100.0 * (style == "None" ? 0.0 : 1.0);
  warp["warpPerspectiveOther"] = w.value("vertical", 0.0) * 100.0 * (style == "None" ? 0.0 : 1.0);
  warp["warpRotate"] = desc_enum("Ornt", w.value("orientation", std::string("horizontal")) == "vertical" ? "Vrtc" : "Hrzn");

  std::vector<std::uint8_t> data;
  ByteWriter<std::vector<std::uint8_t>> out(data);
  out.u16(1);
  for (double v : {1.0, 0.0, 0.0, 1.0, x, y}) {
    out.f64(v);
  }
  out.u16(50);
  out.u32(16);
  write_descriptor(data, text);
  ByteWriter<std::vector<std::uint8_t>> tail(data);
  tail.u16(1);
  tail.u32(16);
  write_descriptor(data, warp);
  ByteWriter<std::vector<std::uint8_t>> end(data);
  for (int k = 0; k < 4; ++k) {
    end.u32(0);
  }
  PsdTextOut result;
  result.block = PsdBlock{"TySh", std::move(data)};
  PsdTextObject &object = result.object;
  object.text = utf16_to_utf8(units);
  for (const Descriptor &len : para_lengths) {
    object.paragraphs.push_back(len.get<std::int64_t>());
  }
  object.justification = justification;
  object.fonts = fonts;
  for (std::size_t k = 0; k < style_runs.size(); ++k) {
    object.styles.emplace_back(style_runs[k]["StyleSheet"]["StyleSheetData"], style_lengths[k].get<std::int64_t>());
  }
  if (path) {
    object.frame = text_path_frame(*path, x, y);
  } else if (boxed) {
    object.frame.kind = 1;
    object.frame.segments = {{0.0, 0.0, 0.0, 0.0, bw, 0.0, bw, 0.0},
                             {bw, 0.0, bw, 0.0, bw, bh, bw, bh},
                             {bw, bh, bw, bh, 0.0, bh, 0.0, bh},
                             {0.0, bh, 0.0, bh, 0.0, 0.0, 0.0, 0.0}};
  }
  return result;
}

}
