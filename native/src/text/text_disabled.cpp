#include "editor/text/text_layout.hpp"

#include "editor/base/status.hpp"

namespace editor {

namespace {

[[noreturn]] void unavailable() {
  fail(StatusCode::Unsupported, "this worker was built without the text engine (EDITOR_TEXT=OFF)");
}

}

bool text_engine_available() { return false; }

void set_text_font_dir(const std::string &) {}

std::string text_font_dir() { return {}; }

TextLayout layout_text(const Json &, double) { unavailable(); }

TextRaster rasterize_text(const Json &, const TextLayout &, const TextRect *) { unavailable(); }

Json text_layout_json(const TextLayout &, const TextRaster *) { unavailable(); }

bool text_font_from_postscript(const std::string &, std::string &, bool &, bool &) { return false; }

std::string text_font_postscript_name(const std::string &, bool, bool) { return {}; }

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
