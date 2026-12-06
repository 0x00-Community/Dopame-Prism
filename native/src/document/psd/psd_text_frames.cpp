#include "editor/document/psd/psd_text.hpp"

#include "psd_text_internal.hpp"

#include "editor/text/text_path.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace editor {

namespace {

constexpr std::size_t kMaxSegments = 4096;
constexpr std::size_t kMaxObjects = 4096;
constexpr double kSame = 1e-3;

using Segment = std::array<double, 8>;

const Descriptor *key(const Descriptor *d, const char *k) {
  if (!d || !d->is_object()) {
    return nullptr;
  }
  auto it = d->find(k);
  return it == d->end() ? nullptr : &*it;
}

const Descriptor *walk(const Descriptor *d, std::initializer_list<const char *> keys) {
  for (const char *k : keys) {
    d = key(d, k);
  }
  return d;
}

const Descriptor *item(const Descriptor *d, std::size_t i) { return d && d->is_array() && i < d->size() ? &(*d)[i] : nullptr; }

bool number(const Descriptor *d, double &out) {
  if (!d || !d->is_number()) {
    return false;
  }
  out = d->get<double>();
  return std::isfinite(out);
}

std::optional<PsdTextFrame> read_frame(const Descriptor *entry) {
  const Descriptor *frame = key(entry, "0");
  if (!frame || !frame->is_object()) {
    return std::nullopt;
  }
  PsdTextFrame f;
  double v = 0.0;
  if (number(walk(frame, {"2", "0"}), v) && v >= 0.0 && v <= 16.0) {
    f.kind = static_cast<int>(v);
  }
  const Descriptor *pts = walk(frame, {"1", "0"});
  if (pts && pts->is_array() && !pts->empty() && pts->size() % 8 == 0 && pts->size() / 8 <= kMaxSegments) {
    for (std::size_t s = 0; s < pts->size(); s += 8) {
      Segment seg{};
      bool ok = true;
      for (std::size_t k = 0; k < 8 && ok; ++k) {
        ok = number(&(*pts)[s + k], seg[k]);
      }
      if (!ok) {
        f.segments.clear();
        break;
      }
      f.segments.push_back(seg);
    }
  }
  const Descriptor *m = walk(frame, {"2", "2"});
  if (m && m->is_array() && m->size() == 6) {
    std::array<double, 6> mat{};
    bool ok = true;
    for (std::size_t k = 0; k < 6 && ok; ++k) {
      ok = number(&(*m)[k], mat[k]);
    }
    if (ok) {
      f.matrix = mat;
    }
  }
  const Descriptor *range = walk(frame, {"2", "6"});
  if (range && range->is_array() && range->size() == 2) {
    number(&(*range)[0], f.start);
    number(&(*range)[1], f.end);
  }
  const Descriptor *flip = walk(frame, {"2", "11", "0"});
  f.reversed = flip && flip->is_boolean() && flip->get<bool>();
  return f;
}

bool same(double ax, double ay, double bx, double by) { return std::fabs(ax - bx) <= kSame && std::fabs(ay - by) <= kSame; }

bool rectangle(const std::vector<Segment> &segs) {
  if (segs.size() != 4 || !same(segs[3][6], segs[3][7], segs[0][0], segs[0][1])) {
    return false;
  }
  for (const Segment &s : segs) {
    const bool straight = same(s[0], s[1], s[2], s[3]) && same(s[4], s[5], s[6], s[7]);
    const bool axis = std::fabs(s[0] - s[6]) <= kSame || std::fabs(s[1] - s[7]) <= kSame;
    if (!straight || !axis) {
      return false;
    }
  }
  return true;
}

double tidy(double v) { return std::round(v * 1e4) / 1e4; }

TextSubpath subpath_of(const Json &sp) {
  TextSubpath out;
  out.closed = sp.value("closed", false);
  if (sp.contains("anchors") && sp["anchors"].is_array()) {
    for (const Json &a : sp["anchors"]) {
      std::array<double, 6> v{};
      for (std::size_t k = 0; k < 6 && k < a.size(); ++k) {
        v[k] = a[k].is_number() ? a[k].get<double>() : 0.0;
      }
      out.anchors.push_back(v);
    }
  }
  return out;
}

Json subpath_json(const TextSubpath &sp) {
  Json anchors = Json::array();
  for (const std::array<double, 6> &a : sp.anchors) {
    anchors.push_back(Json::array({tidy(a[0]), tidy(a[1]), tidy(a[2]), tidy(a[3]), tidy(a[4]), tidy(a[5])}));
  }
  return Json{{"closed", sp.closed}, {"anchors", anchors}};
}

std::vector<Segment> segments_of(const TextSubpath &sp) {
  std::vector<Segment> out;
  const std::size_t n = sp.anchors.size();
  const std::size_t count = n < 2 ? 0 : sp.closed ? n : n - 1;
  for (std::size_t k = 0; k < count; ++k) {
    const std::array<double, 6> &a = sp.anchors[k];
    const std::array<double, 6> &b = sp.anchors[(k + 1) % n];
    out.push_back({a[0], a[1], a[4], a[5], b[2], b[3], b[0], b[1]});
  }
  return out;
}

TextSubpath reversed_of(const TextSubpath &sp) {
  TextSubpath out;
  out.closed = sp.closed;
  for (std::size_t i = sp.anchors.size(); i-- > 0;) {
    const std::array<double, 6> &a = sp.anchors[i];
    out.anchors.push_back({a[0], a[1], a[4], a[5], a[2], a[3]});
  }
  if (sp.closed && !out.anchors.empty()) {
    std::rotate(out.anchors.rbegin(), out.anchors.rbegin() + 1, out.anchors.rend());
  }
  return out;
}

double wrap(double v, double length) {
  if (length <= 0.0) {
    return 0.0;
  }
  v = std::fmod(v, length);
  return v < 0.0 ? v + length : v;
}

Descriptor reals(std::initializer_list<double> values) {
  Descriptor out = Descriptor::array();
  for (double v : values) {
    out.push_back(v);
  }
  return out;
}

Descriptor frame_descriptor(const PsdTextFrame &f) {
  Descriptor data = Descriptor::object();
  Descriptor frame = Descriptor::object();
  if (f.kind == 0) {
    data["6"] = reals({-1.0, -1.0});
    data["11"] = Descriptor{{"4", std::int64_t{-1}}, {"7", false}};
  } else {
    Descriptor pts = Descriptor::array();
    for (const Segment &s : f.segments) {
      for (double v : s) {
        pts.push_back(v);
      }
    }
    frame["1"] = Descriptor{{"0", pts}};
    data["0"] = std::int64_t{f.kind};
    const std::array<double, 6> &m = f.matrix;
    if (m != std::array<double, 6>{1.0, 0.0, 0.0, 1.0, 0.0, 0.0}) {
      data["2"] = reals({m[0], m[1], m[2], m[3], m[4], m[5]});
    }
    if (f.kind == 1) {
      data["6"] = reals({-2.0, -2.0});
      data["11"] = Descriptor{{"4", std::int64_t{-2}}, {"18", -2.0}};
    } else {
      data["6"] = reals({f.start, f.end});
      if (f.reversed) {
        data["11"] = Descriptor{{"0", true}};
      }
    }
  }
  frame["2"] = data;
  return Descriptor{{"0", frame}};
}

Descriptor paint(const Descriptor &values) {
  return Descriptor{{"0", Descriptor{{"0", std::int64_t{1}}, {"1", values}}}, {"99", Descriptor{{"_name", "SimplePaint"}}}};
}

Descriptor txt2_style(const Descriptor &data, std::int64_t font) {
  Descriptor out = Descriptor::object();
  out["0"] = font;
  const char *const keys[][2] = {{"FontSize", "1"},       {"FauxBold", "2"},      {"FauxItalic", "3"},
                                 {"AutoLeading", "4"},    {"Leading", "5"},       {"HorizontalScale", "6"},
                                 {"VerticalScale", "7"},  {"Tracking", "8"},      {"BaselineShift", "9"},
                                 {"FontCaps", "12"},      {"FontBaseline", "13"}, {"Ligatures", "18"},
                                 {"DLigatures", "19"},    {"BaselineDirection", "35"}};
  for (const auto &k : keys) {
    auto it = data.find(k[0]);
    if (it != data.end()) {
      out[k[1]] = *it;
    }
  }
  auto flag = [&](const char *name) {
    auto it = data.find(name);
    return std::int64_t{it != data.end() && it->is_boolean() && it->get<bool>() ? 1 : 0};
  };
  out["11"] = std::int64_t{flag("AutoKerning") ? 1 : 0};
  out["15"] = flag("Strikethrough");
  out["16"] = flag("Underline");
  auto fill = data.find("FillColor");
  if (fill != data.end() && fill->contains("Values")) {
    out["53"] = paint((*fill)["Values"]);
  }
  return out;
}

}

