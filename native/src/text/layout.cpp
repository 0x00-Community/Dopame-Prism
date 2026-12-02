#include "editor/text/text_layout.hpp"

#include "line_break_internal.hpp"
#include "text_internal.hpp"

#include <algorithm>
#include <cmath>

namespace editor {

namespace text {

struct Style {
  std::string family = "Helvetica";
  bool bold = false;
  bool italic = false;
  double size = 12.0;
  std::uint8_t color[3] = {0, 0, 0};
  double tracking = 0.0;
  double shift = 0.0;
  bool faux_bold = false;
  bool faux_italic = false;
  bool underline = false;
  bool strike = false;
  bool upright_roman = false;
  bool tcy = false;
  std::size_t face = 0;
};

namespace {

double num(const Json &o, const char *key, double fallback) {
  auto it = o.find(key);
  return it != o.end() && it->is_number() ? it->get<double>() : fallback;
}

bool flag(const Json &o, const char *key, bool fallback) {
  auto it = o.find(key);
  return it != o.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

void parse_font(const std::string &font, Style &s) {
  const std::size_t q = font.find('"');
  if (q == std::string::npos) {
    s.family = font;
    s.bold = s.italic = false;
    return;
  }
  const std::string prefix = lower(font.substr(0, q));
  const std::size_t last = font.rfind('"');
  s.family = last > q ? font.substr(q + 1, last - q - 1) : font.substr(q + 1);
  s.bold = prefix.find("bold") != std::string::npos;
  s.italic = prefix.find("italic") != std::string::npos;
}

void apply(const Json &o, Style &s) {
  auto font = o.find("font");
  if (font != o.end() && font->is_string()) {
    parse_font(font->get<std::string>(), s);
  }
  s.size = num(o, "size", s.size);
  auto color = o.find("color");
  if (color != o.end() && color->is_array() && color->size() >= 3) {
    for (int i = 0; i < 3; ++i) {
      const double v = (*color)[static_cast<std::size_t>(i)].is_number() ? (*color)[static_cast<std::size_t>(i)].get<double>() : 0.0;
      s.color[i] = static_cast<std::uint8_t>(std::clamp(std::lround(v), 0L, 255L));
    }
  }
  s.tracking = num(o, "tracking", s.tracking);
  s.shift = num(o, "baseline_shift", s.shift);
  s.faux_bold = flag(o, "faux_bold", s.faux_bold);
  s.faux_italic = flag(o, "faux_italic", s.faux_italic);
  s.underline = flag(o, "underline", s.underline);
  s.strike = flag(o, "strike", s.strike);
  s.upright_roman = flag(o, "upright_roman", s.upright_roman);
  s.tcy = flag(o, "tcy", s.tcy);
}

void decode(const std::string &s, std::u32string &cps, std::vector<std::size_t> &u16) {
  std::size_t i = 0;
  std::size_t unit = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    char32_t cp = 0xFFFD;
    std::size_t n = 1;
    if (c < 0x80) {
      cp = c;
    } else if ((c >> 5) == 6 && i + 1 < s.size()) {
      cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
      n = 2;
    } else if ((c >> 4) == 14 && i + 2 < s.size()) {
      cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
           (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
      n = 3;
    } else if ((c >> 3) == 30 && i + 3 < s.size()) {
      cp = ((c & 0x07u) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12) |
           ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
      n = 4;
    }
    cps.push_back(cp);
    u16.push_back(unit);
    unit += cp >= 0x10000 ? 2 : 1;
    i += n;
  }
  u16.push_back(unit);
}

struct Cluster {
  std::size_t start = 0;
  std::size_t end = 0;
  double advance = 0.0;
  std::size_t glyph = 0;
  std::size_t glyphs = 0;
  std::size_t run = 0;
  bool space = false;
};

struct Glyph {
  std::size_t face = 0;
  std::uint32_t id = 0;
  double dx = 0.0;
  double dy = 0.0;
  double advance = 0.0;
  bool upright = false;
};

struct Paragraph {
  std::size_t start = 0;
  std::size_t end = 0;
  std::vector<Cluster> clusters;
  std::vector<Glyph> glyphs;
};

std::vector<std::size_t> faces_for(FaceRegistry &reg, const Paragraph &p, const std::u32string &cps,
                                   const std::vector<std::size_t> &run_of, const std::vector<Style> &styles,
                                   std::vector<std::uint32_t> &missing) {
  const std::size_t n = p.end - p.start;
  std::vector<std::size_t> face_of(n);
  for (std::size_t i = 0; i < n; ++i) {
    const char32_t cp = cps[p.start + i];
    const Style &st = styles[run_of[p.start + i]];
    bool found = true;
    face_of[i] = (cp < 0x20 || is_space(cp)) ? st.face : reg.for_codepoint(st.face, cp, st.family, found);
    if (!found && std::find(missing.begin(), missing.end(), static_cast<std::uint32_t>(cp)) == missing.end()) {
      missing.push_back(static_cast<std::uint32_t>(cp));
    }
  }
  return face_of;
}

double em_ascent(const Face &face, double em) {
  const double total = face.ascender + face.descender;
  return total > 0 ? face.ascender / total * em : em * 0.8;
}

enum Flow : std::uint8_t { Sideways = 0, Upright = 1, Across = 2 };

void shape(FaceRegistry &reg, Paragraph &p, const std::u32string &cps, const std::vector<std::size_t> &run_of,
           std::vector<Style> &styles, double scale, const std::vector<std::size_t> &face_of,
           const std::vector<std::uint8_t> *flow) {
  const std::size_t n = p.end - p.start;
  if (n == 0) {
    return;
  }
  const HbBuffer buffer(hb_buffer_create());
  hb_buffer_t *buf = buffer.get();
  std::size_t seg = 0;
  while (seg < n) {
    std::size_t end = seg + 1;
    const std::size_t run = run_of[p.start + seg];
    const std::uint8_t mode = flow ? (*flow)[seg] : static_cast<std::uint8_t>(Sideways);
    const bool up = mode == Upright;
    while (end < n && run_of[p.start + end] == run && face_of[end] == face_of[seg] && (!flow || (*flow)[end] == mode)) {
      ++end;
    }
    const Style &st = styles[run];
    Face &face = reg.face(face_of[seg]);
    hb_buffer_clear_contents(buf);
    hb_buffer_add_utf32(buf, reinterpret_cast<const std::uint32_t *>(cps.data() + p.start), static_cast<int>(n),
                        static_cast<unsigned>(seg), static_cast<int>(end - seg));
    hb_buffer_set_direction(buf, up ? HB_DIRECTION_TTB : HB_DIRECTION_LTR);
    hb_buffer_guess_segment_properties(buf);
    const double px = st.size * scale;
    const int s64 = static_cast<int>(std::lround(px * 64.0));
    std::vector<Glyph> local;
    std::vector<std::uint32_t> cluster_of;
    if (hb_font_t *font = face.font.get()) {
      hb_font_set_scale(font, s64, s64);
      hb_feature_t features[2];
      unsigned nf = 0;
      if (st.tracking != 0.0) {
        hb_feature_from_string("liga=0", -1, &features[nf++]);
        hb_feature_from_string("clig=0", -1, &features[nf++]);
      }
      hb_shape(font, buf, features, nf);
      unsigned count = 0;
      hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buf, &count);
      hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(buf, &count);
      for (unsigned g = 0; g < count; ++g) {
        Glyph gl;
        gl.face = face_of[seg];
        gl.id = info[g].codepoint;
        gl.dx = pos[g].x_offset / 64.0;
        gl.dy = pos[g].y_offset / 64.0;
        gl.advance = up ? -pos[g].y_advance / 64.0 : pos[g].x_advance / 64.0;
        gl.upright = up;
        if (up && !face.vertical_metrics) {
          hb_position_t ox = 0;
          hb_position_t oy = 0;
          hb_font_get_glyph_v_origin(font, gl.id, &ox, &oy);
          const double half = hb_font_get_glyph_h_advance(font, gl.id) / 128.0;
          gl.dx += ox / 64.0 - half;
          gl.dy += oy / 64.0 - em_ascent(face, px);
          gl.advance = px;
        }
        local.push_back(gl);
        cluster_of.push_back(info[g].cluster);
      }
    } else {
      for (std::size_t i = seg; i < end; ++i) {
        Glyph gl;
        gl.face = face_of[seg];
        gl.advance = up ? px : px * 0.5;
        gl.upright = up;
        local.push_back(gl);
        cluster_of.push_back(static_cast<std::uint32_t>(i));
      }
    }
    if (mode == Across && !local.empty()) {
      double width = 0.0;
      for (const Glyph &gl : local) {
        width += gl.advance;
      }
      double pen = 0.0;
      for (Glyph &gl : local) {
        const double advance = gl.advance;
        gl.dx += pen - width / 2.0;
        gl.dy -= em_ascent(face, px);
        gl.advance = 0.0;
        gl.upright = true;
        pen += advance;
      }
      local.back().advance = px;
      std::fill(cluster_of.begin(), cluster_of.end(), static_cast<std::uint32_t>(seg));
    }
    std::size_t g = 0;
    while (g < local.size()) {
      std::size_t h = g + 1;
      while (h < local.size() && cluster_of[h] == cluster_of[g]) {
        ++h;
      }
      Cluster c;
      c.start = p.start + cluster_of[g];
      c.end = p.start + (h < local.size() ? cluster_of[h] : end);
      if (c.end <= c.start) {
        c.end = c.start + 1;
      }
      c.run = run;
      c.glyph = p.glyphs.size();
      c.glyphs = h - g;
      c.space = is_space(cps[c.start]);
      for (std::size_t k = g; k < h; ++k) {
        c.advance += local[k].advance;
        p.glyphs.push_back(local[k]);
      }
      c.advance += st.tracking / 1000.0 * px * static_cast<double>(c.end - c.start);
      p.clusters.push_back(c);
      g = h;
    }
    seg = end;
  }
}

bool vert_substitutes(Face &face, char32_t cp, double px) {
  hb_codepoint_t nominal = 0;
  hb_font_t *font = face.font.get();
  if (!font || !hb_font_get_nominal_glyph(font, cp, &nominal)) {
    return false;
  }
  const int s64 = static_cast<int>(std::lround(px * 64.0));
  hb_font_set_scale(font, s64, s64);
  const HbBuffer buf(hb_buffer_create());
  const std::uint32_t one = static_cast<std::uint32_t>(cp);
  hb_buffer_add_utf32(buf.get(), &one, 1, 0, 1);
  hb_buffer_set_direction(buf.get(), HB_DIRECTION_TTB);
  hb_buffer_guess_segment_properties(buf.get());
  hb_shape(font, buf.get(), nullptr, 0);
  unsigned count = 0;
  hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buf.get(), &count);
  return count >= 1 && info[0].codepoint != nominal;
}

std::vector<std::uint8_t> vertical_flow(FaceRegistry &reg, const Paragraph &p, std::u32string &cps,
                                        const std::vector<std::size_t> &run_of, const std::vector<Style> &styles,
                                        double scale, const std::vector<std::size_t> &face_of) {
  const std::size_t n = p.end - p.start;
  std::vector<std::uint8_t> flow(n, Sideways);
  for (std::size_t i = 0; i < n; ++i) {
    const char32_t cp = cps[p.start + i];
    const Style &st = styles[run_of[p.start + i]];
    if (st.tcy) {
      flow[i] = Across;
      continue;
    }
    const VerticalOrientation o = vertical_orientation(cp);
    if (o == VerticalOrientation::Upright) {
      flow[i] = Upright;
      continue;
    }
    if (o == VerticalOrientation::Rotated) {
      flow[i] = st.upright_roman && !is_space(cp) && cp >= 0x20 ? Upright : Sideways;
      continue;
    }
    Face &face = reg.face(face_of[i]);
    if (vert_substitutes(face, cp, st.size * scale)) {
      flow[i] = Upright;
      continue;
    }
    const char32_t form = vertical_presentation_form(cp);
    if (form != 0 && reg.has_glyph(face_of[i], form)) {
      cps[p.start + i] = form;
      flow[i] = Upright;
      continue;
    }
    flow[i] = o == VerticalOrientation::UprightUnlessVert ? Upright : Sideways;
  }
  return flow;
}

struct LineSpan {
  std::size_t from = 0;
  std::size_t to = 0;
  std::size_t start = 0;
  std::size_t end = 0;
  bool last = true;
};

double span_width(const Paragraph &p, std::size_t from, std::size_t to) {
  std::size_t visible = to;
  while (visible > from && p.clusters[visible - 1].space) {
    --visible;
  }
  double w = 0.0;
  for (std::size_t k = from; k < visible; ++k) {
    w += p.clusters[k].advance;
  }
  return w;
}

std::vector<LineSpan> wrap(const Paragraph &p, const std::u32string &cps, double limit, bool boxed) {
  std::vector<LineSpan> out;
  const std::size_t n = p.clusters.size();
  if (!boxed || n == 0) {
    out.push_back({0, n, p.start, p.end, true});
    return out;
  }
  const std::u32string para = cps.substr(p.start, p.end - p.start);
  const std::vector<bool> opp = break_opportunities(para);
  std::size_t line = 0;
  double width = 0.0;
  std::size_t last_break = 0;
  for (std::size_t k = 0; k < n; ++k) {
    const Cluster &c = p.clusters[k];
    if (k > line && opp[c.start - p.start]) {
      last_break = k;
    }
    if (!c.space && k > line && width + c.advance > limit + 1e-9) {
      const std::size_t at = last_break > line ? last_break : k;
      out.push_back({line, at, p.clusters[line].start, p.clusters[at].start, false});
      line = at;
      last_break = line;
      width = 0.0;
      for (std::size_t j = line; j < k; ++j) {
        width += p.clusters[j].advance;
      }
    }
    width += c.advance;
  }
  out.push_back({line, n, p.clusters[line].start, p.end, true});
  return out;
}

void layout_vertical(FaceRegistry &reg, const Json &spec, double scale, const std::u32string &cps,
                     const std::vector<std::size_t> &u16, const std::vector<std::size_t> &run_of,
                     std::vector<Style> &styles, std::vector<Paragraph> &paras, TextLayout &out) {
  const double leading = num(spec, "leading", num(spec, "size", 12.0) * 1.2) * scale;
  const double x0 = num(spec, "x", 0.0) * scale;
  const double y0 = num(spec, "y", 0.0) * scale;
  const bool boxed = spec.contains("box") && spec["box"].is_object();
  const double box_w = boxed ? num(spec["box"], "w", 0.0) * scale : 0.0;
  const double box_h = boxed ? num(spec["box"], "h", 0.0) * scale : 0.0;
  const bool justify = boxed && flag(spec, "justify", false);
  const std::string align = spec.value("align", std::string("left"));
  auto style_at = [&](std::size_t cp) -> const Style & {
    return styles[cp < run_of.size() ? run_of[cp] : (run_of.empty() ? 0 : run_of.back())];
  };
  std::u32string shaped = cps;
  double first_half = -1.0;
  std::size_t column = 0;
  for (Paragraph &p : paras) {
    const std::vector<std::size_t> face_of = faces_for(reg, p, cps, run_of, styles, out.missing);
    const std::vector<std::uint8_t> flow = vertical_flow(reg, p, shaped, run_of, styles, scale, face_of);
    shape(reg, p, shaped, run_of, styles, scale, face_of, &flow);
    for (const LineSpan &ls : wrap(p, cps, box_h, boxed)) {
      TextLine line;
      line.start = u16[ls.start];
      line.end = u16[ls.end];
      double half = 0.0;
      if (ls.from == ls.to) {
        half = style_at(ls.start < cps.size() ? ls.start : (ls.start > 0 ? ls.start - 1 : 0)).size * scale / 2.0;
      }
      double ink_left = half;
      double ink_right = half;
      for (std::size_t k = ls.from; k < ls.to; ++k) {
        const Style &st = styles[p.clusters[k].run];
        half = std::max(half, st.size * scale / 2.0);
        ink_left = std::max(ink_left, st.size * scale / 2.0 - st.shift * scale);
        ink_right = std::max(ink_right, st.size * scale / 2.0 + st.shift * scale);
      }
      if (first_half < 0) {
        first_half = half;
      }
      const double cx = (boxed ? x0 + box_w - first_half : x0) - static_cast<double>(column) * leading;
      line.x = cx;
      line.ascent = std::max(half, ink_left);
      line.descent = std::max(half, ink_right);
      const double natural = span_width(p, ls.from, ls.to);
      std::size_t spaces = 0;
      std::size_t visible = ls.to;
      while (visible > ls.from && p.clusters[visible - 1].space) {
        --visible;
      }
      for (std::size_t k = ls.from; k < visible; ++k) {
        spaces += p.clusters[k].space ? 1 : 0;
      }
      const bool spread = justify && !ls.last && spaces > 0;
      const double gap = spread ? (box_h - natural) / static_cast<double>(spaces) : 0.0;
      const double span = spread ? box_h : natural;
      double top = y0;
      if (boxed) {
        top = (align == "left" || spread) ? y0 : align == "center" ? y0 + (box_h - span) / 2.0 : y0 + box_h - span;
      } else {
        top = align == "left" ? y0 : align == "center" ? y0 - span / 2.0 : y0 - span;
      }
      line.baseline = top;
      line.width = span;
      double pen = top;
      for (std::size_t k = ls.from; k < ls.to; ++k) {
        const Cluster &c = p.clusters[k];
        const Style &st = styles[c.run];
        const double em = st.size * scale;
        const std::size_t cps_in = c.end - c.start;
        for (std::size_t j = c.start; j < c.end; ++j) {
          const double at = pen + c.advance * static_cast<double>(j - c.start) / static_cast<double>(cps_in);
          out.carets[u16[j]] = at;
          if (u16[j + 1] - u16[j] == 2) {
            out.carets[u16[j] + 1] = at;
          }
        }
        double gy = pen;
        for (std::size_t g = c.glyph; g < c.glyph + c.glyphs; ++g) {
          const Glyph &gl = p.glyphs[g];
          if (!c.space) {
            if (gl.upright) {
              out.glyphs.push_back({gl.face, gl.id, cx + gl.dx + st.shift * scale, gy - gl.dy, em, c.run, false});
            } else {
              const Face &f = reg.face(gl.face);
              const double asc = em_ascent(f, em);
              const double bx = cx - (asc - (em - asc)) / 2.0;
              out.glyphs.push_back({gl.face, gl.id, bx + gl.dy + st.shift * scale, gy + gl.dx, em, c.run, true});
            }
          }
          gy += gl.advance;
        }
        const double adv = c.advance + (c.space && k < visible ? gap : 0.0);
        if ((st.underline || st.strike) && k < visible) {
          const Face &f = reg.face(st.face);
          auto add = [&](double x, double thick) {
            const double t = std::max(thick * em, 1.0 * scale);
            TextDecoration d{x - t / 2.0, x + t / 2.0, pen, pen + adv, c.run};
            if (!out.decorations.empty()) {
              TextDecoration &prev = out.decorations.back();
              if (prev.run == d.run && std::abs(prev.y1 - d.y0) < 1e-9 && prev.x0 == d.x0) {
                prev.y1 = d.y1;
                return;
              }
            }
            out.decorations.push_back(d);
          };
          if (st.underline) {
            add(cx + em / 2.0 + st.shift * scale, f.underline_thickness);
          }
          if (st.strike) {
            add(cx + st.shift * scale, f.strike_thickness);
          }
        }
        pen += adv;
      }
      out.carets[u16[ls.end]] = pen;
      out.lines.push_back(line);
      ++column;
    }
  }
}

}

TextLayout layout_impl(FaceRegistry &reg, const Json &spec, double scale, std::vector<Style> &styles) {
  TextLayout out;
  out.scale = scale;
  out.vertical = flag(spec, "vertical", false);
  Style base;
  apply(spec, base);
  const std::string content = spec.value("content", std::string());
  std::u32string cps;
  std::vector<std::size_t> u16;
  decode(content, cps, u16);
  const std::size_t units = u16.back();
  std::vector<std::size_t> run_of(cps.size(), 0);
  styles.clear();
  auto runs = spec.find("runs");
  if (runs != spec.end() && runs->is_array() && !runs->empty()) {
    std::size_t at = 0;
    std::size_t cp = 0;
    for (const Json &r : *runs) {
      Style s = base;
      apply(r, s);
      const std::size_t len = r.value("length", std::size_t{0});
      const std::size_t idx = styles.size();
      styles.push_back(s);
      at += len;
      while (cp < cps.size() && u16[cp] < at) {
        run_of[cp++] = idx;
      }
    }
    while (cp < cps.size()) {
      run_of[cp++] = styles.size() - 1;
    }
  } else {
    styles.push_back(base);
  }
  for (Style &s : styles) {
    s.face = reg.primary(s.family, s.bold, s.italic);
    TextPaint paint;
    std::copy(s.color, s.color + 3, paint.color);
    paint.embolden = s.faux_bold || reg.face(s.face).file.synthetic_bold;
    paint.slant = s.faux_italic || reg.face(s.face).file.synthetic_italic;
    out.paints.push_back(paint);
  }
  out.carets.assign(units + 1, 0.0);
  const double leading = num(spec, "leading", base.size * 1.2) * scale;
  const double x0 = num(spec, "x", 0.0) * scale;
  const double y0 = num(spec, "y", 0.0) * scale;
  std::vector<Paragraph> paras;
  std::size_t start = 0;
  for (std::size_t i = 0; i <= cps.size(); ++i) {
    if (i == cps.size() || cps[i] == U'\n') {
      Paragraph p;
      p.start = start;
      p.end = i;
      paras.push_back(std::move(p));
      start = i + 1;
    }
  }
  auto style_at = [&](std::size_t cp) -> const Style & {
    return styles[cp < run_of.size() ? run_of[cp] : (run_of.empty() ? 0 : run_of.back())];
  };
  if (out.vertical) {
    layout_vertical(reg, spec, scale, cps, u16, run_of, styles, paras, out);
    return out;
  }
  const bool boxed = spec.contains("box") && spec["box"].is_object();
  const double box_w = boxed ? num(spec["box"], "w", 0.0) * scale : 0.0;
  const bool justify = boxed && flag(spec, "justify", false);
  const std::string align = spec.value("align", std::string("left"));
  double first_ascent = -1.0;
  std::size_t line_no = 0;
  for (Paragraph &p : paras) {
    shape(reg, p, cps, run_of, styles, scale, faces_for(reg, p, cps, run_of, styles, out.missing), nullptr);
    for (const LineSpan &ls : wrap(p, cps, box_w, boxed)) {
      TextLine line;
      line.start = u16[ls.start];
      line.end = u16[ls.end];
      double asc = 0.0;
      double desc = 0.0;
      if (ls.from == ls.to) {
        const Style &st = style_at(ls.start < cps.size() ? ls.start : (ls.start > 0 ? ls.start - 1 : 0));
        asc = reg.face(st.face).ascender * st.size * scale;
        desc = reg.face(st.face).descender * st.size * scale;
      }
      double ink_asc = asc;
      double ink_desc = desc;
      for (std::size_t k = ls.from; k < ls.to; ++k) {
        const Cluster &c = p.clusters[k];
        const Style &st = styles[c.run];
        asc = std::max(asc, reg.face(st.face).ascender * st.size * scale);
        desc = std::max(desc, reg.face(st.face).descender * st.size * scale);
        for (std::size_t g = c.glyph; g < c.glyph + c.glyphs; ++g) {
          const Face &used = reg.face(p.glyphs[g].face);
          ink_asc = std::max(ink_asc, used.ascender * st.size * scale + st.shift * scale);
          ink_desc = std::max(ink_desc, used.descender * st.size * scale - st.shift * scale);
        }
      }
      if (first_ascent < 0) {
        first_ascent = asc;
      }
      line.ascent = std::max(asc, ink_asc);
      line.descent = std::max(desc, ink_desc);
      const double natural = span_width(p, ls.from, ls.to);
      std::size_t spaces = 0;
      std::size_t visible = ls.to;
      while (visible > ls.from && p.clusters[visible - 1].space) {
        --visible;
      }
      for (std::size_t k = ls.from; k < visible; ++k) {
        spaces += p.clusters[k].space ? 1 : 0;
      }
      const bool spread = justify && !ls.last && spaces > 0;
      const double gap = spread ? (box_w - natural) / static_cast<double>(spaces) : 0.0;
      const double span = spread ? box_w : natural;
      double x = x0;
      if (boxed) {
        x = (align == "left" || spread) ? x0 : align == "center" ? x0 + (box_w - span) / 2.0 : x0 + box_w - span;
      } else {
        x = align == "left" ? x0 : align == "center" ? x0 - span / 2.0 : x0 - span;
      }
      line.x = x;
      line.width = span;
      line.baseline = (boxed ? y0 + first_ascent : y0) + static_cast<double>(line_no) * leading;
      double pen = x;
      for (std::size_t k = ls.from; k < ls.to; ++k) {
        const Cluster &c = p.clusters[k];
        const Style &st = styles[c.run];
        const std::size_t cps_in = c.end - c.start;
        for (std::size_t j = c.start; j < c.end; ++j) {
          const double at = pen + c.advance * static_cast<double>(j - c.start) / static_cast<double>(cps_in);
          out.carets[u16[j]] = at;
          if (u16[j + 1] - u16[j] == 2) {
            out.carets[u16[j] + 1] = at;
          }
        }
        double gx = pen;
        for (std::size_t g = c.glyph; g < c.glyph + c.glyphs; ++g) {
          const Glyph &gl = p.glyphs[g];
          if (!c.space) {
            out.glyphs.push_back({gl.face, gl.id, gx + gl.dx, line.baseline - gl.dy - st.shift * scale, st.size * scale, c.run});
          }
          gx += gl.advance;
        }
        const double adv = c.advance + (c.space && k < visible ? gap : 0.0);
        if (st.underline || st.strike) {
          const Face &f = reg.face(st.face);
          const double px = st.size * scale;
          auto add = [&](double pos, double thick) {
            const double t = std::max(thick * px, 1.0 * scale);
            const double cy = line.baseline - pos * px - st.shift * scale;
            TextDecoration d{pen, pen + adv, cy - t / 2.0, cy + t / 2.0, c.run};
            if (!out.decorations.empty()) {
              TextDecoration &prev = out.decorations.back();
              if (prev.run == d.run && std::abs(prev.x1 - d.x0) < 1e-9 && prev.y0 == d.y0) {
                prev.x1 = d.x1;
                return;
              }
            }
            out.decorations.push_back(d);
          };
          if (st.underline && k < visible) {
            add(f.underline_position, f.underline_thickness);
          }
          if (st.strike && k < visible) {
            add(f.strike_position, f.strike_thickness);
          }
        }
        pen += adv;
      }
      out.carets[u16[ls.end]] = pen;
      out.lines.push_back(line);
      ++line_no;
    }
  }
  return out;
}

}

namespace text {

TextLayout layout_entry(FaceRegistry &reg, const Json &spec, double scale) {
  std::vector<Style> styles;
  return layout_impl(reg, spec, scale, styles);
}

}

std::size_t utf16_length(const std::string &utf8) {
  std::u32string cps;
  std::vector<std::size_t> u16;
  text::decode(utf8, cps, u16);
  return u16.back();
}

}
