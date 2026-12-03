/**
 * @file
 *
 * The content language (`lang`, `xml:lang`) of a span, as the paragraph layout takes it. The layout classes the colon and dot marks of CJK text by it under `text-spacing-trim` (CSS Text 4,
 * the table of text spacing trim character classes: the ideographic comma and full stop and the fullwidth comma are closing marks in Simplified Chinese, Japanese and Korean and
 * middle dots in Traditional Chinese, and the fullwidth colon and semicolon are closing in Simplified Chinese and middle dots in the other three), and where no language is given reads
 * the Simplified Chinese column. Two marks of the same class beside each other collapse only when the first is a closing mark, so the position of the second of two marks says
 * which class the first was in.
 *
 * The font is `Vector Test CJK` of tests/data/lang-fonts: the ideograph U+65E5, the full stop U+3002, the fullwidth colon U+FF1A and the corner brackets, each a box a whole em
 * wide, so that at the size 100 of these tests a mark that collapses gives up 50. Each case reads where the second of two marks is: 100 where the pair does not collapse and
 * 50 where it does. (The OpenType language system, which the shaper reads, is held by LowerTextLanguage in test_lower_text.cpp, with a face that has `locl`.)
 */

#include <string>
#include <vector>

#include <ghoti.io/shape-scene/glyph.h>
#include <ghoti.io/shape-scene/glyph_provider.h>

#include "../lower_helpers.h"

using namespace gvec_test;

namespace {

struct Fonts {
  GFNT_FontSet * set = nullptr;
  GVEC_Fonts * fonts = nullptr;
  Fonts() {
    const char * dirs[] = {"tests/data/lang-fonts"};
    EXPECT_EQ(gfnt_fontset_scan(dirs, 1, nullptr, 0, nullptr, &set, nullptr), GFNT_OK);
    EXPECT_EQ(gvec_fonts_new(set, nullptr, &fonts), GVEC_OK);
  }
  ~Fonts() {
    gvec_fonts_free(fonts);
    gfnt_fontset_free(set);
  }
};

const char * const kDot = "&#x3002;";
const char * const kColon = "&#xFF1A;";

/** How the writing is laid out: along a line, in a column, or wrapped into a line wider than the text. */
enum class Way { Plain, Vertical, Wrapped };

const Way kWays[] = {Way::Plain, Way::Vertical, Way::Wrapped};

const char * Name(Way way) { return way == Way::Plain ? "plain" : way == Way::Vertical ? "vertical" : "wrapped"; }

/**
 * The distance along the line from the first glyph of `content` to the second, in a text of the font size 100 whose element has `text_attrs` and whose root has `root_attrs`. The text
 * is `text-autospace: no-autospace`, so that a mark beside an ideograph or a letter is not moved for that.
 */
double Second(Fonts & f, Way way, const std::string & root_attrs, const std::string & text_attrs, const std::string & content) {
  std::string attrs = "x=\"0\" y=\"100\" " + text_attrs;
  std::string style = "text-autospace: no-autospace";
  if (way == Way::Vertical) {
    attrs = "x=\"300\" y=\"0\" writing-mode=\"vertical-rl\" " + text_attrs;
  }
  else if (way == Way::Wrapped) {
    style += "; inline-size: 2000px";
  }
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  Lowered l;
  LowerSvg(Svg("width=\"4000\" height=\"4000\" font-size=\"100\" font-family=\"Vector Test CJK\" " + root_attrs, "<text " + attrs + " style=\"" + style + "\">" + content + "</text>"), l, 0,
      0, &options);
  std::vector<double> along;
  for (size_t i = 0; i < l.Items(); i++) {
    GSHSCENE_Glyph_Run run;
    if (gshscene_resource_glyph_run(l.Item(i).resource, &run) != GSHSCENE_OK) {
      continue;
    }
    for (size_t g = 0; g < run.glyph_count; g++) {
      along.push_back(way == Way::Vertical ? run.glyphs[g].y : run.glyphs[g].x);
    }
  }
  EXPECT_EQ(along.size(), (size_t) 2) << Name(way) << " " << content;
  return along.size() == 2 ? along[1] - along[0] : -1;
}

/** Two marks, the first of which gives up half an em if it is a closing mark, and then the pair collapses. */
double Pair(Fonts & f, Way way, const std::string & lang_attrs, const char * mark) {
  return Second(f, way, "", lang_attrs, std::string(mark) + mark);
}

const double kCollapsed = 50, kApart = 100;

}  // namespace

