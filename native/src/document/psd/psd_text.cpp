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

constexpr int kMaxDepth = 64;

struct EngineParser {
  const std::uint8_t *p;
  std::size_t n;
  std::size_t i = 0;

  [[noreturn]] void bad(const std::string &why) const {
    throw ParseError("EngineData: " + why + " at byte " + std::to_string(i));
  }

  void ws() {
    while (i < n && (p[i] == ' ' || p[i] == '\t' || p[i] == '\r' || p[i] == '\n' || p[i] == 0)) {
      ++i;
    }
  }

  static bool delimiter(std::uint8_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == 0 || c == '/' || c == '<' || c == '>' ||
           c == '[' || c == ']' || c == '(' || c == ')';
  }

  std::string word() {
    const std::size_t start = i;
    while (i < n && !delimiter(p[i])) {
      ++i;
    }
    return std::string(reinterpret_cast<const char *>(p + start), i - start);
  }

  Descriptor string() {
    ++i;
    std::vector<std::uint8_t> bytes;
    while (true) {
      if (i >= n) {
        bad("unterminated string");
      }
      const std::uint8_t c = p[i++];
      if (c == ')') {
        break;
      }
      if (c == '\\') {
        if (i >= n) {
          bad("unterminated string");
        }
        bytes.push_back(p[i++]);
        continue;
      }
      bytes.push_back(c);
    }
    if (bytes.size() >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF) {
      std::vector<std::uint16_t> units;
      for (std::size_t k = 2; k + 1 < bytes.size(); k += 2) {
        units.push_back(static_cast<std::uint16_t>((bytes[k] << 8) | bytes[k + 1]));
      }
      return utf16_to_utf8(units);
    }
    return Descriptor{{"_bytes", to_hex(bytes.data(), bytes.size())}};
  }

  Descriptor value(int depth) {
    if (depth > kMaxDepth) {
      bad("nested too deeply");
    }
    ws();
    if (i >= n) {
      bad("value expected");
    }
    const std::uint8_t c = p[i];
    if (c == '<' && i + 1 < n && p[i + 1] == '<') {
      i += 2;
      Descriptor d = Descriptor::object();
      while (true) {
        ws();
        if (i + 1 < n && p[i] == '>' && p[i + 1] == '>') {
          i += 2;
          return d;
        }
        if (i >= n || p[i] != '/') {
          bad("key expected");
        }
        ++i;
        const std::string key = word();
        d[key] = value(depth + 1);
      }
    }
    if (c == '[') {
      ++i;
      Descriptor a = Descriptor::array();
      while (true) {
        ws();
        if (i < n && p[i] == ']') {
          ++i;
          return a;
        }
        a.push_back(value(depth + 1));
      }
    }
    if (c == '(') {
      return string();
    }
    if (c == '/') {
      ++i;
      return Descriptor{{"_name", word()}};
    }
    const std::string w = word();
    if (w == "true") {
      return true;
    }
    if (w == "false") {
      return false;
    }
    if (w == "null") {
      return nullptr;
    }
    if (w.empty()) {
      bad("unexpected byte");
    }
    const bool real = w.find_first_of(".eE") != std::string::npos;
    char *end = nullptr;
    if (real) {
      const double v = std::strtod(w.c_str(), &end);
      if (*end != 0) {
        bad("bad number '" + w + "'");
      }
      return v;
    }
    const long long v = std::strtoll(w.c_str(), &end, 10);
    if (*end != 0) {
      bad("bad token '" + w + "'");
    }
    return static_cast<std::int64_t>(v);
  }
};

std::string number_text(double v) {
  if (!std::isfinite(v)) {
    v = 0.0;
  }
  char buf[64];
  if (std::fabs(v - std::round(v)) < 1e-12 && std::fabs(v) < 1e15) {
    std::snprintf(buf, sizeof buf, "%.1f", std::round(v));
    return buf;
  }
  std::snprintf(buf, sizeof buf, "%.8f", v);
  std::string s = buf;
  while (!s.empty() && s.back() == '0') {
    s.pop_back();
  }
  if (s.compare(0, 2, "0.") == 0) {
    s.erase(0, 1);
  } else if (s.compare(0, 3, "-0.") == 0) {
    s.erase(1, 1);
  }
  return s;
}

void put_bytes(std::string &out, const std::vector<std::uint8_t> &bytes) {
  out += '(';
  for (std::uint8_t b : bytes) {
    if (b == '(' || b == ')' || b == '\\') {
      out += '\\';
    }
    out += static_cast<char>(b);
  }
  out += ')';
}

bool scalar(const Descriptor &v) { return !v.is_array() && !(v.is_object() && !v.contains("_name") && !v.contains("_bytes")); }

void put_value(std::string &out, const Descriptor &v, int indent);

void put_dict(std::string &out, const Descriptor &d, int indent) {
  const std::string tabs(static_cast<std::size_t>(indent), '\t');
  out += "<<\n";
  for (auto it = d.begin(); it != d.end(); ++it) {
    out += tabs + "\t/" + it.key();
    if (it.value().is_object() && !scalar(it.value())) {
      out += "\n" + tabs + "\t";
    } else {
      out += ' ';
    }
    put_value(out, it.value(), indent + 1);
    out += '\n';
  }
  out += tabs + ">>";
}

