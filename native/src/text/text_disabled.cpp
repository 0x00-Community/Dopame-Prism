#include "editor/text/text_layout.hpp"

#include "editor/base/status.hpp"

namespace editor {

namespace {

[[noreturn]] void unavailable() {
  fail(StatusCode::Unsupported, "this worker was built without the text engine (EDITOR_TEXT=OFF)");
}

}

bool text_engine_available() { return false; }

struct TextEngine::State {};

TextEngine::TextEngine() = default;

TextEngine::~TextEngine() = default;

void TextEngine::set_font_dir(const std::string &) {}

std::string TextEngine::font_dir() { return {}; }

TextLayout TextEngine::layout(const TextSpec &, double) { unavailable(); }

TextRaster TextEngine::rasterize(const TextSpec &, const TextLayout &, const TextRect *) { unavailable(); }

bool TextEngine::font_from_postscript(const std::string &, FontName &) { return false; }

std::string TextEngine::font_postscript_name(const FontName &) { return {}; }

std::shared_ptr<const FontCatalog> TextEngine::fonts(bool, bool &) { unavailable(); }

std::size_t utf16_length(const std::string &utf8) {
  std::size_t n = 0;
  for (std::size_t i = 0; i < utf8.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(utf8[i]);
    if ((c & 0xC0) != 0x80) {
      n += (c >= 0xF0) ? 2 : 1;
    }
  }
  return n;
}

}
