#include "harness.hpp"

#include "editor/base/sha256.hpp"
#include "editor/text/text_layout.hpp"

#include <cstdio>
#include <string>

using namespace editor;

namespace {

void use_test_fonts() {
  const std::string here = __FILE__;
  set_text_font_dir(here.substr(0, here.rfind("/text/")) + "/fixtures/fonts");
}

Json spec(const std::string &content, double size, const std::string &font = "\"Noto Sans\"") {
  return Json{{"content", content}, {"font", font},      {"size", size},       {"color", {0, 0, 0}}, {"x", 10},
              {"y", 100},          {"align", "left"},    {"leading", size * 1.2}, {"antialias", true}, {"aa", "smooth"}};
}

std::string hash(const TextRaster &r) {
  std::string rect = std::to_string(r.rect.x) + "," + std::to_string(r.rect.y) + "," + std::to_string(r.rect.w) + "," +
                     std::to_string(r.rect.h) + ":";
  return rect + to_hex(sha256(r.rgba.data(), r.rgba.size())).substr(0, 16);
}

std::string carets(const TextLayout &l) {
  std::string out;
  for (double c : l.carets) {
    out += std::to_string(static_cast<long>(c * 64.0 + (c >= 0 ? 0.5 : -0.5))) + " ";
  }
  return out;
}

void show(const char *name, const std::string &value) {
  if (std::getenv("TEXT_GOLDEN_PRINT")) {
    std::printf("%s = %s\n", name, value.c_str());
  }
}

}

TEST(text_kerning_pair_moves_v_closer) {
  use_test_fonts();
  TextLayout av = layout_text(spec("AV", 100), 1.0);
  TextLayout ax = layout_text(spec("AX", 100), 1.0);
  show("kern AV", carets(av));
  show("kern AX", carets(ax));
  CHECK_EQ(carets(av), std::string("640 4474 8314 "));
  CHECK(av.carets[1] < ax.carets[1] - 3.0);
}

TEST(text_fi_ligature_is_one_glyph_and_tracking_breaks_it) {
  use_test_fonts();
  TextLayout lig = layout_text(spec("fi", 100), 1.0);
  CHECK_EQ(lig.glyphs.size(), std::size_t{1});
  CHECK_NEAR(lig.carets[1] - lig.carets[0], (lig.carets[2] - lig.carets[0]) / 2.0, 1.0 / 64.0);
  show("liga fi", carets(lig));
  CHECK_EQ(carets(lig), std::string("640 2567 4493 "));
  Json tracked = spec("fi", 100);
  tracked["tracking"] = 50;
  TextLayout split = layout_text(tracked, 1.0);
  CHECK_EQ(split.glyphs.size(), std::size_t{2});
  show("tracked fi", carets(split));
  CHECK_EQ(carets(split), std::string("640 3162 5133 "));
}

TEST(text_overlapping_runs_composite_over_each_other) {
  use_test_fonts();
  Json s = spec("AVA", 60);
  s["tracking"] = -400;
  s["runs"] = Json::array({Json{{"length", 1}, {"color", {255, 0, 0}}}, Json{{"length", 1}, {"color", {0, 0, 255}}, {"faux_italic", true}},
                           Json{{"length", 1}, {"color", {0, 160, 0}}, {"faux_bold", true}, {"strike", true}}});
  TextRaster r = rasterize_text(s, layout_text(s, 1.0));
  show("overlap raster", hash(r));
  CHECK_EQ(hash(r), std::string("10,55,67,47:86ec7f1c262a8f72"));
}

TEST(text_cjk_breaks_anywhere_but_not_before_closing_punctuation) {
  use_test_fonts();
  Json s = spec(u8"中文排版测试，标点", 100, "\"Noto Sans SC\"");
  s["box"] = {{"w", 350}, {"h", 1000}};
  TextLayout l = layout_text(s, 1.0);
  std::string lines;
  for (const TextLine &line : l.lines) {
    lines += std::to_string(line.start) + "-" + std::to_string(line.end) + " ";
  }
  show("cjk lines", lines);
  CHECK_EQ(lines, std::string("0-3 3-5 5-8 8-9 "));
  CHECK_NEAR(l.lines[1].baseline - l.lines[0].baseline, 120.0, 1e-9);
  CHECK(l.lines[0].ascent > 80.0);
  CHECK_NEAR(l.lines[0].baseline, 100.0 + l.lines[0].ascent, 1e-9);
}

TEST(text_latin_wraps_at_spaces_and_spaces_hang) {
  use_test_fonts();
  Json s = spec("Hello world again", 40);
  s["box"] = {{"w", 130}, {"h", 400}};
  TextLayout l = layout_text(s, 1.0);
  REQUIRE(l.lines.size() == 3);
  CHECK_EQ(l.lines[0].start, std::size_t{0});
  CHECK_EQ(l.lines[1].start, std::size_t{6});
  CHECK_EQ(l.lines[2].start, std::size_t{12});
  CHECK(l.lines[0].width < 130.0);
}