PsdTextFrames text_frames_from_psd(const std::vector<std::uint8_t> &txt2) {
  PsdTextFrames out;
  Descriptor root;
  std::string why;
  if (txt2.empty() || !parse_engine_body(txt2.data(), txt2.size(), root, why)) {
    return out;
  }
  const Descriptor *frames = walk(&root, {"0", "8", "0"});
  const Descriptor *objects = walk(&root, {"1", "1"});
  if (!objects || !objects->is_array()) {
    return out;
  }
  const std::size_t n = std::min(objects->size(), kMaxObjects);
  out.resize(n);
  for (std::size_t i = 0; i < n; ++i) {
    double index = -1.0;
    if (!number(walk(item(walk(&(*objects)[i], {"1", "0"}), 0), {"0"}), index) || index < 0.0) {
      continue;
    }
    out[i] = read_frame(item(frames, static_cast<std::size_t>(index)));
  }
  return out;
}

bool text_frame_path(const PsdTextFrame &f, const double t[6], Json &path, std::string &why) {
  if (f.kind != 1 && f.kind != 2) {
    return false;
  }
  if (f.segments.empty()) {
    if (f.kind == 2) {
      why = "its type path could not be read";
    }
    return false;
  }
  if (f.kind == 1 && rectangle(f.segments)) {
    return false;
  }
  const std::array<double, 6> &m = f.matrix;
  auto map = [&](double x, double y, double &ox, double &oy) {
    const double fx = m[0] * x + m[2] * y + m[4];
    const double fy = m[1] * x + m[3] * y + m[5];
    ox = t[0] * fx + t[2] * fy + t[4];
    oy = t[1] * fx + t[3] * fy + t[5];
  };
  std::vector<std::vector<Segment>> pieces;
  for (const Segment &s : f.segments) {
    if (pieces.empty() || !same(pieces.back().back()[6], pieces.back().back()[7], s[0], s[1])) {
      pieces.emplace_back();
    }
    pieces.back().push_back(s);
  }
  if (f.kind == 2) {
    pieces.resize(1);
  }
  std::vector<TextSubpath> subpaths;
  for (const std::vector<Segment> &piece : pieces) {
    const std::size_t n = piece.size();
    TextSubpath sp;
    sp.closed = n >= 2 && same(piece.back()[6], piece.back()[7], piece.front()[0], piece.front()[1]);
    auto anchor = [&](double x, double y, double ix, double iy, double ox, double oy) {
      std::array<double, 6> a{};
      map(x, y, a[0], a[1]);
      map(ix, iy, a[2], a[3]);
      map(ox, oy, a[4], a[5]);
      sp.anchors.push_back(a);
    };
    for (std::size_t k = 0; k < n; ++k) {
      const Segment &s = piece[k];
      const Segment &prev = piece[(k + n - 1) % n];
      const bool first_open = k == 0 && !sp.closed;
      anchor(s[0], s[1], first_open ? s[0] : prev[4], first_open ? s[1] : prev[5], s[2], s[3]);
    }
    if (!sp.closed) {
      const Segment &s = piece.back();
      anchor(s[6], s[7], s[4], s[5], s[6], s[7]);
    }
    if (sp.anchors.size() < 2) {
      why = "its type path is a single point";
      return false;
    }
    if (f.kind == 1 && !sp.closed) {
      why = "its text frame is not a closed path";
      return false;
    }
    subpaths.push_back(std::move(sp));
  }
  Json list = Json::array();
  for (const TextSubpath &sp : subpaths) {
    list.push_back(subpath_json(sp));
  }
  if (f.kind == 1) {
    path = Json{{"mode", "in"}, {"subpaths", list}};
    return true;
  }
  const TextSubpath &sp = subpaths.front();
  const double count = static_cast<double>(segments_of(sp).size());
  const double length = text_path_length(sp);
  const bool has_start = f.start >= 0.0 && f.start <= count;
  const bool has_end = f.end >= 0.0 && f.end <= count;
  double start = 0.0;
  if (has_start) {
    start = text_path_arc_at(sp, f.start);
  } else if (sp.closed) {
    start = text_path_arc_at(sp, count - 1.0);
  }
  path = Json{{"mode", "on"}, {"subpaths", list}, {"start", tidy(start)}, {"flip", f.reversed}};
  if (has_end) {
    double end = text_path_arc_at(sp, f.end);
    if (sp.closed && end <= start + 1e-6) {
      end += length;
    }
    path["end"] = tidy(std::max(end, start));
  }
  return true;
}

