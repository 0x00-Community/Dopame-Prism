#include "editor/document/psd/psd_text.hpp"

#include "psd_text_internal.hpp"

#include "editor/base/endian.hpp"
#include "editor/base/hex.hpp"
#include "editor/base/status.hpp"
#include "editor/base/text_encoding.hpp"
#include "editor/text/text_layout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>

namespace editor {

namespace {

const Descriptor *at(const Descriptor &d, const char *key) {
  if (!d.is_object()) {
    return nullptr;
  }
  auto it = d.find(key);
  return it == d.end() ? nullptr : &*it;
}

const Descriptor *path(const Descriptor &d, std::initializer_list<const char *> keys) {
  const Descriptor *cur = &d;
  for (const char *k : keys) {
    cur = at(*cur, k);
    if (!cur) {
      return nullptr;
    }
  }
  return cur;
}

double number(const Descriptor *v, double fallback) { return v && v->is_number() ? v->get<double>() : fallback; }

bool truth(const Descriptor *v, bool fallback) {
  if (v && v->is_boolean()) {
    return v->get<bool>();
  }
  if (v && v->is_number()) {
    return v->get<double>() != 0.0;
  }
  return fallback;
}

void overlay(Descriptor &base, const Descriptor *top) {
  if (!top || !top->is_object()) {
    return;
  }
  for (auto it = top->begin(); it != top->end(); ++it) {
    base[it.key()] = it.value();
  }
}

std::string font_string(const std::string &family, bool bold, bool italic) {
  const std::string prefix = bold && italic ? "bold italic " : bold ? "bold " : italic ? "italic " : "";
  return prefix + "\"" + family + "\"";
}

bool ends_with(const std::string &s, const std::string &tail) {
  return s.size() > tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

void guess_font(const std::string &ps, std::string &family, bool &bold, bool &italic) {
  const std::size_t dash = ps.find('-');
  std::string name = ps.substr(0, dash);
  std::string style = dash == std::string::npos ? std::string() : ps.substr(dash + 1);
  for (const char *tail : {"PSMT", "MT", "PS"}) {
    if (ends_with(name, tail)) {
      name.erase(name.size() - std::string(tail).size());
      break;
    }
  }
  family.clear();
  for (std::size_t k = 0; k < name.size(); ++k) {
    const char c = name[k];
    if (k > 0 && std::isupper(static_cast<unsigned char>(c)) &&
        std::islower(static_cast<unsigned char>(name[k - 1]))) {
      family += ' ';
    }
    family += c;
  }
  bold = style.find("Bold") != std::string::npos || style.find("Black") != std::string::npos ||
         style.find("Heavy") != std::string::npos;
  italic = style.find("Italic") != std::string::npos || style.find("Oblique") != std::string::npos ||
           ends_with(style, "It");
}

bool same_style(const RunStyle &a, const RunStyle &b) {
  return a.font == b.font && a.size == b.size && a.color[0] == b.color[0] && a.color[1] == b.color[1] &&
         a.color[2] == b.color[2] && a.tracking == b.tracking && a.shift == b.shift && a.faux_bold == b.faux_bold &&
         a.faux_italic == b.faux_italic && a.underline == b.underline && a.strike == b.strike &&
         a.upright_roman == b.upright_roman && a.tcy == b.tcy;
}

double rounded(double v, double step) { return std::round(v / step) * step; }

struct Importer {
  PsdTextImport &out;
  TextEngine &typeset;
  std::map<std::string, std::string> fonts;
  std::set<std::string> noted;
  bool vertical = false;

  void note(const std::string &text) {
    if (noted.insert(text).second) {
      out.notes.push_back(text);
    }
  }

  std::string font_for(const std::string &ps) {
    auto known = fonts.find(ps);
    if (known != fonts.end()) {
      return known->second;
    }
    std::string family;
    bool bold = false;
    bool italic = false;
    if (!typeset.font_from_postscript(ps, family, bold, italic)) {
      guess_font(ps, family, bold, italic);
      note("font " + ps + " is not installed; it is shown as " + family + " when the text is edited");
    }
    const std::string f = font_string(family, bold, italic);
    fonts.emplace(ps, f);
    return f;
  }

  RunStyle style(const Descriptor &data, const std::vector<std::string> &names, double scale) {
    RunStyle s;
    const int font = static_cast<int>(number(at(data, "Font"), 0));
    s.font = font >= 0 && static_cast<std::size_t>(font) < names.size() ? font_for(names[static_cast<std::size_t>(font)])
                                                                          : font_string("Helvetica", false, false);
    s.size = rounded(number(at(data, "FontSize"), 12.0) * scale, 1e-4);
    const Descriptor *fill = at(data, "FillColor");
    const Descriptor *values = fill ? at(*fill, "Values") : nullptr;
    if (values && values->is_array() && values->size() == 4 && number(at(*fill, "Type"), 1) == 1) {
      for (int c = 0; c < 3; ++c) {
        const double v = number(&(*values)[static_cast<std::size_t>(c + 1)], 0.0);
        s.color[c] = static_cast<int>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0));
      }
    } else if (fill) {
      note("a fill colour that is not RGB is shown as black");
    }
    s.tracking = number(at(data, "Tracking"), 0.0);
    s.shift = rounded(number(at(data, "BaselineShift"), 0.0) * scale, 1e-4);
    s.faux_bold = truth(at(data, "FauxBold"), false);
    s.faux_italic = truth(at(data, "FauxItalic"), false);
    s.underline = truth(at(data, "Underline"), false);
    s.strike = truth(at(data, "Strikethrough"), false);
    if (vertical) {
      const int direction = static_cast<int>(number(at(data, "BaselineDirection"), 2));
      s.upright_roman = direction == 1;
      s.tcy = direction == 3;
    }
    s.leading = truth(at(data, "AutoLeading"), true) ? -1.0 : rounded(number(at(data, "Leading"), 0.0) * scale, 1e-4);
    if (number(at(data, "HorizontalScale"), 1.0) != 1.0 || number(at(data, "VerticalScale"), 1.0) != 1.0) {
      note("horizontal or vertical character scale is kept only in the pixels");
    }
    if (number(at(data, "FontCaps"), 0) != 0) {
      note("all caps and small caps are kept only in the pixels");
    }
    if (number(at(data, "FontBaseline"), 0) != 0) {
      note("superscript and subscript are kept only in the pixels");
    }
    if (truth(at(data, "StrokeFlag"), false)) {
      note("the text stroke is kept only in the pixels");
    }
    if (!truth(at(data, "FillFlag"), true)) {
      note("text without fill is shown filled when edited");
    }
    if (!truth(at(data, "AutoKerning"), true) || number(at(data, "Kerning"), 0) != 0) {
      note("manual or optical kerning is kept only in the pixels");
    }
    return s;
  }
};

const char *const kAntialias[][2] = {{"Anno", "none"},
                                     {"antiAliasNone", "none"},
                                     {"antiAliasSharp", "sharp"},
                                     {"AnSh", "sharp"},
                                     {"AnCr", "crisp"},
                                     {"antiAliasCrisp", "crisp"},
                                     {"AnSt", "strong"},
                                     {"antiAliasStrong", "strong"},
                                     {"AnSm", "smooth"},
                                     {"antiAliasSmooth", "smooth"}};

struct TySh {
  double t[6] = {1, 0, 0, 1, 0, 0};
  Descriptor text;
  Descriptor warp;
};

bool read_tysh(const std::vector<std::uint8_t> &data, TySh &out, std::string &why) {
  if (data.size() < 2 + 48 + 2 + 4) {
    why = "type data too short";
    return false;
  }
  ByteReader in(data.data(), data.size());
  if (in.u16() != 1) {
    why = "type data version is not 1";
    return false;
  }
  for (double &v : out.t) {
    v = in.f64();
  }
  if (in.u16() != 50 || in.u32() != 16) {
    why = "text data version is not 50";
    return false;
  }
  std::size_t pos = in.pos();
  if (!read_descriptor(data.data(), data.size(), pos, out.text, why)) {
    return false;
  }
  if (pos + 6 <= data.size() && load_be16(data.data() + pos) == 1 && load_be32(data.data() + pos + 2) == 16) {
    pos += 6;
    std::string error;
    if (!read_descriptor(data.data(), data.size(), pos, out.warp, error)) {
      out.warp = Descriptor();
    }
  }
  return true;
}

}