TEST(LowerTextContentLanguage, TheMarksAreClassedByTheLanguageOfTheText) {
  Fonts f;
  struct Row {
    const char * lang;
    double dot;    // two full stops
    double colon;  // two colons
  };
  const Row rows[] = {
      {nullptr, kCollapsed, kCollapsed},      // no language: Simplified Chinese's column
      {"", kCollapsed, kCollapsed},           // an empty tag says there is none
      {"en", kCollapsed, kCollapsed},         // a language the layout has no rule for
      {"zh", kCollapsed, kCollapsed},
      {"zh-CN", kCollapsed, kCollapsed},
      {"zh-SG", kCollapsed, kCollapsed},
      {"zh-Hans", kCollapsed, kCollapsed},
      {"zh-Hans-TW", kCollapsed, kCollapsed},  // the script says more than the region
      {"zh-Hant", kApart, kApart},
      {"ZH-hANT", kApart, kApart},             // the tag is read without regard to case
      {"zh-TW", kApart, kApart},
      {"zh-HK", kApart, kApart},
      {"zh-MO", kApart, kApart},
      {"zh-Hant-CN", kApart, kApart},
      {"zh_TW", kApart, kApart},               // and `_` is read as `-`
      {"zh-Hant-x-private", kApart, kApart},
      {"zh-x-tw", kCollapsed, kCollapsed},     // after a singleton nothing is a script or a region
      {"ja", kCollapsed, kApart},
      {"ja-JP", kCollapsed, kApart},
      {"ko", kCollapsed, kApart},
      {"ko-KR", kCollapsed, kApart},
      {"kok", kCollapsed, kCollapsed},         // Konkani: it begins with the letters of Korean
      {"jam", kCollapsed, kCollapsed},         // Jamaican Creole, likewise
      {"zhx", kCollapsed, kCollapsed},         // no language of ours either
  };
  for (const Way way : kWays) {
    for (const Row & row : rows) {
      const std::string attrs = row.lang ? std::string("lang=\"") + row.lang + "\"" : "";
      SCOPED_TRACE(std::string(Name(way)) + " lang=" + (row.lang ? row.lang : "(none)"));
      EXPECT_NEAR(Pair(f, way, attrs, kDot), row.dot, 1e-6) << "two full stops";
      EXPECT_NEAR(Pair(f, way, attrs, kColon), row.colon, 1e-6) << "two colons";
    }
  }
}

TEST(LowerTextContentLanguage, TheLanguageIsInheritedAnElementsOwnReplacesItAndXmlLangIsRead) {
  Fonts f;
  for (const Way way : kWays) {
    SCOPED_TRACE(Name(way));
    // on the root, inherited by the text
    EXPECT_NEAR(Second(f, way, "lang=\"zh-Hant\"", "", std::string(kDot) + kDot), kApart, 1e-6);
    // the text's own replaces the root's, in either direction
    EXPECT_NEAR(Second(f, way, "lang=\"zh-Hant\"", "lang=\"zh-Hans\"", std::string(kDot) + kDot), kCollapsed, 1e-6);
    EXPECT_NEAR(Second(f, way, "lang=\"zh-Hans\"", "lang=\"zh-Hant\"", std::string(kDot) + kDot), kApart, 1e-6);
    // `xml:lang`, which is read before `lang` of the same element
    EXPECT_NEAR(Second(f, way, "xmlns:xml=\"http://www.w3.org/XML/1998/namespace\"", "xml:lang=\"zh-Hant\"", std::string(kDot) + kDot), kApart, 1e-6);
    EXPECT_NEAR(Second(f, way, "", "xml:lang=\"zh-Hant\" lang=\"zh-Hans\"", std::string(kDot) + kDot), kApart, 1e-6);
    // an empty one says there is none, whatever an element outside it says
    EXPECT_NEAR(Second(f, way, "lang=\"zh-Hant\"", "lang=\"\"", std::string(kDot) + kDot), kCollapsed, 1e-6);
  }
}

TEST(LowerTextContentLanguage, EachSpanHasTheLanguageOfItsOwnElement) {
  Fonts f;
  for (const Way way : kWays) {
    SCOPED_TRACE(Name(way));
    // the class of a mark is that of its own span: a colon that is a middle dot (Japanese) does not collapse with the mark after it, and a closing one (Chinese) does
    EXPECT_NEAR(Second(f, way, "", "", std::string("<tspan lang=\"ja\">") + kColon + "</tspan><tspan lang=\"ja\">" + kColon + "</tspan>"), kApart, 1e-6);
    EXPECT_NEAR(Second(f, way, "", "", std::string("<tspan lang=\"zh-CN\">") + kColon + "</tspan><tspan lang=\"ja\">" + kColon + "</tspan>"), kCollapsed, 1e-6)
        << "a closing mark before a middle dot collapses";
    EXPECT_NEAR(Second(f, way, "", "", std::string("<tspan lang=\"ja\">") + kColon + "</tspan><tspan lang=\"zh-CN\">" + kColon + "</tspan>"), kApart, 1e-6)
        << "a middle dot before a closing mark does not";
    // a span with no language of its own has the text's
    EXPECT_NEAR(Second(f, way, "", "lang=\"ja\"", std::string(kColon) + "<tspan>" + kColon + "</tspan>"), kApart, 1e-6);
    EXPECT_NEAR(Second(f, way, "", "lang=\"zh-Hant\"", std::string("<tspan lang=\"zh-Hans\">") + kDot + "</tspan>" + kDot), kCollapsed, 1e-6);
    // and a span's own replaces the text's
    EXPECT_NEAR(Second(f, way, "", "lang=\"zh-Hans\"", std::string("<tspan lang=\"zh-Hant\">") + kDot + "</tspan>" + kDot), kApart, 1e-6);
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
