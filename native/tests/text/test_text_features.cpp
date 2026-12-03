#include "harness.hpp"

#include "editor/document/args/text_args.hpp"
#include "editor/text/text_layout.hpp"

#include <string>
#include <vector>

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

Json styled(const std::string &content, double size, const Json &run, const std::string &font = "\"Noto Sans\"") {
  Json s = spec(content, size, font);
  Json r = run;
  r["length"] = utf16_length(content);
  s["runs"] = Json::array({r});
  return s;
}

TextLayout lay(const Json &s) { return typeset().layout(text_spec_from_json(s), 1.0); }

std::vector<std::uint32_t> ids(const TextLayout &l) {
  std::vector<std::uint32_t> out;
  for (const PlacedGlyph &g : l.glyphs) {
    out.push_back(g.glyph);
  }
  return out;
}

double advance(const TextLayout &l) { return l.carets.back() - l.carets.front(); }

std::size_t ink_rows(const TextRaster &r) {
  std::size_t rows = 0;
  for (std::int64_t y = 0; y < r.rect.h; ++y) {
    bool any = false;
    for (std::int64_t x = 0; x < r.rect.w && !any; ++x) {
      any = r.rgba[static_cast<std::size_t>((y * r.rect.w + x) * 4 + 3)] > 0;
    }
    rows += any ? 1 : 0;
  }
  return rows;
}

}

TEST(text_ligatures_follow_the_flag_and_spacing_only_breaks_them_when_unset) {
  use_test_fonts();
  CHECK_EQ(lay(spec("fi", 100)).glyphs.size(), std::size_t{1});
  CHECK_EQ(lay(styled("fi", 100, {{"ligatures", false}})).glyphs.size(), std::size_t{2});
  Json tracked = spec("fi", 100);
  tracked["tracking"] = 50;
  CHECK_EQ(lay(tracked).glyphs.size(), std::size_t{2});
  tracked["runs"] = Json::array({Json{{"length", 2}, {"ligatures", true}}});
  TextLayout kept = lay(tracked);
  CHECK_EQ(kept.glyphs.size(), std::size_t{1});
  CHECK_NEAR(advance(kept), advance(lay(spec("fi", 100))) + 2 * 5.0, 1.0 / 64.0);
  CHECK_EQ(lay(styled("fi", 100, {{"kerning", -100}})).glyphs.size(), std::size_t{2});
  CHECK_EQ(lay(styled("fi", 100, {{"kerning", 0}})).glyphs.size(), std::size_t{1});
  CHECK_EQ(lay(styled("fi", 100, {{"kerning", -100}, {"ligatures", true}})).glyphs.size(), std::size_t{1});
}

TEST(text_font_features_are_reported_per_run) {
  use_test_fonts();
  Json s = spec("ab", 40);
  s["runs"] = Json::array({Json{{"length", 1}}, Json{{"length", 1}, {"font", "\"Noto Sans Plain\""}}});
  TextLayout l = lay(s);
  REQUIRE(l.features.size() == 2);
  const std::uint32_t noto = kFeatureLiga | kFeatureFrac | kFeatureOnum | kFeatureOrdn | kFeatureSalt | kFeatureSmcp;
  CHECK_EQ(l.features[0], noto);
  CHECK_EQ(l.features[1], std::uint32_t{kFeatureLiga});
}

TEST(text_small_caps_and_fractions_use_the_fonts_glyphs) {
  use_test_fonts();
  CHECK(ids(lay(spec("Office", 100))) == (std::vector<std::uint32_t>{48, 113, 68, 70}));
  CHECK(ids(lay(styled("Office", 100, {{"caps", "small"}}))) == (std::vector<std::uint32_t>{48, 126, 126, 129, 123, 125}));
  CHECK(ids(lay(spec("1/2", 100))) == (std::vector<std::uint32_t>{18, 16, 19}));
  CHECK(ids(lay(styled("1/2", 100, {{"fractions", true}}))) == (std::vector<std::uint32_t>{207, 101, 198}));
  for (const PlacedGlyph &g : lay(styled("Office", 100, {{"caps", "small"}})).glyphs) {
    CHECK_NEAR(g.size, 100.0, 1e-9);
  }
}

