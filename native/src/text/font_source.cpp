#include "text_internal.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <dirent.h>

#include FT_TRUETYPE_TABLES_H
#include <hb-ot.h>

#if defined(__APPLE__)
#include "editor/base/cf_ref.hpp"

#include <CoreText/CoreText.h>
#elif defined(EDITOR_HAVE_FONTCONFIG)
#include <fontconfig/fontconfig.h>
#include <fontconfig/fcfreetype.h>
#endif

namespace editor {

namespace text {

std::string lower(std::string s) {
  for (char &c : s) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return s;
}

FtFace open_ft_face(FT_Library lib, const std::string &path, FT_Long index) {
  FT_Face face = nullptr;
  if (FT_New_Face(lib, path.c_str(), index, &face) != 0) {
    return nullptr;
  }
  return FtFace(face);
}

namespace {

FT_Long face_count(FT_Library lib, const std::string &path) {
  const FtFace probe = open_ft_face(lib, path, -1);
  return probe ? probe->num_faces : -1;
}

struct DirFace {
  std::string path;
  int index = 0;
  std::string family;
  bool bold = false;
  bool italic = false;
  std::string postscript;
};

bool font_extension(const std::string &name) {
  std::string l = lower(name);
  auto ends = [&](const char *ext) {
    std::string e(ext);
    return l.size() > e.size() && l.compare(l.size() - e.size(), e.size(), e) == 0;
  };
  return ends(".ttf") || ends(".otf") || ends(".ttc") || ends(".otc");
}

class DirSource : public FontSource {
public:
  DirSource(const std::string &dir, FT_Library lib) : lib_(lib) {
    std::vector<std::string> files;
    if (const UniqueDir d{opendir(dir.c_str())}) {
      while (dirent *e = readdir(d.get())) {
        if (font_extension(e->d_name)) {
          files.push_back(dir + "/" + e->d_name);
        }
      }
    }
    std::sort(files.begin(), files.end());
    for (const std::string &path : files) {
      const FT_Long count = face_count(lib_, path);
      for (FT_Long i = 0; i < count; ++i) {
        const FtFace f = open_ft_face(lib_, path, i);
        if (!f) {
          continue;
        }
        DirFace df;
        df.path = path;
        df.index = static_cast<int>(i);
        df.family = f->family_name ? f->family_name : "";
        df.bold = (f->style_flags & FT_STYLE_FLAG_BOLD) != 0;
        df.italic = (f->style_flags & FT_STYLE_FLAG_ITALIC) != 0;
        const char *ps = FT_Get_Postscript_Name(f.get());
        df.postscript = ps ? ps : "";
        faces_.push_back(df);
      }
    }
  }

  bool resolve(const std::string &family, bool bold, bool italic, FontFile &out) override {
    const std::string want = lower(family);
    const DirFace *best = nullptr;
    int best_score = -1;
    for (const DirFace &f : faces_) {
      if (lower(f.family) != want) {
        continue;
      }
      int score = (f.bold == bold ? 2 : 0) + (f.italic == italic ? 1 : 0);
      if (score > best_score) {
        best = &f;
        best_score = score;
      }
    }
    if (!best) {
      return false;
    }
    out.path = best->path;
    out.index = best->index;
    out.synthetic_bold = bold && !best->bold;
    out.synthetic_italic = italic && !best->italic;
    return true;
  }

  bool fallback(char32_t cp, const std::string &, FontFile &out) override {
    for (const DirFace &f : faces_) {
      const FtFace face = open_ft_face(lib_, f.path, f.index);
      if (face && FT_Get_Char_Index(face.get(), cp) != 0) {
        out.path = f.path;
        out.index = f.index;
        return true;
      }
    }
    return false;
  }

  bool by_postscript(const std::string &name, FontFile &out) override {
    for (const DirFace &f : faces_) {
      if (f.postscript == name) {
        out.path = f.path;
        out.index = f.index;
        return true;
      }
    }
    return false;
  }

