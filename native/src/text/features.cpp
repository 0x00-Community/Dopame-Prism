#include "layout_internal.hpp"

#include FT_OUTLINE_H
#include FT_BITMAP_H
#include <hb-aat.h>
#include <hb-ot.h>

#include <algorithm>
#include <cmath>

namespace editor {

namespace text {

namespace {

struct FeatureTag {
  std::uint32_t bit;
  hb_tag_t tag;
};

const FeatureTag kTags[] = {
    {kFeatureLiga, HB_TAG('l', 'i', 'g', 'a')}, {kFeatureDlig, HB_TAG('d', 'l', 'i', 'g')},
    {kFeatureCalt, HB_TAG('c', 'a', 'l', 't')}, {kFeatureSwsh, HB_TAG('s', 'w', 's', 'h')},
    {kFeatureSalt, HB_TAG('s', 'a', 'l', 't')}, {kFeatureTitl, HB_TAG('t', 'i', 't', 'l')},
    {kFeatureOrdn, HB_TAG('o', 'r', 'd', 'n')}, {kFeatureFrac, HB_TAG('f', 'r', 'a', 'c')},
    {kFeatureOnum, HB_TAG('o', 'n', 'u', 'm')}, {kFeatureSmcp, HB_TAG('s', 'm', 'c', 'p')},
};

const char kProbe[] = "fi fl ffi ffl ff st ct sp Th Qu 1/2 3/4 1st 2nd 3rd 4th No a e g k y z A J K Q R 0123456789 &";

std::vector<std::uint32_t> probe_glyphs(hb_font_t *font, const hb_feature_t *feature) {
  const HbBuffer buf(hb_buffer_create());
  hb_buffer_add_utf8(buf.get(), kProbe, -1, 0, -1);
  hb_buffer_set_direction(buf.get(), HB_DIRECTION_LTR);
  hb_buffer_guess_segment_properties(buf.get());
  hb_shape(font, buf.get(), feature, feature ? 1 : 0);
  unsigned count = 0;
  const hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buf.get(), &count);
  std::vector<std::uint32_t> out;
  out.reserve(count);
  for (unsigned i = 0; i < count; ++i) {
    out.push_back(info[i].codepoint);
  }
  return out;
}

void add(std::vector<hb_feature_t> &out, hb_tag_t tag, unsigned value) {
  out.push_back({tag, value, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END});
}

constexpr double kProfileEm = 64.0;
constexpr double kProfileCap = 0.25;

GlyphProfile measure(FaceRegistry &reg, Face &face, std::uint32_t gid) {
  GlyphProfile pr;
  FT_Face ft = face.ft.get();
  if (!ft || FT_Set_Char_Size(ft, 0, static_cast<FT_F26Dot6>(kProfileEm * 64.0), 72, 72) != 0 ||
      FT_Load_Glyph(ft, gid, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) != 0) {
    return pr;
  }
  FT_GlyphSlot slot = ft->glyph;
  if (slot->format != FT_GLYPH_FORMAT_OUTLINE || slot->outline.n_points == 0) {
    return pr;
  }
  const double advance = slot->metrics.horiAdvance / 64.0;
  const double top = face.ascender * kProfileEm;
  const double bottom = -face.descender * kProfileEm;
  FT_BBox box;
  FT_Outline_Get_CBox(&slot->outline, &box);
  const long x0 = static_cast<long>(std::floor(box.xMin / 64.0));
  const long x1 = static_cast<long>(std::ceil(box.xMax / 64.0));
  const long y0 = static_cast<long>(std::floor(bottom));
  const long y1 = static_cast<long>(std::ceil(top));
  const int w = static_cast<int>(x1 - x0);
  const int h = static_cast<int>(y1 - y0);
  if (w <= 0 || h <= 0 || w > 4096) {
    return pr;
  }
  FT_Outline_Translate(&slot->outline, -x0 * 64, -y0 * 64);
  std::vector<std::uint8_t> cover(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
  FT_Bitmap bmp;
  FT_Bitmap_Init(&bmp);
  bmp.rows = static_cast<unsigned>(h);
  bmp.width = static_cast<unsigned>(w);
  bmp.pitch = w;
  bmp.buffer = cover.data();
  bmp.num_grays = 256;
  bmp.pixel_mode = FT_PIXEL_MODE_GRAY;
  if (FT_Outline_Get_Bitmap(reg.library(), &slot->outline, &bmp) != 0) {
    return pr;
  }
  int lo[GlyphProfile::kBands];
  int hi[GlyphProfile::kBands];
  std::fill(lo, lo + GlyphProfile::kBands, w);
  std::fill(hi, hi + GlyphProfile::kBands, -1);
  for (int r = 0; r < h; ++r) {
    const int band = std::min(GlyphProfile::kBands - 1, r * GlyphProfile::kBands / h);
    const std::uint8_t *row = cover.data() + static_cast<std::size_t>(r) * static_cast<std::size_t>(w);
    for (int c = 0; c < w; ++c) {
      if (row[c] >= 128) {
        lo[band] = std::min(lo[band], c);
        hi[band] = std::max(hi[band], c);
      }
    }
  }
  for (int k = 0; k < GlyphProfile::kBands; ++k) {
    if (hi[k] >= 0) {
      pr.ink |= 1u << k;
      pr.left[k] = static_cast<float>((static_cast<double>(x0 + lo[k])) / kProfileEm);
      pr.right[k] = static_cast<float>((advance - static_cast<double>(x0 + hi[k] + 1)) / kProfileEm);
    }
  }
  return pr;
}

const GlyphProfile &profile(FaceRegistry &reg, Face &face, std::uint32_t gid) {
  auto it = face.profiles.find(gid);
  if (it != face.profiles.end()) {
    return it->second;
  }
  return face.profiles.emplace(gid, measure(reg, face, gid)).first->second;
}

double gap(const GlyphProfile &a, const GlyphProfile &b, int k) {
  return std::min(kProfileCap, static_cast<double>(a.right[k]) + static_cast<double>(b.left[k]));
}

}

double script_factor(const Style &st) { return st.position == TextPosition::Normal ? 1.0 : kScriptSize; }

double raise(const Style &st) {
  const double pos = st.position == TextPosition::Super ? kScriptPosition
                     : st.position == TextPosition::Sub ? -kScriptPosition
                                                         : 0.0;
  return st.shift + pos * st.size;
}

char32_t upper_case(char32_t c) {
  if ((c >= U'a' && c <= U'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7) || (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) ||
      (c >= 0x430 && c <= 0x44F) || (c >= 0xFF41 && c <= 0xFF5A)) {
    return c - 0x20;
  }
  if (c == 0xFF) {
    return 0x178;
  }
  if (c == 0x131) {
    return U'I';
  }
  if (c == 0x3C2) {
    return 0x3A3;
  }
  if (c >= 0x450 && c <= 0x45F) {
    return c - 0x50;
  }
  if (c == 0x3AC) {
    return 0x386;
  }
  if (c >= 0x3AD && c <= 0x3AF) {
    return c - 0x25;
  }
  if (c == 0x3CC) {
    return 0x38C;
  }
  if (c == 0x3CD || c == 0x3CE) {
    return c - 0x3F;
  }
  const bool even_upper = (c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177) || (c >= 0x460 && c <= 0x481) ||
                          (c >= 0x48A && c <= 0x4BF) || (c >= 0x4D0 && c <= 0x52F) || (c >= 0x1E00 && c <= 0x1E95) ||
                          (c >= 0x1EA0 && c <= 0x1EFF);
  if (even_upper && (c & 1u)) {
    return c - 1;
  }
  const bool odd_upper = (c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E) || (c >= 0x4C1 && c <= 0x4CE);
  if (odd_upper && !(c & 1u)) {
    return c - 1;
  }
  return c;
}

std::uint32_t face_features(Face &face) {
  if (face.features_known) {
    return face.features;
  }
  face.features_known = true;
  hb_face_t *hb = face.hb.get();
  hb_font_t *font = face.font.get();
  if (!hb || !font) {
    return face.features;
  }
  if (hb_aat_layout_has_substitution(hb)) {
    const int upem = hb_face_get_upem(hb);
    hb_font_set_scale(font, upem, upem);
    for (const FeatureTag &f : kTags) {
      const hb_feature_t on{f.tag, 1, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END};
      const hb_feature_t off{f.tag, 0, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END};
      if (probe_glyphs(font, &on) != probe_glyphs(font, &off)) {
        face.features |= f.bit;
      }
    }
  } else if (hb_ot_layout_has_substitution(hb)) {
    unsigned total = hb_ot_layout_table_get_feature_tags(hb, HB_OT_TAG_GSUB, 0, nullptr, nullptr);
    std::vector<hb_tag_t> tags(total);
    hb_ot_layout_table_get_feature_tags(hb, HB_OT_TAG_GSUB, 0, &total, tags.data());
    for (const FeatureTag &f : kTags) {
      if (std::find(tags.begin(), tags.end(), f.tag) != tags.end()) {
        face.features |= f.bit;
      }
    }
  }
  return face.features;
}

void shaping_features(const Style &st, bool real_small, std::vector<hb_feature_t> &out) {
  out.clear();
  if (st.kerning != TextKerning::Metrics) {
    add(out, HB_TAG('k', 'e', 'r', 'n'), 0);
  }
  const bool spaced = st.tracking != 0.0 || (st.kerning == TextKerning::Manual && st.kern != 0.0);
  if (!st.ligatures.value_or(!spaced)) {
    add(out, HB_TAG('l', 'i', 'g', 'a'), 0);
    add(out, HB_TAG('c', 'l', 'i', 'g'), 0);
  }
  if (!st.contextual) {
    add(out, HB_TAG('c', 'a', 'l', 't'), 0);
    add(out, HB_TAG('c', 'l', 'i', 'g'), 0);
  }
  const std::pair<bool, hb_tag_t> on[] = {
      {st.dligatures, HB_TAG('d', 'l', 'i', 'g')}, {st.swash, HB_TAG('s', 'w', 's', 'h')},
      {st.stylistic, HB_TAG('s', 'a', 'l', 't')},  {st.titling, HB_TAG('t', 'i', 't', 'l')},
      {st.ordinals, HB_TAG('o', 'r', 'd', 'n')},   {st.fractions, HB_TAG('f', 'r', 'a', 'c')},
      {st.oldstyle, HB_TAG('o', 'n', 'u', 'm')},   {real_small, HB_TAG('s', 'm', 'c', 'p')},
  };
  for (const auto &f : on) {
    if (f.first) {
      add(out, f.second, 1);
    }
  }
}

double optical_kern(FaceRegistry &reg, std::size_t face_id, std::uint32_t left, std::uint32_t right) {
  Face &face = reg.face(face_id);
  const GlyphProfile &a = profile(reg, face, left);
  const GlyphProfile &b = profile(reg, face, right);
  const std::uint32_t both = a.ink & b.ink;
  if (both == 0) {
    return 0.0;
  }
  double pair = 0.0;
  double own = 0.0;
  int n = 0;
  for (int k = 0; k < GlyphProfile::kBands; ++k) {
    if (both & (1u << k)) {
      pair += gap(a, b, k);
      own += (gap(a, a, k) + gap(b, b, k)) / 2.0;
      ++n;
    }
  }
  return (own - pair) / n;
}

}

}
