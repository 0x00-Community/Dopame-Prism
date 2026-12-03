#include "layout_internal.hpp"

#include "line_break_internal.hpp"

#include <algorithm>
#include <cmath>

namespace editor {

namespace text {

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

void shape(FaceRegistry &reg, Paragraph &p, const std::u32string &cps, const std::vector<std::size_t> &run_of,
           std::vector<Style> &styles, double scale, const std::vector<std::size_t> &face_of,
           const std::vector<std::uint8_t> *flow) {
  const std::size_t n = p.end - p.start;
  if (n == 0) {
    return;
  }
  std::u32string text = cps.substr(p.start, n);
  std::vector<std::uint8_t> small(n, 0);
  for (std::size_t i = 0; i < n; ++i) {
    const Style &st = styles[run_of[p.start + i]];
    if (st.caps == TextCaps::Normal) {
      continue;
    }
    const char32_t up = upper_case(text[i]);
    if (st.caps == TextCaps::All) {
      text[i] = up;
    } else if (up != text[i] && !(face_features(reg.face(face_of[i])) & kFeatureSmcp)) {
      text[i] = up;
      small[i] = 1;
    }
  }
  const HbBuffer buffer(hb_buffer_create());
  hb_buffer_t *buf = buffer.get();
  std::vector<hb_feature_t> features;
  std::size_t seg = 0;
  while (seg < n) {
    std::size_t end = seg + 1;
    const std::size_t run = run_of[p.start + seg];
    const std::uint8_t mode = flow ? (*flow)[seg] : static_cast<std::uint8_t>(Sideways);
    const bool up = mode == Upright;
    while (end < n && run_of[p.start + end] == run && face_of[end] == face_of[seg] && small[end] == small[seg] &&
           (!flow || (*flow)[end] == mode)) {
      ++end;
    }
    const Style &st = styles[run];
    Face &face = reg.face(face_of[seg]);
    hb_buffer_clear_contents(buf);
    hb_buffer_add_utf32(buf, reinterpret_cast<const std::uint32_t *>(text.data()), static_cast<int>(n),
                        static_cast<unsigned>(seg), static_cast<int>(end - seg));
    hb_buffer_set_direction(buf, up ? HB_DIRECTION_TTB : HB_DIRECTION_LTR);
    hb_buffer_guess_segment_properties(buf);
    const double base = st.size * scale;
    const double em = base * script_factor(st) * (small[seg] ? kSmallCapSize : 1.0);
    const bool turned = flow && mode == Sideways;
    const double ex = em * (turned ? st.v_scale : st.h_scale);
    const double ey = em * (turned ? st.h_scale : st.v_scale);
    const double along = em * st.v_scale;
    std::vector<Glyph> local;
    std::vector<std::uint32_t> cluster_of;
    if (hb_font_t *font = face.font.get()) {
      hb_font_set_scale(font, static_cast<int>(std::lround(ex * 64.0)), static_cast<int>(std::lround(ey * 64.0)));
      const bool real_small = st.caps == TextCaps::Small && (face_features(face) & kFeatureSmcp);
      shaping_features(st, real_small, features);
      hb_shape(font, buf, features.data(), static_cast<unsigned>(features.size()));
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
        gl.ex = ex;
        gl.ey = ey;
        gl.upright = up;
        if (up && !face.vertical_metrics) {
          hb_position_t ox = 0;
          hb_position_t oy = 0;
          hb_font_get_glyph_v_origin(font, gl.id, &ox, &oy);
          const double half = hb_font_get_glyph_h_advance(font, gl.id) / 128.0;
          gl.dx += ox / 64.0 - half;
          gl.dy += oy / 64.0 - em_ascent(face, along);
          gl.advance = along;
        }
        local.push_back(gl);
        cluster_of.push_back(info[g].cluster);
      }
      if (st.kerning == TextKerning::Optical && !up && mode != Across) {
        for (std::size_t g = 0; g + 1 < local.size(); ++g) {
          if (cluster_of[g + 1] != cluster_of[g]) {
            local[g].advance += optical_kern(reg, face_of[seg], local[g].id, local[g + 1].id) * ex;
          }
        }
      }
    } else {
      for (std::size_t i = seg; i < end; ++i) {
        Glyph gl;
        gl.face = face_of[seg];
        gl.advance = up ? along : ex * 0.5;
        gl.ex = ex;
        gl.ey = ey;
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
        gl.dy -= em_ascent(face, along);
        gl.advance = 0.0;
        gl.upright = true;
        pen += advance;
      }
      local.back().advance = along;
      std::fill(cluster_of.begin(), cluster_of.end(), static_cast<std::uint32_t>(seg));
    }
    const double manual = st.kerning == TextKerning::Manual ? st.kern : 0.0;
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
      c.advance += (st.tracking + manual) / 1000.0 * base * static_cast<double>(c.end - c.start);
      p.clusters.push_back(c);
      g = h;
    }
    seg = end;
  }
}


namespace {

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

}

}