PsdTextFrame text_path_frame(const Json &path, double x, double y) {
  PsdTextFrame f;
  f.matrix = {1.0, 0.0, 0.0, 1.0, -x, -y};
  const Json &list = path["subpaths"];
  if (path.value("mode", std::string("on")) == "in") {
    f.kind = 1;
    for (const Json &sp : list) {
      const std::vector<Segment> segs = segments_of(subpath_of(sp));
      f.segments.insert(f.segments.end(), segs.begin(), segs.end());
    }
    return f;
  }
  f.kind = 2;
  TextSubpath sp = subpath_of(list.at(0));
  const double length = text_path_length(sp);
  double start = path.value("start", 0.0);
  std::optional<double> end;
  if (path.contains("end") && path["end"].is_number()) {
    end = path["end"].get<double>();
  }
  double span = length;
  if (sp.closed && end) {
    span = wrap(*end - start, length);
    if (span <= 1e-9) {
      span += length;
    }
  }
  if (path.value("flip", false)) {
    if (sp.closed) {
      start = wrap(length - (start + span), length);
      if (end) {
        end = start + span;
      }
    } else {
      const double e = end ? std::clamp(*end, 0.0, length) : length;
      const double s = std::clamp(start, 0.0, e);
      start = length - e;
      end = s > 1e-9 || end ? std::optional<double>(length - s) : std::nullopt;
    }
    sp = reversed_of(sp);
  }
  f.segments = segments_of(sp);
  const double count = static_cast<double>(f.segments.size());
  if (sp.closed) {
    const double last = text_path_arc_at(sp, count - 1.0);
    if (!end && std::fabs(wrap(start, length) - last) < kSame) {
      return f;
    }
    f.start = text_path_position_at(sp, wrap(start, length));
    f.end = end && span < length - kSame ? text_path_position_at(sp, wrap(start + span, length)) : -1.0;
    return f;
  }
  start = std::clamp(start, 0.0, length);
  if (end) {
    f.start = text_path_position_at(sp, start);
    f.end = text_path_position_at(sp, std::clamp(*end, start, length));
  } else if (start > 1e-9) {
    f.start = text_path_position_at(sp, start);
  }
  return f;
}