void put_value(std::string &out, const Descriptor &v, int indent) {
  if (v.is_object() && v.contains("_name")) {
    out += "/" + v["_name"].get<std::string>();
  } else if (v.is_object() && v.contains("_bytes")) {
    put_bytes(out, hex_decode(v["_bytes"].get<std::string>()));
  } else if (v.is_object()) {
    put_dict(out, v, indent);
  } else if (v.is_array()) {
    const bool flat = std::all_of(v.begin(), v.end(), [](const Descriptor &x) { return scalar(x); });
    if (flat) {
      out += "[";
      for (const Descriptor &x : v) {
        out += ' ';
        put_value(out, x, indent);
      }
      out += " ]";
    } else {
      const std::string tabs(static_cast<std::size_t>(indent), '\t');
      out += "[\n";
      for (const Descriptor &x : v) {
        out += tabs + "\t";
        put_value(out, x, indent + 1);
        out += '\n';
      }
      out += tabs + "]";
    }
  } else if (v.is_boolean()) {
    out += v.get<bool>() ? "true" : "false";
  } else if (v.is_number_integer()) {
    out += std::to_string(v.get<std::int64_t>());
  } else if (v.is_number()) {
    out += number_text(v.get<double>());
  } else if (v.is_string()) {
    const std::vector<std::uint16_t> units = utf8_to_utf16(v.get<std::string>());
    std::vector<std::uint8_t> bytes{0xFE, 0xFF};
    for (std::uint16_t u : units) {
      bytes.push_back(static_cast<std::uint8_t>(u >> 8));
      bytes.push_back(static_cast<std::uint8_t>(u & 0xFF));
    }
    put_bytes(out, bytes);
  } else {
    out += "null";
  }
}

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

struct RunStyle {
  std::string font;
  double size = 12.0;
  int color[3] = {0, 0, 0};
  double tracking = 0.0;
  double shift = 0.0;
  bool faux_bold = false;
  bool faux_italic = false;
  bool underline = false;
  bool strike = false;
  double leading = -1.0;
  bool upright_roman = false;
  bool tcy = false;
};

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

bool parse_engine_data(const std::uint8_t *data, std::size_t size, Descriptor &out, std::string &error) {
  try {
    EngineParser p{data, size};
    p.ws();
    out = p.value(0);
    return true;
  } catch (const std::exception &e) {
    if (!parse_failure(e)) {
      throw;
    }
    error = e.what();
    return false;
  }
}

std::vector<std::uint8_t> write_engine_data(const Descriptor &value) {
  std::string out = "\n\n";
  put_value(out, value, 0);
  out += '\n';
  return std::vector<std::uint8_t>(out.begin(), out.end());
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

PsdBlock text_to_psd(const Json &spec, const IRect &pixels, TextEngine &typeset) {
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
    std::string family;
    bool bold = false;
    bool italic = false;
    parse_font(font, family, bold, italic);
    std::string ps = typeset.font_postscript_name(family, bold, italic);
    if (ps.empty()) {
      ps = guess_postscript(family, bold, italic);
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
    data["HorizontalScale"] = 1.0;
    data["VerticalScale"] = 1.0;
    data["Tracking"] = static_cast<std::int64_t>(std::lround(r["tracking"].get<double>()));
    data["AutoKerning"] = true;
    data["Kerning"] = std::int64_t{0};
    data["BaselineShift"] = r["baseline_shift"].get<double>();
    data["FontCaps"] = std::int64_t{0};
    data["FontBaseline"] = std::int64_t{0};
    data["Underline"] = r["underline"].get<bool>();
    data["Strikethrough"] = r["strike"].get<bool>();
    if (r.value("tcy", false)) {
      data["BaselineDirection"] = std::int64_t{3};
    } else if (r.value("upright_roman", false)) {
      data["BaselineDirection"] = std::int64_t{1};
    }
    data["Ligatures"] = true;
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
  const bool boxed = spec.contains("box") && spec["box"].is_object();
  std::int64_t justification = align == "right" ? 1 : align == "center" ? 2 : 0;
  if (boxed && spec.value("justify", false)) {
    justification += 3;
  }
  Descriptor para_props = Descriptor{{"Justification", justification},
                                     {"FirstLineIndent", 0.0},
                                     {"StartIndent", 0.0},
                                     {"EndIndent", 0.0},
                                     {"SpaceBefore", 0.0},
                                     {"SpaceAfter", 0.0},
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
  const double x = spec.value("x", 0.0);
  const double y = spec.value("y", 0.0);
  const double bw = boxed ? spec["box"].value("w", 0.0) : 0.0;
  const double bh = boxed ? spec["box"].value("h", 0.0) : 0.0;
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
  text["TextIndex"] = 0;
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
  return PsdBlock{"TySh", std::move(data)};
}

}
