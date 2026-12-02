#pragma once

#include "editor/base/json_types.hpp"
#include "editor/text/text_spec.hpp"

#include <cstdint>
#include <memory>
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
};

struct TextDecoration {
  double x0 = 0.0;
  double x1 = 0.0;
  double y0 = 0.0;
  double y1 = 0.0;
  std::size_t run = 0;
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
  std::vector<std::uint32_t> missing;
  std::vector<TextPaint> paints;
  double scale = 1.0;
};

struct TextRaster {
  TextRect rect;
  std::vector<std::uint8_t> rgba;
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
  bool font_from_postscript(const std::string &name, std::string &family, bool &bold, bool &italic);
  std::string font_postscript_name(const std::string &family, bool bold, bool italic);

private:
  struct State;
  std::unique_ptr<State> state_;
};

bool text_engine_available();
Json text_layout_json(const TextLayout &layout, const TextRaster *raster);
std::size_t utf16_length(const std::string &utf8);

}