void parse_font(const std::string &font, std::string &family, bool &bold, bool &italic) {
  const std::size_t q = font.find('"');
  if (q == std::string::npos) {
    family = font;
    bold = italic = false;
    return;
  }
  const std::string prefix = font.substr(0, q);
  const std::size_t last = font.rfind('"');
  family = last > q ? font.substr(q + 1, last - q - 1) : font.substr(q + 1);
  bold = prefix.find("bold") != std::string::npos;
  italic = prefix.find("italic") != std::string::npos;
}

std::string guess_postscript(const std::string &family, bool bold, bool italic) {
  std::string name;
  for (char c : family) {
    if (c != ' ') {
      name += c;
    }
  }
  if (bold || italic) {
    name += std::string("-") + (bold ? "Bold" : "") + (italic ? "Italic" : "");
  }
  return name;
}

Json run_json(const RunStyle &s) {
  Json out{{"font", s.font},
           {"size", s.size},
           {"color", Json::array({s.color[0], s.color[1], s.color[2]})},
           {"tracking", s.tracking},
           {"baseline_shift", s.shift},
           {"faux_bold", s.faux_bold},
           {"faux_italic", s.faux_italic},
           {"underline", s.underline},
           {"strike", s.strike}};
  if (s.upright_roman) {
    out["upright_roman"] = true;
  }
  if (s.tcy) {
    out["tcy"] = true;
  }
  return out;
}

