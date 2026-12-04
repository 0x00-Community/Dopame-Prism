#include "layout_internal.hpp"

#include <algorithm>
#include <cmath>

namespace editor {

namespace text {


void layout_vertical(FaceRegistry &reg, const TextSpec &spec, double scale, const std::u32string &cps,
                     const std::vector<std::size_t> &u16, const std::vector<std::size_t> &run_of,
                     std::vector<Style> &styles, std::vector<Paragraph> &paras, TextLayout &out) {
  const double leading = spec.leading.value_or(spec.style.size.value_or(12.0) * 1.2) * scale;
  const double x0 = spec.x * scale;
  const double y0 = spec.y * scale;
  const bool boxed = spec.box.has_value();
  const double box_w = boxed ? spec.box->w * scale : 0.0;
  const double box_h = boxed ? spec.box->h * scale : 0.0;
  const bool justify = boxed && spec.justify;
  const TextAlign align = spec.align;
  const double top_indent = spec.indent_left * scale;
  const double bottom_indent = spec.indent_right * scale;
  const double first_indent = spec.indent_first * scale;
  const double between = (spec.space_before + spec.space_after) * scale;
  const double avail = box_h - top_indent - bottom_indent;
  auto style_at = [&](std::size_t cp) -> const Style & {
    return styles[cp < run_of.size() ? run_of[cp] : (run_of.empty() ? 0 : run_of.back())];
  };
  std::u32string shaped = cps;
  double first_half = -1.0;
  std::size_t column = 0;
  double extra = 0.0;
  for (std::size_t pi = 0; pi < paras.size(); ++pi) {
    Paragraph &p = paras[pi];
    if (pi > 0) {
      extra += between;
    }
    const std::vector<std::size_t> face_of = faces_for(reg, p, cps, run_of, styles, out.missing);
    const std::vector<std::uint8_t> flow = vertical_flow(reg, p, shaped, run_of, styles, scale, face_of);
    shape(reg, p, shaped, run_of, styles, scale, face_of, &flow);
    bool first_line = true;
    for (const LineSpan &ls : wrap(p, cps, avail - first_indent, avail, boxed)) {
      const double indent = top_indent + (first_line ? first_indent : 0.0);
      const double length = avail - (first_line ? first_indent : 0.0);
      first_line = false;
      TextLine line;
      line.start = u16[ls.start];
      line.end = u16[ls.end];
      double half = 0.0;
      if (ls.from == ls.to) {
        const Style &st = style_at(ls.start < cps.size() ? ls.start : (ls.start > 0 ? ls.start - 1 : 0));
        half = st.size * st.h_scale * scale / 2.0;
      }
      double ink_left = half;
      double ink_right = half;
      for (std::size_t k = ls.from; k < ls.to; ++k) {
        const Style &st = styles[p.clusters[k].run];
        const double across = st.size * st.h_scale * scale / 2.0;
        half = std::max(half, across);
        ink_left = std::max(ink_left, across - raise(st) * scale);
        ink_right = std::max(ink_right, across + raise(st) * scale);
      }
      if (first_half < 0) {
        first_half = half;
      }
      const double cx = (boxed ? x0 + box_w - first_half : x0) - static_cast<double>(column) * leading - extra;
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
      const double gap = spread ? (length - natural) / static_cast<double>(spaces) : 0.0;
      const double span = spread ? length : natural;
      double top = y0;
      if (boxed) {
        top = (align == TextAlign::Left || spread) ? y0 + indent
              : align == TextAlign::Center       ? y0 + indent + (length - span) / 2.0
                                                 : y0 + box_h - bottom_indent - span;
      } else {
        top = align == TextAlign::Left     ? y0 + indent
              : align == TextAlign::Center ? y0 + (indent - bottom_indent) / 2.0 - span / 2.0
                                           : y0 - bottom_indent - span;
      }
      line.baseline = top;
      line.width = span;
      double pen = top;
      for (std::size_t k = ls.from; k < ls.to; ++k) {
        const Cluster &c = p.clusters[k];
        const Style &st = styles[c.run];
        const double em = st.size * scale;
        const double lift = raise(st) * scale;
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
              out.glyphs.push_back(
                  {gl.face, gl.id, cx + gl.dx + lift, gy - gl.dy, gl.ey, c.run, false, gl.ex, pen + c.advance / 2.0, c.advance});
            } else {
              const Face &f = reg.face(gl.face);
              const double asc = em_ascent(f, gl.ey);
              const double bx = cx - (asc - (gl.ey - asc)) / 2.0;
              out.glyphs.push_back(
                  {gl.face, gl.id, bx + gl.dy + lift, gy + gl.dx, gl.ey, c.run, true, gl.ex, pen + c.advance / 2.0, c.advance});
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
            add(cx + em / 2.0 + lift, f.underline_thickness);
          }
          if (st.strike) {
            add(cx + lift, f.strike_thickness);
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

}
