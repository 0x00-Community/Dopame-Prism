#include "editor/text/text_layout.hpp"

#include "layout_internal.hpp"
#include "line_break_internal.hpp"

#include <algorithm>
#include <cmath>

namespace editor {

namespace text {

namespace {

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

void apply(const TextStyleSpec &o, Style &s) {
  if (o.font) {
    parse_font(*o.font, s);
  }
  s.size = o.size.value_or(s.size);
  if (o.color) {
    std::copy(o.color->begin(), o.color->end(), s.color);
  }
  s.tracking = o.tracking.value_or(s.tracking);
  s.shift = o.baseline_shift.value_or(s.shift);
  s.faux_bold = o.faux_bold.value_or(s.faux_bold);
  s.faux_italic = o.faux_italic.value_or(s.faux_italic);
  s.underline = o.underline.value_or(s.underline);
  s.strike = o.strike.value_or(s.strike);
  s.upright_roman = o.upright_roman.value_or(s.upright_roman);
  s.tcy = o.tcy.value_or(s.tcy);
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

}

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

TextLayout layout_impl(FaceRegistry &reg, const TextSpec &spec, double scale, std::vector<Style> &styles) {
  TextLayout out;
  out.scale = scale;
  out.vertical = spec.vertical;
  Style base;
  apply(spec.style, base);
  const std::string &content = spec.content;
  std::u32string cps;
  std::vector<std::size_t> u16;
  decode(content, cps, u16);
  const std::size_t units = u16.back();
  std::vector<std::size_t> run_of(cps.size(), 0);
  styles.clear();
  if (!spec.runs.empty()) {
    std::size_t at = 0;
    std::size_t cp = 0;
    for (const TextRunSpec &r : spec.runs) {
      Style s = base;
      apply(r.style, s);
      const std::size_t len = r.length;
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
  const double leading = spec.leading.value_or(base.size * 1.2) * scale;
  const double x0 = spec.x * scale;
  const double y0 = spec.y * scale;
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
  const bool boxed = spec.box.has_value();
  const double box_w = boxed ? spec.box->w * scale : 0.0;
  const bool justify = boxed && spec.justify;
  const TextAlign align = spec.align;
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
        x = (align == TextAlign::Left || spread) ? x0
            : align == TextAlign::Center       ? x0 + (box_w - span) / 2.0
                                               : x0 + box_w - span;
      } else {
        x = align == TextAlign::Left ? x0 : align == TextAlign::Center ? x0 - span / 2.0 : x0 - span;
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

TextLayout layout_entry(FaceRegistry &reg, const TextSpec &spec, double scale) {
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