TEST(text_mixed_runs_fall_back_to_cjk_and_keep_their_style) {
  use_test_fonts();
  Json s = spec(u8"Ab中文", 40);
  s["runs"] = Json::array({Json{{"length", 1}}, Json{{"length", 1}, {"size", 80}, {"color", {255, 0, 0}}}, Json{{"length", 2}}});
  TextLayout l = layout_text(s, 1.0);
  REQUIRE(l.glyphs.size() == 4);
  CHECK_NEAR(l.glyphs[1].size, 80.0, 1e-9);
  CHECK(l.glyphs[2].face != l.glyphs[0].face);
  CHECK(l.missing.empty());
  CHECK_NEAR(l.carets[4] - l.carets[3], 40.0, 1e-9);
  show("mixed carets", carets(l));
  CHECK_EQ(carets(l), std::string("640 2276 5425 7985 10545 "));
  TextRaster r = rasterize_text(s, l);
  bool red = false;
  bool black = false;
  for (std::size_t i = 0; i < r.rgba.size(); i += 4) {
    if (r.rgba[i + 3] == 255) {
      red = red || (r.rgba[i] == 255 && r.rgba[i + 1] == 0);
      black = black || (r.rgba[i] == 0 && r.rgba[i + 1] == 0);
    }
  }
  CHECK(red);
  CHECK(black);
  show("mixed raster", hash(r));
  CHECK_EQ(hash(r), std::string("10,39,154,65:121626b34ee07954"));
}

TEST(text_line_box_covers_shifted_and_fallback_glyphs) {
  use_test_fonts();
  Json plain = spec(u8"a中", 40);
  Json shifted = plain;
  shifted["runs"] = Json::array({Json{{"length", 1}}, Json{{"length", 1}, {"baseline_shift", 30}}});
  TextLayout a = layout_text(plain, 1.0);
  TextLayout b = layout_text(shifted, 1.0);
  CHECK_NEAR(b.lines[0].ascent, 1.16 * 40.0 + 30.0, 0.1);
  CHECK_NEAR(b.lines[0].baseline, a.lines[0].baseline, 1e-9);
  CHECK(b.lines[0].ascent > a.lines[0].ascent + 20.0);
}

TEST(text_missing_glyphs_are_reported) {
  use_test_fonts();
  TextLayout l = layout_text(spec(u8"A\U0001F600", 20), 1.0);
  REQUIRE(l.missing.size() == 1);
  CHECK_EQ(l.missing[0], 0x1F600u);
  CHECK_EQ(l.carets.size(), std::size_t{4});
  CHECK_EQ(l.carets[2], l.carets[1]);
  CHECK(l.carets[3] > l.carets[1]);
}

TEST(text_raster_is_deterministic_and_scales) {
  use_test_fonts();
  Json s = spec(u8"fi AV 中文，测试", 32);
  TextLayout a = layout_text(s, 1.0);
  TextRaster ra = rasterize_text(s, a);
  TextRaster rb = rasterize_text(s, layout_text(s, 1.0));
  CHECK_EQ(hash(ra), hash(rb));
  show("raster 32", hash(ra));
  CHECK_EQ(hash(ra), std::string("10,72,234,32:b7788b36b5054087"));
  TextLayout twice = layout_text(s, 2.0);
  for (std::size_t i = 0; i < a.carets.size(); ++i) {
    CHECK_NEAR(twice.carets[i], 2.0 * a.carets[i], 1.0 / 32.0);
  }
}

TEST(text_antialias_none_is_binary) {
  use_test_fonts();
  Json s = spec("Type", 30);
  s["antialias"] = false;
  TextRaster r = rasterize_text(s, layout_text(s, 1.0));
  REQUIRE(!r.rgba.empty());
  bool binary = true;
  for (std::size_t i = 3; i < r.rgba.size(); i += 4) {
    binary = binary && (r.rgba[i] == 0 || r.rgba[i] == 255);
  }
  CHECK(binary);
}

TEST(text_vertical_stacks_one_em_per_character) {
  use_test_fonts();
  Json s = spec(u8"中文\nAB", 40, "\"Noto Sans SC\"");
  s["vertical"] = true;
  s["tracking"] = 100;
  TextLayout l = layout_text(s, 1.0);
  REQUIRE(l.lines.size() == 2);
  CHECK_NEAR(l.carets[1] - l.carets[0], 44.0, 1e-9);
  CHECK_NEAR(l.lines[1].x, l.lines[0].x - 48.0, 1e-9);
  CHECK_NEAR(l.carets[3], 100.0, 1e-9);
}

TEST(text_underline_and_faux_bold_add_ink) {
  use_test_fonts();
  Json plain = spec("ab", 40);
  Json styled = plain;
  styled["runs"] = Json::array({Json{{"length", 2}, {"underline", true}, {"faux_bold", true}}});
  TextRaster a = rasterize_text(plain, layout_text(plain, 1.0));
  TextRaster b = rasterize_text(styled, layout_text(styled, 1.0));
  auto ink = [](const TextRaster &r) {
    std::size_t sum = 0;
    for (std::size_t i = 3; i < r.rgba.size(); i += 4) {
      sum += r.rgba[i];
    }
    return sum;
  };
  CHECK(ink(b) > ink(a) + 255 * 40);
  CHECK(b.rect.y + b.rect.h > a.rect.y + a.rect.h);
}