TEST(text_all_caps_and_synthesized_small_caps_shape_capitals) {
  use_test_fonts();
  const std::string plain = "\"Noto Sans Plain\"";
  TextLayout caps = lay(spec("AB", 100, plain));
  TextLayout all = lay(styled("ab", 100, {{"caps", "all"}}, plain));
  CHECK(ids(all) == ids(caps));
  CHECK(all.carets == caps.carets);
  TextLayout small = lay(styled("Ab", 100, {{"caps", "small"}}, plain));
  REQUIRE(small.glyphs.size() == 2);
  CHECK(ids(small) == ids(caps));
  CHECK_NEAR(small.glyphs[0].size, 100.0, 1e-9);
  CHECK_NEAR(small.glyphs[1].size, 70.0, 1e-9);
  CHECK_NEAR(small.carets[2] - small.carets[1], (caps.carets[2] - caps.carets[1]) * 0.7, 1.0 / 32.0);
}

TEST(text_kerning_metrics_none_manual_and_optical) {
  use_test_fonts();
  TextLayout metrics = lay(spec("AV", 100));
  TextLayout none = lay(styled("AV", 100, {{"kerning", 0}}));
  TextLayout manual = lay(styled("AV", 100, {{"kerning", -100}}));
  TextLayout optical = lay(styled("AV", 100, {{"kerning", "optical"}}));
  CHECK(metrics.carets[1] < none.carets[1] - 3.0);
  CHECK_NEAR(manual.carets[1], none.carets[1] - 10.0, 1.0 / 64.0);
  CHECK(optical.carets[1] < none.carets[1] - 3.0);
  for (const char *same : {"nn", "HH", "oo"}) {
    TextLayout plain = lay(styled(same, 100, {{"kerning", 0}}));
    TextLayout opt = lay(styled(same, 100, {{"kerning", "optical"}}));
    CHECK(opt.carets == plain.carets);
  }
  TextLayout to = lay(styled("To", 100, {{"kerning", "optical"}}));
  CHECK(to.carets[1] < lay(styled("To", 100, {{"kerning", 0}})).carets[1] - 2.0);
}

TEST(text_horizontal_and_vertical_scale_stretch_advances_and_glyphs) {
  use_test_fonts();
  Json base = styled("HxH", 60, {{"kerning", 0}});
  Json wide = styled("HxH", 60, {{"kerning", 0}, {"h_scale", 200}});
  Json tall = styled("HxH", 60, {{"kerning", 0}, {"v_scale", 200}});
  TextLayout a = lay(base);
  TextLayout w = lay(wide);
  TextLayout t = lay(tall);
  CHECK_NEAR(advance(w), 2.0 * advance(a), 3.0 / 64.0);
  CHECK_NEAR(advance(t), advance(a), 1e-9);
  CHECK_NEAR(w.glyphs[0].size_x, 120.0, 1e-9);
  CHECK_NEAR(w.glyphs[0].size, 60.0, 1e-9);
  CHECK_NEAR(t.glyphs[0].size, 120.0, 1e-9);
  CHECK_NEAR(t.lines[0].ascent, 2.0 * a.lines[0].ascent, 1e-6);
  TextRaster ra = typeset().rasterize(text_spec_from_json(base), a);
  TextRaster rw = typeset().rasterize(text_spec_from_json(wide), w);
  TextRaster rt = typeset().rasterize(text_spec_from_json(tall), t);
  CHECK(rw.rect.w > 2 * ra.rect.w - 4 && rw.rect.w < 2 * ra.rect.w + 4);
  CHECK(ink_rows(rt) > 2 * ink_rows(ra) - 3 && ink_rows(rt) < 2 * ink_rows(ra) + 3);
}