namespace {

Descriptor txt2_font(const std::string &name, std::int64_t type) {
  return Descriptor{
      {"0", Descriptor{{"0", Descriptor{{"0", name}, {"2", type}}}, {"99", Descriptor{{"_name", "CoolTypeFont"}}}}}};
}

template <typename FontIndex>
Descriptor txt2_object(const PsdTextObject &o, std::int64_t frame, FontIndex font_index) {
  Descriptor paragraphs = Descriptor::array();
  for (std::int64_t len : o.paragraphs) {
    const Descriptor sheet{{"0", ""}, {"5", Descriptor{{"0", o.justification}}}, {"6", std::int64_t{0}}};
    paragraphs.push_back(Descriptor{{"0", Descriptor{{"0", sheet}}}, {"1", len}});
  }
  Descriptor styles = Descriptor::array();
  for (const auto &s : o.styles) {
    std::int64_t font = 0;
    auto f = s.first.find("Font");
    if (f != s.first.end() && f->is_number_integer()) {
      const std::int64_t k = f->get<std::int64_t>();
      if (k >= 0 && static_cast<std::size_t>(k) < o.fonts.size()) {
        font = font_index(o.fonts[static_cast<std::size_t>(k)]);
      }
    }
    const Descriptor sheet{{"0", ""}, {"5", std::int64_t{0}}, {"6", txt2_style(s.first, font)}};
    styles.push_back(Descriptor{{"0", Descriptor{{"0", sheet}}}, {"1", s.second}});
  }
  const Descriptor model{{"0", o.text}, {"5", Descriptor{{"0", paragraphs}}}, {"6", Descriptor{{"0", styles}}}};
  const Descriptor view{{"0", Descriptor::array({Descriptor{{"0", frame}}})}};
  return Descriptor{{"0", model}, {"1", view}};
}

const std::vector<std::string> kTxt2Objects{"1", "1"};
const std::vector<std::string> kTxt2Frames{"0", "8", "0"};
const std::vector<std::string> kTxt2Fonts{"0", "1", "0"};

}

