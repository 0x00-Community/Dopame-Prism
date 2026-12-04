#pragma once

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>

#include "editor/base/c_handle.hpp"
#include "editor/text/text_layout.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace editor {

namespace text {

struct FontFile {
  std::string path;
  int index = 0;
  bool synthetic_bold = false;
  bool synthetic_italic = false;
  std::string style;
};

struct ListedFace {
  std::string family;
  FontStyleInfo info;
};

class FontSource {
public:
  virtual ~FontSource() = default;
  virtual bool resolve(const std::string &family, bool bold, bool italic, FontFile &out) = 0;
  virtual bool fallback(char32_t cp, const std::string &family, FontFile &out) = 0;
  virtual bool by_postscript(const std::string &name, FontFile &out) {
    (void)name;
    (void)out;
    return false;
  }
  virtual bool by_style(const std::string &family, const std::string &style, FontFile &out) = 0;
  virtual void list(std::vector<ListedFace> &out) = 0;
  virtual const char *kind() const = 0;
};

using FtLibrary = CHandle<FT_LibraryRec_, &FT_Done_FreeType>;
using FtFace = CHandle<FT_FaceRec_, &FT_Done_Face>;
using HbBlob = CHandle<hb_blob_t, &hb_blob_destroy>;
using HbFace = CHandle<hb_face_t, &hb_face_destroy>;
using HbFont = CHandle<hb_font_t, &hb_font_destroy>;
using HbBuffer = CHandle<hb_buffer_t, &hb_buffer_destroy>;

FtFace open_ft_face(FT_Library lib, const std::string &path, FT_Long index);

std::unique_ptr<FontSource> make_dir_source(const std::string &dir, FT_Library lib);
std::unique_ptr<FontSource> make_system_source(FT_Library lib);
FontCatalog group_fonts(std::vector<ListedFace> faces);
int css_weight(double coretext_weight);
int stretch_of_width_class(int width_class);

struct GlyphProfile {
  static constexpr int kBands = 16;
  float left[kBands] = {};
  float right[kBands] = {};
  std::uint32_t ink = 0;
};

struct Face {
  FontFile file;
  FtFace ft;
  HbFace hb;
  HbFont font;
  double upem = 1000.0;
  double ascender = 0.8;
  double descender = 0.2;
  double underline_position = -0.1;
  double underline_thickness = 0.05;
  double strike_position = 0.3;
  double strike_thickness = 0.05;
  bool vertical_metrics = false;
  bool features_known = false;
  std::uint32_t features = 0;
  std::unordered_map<std::uint32_t, GlyphProfile> profiles;
};

class FaceRegistry {
public:
  FaceRegistry();
  FaceRegistry(const FaceRegistry &) = delete;
  FaceRegistry &operator=(const FaceRegistry &) = delete;

  std::size_t primary(const std::string &family, const std::string &style, bool bold, bool italic);
  std::size_t for_codepoint(std::size_t primary, char32_t cp, const std::string &family, bool &found);
  bool has_glyph(std::size_t face, char32_t cp) const;
  Face &face(std::size_t id) { return *faces_[id]; }
  FT_Library library() const { return lib_.get(); }
  void set_dir(const std::string &dir);
  bool postscript(const std::string &name, FontName &out);
  std::string postscript_name(const FontName &name);
  std::shared_ptr<const FontCatalog> catalog(bool refresh, bool &cached);
  const std::string &dir() const { return dir_; }

private:
  std::size_t open(const FontFile &file);
  FontSource &source();

  FtLibrary lib_;
  std::string dir_;
  std::unique_ptr<FontSource> source_;
  std::shared_ptr<const FontCatalog> catalog_;
  std::vector<std::unique_ptr<Face>> faces_;
  std::unordered_map<std::string, std::size_t> primaries_;
  std::unordered_map<std::string, std::size_t> fallbacks_;
};

TextLayout layout_entry(FaceRegistry &reg, const TextSpec &spec, double scale);

std::string lower(std::string s);

}

}
