#pragma once

#include "text_internal.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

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

enum Flow : std::uint8_t { Sideways = 0, Upright = 1, Across = 2 };

struct LineSpan {
  std::size_t from = 0;
  std::size_t to = 0;
  std::size_t start = 0;
  std::size_t end = 0;
  bool last = true;
};

std::vector<std::size_t> faces_for(FaceRegistry &reg, const Paragraph &p, const std::u32string &cps,
                                   const std::vector<std::size_t> &run_of, const std::vector<Style> &styles,
                                   std::vector<std::uint32_t> &missing);
double em_ascent(const Face &face, double em);
void shape(FaceRegistry &reg, Paragraph &p, const std::u32string &cps, const std::vector<std::size_t> &run_of,
           std::vector<Style> &styles, double scale, const std::vector<std::size_t> &face_of,
           const std::vector<std::uint8_t> *flow);
std::vector<std::uint8_t> vertical_flow(FaceRegistry &reg, const Paragraph &p, std::u32string &cps,
                                        const std::vector<std::size_t> &run_of, const std::vector<Style> &styles,
                                        double scale, const std::vector<std::size_t> &face_of);
double span_width(const Paragraph &p, std::size_t from, std::size_t to);
std::vector<LineSpan> wrap(const Paragraph &p, const std::u32string &cps, double limit, bool boxed);
void layout_vertical(FaceRegistry &reg, const TextSpec &spec, double scale, const std::u32string &cps,
                     const std::vector<std::size_t> &u16, const std::vector<std::size_t> &run_of,
                     std::vector<Style> &styles, std::vector<Paragraph> &paras, TextLayout &out);

}

}