TEST(text_vertical_scale_runs_along_the_column_and_horizontal_scale_across_it) {
  use_test_fonts();
  auto vertical = [](Json run) {
    Json s = styled(u8"中AB", 40, run, "\"Noto Sans SC\"");
    s["vertical"] = true;
    return s;
  };
  TextLayout a = lay(vertical(Json::object()));
  TextLayout along = lay(vertical({{"v_scale", 200}}));
  TextLayout across = lay(vertical({{"h_scale", 200}}));
  CHECK_NEAR(along.carets[1] - along.carets[0], 2.0 * (a.carets[1] - a.carets[0]), 1.0 / 32.0);
  CHECK_NEAR(along.carets[3] - along.carets[1], 2.0 * (a.carets[3] - a.carets[1]), 1.0 / 16.0);
  CHECK_NEAR(across.carets[3] - across.carets[0], a.carets[3] - a.carets[0], 1.0 / 32.0);
  CHECK_NEAR(across.lines[0].ascent, 2.0 * a.lines[0].ascent, 1e-6);
  for (const PlacedGlyph &g : along.glyphs) {
    CHECK_NEAR(g.rotated ? g.size_x : g.size, 80.0, 1e-9);
  }
}

TEST(text_superscript_and_subscript_shrink_and_move_the_baseline) {
  use_test_fonts();
  TextLayout plain = lay(spec("H", 100));
  TextLayout sup = lay(styled("H", 100, {{"position", "super"}}));
  TextLayout sub = lay(styled("H", 100, {{"position", "sub"}, {"baseline_shift", 5}}));
  CHECK_NEAR(sup.glyphs[0].size, 58.3, 1e-9);
  CHECK_NEAR(sup.glyphs[0].y, plain.glyphs[0].y - 33.3, 1e-9);
  CHECK_NEAR(sub.glyphs[0].y, plain.glyphs[0].y + 33.3 - 5.0, 1e-9);
  CHECK_NEAR(sup.carets[1] - sup.carets[0], (plain.carets[1] - plain.carets[0]) * 0.583, 1.0 / 32.0);
}

TEST(text_indents_move_lines_and_paragraph_spacing_moves_baselines) {
  use_test_fonts();
  Json s = spec("one two three four\nfive six", 20);
  s["box"] = {{"w", 120}, {"h", 400}};
  TextLayout plain = lay(s);
  s["indent_left"] = 15;
  s["indent_right"] = 10;
  s["indent_first"] = 25;
  s["space_before"] = 7;
  s["space_after"] = 4;
  TextLayout l = lay(s);
  REQUIRE(l.lines.size() >= 3);
  CHECK_NEAR(l.lines[0].x, 10.0 + 40.0, 1e-9);
  CHECK_NEAR(l.lines[1].x, 10.0 + 15.0, 1e-9);
  for (const TextLine &line : l.lines) {
    CHECK(line.x + line.width <= 10.0 + 120.0 - 10.0 + 1e-6);
  }
  CHECK(l.lines.size() > plain.lines.size() || l.lines[0].end < plain.lines[0].end);
  std::size_t second = 0;
  for (std::size_t i = 0; i < l.lines.size(); ++i) {
    if (l.lines[i].start == 19) {
      second = i;
    }
  }
  REQUIRE(second > 0);
  CHECK_NEAR(l.lines[second].baseline - l.lines[second - 1].baseline, 24.0 + 11.0, 1e-9);
  CHECK_NEAR(l.lines[second].x, 10.0 + 40.0, 1e-9);
  CHECK_NEAR(l.lines[0].baseline, plain.lines[0].baseline, 1e-9);
  Json centred = spec("ab", 20);
  centred["align"] = "center";
  TextLayout c0 = lay(centred);
  centred["indent_left"] = 30;
  TextLayout c1 = lay(centred);
  CHECK_NEAR(c1.lines[0].x, c0.lines[0].x + 15.0, 1e-9);
}

TEST(text_vertical_indents_move_the_column_top_and_spacing_moves_columns) {
  use_test_fonts();
  Json s = spec(u8"中文\n中文", 40, "\"Noto Sans SC\"");
  s["vertical"] = true;
  s["x"] = 200;
  TextLayout plain = lay(s);
  s["indent_left"] = 12;
  s["indent_first"] = 8;
  s["space_after"] = 6;
  TextLayout l = lay(s);
  REQUIRE(l.lines.size() == 2);
  CHECK_NEAR(l.lines[0].baseline, plain.lines[0].baseline + 20.0, 1e-9);
  CHECK_NEAR(l.lines[1].x, plain.lines[1].x - 6.0, 1e-9);
}
