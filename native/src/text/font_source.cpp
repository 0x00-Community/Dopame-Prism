#include "text_internal.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <dirent.h>

#include FT_TRUETYPE_TABLES_H
#include <hb-ot.h>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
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

namespace {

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
    if (DIR *d = opendir(dir.c_str())) {
      while (dirent *e = readdir(d)) {
        if (font_extension(e->d_name)) {
          files.push_back(dir + "/" + e->d_name);
        }
      }
      closedir(d);
    }
    std::sort(files.begin(), files.end());
    for (const std::string &path : files) {
      FT_Face probe = nullptr;
      if (FT_New_Face(lib_, path.c_str(), -1, &probe) != 0) {
        continue;
      }
      const FT_Long count = probe->num_faces;
      FT_Done_Face(probe);
      for (FT_Long i = 0; i < count; ++i) {
        FT_Face f = nullptr;
        if (FT_New_Face(lib_, path.c_str(), i, &f) != 0) {
          continue;
        }
        DirFace df;
        df.path = path;
        df.index = static_cast<int>(i);
        df.family = f->family_name ? f->family_name : "";
        df.bold = (f->style_flags & FT_STYLE_FLAG_BOLD) != 0;
        df.italic = (f->style_flags & FT_STYLE_FLAG_ITALIC) != 0;
        const char *ps = FT_Get_Postscript_Name(f);
        df.postscript = ps ? ps : "";
        FT_Done_Face(f);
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
      FT_Face face = nullptr;
      if (FT_New_Face(lib_, f.path.c_str(), f.index, &face) != 0) {
        continue;
      }
      const bool has = FT_Get_Char_Index(face, cp) != 0;
      FT_Done_Face(face);
      if (has) {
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
  FT_Face probe = nullptr;
  if (FT_New_Face(lib, path.c_str(), -1, &probe) != 0) {
    return 0;
  }
  const FT_Long count = probe->num_faces;
  FT_Done_Face(probe);
  for (FT_Long i = 0; i < count; ++i) {
    FT_Face f = nullptr;
    if (FT_New_Face(lib, path.c_str(), i, &f) != 0) {
      continue;
    }
    const char *name = FT_Get_Postscript_Name(f);
    const bool same = name && postscript == name;
    FT_Done_Face(f);
    if (same) {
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
  CFURLRef url = static_cast<CFURLRef>(CTFontCopyAttribute(font, kCTFontURLAttribute));
  if (!url) {
    return false;
  }
  char path[4096];
  const bool ok = CFURLGetFileSystemRepresentation(url, true, reinterpret_cast<UInt8 *>(path), sizeof path);
  CFRelease(url);
  if (!ok) {
    return false;
  }
  CFStringRef ps = CTFontCopyPostScriptName(font);
  out.path = path;
  out.index = face_index_for(lib, out.path, cf_string(ps));
  if (ps) {
    CFRelease(ps);
  }
  return true;
}

class CoreTextSource : public FontSource {
public:
  explicit CoreTextSource(FT_Library lib) : lib_(lib) {}

  bool resolve(const std::string &family, bool bold, bool italic, FontFile &out) override {
    CFStringRef name = CFStringCreateWithCString(nullptr, family.c_str(), kCFStringEncodingUTF8);
    if (!name) {
      return false;
    }
    const void *keys[] = {kCTFontFamilyNameAttribute};
    const void *values[] = {name};
    CFDictionaryRef attrs =
        CFDictionaryCreate(nullptr, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CTFontDescriptorRef desc = CTFontDescriptorCreateWithAttributes(attrs);
    CFRelease(attrs);
    CTFontRef base = CTFontCreateWithFontDescriptor(desc, 12.0, nullptr);
    CFRelease(desc);
    bool ok = false;
    if (base) {
      CFStringRef got = CTFontCopyFamilyName(base);
      const bool same = lower(cf_string(got)) == lower(family);
      if (got) {
        CFRelease(got);
      }
      if (same) {
        CTFontSymbolicTraits want = (bold ? kCTFontTraitBold : 0) | (italic ? kCTFontTraitItalic : 0);
        CTFontRef styled = want ? CTFontCreateCopyWithSymbolicTraits(base, 0.0, nullptr, want, want) : nullptr;
        if (!styled && want) {
          CTFontSymbolicTraits partial = bold ? kCTFontTraitBold : kCTFontTraitItalic;
          styled = CTFontCreateCopyWithSymbolicTraits(base, 0.0, nullptr, partial, partial);
        }
        CTFontRef use = styled ? styled : base;
        const CTFontSymbolicTraits have = CTFontGetSymbolicTraits(use);
        ok = file_of(lib_, use, out);
        out.synthetic_bold = bold && !(have & kCTFontTraitBold);
        out.synthetic_italic = italic && !(have & kCTFontTraitItalic);
        if (styled) {
          CFRelease(styled);
        }
      }
      CFRelease(base);
    }
    CFRelease(name);
    return ok;
  }

  bool fallback(char32_t cp, const std::string &family, FontFile &out) override {
    CFStringRef name = CFStringCreateWithCString(nullptr, family.c_str(), kCFStringEncodingUTF8);
    CTFontRef base = CTFontCreateWithName(name ? name : CFSTR("Helvetica"), 12.0, nullptr);
    if (name) {
      CFRelease(name);
    }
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
    CFStringRef str = CFStringCreateWithCharacters(nullptr, units, n);
    CTFontRef font = CTFontCreateForString(base, str, CFRangeMake(0, n));
    CFRelease(str);
    CFRelease(base);
    if (!font) {
      return false;
    }
    CGGlyph glyphs[2] = {0, 0};
    const bool covered = CTFontGetGlyphsForCharacters(font, units, glyphs, n);
    const bool ok = covered && file_of(lib_, font, out);
    CFRelease(font);
    return ok;
  }

  bool by_postscript(const std::string &name, FontFile &out) override {
    CFStringRef ps = CFStringCreateWithCString(nullptr, name.c_str(), kCFStringEncodingUTF8);
    if (!ps) {
      return false;
    }
    CTFontRef font = CTFontCreateWithName(ps, 12.0, nullptr);
    CFRelease(ps);
    if (!font) {
      return false;
    }
    CFStringRef got = CTFontCopyPostScriptName(font);
    const bool same = cf_string(got) == name;
    if (got) {
      CFRelease(got);
    }
    const bool ok = same && file_of(lib_, font, out);
    CFRelease(font);
    return ok;
  }

private:
  FT_Library lib_;
};

#elif defined(EDITOR_HAVE_FONTCONFIG)

class FontconfigSource : public FontSource {
public:
  explicit FontconfigSource(FT_Library) { FcInit(); }

  bool resolve(const std::string &family, bool bold, bool italic, FontFile &out) override {
    FcPattern *pat = FcPatternCreate();
    FcPatternAddString(pat, FC_FAMILY, reinterpret_cast<const FcChar8 *>(family.c_str()));
    FcPatternAddInteger(pat, FC_WEIGHT, bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
    FcPatternAddInteger(pat, FC_SLANT, italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
    const bool ok = match(pat, &family, out);
    FcPatternDestroy(pat);
    return ok;
  }

  bool fallback(char32_t cp, const std::string &family, FontFile &out) override {
    FcPattern *pat = FcPatternCreate();
    FcPatternAddString(pat, FC_FAMILY, reinterpret_cast<const FcChar8 *>(family.c_str()));
    FcCharSet *cs = FcCharSetCreate();
    FcCharSetAddChar(cs, cp);
    FcPatternAddCharSet(pat, FC_CHARSET, cs);
    const bool ok = match(pat, nullptr, out);
    FcCharSetDestroy(cs);
    FcPatternDestroy(pat);
    return ok;
  }

  bool by_postscript(const std::string &name, FontFile &out) override {
    FcPattern *pat = FcPatternCreate();
    FcPatternAddString(pat, FC_POSTSCRIPT_NAME, reinterpret_cast<const FcChar8 *>(name.c_str()));
    FcConfigSubstitute(nullptr, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);
    FcResult result = FcResultNoMatch;
    FcPattern *m = FcFontMatch(nullptr, pat, &result);
    FcPatternDestroy(pat);
    if (!m) {
      return false;
    }
    FcChar8 *file = nullptr;
    FcChar8 *ps = nullptr;
    int index = 0;
    bool ok = FcPatternGetString(m, FC_FILE, 0, &file) == FcResultMatch &&
              FcPatternGetString(m, FC_POSTSCRIPT_NAME, 0, &ps) == FcResultMatch &&
              name == reinterpret_cast<const char *>(ps);
    if (ok) {
      FcPatternGetInteger(m, FC_INDEX, 0, &index);
      out.path = reinterpret_cast<const char *>(file);
      out.index = index;
    }
    FcPatternDestroy(m);
    return ok;
  }

private:
  bool match(FcPattern *pat, const std::string *family, FontFile &out) {
    FcConfigSubstitute(nullptr, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);
    FcResult result = FcResultNoMatch;
    FcPattern *m = FcFontMatch(nullptr, pat, &result);
    if (!m) {
      return false;
    }
    FcChar8 *file = nullptr;
    FcChar8 *fam = nullptr;
    int index = 0;
    bool ok = FcPatternGetString(m, FC_FILE, 0, &file) == FcResultMatch;
    FcPatternGetInteger(m, FC_INDEX, 0, &index);
    if (ok && family && FcPatternGetString(m, FC_FAMILY, 0, &fam) == FcResultMatch) {
      ok = lower(reinterpret_cast<const char *>(fam)) == lower(*family);
    }
    if (ok) {
      int weight = FC_WEIGHT_REGULAR;
      int slant = FC_SLANT_ROMAN;
      FcPattern *real = FcFreeTypeQuery(file, static_cast<unsigned>(index), nullptr, nullptr);
      FcPatternGetInteger(real ? real : m, FC_WEIGHT, 0, &weight);
      FcPatternGetInteger(real ? real : m, FC_SLANT, 0, &slant);
      if (real) {
        FcPatternDestroy(real);
      }
      int want_weight = FC_WEIGHT_REGULAR;
      int want_slant = FC_SLANT_ROMAN;
      FcPatternGetInteger(pat, FC_WEIGHT, 0, &want_weight);
      FcPatternGetInteger(pat, FC_SLANT, 0, &want_slant);
      out.path = reinterpret_cast<const char *>(file);
      out.index = index;
      out.synthetic_bold = want_weight >= FC_WEIGHT_BOLD && weight < FC_WEIGHT_DEMIBOLD;
      out.synthetic_italic = want_slant != FC_SLANT_ROMAN && slant == FC_SLANT_ROMAN;
    }
    FcPatternDestroy(m);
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
  FT_Init_FreeType(&lib_);
  if (const char *env = std::getenv("EDITOR_FONT_DIR")) {
    dir_ = env;
  }
}

FaceRegistry::~FaceRegistry() {
  for (auto &f : faces_) {
    if (f->font) {
      hb_font_destroy(f->font);
    }
    if (f->hb) {
      hb_face_destroy(f->hb);
    }
    if (f->ft) {
      FT_Done_Face(f->ft);
    }
  }
  FT_Done_FreeType(lib_);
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
    source_ = dir_.empty() ? make_system_source(lib_) : make_dir_source(dir_, lib_);
    if (!source_) {
      source_ = make_dir_source("/usr/share/fonts", lib_);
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
  if (FT_New_Face(lib_, file.path.c_str(), file.index, &face->ft) != 0) {
    face->ft = nullptr;
  }
  hb_blob_t *blob = hb_blob_create_from_file_or_fail(file.path.c_str());
  if (blob) {
    face->hb = hb_face_create(blob, static_cast<unsigned>(file.index));
    hb_blob_destroy(blob);
    face->font = hb_font_create(face->hb);
  }
  if (face->ft) {
    FT_Face f = face->ft;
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
  FT_Face f = nullptr;
  if (FT_New_Face(lib_, file.path.c_str(), file.index, &f) != 0) {
    return false;
  }
  family = f->family_name ? f->family_name : "";
  bold = (f->style_flags & FT_STYLE_FLAG_BOLD) != 0;
  italic = (f->style_flags & FT_STYLE_FLAG_ITALIC) != 0;
#if defined(__APPLE__)
  if (dir_.empty()) {
    CFStringRef ps = CFStringCreateWithCString(nullptr, name.c_str(), kCFStringEncodingUTF8);
    CTFontRef font = ps ? CTFontCreateWithName(ps, 12.0, nullptr) : nullptr;
    if (font) {
      CFStringRef fam = CTFontCopyFamilyName(font);
      if (fam) {
        family = cf_string(fam);
        CFRelease(fam);
      }
      const CTFontSymbolicTraits traits = CTFontGetSymbolicTraits(font);
      bold = (traits & kCTFontTraitBold) != 0;
      italic = (traits & kCTFontTraitItalic) != 0;
      CFRelease(font);
    }
    if (ps) {
      CFRelease(ps);
    }
  }
#endif
  FT_Done_Face(f);
  return !family.empty();
}

std::string FaceRegistry::postscript_name(const std::string &family, bool bold, bool italic) {
  FontFile file;
  if (!source().resolve(family, bold, italic, file) || file.synthetic_bold || file.synthetic_italic) {
    return {};
  }
  FT_Face f = nullptr;
  if (FT_New_Face(lib_, file.path.c_str(), file.index, &f) != 0) {
    return {};
  }
  const char *ps = FT_Get_Postscript_Name(f);
  std::string out = ps ? ps : "";
  FT_Done_Face(f);
  return out;
}

bool FaceRegistry::has_glyph(std::size_t id, char32_t cp) const {
  const Face &f = *faces_[id];
  if (f.font) {
    hb_codepoint_t g = 0;
    return hb_font_get_nominal_glyph(f.font, cp, &g) && g != 0;
  }
  return f.ft && FT_Get_Char_Index(f.ft, cp) != 0;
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
