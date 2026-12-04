#pragma once

#include "editor/text/text_spec.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace editor {

struct TextRect {
  std::int64_t x = 0;
  std::int64_t y = 0;
  std::int64_t w = 0;
  std::int64_t h = 0;
};

struct TextLine {
  std::size_t start = 0;
  std::size_t end = 0;
  double x = 0.0;
  double baseline = 0.0;
  double ascent = 0.0;
  double descent = 0.0;
  double width = 0.0;
};

struct PlacedGlyph {
  std::size_t face = 0;
  std::uint32_t glyph = 0;
  double x = 0.0;
  double y = 0.0;
  double size = 0.0;
  std::size_t run = 0;
  bool rotated = false;
  double size_x = 0.0;
  double mid = 0.0;
  double width = 0.0;
  double angle = 0.0;
};

struct TextDecoration {
  double x0 = 0.0;
  double x1 = 0.0;
  double y0 = 0.0;
  double y1 = 0.0;
  std::size_t run = 0;
};

struct TextPolygon {
  std::vector<double> x;
  std::vector<double> y;
  std::size_t run = 0;
};

struct TextPathPoint {
  double x = 0.0;
  double y = 0.0;
  double angle = 0.0;
};

struct TextExtent {
  double x0 = 0.0;
  double y0 = 0.0;
  double x1 = 0.0;
  double y1 = 0.0;
};

struct TextPaint {
  std::uint8_t color[3] = {0, 0, 0};
  bool embolden = false;
  bool slant = false;
};

struct TextLayout {
  bool vertical = false;
  std::vector<TextLine> lines;
  std::vector<double> carets;
  std::vector<PlacedGlyph> glyphs;
  std::vector<TextDecoration> decorations;
  std::vector<TextPolygon> polygons;
  std::vector<TextPathPoint> path_carets;
  std::optional<TextExtent> extent;
  double path_length = 0.0;
  bool overflow = false;
  std::vector<std::uint32_t> missing;
  std::vector<TextPaint> paints;
  std::vector<std::uint32_t> features;
  double scale = 1.0;
};

struct TextRaster {
  TextRect rect;
  std::vector<std::uint8_t> rgba;
};

enum TextFeature : std::uint32_t {
  kFeatureLiga = 1u << 0,
  kFeatureDlig = 1u << 1,
  kFeatureCalt = 1u << 2,
  kFeatureSwsh = 1u << 3,
  kFeatureSalt = 1u << 4,
  kFeatureTitl = 1u << 5,
  kFeatureOrdn = 1u << 6,
  kFeatureFrac = 1u << 7,
  kFeatureOnum = 1u << 8,
  kFeatureSmcp = 1u << 9,
};

struct FontName {
  std::string family;
  bool bold = false;
  bool italic = false;
  std::string style;
};

FontName parse_font_name(const std::string &font);
std::string font_name_string(const FontName &name);
bool classic_style(const std::string &style);

struct FontStyleInfo {
  std::string style;
  std::string postscript;
  std::string path;
  int index = -1;
  int weight = 400;
  int stretch = 100;
  bool italic = false;
};

struct FontFamilyInfo {
  std::string family;
  std::vector<FontStyleInfo> styles;
};

struct FontCatalog {
  std::string source;
  std::vector<FontFamilyInfo> families;
  std::size_t faces = 0;
  double ms = 0.0;
};

class TextEngine {
public:
  TextEngine();
  ~TextEngine();
  TextEngine(const TextEngine &) = delete;
  TextEngine &operator=(const TextEngine &) = delete;

  void set_font_dir(const std::string &dir);
  std::string font_dir();
  TextLayout layout(const TextSpec &spec, double scale);
  TextRaster rasterize(const TextSpec &spec, const TextLayout &layout, const TextRect *clip = nullptr);
  bool font_from_postscript(const std::string &name, FontName &out);
  std::string font_postscript_name(const FontName &name);
  std::shared_ptr<const FontCatalog> fonts(bool refresh, bool &cached);

private:
  struct State;
  std::unique_ptr<State> state_;
};

bool text_engine_available();
std::size_t utf16_length(const std::string &utf8);

}