  std::string first_family() const { return faces_.empty() ? std::string() : faces_.front().family; }

private:
  FT_Library lib_;
  std::vector<DirFace> faces_;
};

#if defined(__APPLE__)

int face_index_for(FT_Library lib, const std::string &path, const std::string &postscript) {
  const FT_Long count = face_count(lib, path);
  for (FT_Long i = 0; i < count; ++i) {
    const FtFace f = open_ft_face(lib, path, i);
    if (!f) {
      continue;
    }
    const char *name = FT_Get_Postscript_Name(f.get());
    if (name && postscript == name) {
      return static_cast<int>(i);
    }
  }
  return 0;
}

std::string cf_string(CFStringRef s) {
  if (!s) {
    return {};
  }
  char buf[1024];
  if (CFStringGetCString(s, buf, sizeof buf, kCFStringEncodingUTF8)) {
    return buf;
  }
  return {};
}

bool file_of(FT_Library lib, CTFontRef font, FontFile &out) {
  const CFRef<CFURLRef> url(static_cast<CFURLRef>(CTFontCopyAttribute(font, kCTFontURLAttribute)));
  if (!url) {
    return false;
  }
  char path[4096];
  if (!CFURLGetFileSystemRepresentation(url.get(), true, reinterpret_cast<UInt8 *>(path), sizeof path)) {
    return false;
  }
  const CFRef<CFStringRef> ps(CTFontCopyPostScriptName(font));
  out.path = path;
  out.index = face_index_for(lib, out.path, cf_string(ps.get()));
  return true;
}

class CoreTextSource : public FontSource {
public:
  explicit CoreTextSource(FT_Library lib) : lib_(lib) {}

