#include "harness.hpp"

#include "editor/base/sha256.hpp"
#include "editor/document/args/text_args.hpp"
#include "editor/text/text_layout.hpp"

#include <cstdio>
#include <string>

using namespace editor;

namespace {

TextEngine &typeset() {
  static TextEngine engine;
  return engine;
}

void use_test_fonts() {
  const std::string here = __FILE__;
  typeset().set_font_dir(here.substr(0, here.rfind("/text/")) + "/fixtures/fonts");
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
  TextLayout av = typeset().layout(text_spec_from_json(spec("AV", 100)), 1.0);
  TextLayout ax = typeset().layout(text_spec_from_json(spec("AX", 100)), 1.0);
  show("kern AV", carets(av));
  show("kern AX", carets(ax));
  CHECK_EQ(carets(av), std::string("640 4474 8314 "));
  CHECK(av.carets[1] < ax.carets[1] - 3.0);
}

TEST(text_fi_ligature_is_one_glyph_and_tracking_breaks_it) {
  use_test_fonts();
  TextLayout lig = typeset().layout(text_spec_from_json(spec("fi", 100)), 1.0);
  CHECK_EQ(lig.glyphs.size(), std::size_t{1});
  CHECK_NEAR(lig.carets[1] - lig.carets[0], (lig.carets[2] - lig.carets[0]) / 2.0, 1.0 / 64.0);
  show("liga fi", carets(lig));
  CHECK_EQ(carets(lig), std::string("640 2567 4493 "));
  Json tracked = spec("fi", 100);
  tracked["tracking"] = 50;
  TextLayout split = typeset().layout(text_spec_from_json(tracked), 1.0);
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
  TextRaster r = typeset().rasterize(text_spec_from_json(s), typeset().layout(text_spec_from_json(s), 1.0));
  show("overlap raster", hash(r));
  CHECK_EQ(hash(r), std::string("10,55,67,47:86ec7f1c262a8f72"));
}

TEST(text_cjk_breaks_anywhere_but_not_before_closing_punctuation) {
  use_test_fonts();
  Json s = spec(u8"中文排版测试，标点", 100, "\"Noto Sans SC\"");
  s["box"] = {{"w", 350}, {"h", 1000}};
  TextLayout l = typeset().layout(text_spec_from_json(s), 1.0);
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
  TextLayout l = typeset().layout(text_spec_from_json(s), 1.0);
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
  TextLayout l = typeset().layout(text_spec_from_json(s), 1.0);
  REQUIRE(l.glyphs.size() == 4);
  CHECK_NEAR(l.glyphs[1].size, 80.0, 1e-9);
  CHECK(l.glyphs[2].face != l.glyphs[0].face);
  CHECK(l.missing.empty());
  CHECK_NEAR(l.carets[4] - l.carets[3], 40.0, 1e-9);
  show("mixed carets", carets(l));
  CHECK_EQ(carets(l), std::string("640 2276 5425 7985 10545 "));
  TextRaster r = typeset().rasterize(text_spec_from_json(s), l);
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
  TextLayout a = typeset().layout(text_spec_from_json(plain), 1.0);
  TextLayout b = typeset().layout(text_spec_from_json(shifted), 1.0);
  CHECK_NEAR(b.lines[0].ascent, 1.16 * 40.0 + 30.0, 0.1);
  CHECK_NEAR(b.lines[0].baseline, a.lines[0].baseline, 1e-9);
  CHECK(b.lines[0].ascent > a.lines[0].ascent + 20.0);
}

TEST(text_missing_glyphs_are_reported) {
  use_test_fonts();
  TextLayout l = typeset().layout(text_spec_from_json(spec(u8"A\U0001F600", 20)), 1.0);
  REQUIRE(l.missing.size() == 1);
  CHECK_EQ(l.missing[0], 0x1F600u);
  CHECK_EQ(l.carets.size(), std::size_t{4});
  CHECK_EQ(l.carets[2], l.carets[1]);
  CHECK(l.carets[3] > l.carets[1]);
}

TEST(text_raster_is_deterministic_and_scales) {
  use_test_fonts();
  Json s = spec(u8"fi AV 中文，测试", 32);
  TextLayout a = typeset().layout(text_spec_from_json(s), 1.0);
  TextRaster ra = typeset().rasterize(text_spec_from_json(s), a);
  TextRaster rb = typeset().rasterize(text_spec_from_json(s), typeset().layout(text_spec_from_json(s), 1.0));
  CHECK_EQ(hash(ra), hash(rb));
  show("raster 32", hash(ra));
  CHECK_EQ(hash(ra), std::string("10,72,234,32:b7788b36b5054087"));
  TextLayout twice = typeset().layout(text_spec_from_json(s), 2.0);
  for (std::size_t i = 0; i < a.carets.size(); ++i) {
    CHECK_NEAR(twice.carets[i], 2.0 * a.carets[i], 1.0 / 32.0);
  }
}

TEST(text_antialias_none_is_binary) {
  use_test_fonts();
  Json s = spec("Type", 30);
  s["antialias"] = false;
  TextRaster r = typeset().rasterize(text_spec_from_json(s), typeset().layout(text_spec_from_json(s), 1.0));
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
  TextLayout l = typeset().layout(text_spec_from_json(s), 1.0);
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
  TextRaster a = typeset().rasterize(text_spec_from_json(plain), typeset().layout(text_spec_from_json(plain), 1.0));
  TextRaster b = typeset().rasterize(text_spec_from_json(styled), typeset().layout(text_spec_from_json(styled), 1.0));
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

namespace {

double hb40(double units) { return static_cast<double>(std::lround(units * 40.0 * 64.0 / 1000.0)) / 64.0; }

Json vertical_spec(const std::string &content, const std::string &font = "\"Noto Sans SC\"") {
  Json s = spec(content, 40, font);
  s["x"] = 200;
  s["y"] = 100;
  s["vertical"] = true;
  return s;
}

}

TEST(text_vertical_shapes_cjk_punctuation_and_a_rotated_latin_word_like_hb_shape_ttb) {
  use_test_fonts();
  TextLayout l = typeset().layout(text_spec_from_json(vertical_spec(u8"中文，测试。「Abc」、")), 1.0);
  REQUIRE(l.glyphs.size() == 12);
  REQUIRE(l.carets.size() == 13);
  const std::uint32_t ids[12] = {22, 39, 48, 41, 46, 50, 59, 5, 9, 10, 60, 49};
  const double latin[3] = {608, 618, 510};
  double y = 100.0;
  for (std::size_t i = 0; i < 12; ++i) {
    CHECK_EQ(l.glyphs[i].glyph, ids[i]);
    CHECK_NEAR(l.carets[i], y, 1e-9);
    const bool rotated = i >= 7 && i < 10;
    CHECK_EQ(l.glyphs[i].rotated, rotated);
    if (rotated) {
      const double em_ascent = 1160.0 / (1160.0 + 288.0) * 40.0;
      CHECK_NEAR(l.glyphs[i].x, 200.0 - (em_ascent - (40.0 - em_ascent)) / 2.0, 1e-9);
      CHECK_NEAR(l.glyphs[i].y, y, 1e-9);
      y += hb40(latin[i - 7]);
    } else {
      CHECK_NEAR(l.glyphs[i].x, 200.0 + hb40(-500), 1e-9);
      CHECK_NEAR(l.glyphs[i].y, y - hb40(-880), 1e-9);
      y += hb40(1000);
    }
  }
  CHECK_NEAR(l.carets[12], y, 1e-9);
  REQUIRE(l.lines.size() == 1);
  CHECK_NEAR(l.lines[0].x, 200.0, 1e-9);
  CHECK_NEAR(l.lines[0].width, y - 100.0, 1e-9);
  CHECK_NEAR(l.lines[0].ascent, 20.0, 1e-9);
}

TEST(text_vertical_upright_roman_in_a_font_without_vertical_metrics_takes_one_em_centred) {
  use_test_fonts();
  Json s = vertical_spec("AB", "\"Noto Sans\"");
  TextLayout rotated = typeset().layout(text_spec_from_json(s), 1.0);
  REQUIRE(rotated.glyphs.size() == 2);
  CHECK(rotated.glyphs[0].rotated);
  CHECK_NEAR(rotated.carets[1] - rotated.carets[0], hb40(639), 1e-9);
  s["runs"] = Json::array({Json{{"length", 2}, {"upright_roman", true}}});
  TextLayout up = typeset().layout(text_spec_from_json(s), 1.0);
  REQUIRE(up.glyphs.size() == 2);
  CHECK(!up.glyphs[0].rotated);
  CHECK_NEAR(up.carets[1] - up.carets[0], 40.0, 1e-9);
  CHECK_NEAR(up.carets[2] - up.carets[1], 40.0, 1e-9);
  CHECK_NEAR(up.glyphs[0].x, 200.0 - hb40(639) / 2.0, 1.0 / 64.0);
  CHECK(up.glyphs[0].y > 100.0 + 20.0 && up.glyphs[0].y < 140.0);
  CHECK_NEAR(up.glyphs[1].y - up.glyphs[0].y, 40.0, 1e-9);
}

TEST(text_vertical_box_fills_columns_right_to_left_and_keeps_closing_punctuation_off_the_column_top) {
  use_test_fonts();
  Json s = vertical_spec(u8"中文测试。中文");
  s["box"] = {{"w", 100}, {"h", 160}};
  s["leading"] = 48;
  TextLayout l = typeset().layout(text_spec_from_json(s), 1.0);
  REQUIRE(l.lines.size() == 2);
  CHECK_EQ(l.lines[0].end, std::size_t{3});
  CHECK_EQ(l.lines[1].start, std::size_t{3});
  CHECK_NEAR(l.lines[0].x, 280.0, 1e-9);
  CHECK_NEAR(l.lines[1].x, 232.0, 1e-9);
  CHECK_NEAR(l.carets[3], 100.0, 1e-9);
  CHECK_NEAR(l.lines[1].width, 160.0, 1e-9);
  s["align"] = "right";
  TextLayout bottom = typeset().layout(text_spec_from_json(s), 1.0);
  CHECK_NEAR(bottom.lines[0].baseline, 100.0 + 160.0 - 120.0, 1e-9);
  TextRaster r = typeset().rasterize(text_spec_from_json(s), typeset().layout(text_spec_from_json(s), 1.0));
  CHECK(r.rect.x >= 200 && r.rect.x + r.rect.w <= 300);
}

TEST(text_vertical_rotated_latin_ink_lies_across_and_underline_runs_down_the_right_side) {
  use_test_fonts();
  Json across = vertical_spec("l", "\"Noto Sans\"");
  Json flat = spec("l", 40);
  TextRaster a = typeset().rasterize(text_spec_from_json(across), typeset().layout(text_spec_from_json(across), 1.0));
  TextRaster f = typeset().rasterize(text_spec_from_json(flat), typeset().layout(text_spec_from_json(flat), 1.0));
  CHECK(f.rect.h > 3 * f.rect.w);
  CHECK(a.rect.w > 3 * a.rect.h);
  Json lined = vertical_spec(u8"中文");
  lined["runs"] = Json::array({Json{{"length", 2}, {"underline", true}}});
  TextLayout l = typeset().layout(text_spec_from_json(lined), 1.0);
  REQUIRE(l.decorations.size() == 1);
  CHECK_NEAR(l.decorations[0].y1 - l.decorations[0].y0, 80.0, 1e-9);
  CHECK((l.decorations[0].x0 + l.decorations[0].x1) / 2.0 > 219.0);
  TextRaster r = typeset().rasterize(text_spec_from_json(lined), l);
  show("vertical raster", hash(r));
  CHECK_EQ(hash(r), std::string("181,100,40,80:a899116e7ae75320"));
}

TEST(text_vertical_tate_chu_yoko_sets_a_run_across_one_em_centred_on_the_column) {
  use_test_fonts();
  Json s = vertical_spec(u8"中AB文");
  s["runs"] = Json::array({Json{{"length", 1}}, Json{{"length", 2}, {"tcy", true}}, Json{{"length", 1}}});
  TextLayout l = typeset().layout(text_spec_from_json(s), 1.0);
  REQUIRE(l.glyphs.size() == 4);
  CHECK_NEAR(l.carets[1], 140.0, 1e-9);
  CHECK_NEAR(l.carets[2], 160.0, 1e-9);
  CHECK_NEAR(l.carets[3], 180.0, 1e-9);
  CHECK_NEAR(l.carets[4], 220.0, 1e-9);
  const double width = hb40(608) + hb40(657);
  CHECK(!l.glyphs[1].rotated);
  CHECK(!l.glyphs[2].rotated);
  CHECK_NEAR(l.glyphs[1].x, 200.0 - width / 2.0, 1e-9);
  CHECK_NEAR(l.glyphs[2].x, 200.0 - width / 2.0 + hb40(608), 1e-9);
  const double em_ascent = 1160.0 / (1160.0 + 288.0) * 40.0;
  CHECK_NEAR(l.glyphs[1].y, 140.0 + em_ascent, 1e-9);
  CHECK_NEAR(l.glyphs[2].y, l.glyphs[1].y, 1e-9);
  CHECK_NEAR(l.glyphs[3].y, 180.0 - hb40(-880), 1e-9);
}
