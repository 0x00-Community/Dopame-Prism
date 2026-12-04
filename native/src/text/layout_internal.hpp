#pragma once

#include "text_internal.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace editor {

namespace text {

struct Style {
  std::string family = "Helvetica";
  std::string style;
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
  TextKerning kerning = TextKerning::Metrics;
  double kern = 0.0;
  double h_scale = 1.0;
  double v_scale = 1.0;
  TextCaps caps = TextCaps::Normal;
  TextPosition position = TextPosition::Normal;
  std::optional<bool> ligatures;
  bool dligatures = false;
  bool contextual = true;
  bool swash = false;
  bool stylistic = false;
  bool titling = false;
  bool ordinals = false;
  bool fractions = false;
  bool oldstyle = false;
  std::size_t face = 0;
};

constexpr double kScriptSize = 0.583;
constexpr double kScriptPosition = 0.333;
constexpr double kSmallCapSize = 0.7;

double script_factor(const Style &st);
double raise(const Style &st);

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
  double ex = 0.0;
  double ey = 0.0;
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
std::vector<LineSpan> wrap(const Paragraph &p, const std::u32string &cps, double first, double rest, bool boxed);
char32_t upper_case(char32_t cp);
std::uint32_t face_features(Face &face);
void shaping_features(const Style &st, bool real_small, std::vector<hb_feature_t> &out);
double optical_kern(FaceRegistry &reg, std::size_t face, std::uint32_t left, std::uint32_t right);
struct Prepared {
  Style base;
  std::u32string cps;
  std::vector<std::size_t> u16;
  std::vector<std::size_t> run_of;
  std::vector<Paragraph> paras;
};

struct LineMetrics {
  double ascent = 0.0;
  double descent = 0.0;
  double layout_ascent = 0.0;
};

Prepared prepare(FaceRegistry &reg, const TextSpec &spec, double scale, std::vector<Style> &styles, TextLayout &out);
const Style &style_at(const Prepared &pr, const std::vector<Style> &styles, std::size_t cp);
LineMetrics line_metrics(FaceRegistry &reg, const Prepared &pr, const Paragraph &p, const LineSpan &ls,
                         const std::vector<Style> &styles, double scale);
std::size_t visible_end(const Paragraph &p, const LineSpan &ls);
std::size_t space_count(const Paragraph &p, const LineSpan &ls);
void emit_line(FaceRegistry &reg, const Prepared &pr, const Paragraph &p, const LineSpan &ls,
               const std::vector<Style> &styles, double scale, double gap, TextLine &line, TextLayout &out);
TextLayout layout_path(FaceRegistry &reg, const TextSpec &spec, double scale);
TextLayout layout_impl(FaceRegistry &reg, const TextSpec &spec, double scale, std::vector<Style> &styles);
void layout_vertical(FaceRegistry &reg, const TextSpec &spec, double scale, const std::u32string &cps,
                     const std::vector<std::size_t> &u16, const std::vector<std::size_t> &run_of,
                     std::vector<Style> &styles, std::vector<Paragraph> &paras, TextLayout &out);

}

}