  bool resolve(const std::string &family, bool bold, bool italic, FontFile &out) override {
    const CFRef<CFStringRef> name(CFStringCreateWithCString(nullptr, family.c_str(), kCFStringEncodingUTF8));
    if (!name) {
      return false;
    }
    const void *keys[] = {kCTFontFamilyNameAttribute};
    const void *values[] = {name.get()};
    const CFRef<CFDictionaryRef> attrs(
        CFDictionaryCreate(nullptr, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
    const CFRef<CTFontDescriptorRef> desc(attrs ? CTFontDescriptorCreateWithAttributes(attrs.get()) : nullptr);
    const CFRef<CTFontRef> base(desc ? CTFontCreateWithFontDescriptor(desc.get(), 12.0, nullptr) : nullptr);
    if (!base) {
      return false;
    }
    const CFRef<CFStringRef> got(CTFontCopyFamilyName(base.get()));
    if (lower(cf_string(got.get())) != lower(family)) {
      return false;
    }
    const CTFontSymbolicTraits want = (bold ? kCTFontTraitBold : 0) | (italic ? kCTFontTraitItalic : 0);
    CFRef<CTFontRef> styled(want ? CTFontCreateCopyWithSymbolicTraits(base.get(), 0.0, nullptr, want, want) : nullptr);
    if (!styled && want) {
      const CTFontSymbolicTraits partial = bold ? kCTFontTraitBold : kCTFontTraitItalic;
      styled.reset(CTFontCreateCopyWithSymbolicTraits(base.get(), 0.0, nullptr, partial, partial));
    }
    CTFontRef use = styled ? styled.get() : base.get();
    const CTFontSymbolicTraits have = CTFontGetSymbolicTraits(use);
    const bool ok = file_of(lib_, use, out);
    out.synthetic_bold = bold && !(have & kCTFontTraitBold);
    out.synthetic_italic = italic && !(have & kCTFontTraitItalic);
    return ok;
  }

  bool fallback(char32_t cp, const std::string &family, FontFile &out) override {
    const CFRef<CFStringRef> name(CFStringCreateWithCString(nullptr, family.c_str(), kCFStringEncodingUTF8));
    const CFRef<CTFontRef> base(CTFontCreateWithName(name ? name.get() : CFSTR("Helvetica"), 12.0, nullptr));
    if (!base) {
      return false;
    }
    UniChar units[2];
    CFIndex n = 1;
    if (cp >= 0x10000) {
      const char32_t v = cp - 0x10000;
      units[0] = static_cast<UniChar>(0xD800 + (v >> 10));
      units[1] = static_cast<UniChar>(0xDC00 + (v & 0x3FF));
      n = 2;
    } else {
      units[0] = static_cast<UniChar>(cp);
    }
    const CFRef<CFStringRef> str(CFStringCreateWithCharacters(nullptr, units, n));
    if (!str) {
      return false;
    }
    const CFRef<CTFontRef> font(CTFontCreateForString(base.get(), str.get(), CFRangeMake(0, n)));
    if (!font) {
      return false;
    }
    CGGlyph glyphs[2] = {0, 0};
    return CTFontGetGlyphsForCharacters(font.get(), units, glyphs, n) && file_of(lib_, font.get(), out);
  }

  bool by_postscript(const std::string &name, FontFile &out) override {
    const CFRef<CFStringRef> ps(CFStringCreateWithCString(nullptr, name.c_str(), kCFStringEncodingUTF8));
    if (!ps) {
      return false;
    }
    const CFRef<CTFontRef> font(CTFontCreateWithName(ps.get(), 12.0, nullptr));
    if (!font) {
      return false;
    }
    const CFRef<CFStringRef> got(CTFontCopyPostScriptName(font.get()));
    return cf_string(got.get()) == name && file_of(lib_, font.get(), out);
  }

private:
  FT_Library lib_;
};

#elif defined(EDITOR_HAVE_FONTCONFIG)

using FcPatternHandle = CHandle<FcPattern, &FcPatternDestroy>;
using FcCharSetHandle = CHandle<FcCharSet, &FcCharSetDestroy>;

class FontconfigSource : public FontSource {
public:
  explicit FontconfigSource(FT_Library) { FcInit(); }

  bool resolve(const std::string &family, bool bold, bool italic, FontFile &out) override {
    const FcPatternHandle pat(FcPatternCreate());
    if (!pat) {
      return false;
    }
    FcPatternAddString(pat.get(), FC_FAMILY, reinterpret_cast<const FcChar8 *>(family.c_str()));
    FcPatternAddInteger(pat.get(), FC_WEIGHT, bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
    FcPatternAddInteger(pat.get(), FC_SLANT, italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
    return match(pat.get(), &family, out);
  }

  bool fallback(char32_t cp, const std::string &family, FontFile &out) override {
    const FcPatternHandle pat(FcPatternCreate());
    const FcCharSetHandle cs(FcCharSetCreate());
    if (!pat || !cs) {
      return false;
    }
    FcPatternAddString(pat.get(), FC_FAMILY, reinterpret_cast<const FcChar8 *>(family.c_str()));
    FcCharSetAddChar(cs.get(), cp);
    FcPatternAddCharSet(pat.get(), FC_CHARSET, cs.get());
    return match(pat.get(), nullptr, out);
  }

  bool by_postscript(const std::string &name, FontFile &out) override {
    const FcPatternHandle pat(FcPatternCreate());
    if (!pat) {
      return false;
    }
    FcPatternAddString(pat.get(), FC_POSTSCRIPT_NAME, reinterpret_cast<const FcChar8 *>(name.c_str()));
    FcConfigSubstitute(nullptr, pat.get(), FcMatchPattern);
    FcDefaultSubstitute(pat.get());
    FcResult result = FcResultNoMatch;
    const FcPatternHandle m(FcFontMatch(nullptr, pat.get(), &result));
    if (!m) {
      return false;
    }
    FcChar8 *file = nullptr;
    FcChar8 *ps = nullptr;
    int index = 0;
    const bool ok = FcPatternGetString(m.get(), FC_FILE, 0, &file) == FcResultMatch &&
                    FcPatternGetString(m.get(), FC_POSTSCRIPT_NAME, 0, &ps) == FcResultMatch &&
                    name == reinterpret_cast<const char *>(ps);
    if (ok) {
      FcPatternGetInteger(m.get(), FC_INDEX, 0, &index);
      out.path = reinterpret_cast<const char *>(file);
      out.index = index;
    }
    return ok;
  }

private:
  bool match(FcPattern *pat, const std::string *family, FontFile &out) {
    FcConfigSubstitute(nullptr, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);
    FcResult result = FcResultNoMatch;
    const FcPatternHandle m(FcFontMatch(nullptr, pat, &result));
    if (!m) {
      return false;
    }
    FcChar8 *file = nullptr;
    FcChar8 *fam = nullptr;
    int index = 0;
    bool ok = FcPatternGetString(m.get(), FC_FILE, 0, &file) == FcResultMatch;
    FcPatternGetInteger(m.get(), FC_INDEX, 0, &index);
    if (ok && family && FcPatternGetString(m.get(), FC_FAMILY, 0, &fam) == FcResultMatch) {
      ok = lower(reinterpret_cast<const char *>(fam)) == lower(*family);
    }
    if (ok) {
      int weight = FC_WEIGHT_REGULAR;
      int slant = FC_SLANT_ROMAN;
      const FcPatternHandle real(FcFreeTypeQuery(file, static_cast<unsigned>(index), nullptr, nullptr));
      FcPattern *metrics = real ? real.get() : m.get();
      FcPatternGetInteger(metrics, FC_WEIGHT, 0, &weight);
      FcPatternGetInteger(metrics, FC_SLANT, 0, &slant);
      int want_weight = FC_WEIGHT_REGULAR;
      int want_slant = FC_SLANT_ROMAN;
      FcPatternGetInteger(pat, FC_WEIGHT, 0, &want_weight);
      FcPatternGetInteger(pat, FC_SLANT, 0, &want_slant);
      out.path = reinterpret_cast<const char *>(file);
      out.index = index;
      out.synthetic_bold = want_weight >= FC_WEIGHT_BOLD && weight < FC_WEIGHT_DEMIBOLD;
      out.synthetic_italic = want_slant != FC_SLANT_ROMAN && slant == FC_SLANT_ROMAN;
    }
    return ok;
  }
};

#endif

}

std::unique_ptr<FontSource> make_dir_source(const std::string &dir, FT_Library lib) {
  return std::make_unique<DirSource>(dir, lib);
}

std::unique_ptr<FontSource> make_system_source(FT_Library lib) {
#if defined(__APPLE__)
  return std::make_unique<CoreTextSource>(lib);
#elif defined(EDITOR_HAVE_FONTCONFIG)
  return std::make_unique<FontconfigSource>(lib);
#else
  (void)lib;
  return nullptr;
#endif
}

FaceRegistry::FaceRegistry() {
  FT_Library lib = nullptr;
  if (FT_Init_FreeType(&lib) == 0) {
    lib_.reset(lib);
  }
  if (const char *env = std::getenv("EDITOR_FONT_DIR")) {
    dir_ = env;
  }
}

void FaceRegistry::set_dir(const std::string &dir) {
  if (dir == dir_) {
    return;
  }
  dir_ = dir;
  source_.reset();
  primaries_.clear();
  fallbacks_.clear();
}

FontSource &FaceRegistry::source() {
  if (!source_) {
    source_ = dir_.empty() ? make_system_source(lib_.get()) : make_dir_source(dir_, lib_.get());
    if (!source_) {
      source_ = make_dir_source("/usr/share/fonts", lib_.get());
    }
  }
  return *source_;
}

std::size_t FaceRegistry::open(const FontFile &file) {
  for (std::size_t i = 0; i < faces_.size(); ++i) {
    const FontFile &f = faces_[i]->file;
    if (f.path == file.path && f.index == file.index && f.synthetic_bold == file.synthetic_bold &&
        f.synthetic_italic == file.synthetic_italic) {
      return i;
    }
  }
  auto face = std::make_unique<Face>();
  face->file = file;
  face->ft = open_ft_face(lib_.get(), file.path, file.index);
  if (const HbBlob blob{hb_blob_create_from_file_or_fail(file.path.c_str())}) {
    face->hb.reset(hb_face_create(blob.get(), static_cast<unsigned>(file.index)));
    face->font.reset(hb_font_create(face->hb.get()));
  }
  if (face->ft) {
    FT_Face f = face->ft.get();
    face->upem = f->units_per_EM > 0 ? f->units_per_EM : 1000.0;
    TT_HoriHeader *hhea = static_cast<TT_HoriHeader *>(FT_Get_Sfnt_Table(f, FT_SFNT_HHEA));
    TT_OS2 *os2 = static_cast<TT_OS2 *>(FT_Get_Sfnt_Table(f, FT_SFNT_OS2));
    const double asc = hhea ? hhea->Ascender : f->ascender;
    const double desc = hhea ? -hhea->Descender : -f->descender;
    face->ascender = asc / face->upem;
    face->descender = desc / face->upem;
    face->vertical_metrics = FT_HAS_VERTICAL(f);
    if (f->underline_thickness > 0) {
      face->underline_position = f->underline_position / face->upem;
      face->underline_thickness = f->underline_thickness / face->upem;
    }
    if (os2 && os2->version != 0xFFFF && os2->yStrikeoutSize > 0) {
      face->strike_position = os2->yStrikeoutPosition / face->upem;
      face->strike_thickness = os2->yStrikeoutSize / face->upem;
    } else {
      face->strike_thickness = face->underline_thickness;
    }
  }
  faces_.push_back(std::move(face));
  return faces_.size() - 1;
}

std::size_t FaceRegistry::primary(const std::string &family, bool bold, bool italic) {
  const std::string key = lower(family) + (bold ? "|b" : "|") + (italic ? "i" : "");
  auto known = primaries_.find(key);
  if (known != primaries_.end()) {
    return known->second;
  }
  FontFile file;
  bool ok = source().resolve(family, bold, italic, file);
  if (!ok) {
    for (const char *fallback : {"Helvetica", "Noto Sans", "DejaVu Sans", "sans-serif"}) {
      if (source().resolve(fallback, bold, italic, file)) {
        ok = true;
        break;
      }
    }
  }
  if (!ok && !source().fallback(U'A', family, file)) {
    file.path.clear();
  }
  std::size_t id = open(file);
  primaries_.emplace(key, id);
  return id;
}

bool FaceRegistry::postscript(const std::string &name, std::string &family, bool &bold, bool &italic) {
  FontFile file;
  if (name.empty() || !source().by_postscript(name, file)) {
    return false;
  }
  const FtFace f = open_ft_face(lib_.get(), file.path, file.index);
  if (!f) {
    return false;
  }
  family = f->family_name ? f->family_name : "";
  bold = (f->style_flags & FT_STYLE_FLAG_BOLD) != 0;
  italic = (f->style_flags & FT_STYLE_FLAG_ITALIC) != 0;
#if defined(__APPLE__)
  if (dir_.empty()) {
    const CFRef<CFStringRef> ps(CFStringCreateWithCString(nullptr, name.c_str(), kCFStringEncodingUTF8));
    const CFRef<CTFontRef> font(ps ? CTFontCreateWithName(ps.get(), 12.0, nullptr) : nullptr);
    if (font) {
      if (const CFRef<CFStringRef> fam{CTFontCopyFamilyName(font.get())}) {
        family = cf_string(fam.get());
      }
      const CTFontSymbolicTraits traits = CTFontGetSymbolicTraits(font.get());
      bold = (traits & kCTFontTraitBold) != 0;
      italic = (traits & kCTFontTraitItalic) != 0;
    }
  }
#endif
  return !family.empty();
}

std::string FaceRegistry::postscript_name(const std::string &family, bool bold, bool italic) {
  FontFile file;
  if (!source().resolve(family, bold, italic, file) || file.synthetic_bold || file.synthetic_italic) {
    return {};
  }
  const FtFace f = open_ft_face(lib_.get(), file.path, file.index);
  if (!f) {
    return {};
  }
  const char *ps = FT_Get_Postscript_Name(f.get());
  return ps ? ps : "";
}

bool FaceRegistry::has_glyph(std::size_t id, char32_t cp) const {
  const Face &f = *faces_[id];
  if (f.font) {
    hb_codepoint_t g = 0;
    return hb_font_get_nominal_glyph(f.font.get(), cp, &g) && g != 0;
  }
  return f.ft && FT_Get_Char_Index(f.ft.get(), cp) != 0;
}

std::size_t FaceRegistry::for_codepoint(std::size_t primary_id, char32_t cp, const std::string &family, bool &found) {
  found = true;
  if (has_glyph(primary_id, cp)) {
    return primary_id;
  }
  const std::string key = std::to_string(primary_id) + "|" + std::to_string(static_cast<std::uint32_t>(cp));
  auto known = fallbacks_.find(key);
  if (known != fallbacks_.end()) {
    found = known->second != primary_id;
    return known->second;
  }
  FontFile file;
  std::size_t id = primary_id;
  if (source().fallback(cp, family, file)) {
    id = open(file);
    if (!has_glyph(id, cp)) {
      id = primary_id;
    }
  }
  found = id != primary_id;
  fallbacks_.emplace(key, id);
  return id;
}

FaceRegistry &registry() {
  static FaceRegistry r;
  return r;
}

std::mutex &engine_mutex() {
  static std::mutex m;
  return m;
}

}

}
