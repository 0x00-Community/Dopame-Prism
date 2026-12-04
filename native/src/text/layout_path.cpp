#include "layout_internal.hpp"
#include "line_break_internal.hpp"
#include "path_internal.hpp"

#include <algorithm>
#include <cmath>

namespace editor {

namespace text {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kFit = 1e-3;

struct Frame {
  double x = 0.0;
  double y = 0.0;
  double c = 1.0;
  double s = 0.0;

  void map(double lx, double ly, double &ox, double &oy) const {
    ox = x + lx * c - ly * s;
    oy = y + lx * s + ly * c;
  }
};

struct Range {
  double from = 0.0;
  double to = 0.0;
};

Range path_range(const TextPathSpec &path, bool closed, double length, double scale) {
  const double start = path.start * scale;
  Range r;
  if (length <= 0.0) {
    return r;
  }
  if (closed) {
    double span = length;
    if (path.end) {
      span = std::fmod(*path.end * scale - start, length);
      if (span <= 1e-9) {
        span += length;
      }
    }
    r.from = std::fmod(start, length);
    if (r.from < 0.0) {
      r.from += length;
    }
    r.to = r.from + span;
    if (path.flip) {
      double from = std::fmod(length - r.to, length);
      if (from < 0.0) {
        from += length;
      }
      r.from = from;
      r.to = from + span;
    }
    return r;
  }
  r.from = std::clamp(start, 0.0, length);
  r.to = std::clamp(path.end ? *path.end * scale : length, r.from, length);
  if (path.flip) {
    const double from = length - r.to;
    r.to = length - r.from;
    r.from = from;
  }
  return r;
}

void grow(TextLayout &out, double x, double y) {
  if (!out.extent) {
    out.extent = TextExtent{x, y, x, y};
    return;
  }
  out.extent->x0 = std::min(out.extent->x0, x);
  out.extent->y0 = std::min(out.extent->y0, y);
  out.extent->x1 = std::max(out.extent->x1, x);
  out.extent->y1 = std::max(out.extent->y1, y);
}

TextLayout layout_on_path(FaceRegistry &reg, const TextSpec &spec, double scale) {
  TextSpec line = spec;
  line.path.reset();
  line.box.reset();
  line.x = 0.0;
  line.y = 0.0;
  line.align = TextAlign::Left;
  line.justify = false;
  line.indent_left = line.indent_right = line.indent_first = 0.0;
  line.space_before = line.space_after = 0.0;
  std::replace(line.content.begin(), line.content.end(), '\n', ' ');
  std::vector<Style> styles;
  TextLayout out = layout_impl(reg, line, scale, styles);
  const TextPathSpec &path = *spec.path;
  Polyline poly = flatten(path.subpaths.front(), scale);
  if (path.flip) {
    poly = reversed(poly);
  }
  const double length = poly.length();
  out.path_length = length;
  const Range range = path_range(path, poly.closed, length, scale);
  const bool vertical = out.vertical;
  const TextLine first = out.lines.empty() ? TextLine{} : out.lines.front();
  const double width = first.width;
  const double span = range.to - range.from;
  const double origin = spec.align == TextAlign::Left     ? range.from
                        : spec.align == TextAlign::Center ? range.from + (span - width) / 2.0
                                                          : range.to - width;
  const double turn = vertical ? -kPi / 2.0 : 0.0;
  auto frame_at = [&](double s) {
    const PathSample p = sample_at(poly, s);
    const double a = p.angle + turn;
    return Frame{p.x, p.y, std::cos(a), std::sin(a)};
  };
  std::vector<PlacedGlyph> placed;
  placed.reserve(out.glyphs.size());
  for (const PlacedGlyph &g : out.glyphs) {
    const double s = origin + g.mid;
    if (s - g.width / 2.0 < range.from - kFit || s + g.width / 2.0 > range.to + kFit) {
      out.overflow = true;
      continue;
    }
    const Frame f = frame_at(s);
    PlacedGlyph p = g;
    const double lx = vertical ? g.x : g.x - g.mid;
    const double ly = vertical ? g.y - g.mid : g.y;
    f.map(lx, ly, p.x, p.y);
    p.angle = std::atan2(f.s, f.c);
    const double lo = -first.ascent;
    const double hi = first.descent;
    for (const double u : {-g.width / 2.0, g.width / 2.0}) {
      for (const double v : {lo, hi}) {
        double ex = 0.0;
        double ey = 0.0;
        if (vertical) {
          f.map(v, u, ex, ey);
        } else {
          f.map(u, v, ex, ey);
        }
        grow(out, ex, ey);
      }
    }
    placed.push_back(p);
  }
  out.glyphs = std::move(placed);
  out.path_carets.reserve(out.carets.size());
  for (const double u : out.carets) {
    const double s = std::clamp(origin + u, range.from, std::max(range.from, range.to));
    const Frame f = frame_at(s);
    out.path_carets.push_back({f.x, f.y, std::atan2(f.s, f.c)});
  }
  const double piece = 2.0 * scale;
  for (const TextDecoration &d : out.decorations) {
    const double a0 = vertical ? d.y0 : d.x0;
    const double a1 = vertical ? d.y1 : d.x1;
    const double b0 = vertical ? d.x0 : d.y0;
    const double b1 = vertical ? d.x1 : d.y1;
    const double from = std::max(a0, range.from - origin);
    const double to = std::min(a1, range.to - origin);
    if (!(to > from)) {
      continue;
    }
    std::vector<double> along;
    for (double u = from; u < to - 1e-9; u += piece) {
      along.push_back(u);
    }
    along.push_back(to);
    TextPolygon poly;
    poly.run = d.run;
    auto add = [&](double u, double v) {
      const Frame f = frame_at(origin + u);
      double x = 0.0;
      double y = 0.0;
      if (vertical) {
        f.map(v, 0.0, x, y);
      } else {
        f.map(0.0, v, x, y);
      }
      poly.x.push_back(x);
      poly.y.push_back(y);
    };
    for (const double u : along) {
      add(u, b0);
    }
    for (auto it = along.rbegin(); it != along.rend(); ++it) {
      add(*it, b1);
    }
    out.polygons.push_back(std::move(poly));
  }
  out.decorations.clear();
  if (!out.extent) {
    const Frame f = frame_at(std::clamp(origin, range.from, range.to));
    const double size = spec.style.size.value_or(12.0) * scale;
    out.extent = TextExtent{f.x - size / 2.0, f.y - size, f.x + size / 2.0, f.y + size / 2.0};
  }
  return out;
}

std::size_t fit_line(const Paragraph &p, const std::vector<bool> &opp, std::size_t from, double width) {
  const std::size_t n = p.clusters.size();
  double used = 0.0;
  std::size_t last_break = from;
  for (std::size_t k = from; k < n; ++k) {
    const Cluster &c = p.clusters[k];
    if (k > from && opp[c.start - p.start]) {
      last_break = k;
    }
    if (!c.space && k > from && used + c.advance > width + 1e-9) {
      return last_break > from ? last_break : k;
    }
    used += c.advance;
  }
  return n;
}

double first_word(const Paragraph &p, const std::vector<bool> &opp, std::size_t from) {
  const std::size_t n = p.clusters.size();
  std::size_t k = from + 1;
  while (k < n && !opp[p.clusters[k].start - p.start]) {
    ++k;
  }
  return span_width(p, from, k);
}

TextLayout layout_in_path(FaceRegistry &reg, const TextSpec &spec, double scale) {
  std::vector<Style> styles;
  TextLayout out;
  Prepared pr = prepare(reg, spec, scale, styles, out);
  std::vector<Polyline> rings;
  double top = 0.0;
  double bottom = 0.0;
  double xmin = 0.0;
  double xmax = 0.0;
  bool any = false;
  for (const TextSubpath &sp : spec.path->subpaths) {
    if (!sp.closed) {
      continue;
    }
    Polyline r = flatten(sp, scale);
    if (r.x.size() < 3) {
      continue;
    }
    for (std::size_t i = 0; i < r.x.size(); ++i) {
      top = any ? std::min(top, r.y[i]) : r.y[i];
      bottom = any ? std::max(bottom, r.y[i]) : r.y[i];
      xmin = any ? std::min(xmin, r.x[i]) : r.x[i];
      xmax = any ? std::max(xmax, r.x[i]) : r.x[i];
      any = true;
    }
    rings.push_back(std::move(r));
  }
  const Style &base = pr.base;
  const std::size_t base_face = reg.primary(base.family, base.style, base.bold, base.italic);
  const double ascent = reg.face(base_face).ascender * base.size * base.v_scale * scale;
  const double descent = reg.face(base_face).descender * base.size * base.v_scale * scale;
  const double leading = std::max(spec.leading.value_or(base.size * 1.2) * scale, 1e-3);
  const double left = spec.indent_left * scale;
  const double right = spec.indent_right * scale;
  const double first_indent = spec.indent_first * scale;
  const double between = (spec.space_before + spec.space_after) * scale;
  auto slots_at = [&](double baseline) {
    std::vector<Span> out_spans;
    for (const Span &sp : band_spans(rings, baseline - ascent, baseline + descent)) {
      if (sp.second - right > sp.first + left) {
        out_spans.push_back({sp.first + left, sp.second - right});
      }
    }
    return out_spans;
  };
  double widest = 0.0;
  for (double b = top + ascent; any && b + descent <= bottom + 1e-9; b += leading) {
    for (const Span &sp : slots_at(b)) {
      widest = std::max(widest, sp.second - sp.first);
    }
  }
  double baseline = top + ascent;
  std::vector<Span> band = any ? slots_at(baseline) : std::vector<Span>{};
  std::size_t at = 0;
  auto next_band = [&](double step) {
    baseline += step;
    band = slots_at(baseline);
    at = 0;
  };
  auto inside = [&]() { return any && baseline + descent <= bottom + 1e-9; };
  double last_pen = any ? xmin : 0.0;
  double last_base = baseline;
  bool full = false;
  for (std::size_t pi = 0; pi < pr.paras.size() && !full; ++pi) {
    Paragraph &p = pr.paras[pi];
    if (pi > 0) {
      next_band(leading + between);
    }
    shape(reg, p, pr.cps, pr.run_of, styles, scale, faces_for(reg, p, pr.cps, pr.run_of, styles, out.missing), nullptr);
    const std::vector<bool> opp = break_opportunities(pr.cps.substr(p.start, p.end - p.start));
    const std::size_t n = p.clusters.size();
    std::size_t from = 0;
    bool first_line = true;
    do {
      const double indent = first_line ? first_indent : 0.0;
      const double need = n == 0 ? 0.0 : first_word(p, opp, from);
      const double one = n == 0 ? 0.0 : p.clusters[from].advance;
      bool found = false;
      while (inside()) {
        while (at < band.size()) {
          const double w = band[at].second - band[at].first - indent;
          if (w > 0.0 && (need <= w + 1e-9 || (need > widest - indent && one <= w + 1e-9))) {
            found = true;
            break;
          }
          ++at;
        }
        if (found) {
          break;
        }
        next_band(leading);
      }
      if (!found) {
        full = true;
        break;
      }
      const Span slot = band[at++];
      const double w = slot.second - slot.first - indent;
      const std::size_t to = n == 0 ? 0 : fit_line(p, opp, from, w);
      LineSpan ls{from, to, n == 0 ? p.start : p.clusters[from].start, to < n ? p.clusters[to].start : p.end, to >= n};
      TextLine line;
      line.start = pr.u16[ls.start];
      line.end = pr.u16[ls.end];
      const LineMetrics m = line_metrics(reg, pr, p, ls, styles, scale);
      line.ascent = m.ascent;
      line.descent = m.descent;
      const double natural = span_width(p, ls.from, ls.to);
      const std::size_t spaces = space_count(p, ls);
      const bool spread = spec.justify && !ls.last && spaces > 0;
      const double gap = spread ? (w - natural) / static_cast<double>(spaces) : 0.0;
      const double used = spread ? w : natural;
      const double l = slot.first + indent;
      line.x = (spec.align == TextAlign::Left || spread) ? l
               : spec.align == TextAlign::Center       ? l + (w - used) / 2.0
                                                       : slot.second - used;
      line.width = used;
      line.baseline = baseline;
      emit_line(reg, pr, p, ls, styles, scale, gap, line, out);
      last_pen = out.carets[pr.u16[ls.end]];
      last_base = line.baseline;
      out.lines.push_back(line);
      from = to;
      first_line = false;
    } while (from < n);
  }
  if (full) {
    out.overflow = true;
    const std::size_t done = out.lines.empty() ? 0 : out.lines.back().end;
    for (std::size_t i = done; i < out.carets.size(); ++i) {
      out.carets[i] = last_pen;
    }
    if (out.lines.empty()) {
      TextLine line;
      line.start = 0;
      line.end = pr.u16.back();
      line.x = last_pen;
      line.baseline = last_base;
      line.ascent = ascent;
      line.descent = descent;
      out.lines.push_back(line);
    }
  }
  if (any) {
    out.extent = TextExtent{xmin, top, xmax, bottom};
  }
  return out;
}

}

TextLayout layout_path(FaceRegistry &reg, const TextSpec &spec, double scale) {
  if (spec.path->mode == TextPathMode::In) {
    return layout_in_path(reg, spec, scale);
  }
  return layout_on_path(reg, spec, scale);
}

}

}
