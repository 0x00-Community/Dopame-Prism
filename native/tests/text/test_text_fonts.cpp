#include "harness.hpp"

#include "../../src/text/text_internal.hpp"

#include <string>

using namespace editor;

namespace {

std::string fonts() {
  const std::string here = __FILE__;
  return here.substr(0, here.rfind("/text/")) + "/fixtures/fonts";
}

bool ends_with(const std::string &s, const std::string &tail) {
  return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

const FontFamilyInfo *family(const FontCatalog &c, const std::string &name) {
  for (const FontFamilyInfo &f : c.families) {
    if (f.family == name) {
      return &f;
    }
  }
  return nullptr;
}

}

TEST(font_name_keeps_trait_prefixes_and_reads_named_styles) {
  const FontName classic = parse_font_name("bold italic \"Helvetica\"");
  CHECK_EQ(classic.family, std::string("Helvetica"));
  CHECK(classic.bold && classic.italic && classic.style.empty());
  CHECK_EQ(font_name_string(classic), std::string("bold italic \"Helvetica\""));
  const FontName named = parse_font_name("\"Avenir Next\" Demi Bold Italic");
  CHECK_EQ(named.family, std::string("Avenir Next"));
  CHECK_EQ(named.style, std::string("Demi Bold Italic"));
  CHECK(named.bold && named.italic);
  CHECK_EQ(font_name_string(named), std::string("\"Avenir Next\" Demi Bold Italic"));
  const FontName light = parse_font_name("\"Helvetica Neue\"  Light ");
  CHECK_EQ(light.style, std::string("Light"));
  CHECK(!light.bold && !light.italic);
  const FontName spelled = parse_font_name("\"Avenir Next\" Bold Italic");
  CHECK(spelled.style.empty() && spelled.bold && spelled.italic);
  CHECK_EQ(font_name_string(spelled), std::string("bold italic \"Avenir Next\""));
  CHECK_EQ(font_name_string({"Arial", true, false, "Regular"}), std::string("\"Arial\""));
  CHECK_EQ(font_name_string({"Arial", false, false, "bold"}), std::string("bold \"Arial\""));
  CHECK(classic_style("Bold Italic") && !classic_style("Demi Bold") && !classic_style(""));
}

TEST(font_catalog_lists_the_font_directory_by_family_with_sorted_styles) {
  text::FaceRegistry reg;
  reg.set_dir(fonts());
  bool cached = true;
  const std::shared_ptr<const FontCatalog> c = reg.catalog(false, cached);
  CHECK(!cached);
  CHECK_EQ(c->source, std::string("directory"));
  REQUIRE(c->families.size() == 3);
  CHECK_EQ(c->families[0].family, std::string("Noto Sans"));
  CHECK_EQ(c->families[1].family, std::string("Noto Sans Plain"));
  CHECK_EQ(c->families[2].family, std::string("Noto Sans SC"));
  CHECK_EQ(c->faces, std::size_t{4});
  const FontFamilyInfo *plain = family(*c, "Noto Sans Plain");
  REQUIRE(plain != nullptr && plain->styles.size() == 2);
  CHECK_EQ(plain->styles[0].style, std::string("Regular"));
  CHECK_EQ(plain->styles[0].postscript, std::string("NotoSansPlain-Regular"));
  CHECK_EQ(plain->styles[0].weight, 400);
  CHECK(ends_with(plain->styles[0].path, "/NotoSansPlain-Test.ttf"));
  CHECK_EQ(plain->styles[0].index, 0);
  CHECK_EQ(plain->styles[1].style, std::string("Demi Bold"));
  CHECK_EQ(plain->styles[1].postscript, std::string("NotoSansPlain-DemiBold"));
  CHECK_EQ(plain->styles[1].weight, 600);
  CHECK_EQ(plain->styles[1].stretch, 100);
  CHECK(!plain->styles[1].italic);
  CHECK(ends_with(plain->styles[1].path, "/NotoSansPlainDemi-Test.ttf"));
  CHECK(c->ms >= 0.0);

  const std::shared_ptr<const FontCatalog> again = reg.catalog(false, cached);
  CHECK(cached);
  CHECK(again.get() == c.get());
  const std::shared_ptr<const FontCatalog> fresh = reg.catalog(true, cached);
  CHECK(!cached);
  CHECK(fresh.get() != c.get());
  CHECK_EQ(fresh->faces, c->faces);
  reg.set_dir(fonts() + "/missing");
  const std::shared_ptr<const FontCatalog> empty = reg.catalog(false, cached);
  CHECK(!cached);
  CHECK(empty->families.empty());
}

TEST(font_catalog_groups_by_family_case_insensitively_and_drops_hidden_and_repeated_faces) {
  std::vector<text::ListedFace> faces;
  auto add = [&](const char *family, const char *style, const char *ps, int weight, bool italic, int stretch) {
    text::ListedFace f;
    f.family = family;
    f.info.style = style;
    f.info.postscript = ps;
    f.info.weight = weight;
    f.info.italic = italic;
    f.info.stretch = stretch;
    faces.push_back(f);
  };
  add("Zeta", "Bold", "Zeta-Bold", 700, false, 100);
  add("zeta", "Regular", "Zeta-Regular", 400, false, 100);
  add("Zeta", "Condensed", "Zeta-Condensed", 400, false, 75);
  add("Zeta", "Italic", "Zeta-Italic", 400, true, 100);
  add("Zeta", "Regular", "Zeta-Regular", 400, false, 100);
  add(".Hidden", "Regular", "Hidden", 400, false, 100);
  add("alpha", "Light", "Alpha-Light", 300, false, 100);
  add("Alpha", "", "Alpha-Nameless", 400, false, 100);
  const FontCatalog c = text::group_fonts(faces);
  REQUIRE(c.families.size() == 2);
  CHECK_EQ(c.families[0].family, std::string("alpha"));
  CHECK_EQ(c.families[1].family, std::string("Zeta"));
  std::string order;
  for (const FontStyleInfo &s : c.families[1].styles) {
    order += s.style + ",";
  }
  CHECK_EQ(order, std::string("Regular,Italic,Bold,Condensed,"));
  CHECK_EQ(c.faces, std::size_t{5});
  CHECK_EQ(text::css_weight(-0.8), 100);
  CHECK_EQ(text::css_weight(0.0), 400);
  CHECK_EQ(text::css_weight(0.3), 600);
  CHECK_EQ(text::css_weight(0.62), 900);
  CHECK_EQ(text::stretch_of_width_class(3), 75);
  CHECK_EQ(text::stretch_of_width_class(0), 100);
}

TEST(font_registry_resolves_named_styles_and_falls_back_to_traits) {
  text::FaceRegistry reg;
  reg.set_dir(fonts());
  const text::Face &demi = reg.face(reg.primary("Noto Sans Plain", "Demi Bold", true, false));
  CHECK(ends_with(demi.file.path, "/NotoSansPlainDemi-Test.ttf"));
  CHECK(!demi.file.synthetic_bold);
  const text::Face &cased = reg.face(reg.primary("noto sans plain", "demi bold", true, false));
  CHECK(ends_with(cased.file.path, "/NotoSansPlainDemi-Test.ttf"));
  const text::Face &black = reg.face(reg.primary("Noto Sans Plain", "Black", true, false));
  CHECK(ends_with(black.file.path, "/NotoSansPlain-Test.ttf"));
  CHECK(black.file.synthetic_bold);
  const text::Face &regular = reg.face(reg.primary("Noto Sans Plain", "", false, false));
  CHECK(ends_with(regular.file.path, "/NotoSansPlain-Test.ttf"));

  FontName from;
  REQUIRE(reg.postscript("NotoSansPlain-DemiBold", from));
  CHECK_EQ(from.family, std::string("Noto Sans Plain"));
  CHECK_EQ(from.style, std::string("Demi Bold"));
  CHECK_EQ(font_name_string(from), std::string("\"Noto Sans Plain\" Demi Bold"));
  FontName plain;
  REQUIRE(reg.postscript("NotoSansPlain-Regular", plain));
  CHECK(plain.style.empty());
  CHECK_EQ(font_name_string(plain), std::string("\"Noto Sans Plain\""));
  CHECK_EQ(reg.postscript_name({"Noto Sans Plain", true, false, "Demi Bold"}), std::string("NotoSansPlain-DemiBold"));
  CHECK_EQ(reg.postscript_name({"Noto Sans Plain", false, false, {}}), std::string("NotoSansPlain-Regular"));
  CHECK_EQ(reg.postscript_name({"Noto Sans Plain", true, false, "Black"}), std::string());
}