PsdTextImport text_from_psd(const PsdLayer &l, TextEngine &typeset) {
  PsdTextImport out;
  const PsdBlock *block = nullptr;
  for (const PsdBlock &b : l.kept) {
    if (b.key == "TySh") {
      block = &b;
    } else if (b.key == "tySh" && !block) {
      out.found = true;
      out.why = "Photoshop 5 type data";
    }
  }
  if (!block) {
    return out;
  }
  out.found = true;
  out.why.clear();
  TySh ty;
  try {
    if (!read_tysh(block->data, ty, out.why)) {
      return out;
    }
  } catch (const std::exception &e) {
    if (!parse_failure(e)) {
      throw;
    }
    out.why = e.what();
    return out;
  }
  const double *t = ty.t;
  const double s = t[0];
  if (!(s > 1e-6) || std::fabs(t[1]) > 1e-9 || std::fabs(t[2]) > 1e-9 || std::fabs(t[3] - s) > 1e-6 * s) {
    out.why = "rotated, skewed or unevenly scaled text";
    return out;
  }
  const Descriptor *engine = at(ty.text, "EngineData");
  if (!engine || !engine->is_object() || !engine->contains("_hex")) {
    out.why = "no text engine data";
    return out;
  }
  const std::vector<std::uint8_t> bytes = hex_decode((*engine)["_hex"].get<std::string>());
  Descriptor root;
  if (!parse_engine_data(bytes.data(), bytes.size(), root, out.why)) {
    return out;
  }
  const Descriptor *dict = at(root, "EngineDict");
  const Descriptor *res = at(root, "ResourceDict");
  if (!res) {
    res = at(root, "DocumentResources");
  }
  const Descriptor *text = dict ? path(*dict, {"Editor", "Text"}) : nullptr;
  if (!text || !text->is_string() || !res) {
    out.why = "the text engine data has no text";
    return out;
  }
  const Descriptor *shapes = path(*dict, {"Rendered", "Shapes", "Children"});
  const Descriptor *cookie = nullptr;
  if (shapes && shapes->is_array() && !shapes->empty()) {
    if (shapes->size() > 1) {
      out.why = "text in more than one frame";
      return out;
    }
    cookie = path((*shapes)[0], {"Cookie", "Photoshop"});
  }
  const int shape = static_cast<int>(number(cookie ? at(*cookie, "ShapeType") : nullptr, 0));
  if (shape != 0 && shape != 1) {
    out.why = "text on a path or in a shape";
    return out;
  }

  Importer im{out, typeset, {}, {}, desc_enum_value(ty.text, "Ornt") == "Vrtc"};
  std::vector<std::uint16_t> units = utf8_to_utf16(text->get<std::string>());
  while (!units.empty() && units.back() == '\r') {
    units.pop_back();
  }
  for (std::uint16_t &u : units) {
    if (u == '\r' || u == 3) {
      u = '\n';
    }
  }
  const std::size_t total = units.size();

  std::vector<std::string> names;
  if (const Descriptor *set = at(*res, "FontSet"); set && set->is_array()) {
    for (const Descriptor &f : *set) {
      const Descriptor *name = at(f, "Name");
      names.push_back(name && name->is_string() ? name->get<std::string>() : std::string());
    }
  }
  Descriptor normal = Descriptor::object();
  if (const Descriptor *sheets = at(*res, "StyleSheetSet"); sheets && sheets->is_array() && !sheets->empty()) {
    const std::size_t k = static_cast<std::size_t>(std::max(0.0, number(at(*res, "TheNormalStyleSheet"), 0)));
    overlay(normal, path((*sheets)[k < sheets->size() ? k : 0], {"StyleSheetData"}));
  }
  overlay(normal, path(*dict, {"StyleRun", "DefaultRunData", "StyleSheet", "StyleSheetData"}));

  std::vector<RunStyle> styles;
  std::vector<std::size_t> lengths;
  const Descriptor *run_array = path(*dict, {"StyleRun", "RunArray"});
  const Descriptor *run_lengths = path(*dict, {"StyleRun", "RunLengthArray"});
  std::size_t used = 0;
  if (run_array && run_lengths && run_array->is_array() && run_lengths->is_array()) {
    for (std::size_t k = 0; k < run_array->size() && k < run_lengths->size() && used < total; ++k) {
      const std::size_t len = std::min(total - used, static_cast<std::size_t>(std::max(0.0, number(&(*run_lengths)[k], 0))));
      if (len == 0) {
        continue;
      }
      Descriptor data = normal;
      overlay(data, path((*run_array)[k], {"StyleSheet", "StyleSheetData"}));
      const RunStyle st = im.style(data, names, s);
      if (!styles.empty() && same_style(styles.back(), st) && styles.back().leading == st.leading) {
        lengths.back() += len;
      } else {
        styles.push_back(st);
        lengths.push_back(len);
      }
      used += len;
    }
  }
  if (styles.empty()) {
    styles.push_back(im.style(normal, names, s));
    lengths.push_back(total);
    used = total;
  }
  if (used < total) {
    lengths.back() += total - used;
  }

  Descriptor para = Descriptor::object();
  if (const Descriptor *sheets = at(*res, "ParagraphSheetSet"); sheets && sheets->is_array() && !sheets->empty()) {
    const std::size_t k = static_cast<std::size_t>(std::max(0.0, number(at(*res, "TheNormalParagraphSheet"), 0)));
    overlay(para, path((*sheets)[k < sheets->size() ? k : 0], {"Properties"}));
  }
  overlay(para, path(*dict, {"ParagraphRun", "DefaultRunData", "ParagraphSheet", "Properties"}));
  const Descriptor *para_runs = path(*dict, {"ParagraphRun", "RunArray"});
  Descriptor first = para;
  if (para_runs && para_runs->is_array() && !para_runs->empty()) {
    overlay(first, path((*para_runs)[0], {"ParagraphSheet", "Properties"}));
    for (const Descriptor &r : *para_runs) {
      Descriptor p = para;
      overlay(p, path(r, {"ParagraphSheet", "Properties"}));
      if (number(at(p, "Justification"), 0) != number(at(first, "Justification"), 0)) {
        im.note("paragraphs with different alignments take the first paragraph's alignment when edited");
      }
      for (const char *k : {"FirstLineIndent", "StartIndent", "EndIndent", "SpaceBefore", "SpaceAfter"}) {
        if (number(at(p, k), 0.0) != 0.0) {
          im.note("paragraph indents and spacing are kept only in the pixels");
        }
      }
    }
  }
  const int justification = static_cast<int>(number(at(first, "Justification"), 0));
  const double auto_factor = number(at(first, "AutoLeading"), 1.2);

  const RunStyle &base = styles.front();
  double max_size = 0.0;
  for (const RunStyle &st : styles) {
    max_size = std::max(max_size, st.size);
    if (st.leading != base.leading) {
      im.note("different leading per character takes the first character's leading when edited");
    }
  }
  const double leading = base.leading >= 0 ? base.leading : rounded(auto_factor * max_size, 1e-4);

  Json spec = Json::object();
  spec["content"] = utf16_to_utf8(units);
  spec["font"] = base.font;
  spec["size"] = base.size;
  spec["color"] = Json::array({base.color[0], base.color[1], base.color[2]});
  const std::string orient = desc_enum_value(ty.text, "Ornt");
  const bool boxed = shape == 1 && cookie && at(*cookie, "BoxBounds") && at(*cookie, "BoxBounds")->is_array() &&
                     at(*cookie, "BoxBounds")->size() == 4;
  if (boxed) {
    const Descriptor &bb = *at(*cookie, "BoxBounds");
    const double b[4] = {number(&bb[0], 0), number(&bb[1], 0), number(&bb[2], 0), number(&bb[3], 0)};
    spec["x"] = t[4] + s * b[0];
    spec["y"] = t[5] + s * b[1];
    spec["box"] = Json{{"w", s * (b[2] - b[0])}, {"h", s * (b[3] - b[1])}};
  } else {
    const Descriptor *pb = cookie ? at(*cookie, "PointBase") : nullptr;
    const double px = pb && pb->is_array() && pb->size() == 2 ? number(&(*pb)[0], 0) : 0.0;
    const double py = pb && pb->is_array() && pb->size() == 2 ? number(&(*pb)[1], 0) : 0.0;
    spec["x"] = t[4] + s * px;
    spec["y"] = t[5] + s * py;
  }
  const int align = justification % 3;
  spec["align"] = justification == 6 ? "left" : align == 1 ? "right" : align == 2 ? "center" : "left";
  spec["leading"] = leading;
  const std::string aa = desc_enum_value(ty.text, "AntA");
  std::string mode = "smooth";
  bool known = false;
  for (const auto &m : kAntialias) {
    if (aa == m[0]) {
      mode = m[1];
      known = true;
    }
  }
  if (!known && !aa.empty()) {
    im.note("anti-aliasing " + aa + " is shown as Smooth when edited");
  }
  spec["antialias"] = mode != "none";
  if (mode != "none") {
    spec["aa"] = mode;
  }
  if (base.tracking != 0.0) {
    spec["tracking"] = base.tracking;
  }
  if (boxed && justification >= 3) {
    spec["justify"] = true;
    if (justification == 6) {
      im.note("Justify All is shown as Justify Left when edited");
    }
  }
  const std::string warp = desc_enum_value(ty.warp, "warpStyle");
  if (!warp.empty() && warp != "warpNone") {
    if (warp.size() > 4 && warp.compare(0, 4, "warp") == 0 && warp != "warpCustom") {
      std::string style = warp.substr(4);
      style[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(style[0])));
      spec["warp"] = Json{{"style", style},
                          {"bend", desc_number(ty.warp, "warpValue", 0.0) / 100.0},
                          {"horizontal", desc_number(ty.warp, "warpPerspective", 0.0) / 100.0},
                          {"vertical", desc_number(ty.warp, "warpPerspectiveOther", 0.0) / 100.0},
                          {"orientation", desc_enum_value(ty.warp, "warpRotate") == "Vrtc" ? "vertical" : "horizontal"}};
    } else {
      im.note("warp " + warp + " is kept only in the pixels");
    }
  }
  if (orient == "Vrtc") {
    spec["vertical"] = true;
  }
  const bool extra =
      base.shift != 0.0 || base.faux_bold || base.faux_italic || base.underline || base.strike || base.upright_roman || base.tcy;
  if (styles.size() > 1 || extra) {
    const Json layer = run_json(RunStyle{base.font, base.size, {base.color[0], base.color[1], base.color[2]},
                                         base.tracking, 0.0, false, false, false, false, -1.0});
    Json runs = Json::array();
    for (std::size_t k = 0; k < styles.size(); ++k) {
      const Json full = run_json(styles[k]);
      Json r = Json{{"length", lengths[k]}};
      for (auto it = full.begin(); it != full.end(); ++it) {
        if (!layer.contains(it.key()) || layer[it.key()] != it.value()) {
          r[it.key()] = it.value();
        }
      }
      runs.push_back(r);
    }
    spec["runs"] = runs;
  }
  out.spec = spec;
  out.ok = true;
  return out;
}

}