std::vector<std::uint8_t> build_txt2(const std::vector<PsdTextObject> &objects) {
  std::vector<std::string> names;
  auto font_index = [&](const std::string &name) {
    auto it = std::find(names.begin(), names.end(), name);
    if (it != names.end()) {
      return static_cast<std::int64_t>(it - names.begin());
    }
    names.push_back(name);
    return static_cast<std::int64_t>(names.size() - 1);
  };
  Descriptor frames = Descriptor::array();
  Descriptor list = Descriptor::array();
  for (std::size_t i = 0; i < objects.size(); ++i) {
    frames.push_back(frame_descriptor(objects[i].frame));
    list.push_back(txt2_object(objects[i], static_cast<std::int64_t>(i), font_index));
  }
  Descriptor fonts = Descriptor::array();
  names.push_back("AdobeInvisFont");
  for (std::size_t k = 0; k < names.size(); ++k) {
    const std::int64_t type = k + 1 == names.size() ? 0 : 1;
    fonts.push_back(txt2_font(names[k], type));
  }
  const Descriptor black = paint(reals({1.0, 0.0, 0.0, 0.0}));
  const Descriptor char_sheet{{"0", Descriptor{{"0", "Normal RGB"}, {"6", Descriptor{{"0", std::int64_t{0}}, {"1", 12.0}, {"53", black}}}}}};
  const Descriptor para_sheet{
      {"0", Descriptor{{"0", "Normal RGB"}, {"5", Descriptor{{"0", std::int64_t{0}}}}, {"6", std::int64_t{0}}}}};
  Descriptor root = Descriptor::object();
  root["0"] = Descriptor{{"1", Descriptor{{"0", fonts}}},
                         {"5", Descriptor{{"0", Descriptor::array({char_sheet})}}},
                         {"6", Descriptor{{"0", Descriptor::array({para_sheet})}}},
                         {"8", Descriptor{{"0", frames}}}};
  root["1"] = Descriptor{{"0", Descriptor{{"1", std::int64_t{0}},
                                          {"2", std::int64_t{0}},
                                          {"3", 0.583},
                                          {"4", 0.333},
                                          {"5", 0.583},
                                          {"6", 0.333},
                                          {"7", 0.7},
                                          {"8", true}}},
                         {"1", list}};
  return write_engine_body(root);
}

std::int64_t txt2_object_count(const std::vector<std::uint8_t> &txt2) {
  std::vector<EngineSpan> objects;
  std::vector<EngineSpan> frames;
  std::vector<EngineSpan> fonts;
  std::size_t close = 0;
  if (txt2.empty() || !engine_body_array(txt2.data(), txt2.size(), kTxt2Objects, objects, close) ||
      !engine_body_array(txt2.data(), txt2.size(), kTxt2Frames, frames, close) ||
      !engine_body_array(txt2.data(), txt2.size(), kTxt2Fonts, fonts, close)) {
    return -1;
  }
  return static_cast<std::int64_t>(objects.size());
}

std::vector<std::uint8_t> merge_txt2(const std::vector<std::uint8_t> &original,
                                     const std::vector<std::pair<std::int64_t, PsdTextObject>> &objects) {
  std::vector<EngineSpan> items;
  std::vector<EngineSpan> frame_items;
  std::vector<EngineSpan> font_items;
  std::size_t objects_close = 0;
  std::size_t frames_close = 0;
  std::size_t fonts_close = 0;
  Descriptor root;
  std::string why;
  if (!engine_body_array(original.data(), original.size(), kTxt2Objects, items, objects_close) ||
      !engine_body_array(original.data(), original.size(), kTxt2Frames, frame_items, frames_close) ||
      !engine_body_array(original.data(), original.size(), kTxt2Fonts, font_items, fonts_close) ||
      !parse_engine_body(original.data(), original.size(), root, why)) {
    return original;
  }
  std::vector<std::string> names;
  if (const Descriptor *list = walk(&root, {"0", "1", "0"})) {
    for (std::size_t k = 0; k < list->size(); ++k) {
      const Descriptor *name = walk(item(list, k), {"0", "0", "0"});
      names.push_back(name && name->is_string() ? name->get<std::string>() : std::string());
    }
  }
  if (names.size() != font_items.size()) {
    return original;
  }
  std::string new_fonts;
  auto font_index = [&](const std::string &name) {
    auto it = std::find(names.begin(), names.end(), name);
    if (it != names.end()) {
      return static_cast<std::int64_t>(it - names.begin());
    }
    names.push_back(name);
    new_fonts += " " + write_engine_body_value(txt2_font(name, 1));
    return static_cast<std::int64_t>(names.size() - 1);
  };
  struct Edit {
    std::size_t begin;
    std::size_t end;
    std::string text;
  };
  std::vector<Edit> edits;
  std::string new_frames;
  std::string appended;
  std::int64_t next_frame = static_cast<std::int64_t>(frame_items.size());
  std::vector<std::pair<std::int64_t, PsdTextObject>> sorted = objects;
  std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
  std::int64_t next_object = static_cast<std::int64_t>(items.size());
  for (const auto &entry : sorted) {
    const std::int64_t frame = next_frame++;
    new_frames += " " + write_engine_body_value(frame_descriptor(entry.second.frame));
    const std::string text = write_engine_body_value(txt2_object(entry.second, frame, font_index));
    if (entry.first >= 0 && entry.first < static_cast<std::int64_t>(items.size())) {
      const EngineSpan &span = items[static_cast<std::size_t>(entry.first)];
      edits.push_back({span.begin, span.end, text});
    } else if (entry.first == next_object) {
      appended += " " + text;
      ++next_object;
    } else {
      return original;
    }
  }
  if (!appended.empty()) {
    edits.push_back({objects_close, objects_close, appended + " "});
  }
  if (!new_frames.empty()) {
    edits.push_back({frames_close, frames_close, new_frames + " "});
  }
  if (!new_fonts.empty()) {
    edits.push_back({fonts_close, fonts_close, new_fonts + " "});
  }
  std::sort(edits.begin(), edits.end(), [](const Edit &a, const Edit &b) { return a.begin > b.begin; });
  std::vector<std::uint8_t> out = original;
  for (const Edit &e : edits) {
    out.erase(out.begin() + static_cast<std::ptrdiff_t>(e.begin), out.begin() + static_cast<std::ptrdiff_t>(e.end));
    out.insert(out.begin() + static_cast<std::ptrdiff_t>(e.begin), e.text.begin(), e.text.end());
  }
  return out;
}

}
