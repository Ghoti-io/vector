/**
 * @file
 *
 * Text: the character data of a `text` element as glyph runs of the waist, with the fonts the caller gives. The tests use two faces of a
 * font the generator writes (tests/data/fonts: every glyph a box, 600 units wide, 700 in the bold face, a space 300) so that the
 * layout is arithmetic: a font size of 100 makes the advance 60 (70 bold), a space 30.
 */

#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-scene/glyph.h>
#include <ghoti.io/shape-scene/glyph_provider.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "../lower_helpers.h"

using namespace gvec_test;

namespace {

/** The font set of tests/data/fonts, with `sans-serif` and `serif` for the family of the test font. */
struct Fonts {
  GFNT_FontSet * set = nullptr;
  GVEC_Fonts * fonts = nullptr;
  Fonts() {
    const char * dirs[] = {"tests/data/fonts"};
    static const GFNT_FontAlias aliases[] = {{"sans-serif", "Vector Test"}, {"serif", "Vector Test"}};
    EXPECT_EQ(gfnt_fontset_scan(dirs, 1, aliases, 2, nullptr, &set, nullptr), GFNT_OK);
    EXPECT_EQ(gvec_fonts_new(set, nullptr, &fonts), GVEC_OK);
  }
  ~Fonts() {
    gvec_fonts_free(fonts);
    gfnt_fontset_free(set);
  }
};

bool LowerText(Fonts & f, const std::string & attributes, const std::string & content, Lowered & l, const std::string & root = "", const std::string & style = "") {
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\" font-family=\"sans-serif\" " + root,
               (style.empty() ? "" : "<style>" + style + "</style>") + "<text " + attributes + ">" + content + "</text>"),
      l, 0, 0, &options);
  return l.Items() >= 1 && l.Item(0).kind == GSHSCENE_ITEM_FILL;
}

bool ReadRun(const Lowered & l, size_t index, GSHSCENE_Glyph_Run & out) {
  return l.Items() > index && gshscene_resource_glyph_run(l.Item(index).resource, &out) == GSHSCENE_OK;
}

}  // namespace

TEST(LowerText, ATextShadowIsAFilterThatDrawsTheBlurredOffsetGlyphsUnderTheText) {
  Fonts f;
  auto filter_of = [](const Lowered & l, GSHSCENE_Filter * out) {
    for (size_t i = 0; i < l.Items(); i++) {
      if (l.Item(i).kind == GSHSCENE_ITEM_GROUP_PUSH && l.Item(i).group.filter) {
        return gshscene_resource_filter(l.Item(i).group.filter, out) == GSHSCENE_OK;
      }
    }
    return false;
  };
  Lowered one;
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\" style=\"text-shadow: 3px 4px 2px red\"", "AB", one) || one.Items() >= 1);
  GSHSCENE_Filter filter;
  ASSERT_TRUE(filter_of(one, &filter));
  ASSERT_EQ(filter.primitive_count, (size_t) 5) << "blur, offset, flood, composite, merge";
  EXPECT_EQ(filter.primitives[0].kind, (uint32_t) GSHSCENE_FILTER_GAUSSIAN_BLUR);
  EXPECT_EQ(filter.primitives[0].inputs[0].kind, (uint32_t) GSHSCENE_FILTER_INPUT_SOURCE_ALPHA) << "the shadow is of the glyphs' alpha";
  EXPECT_NEAR(filter.primitives[0].sx, 1.0, 1e-9) << "the deviation is half the blur radius";
  EXPECT_EQ(filter.primitives[1].kind, (uint32_t) GSHSCENE_FILTER_OFFSET);
  EXPECT_NEAR(filter.primitives[1].dx, 3.0, 1e-9);
  EXPECT_NEAR(filter.primitives[1].dy, 4.0, 1e-9);
  EXPECT_EQ(filter.primitives[2].kind, (uint32_t) GSHSCENE_FILTER_FLOOD);
  EXPECT_NEAR(filter.primitives[2].color.rgba[0], 1.0, 1e-6);
  EXPECT_NEAR(filter.primitives[2].color.rgba[1], 0.0, 1e-6);
  EXPECT_EQ(filter.primitives[3].kind, (uint32_t) GSHSCENE_FILTER_COMPOSITE);
  EXPECT_EQ(filter.primitives[3].mode, (uint32_t) GSHSCENE_FILTER_COMPOSITE_IN);
  EXPECT_EQ(filter.primitives[4].kind, (uint32_t) GSHSCENE_FILTER_MERGE);
  ASSERT_EQ(filter.primitives[4].input_count, (size_t) 2);
  EXPECT_EQ(filter.primitives[4].inputs[0].kind, (uint32_t) GSHSCENE_FILTER_INPUT_RESULT);
  EXPECT_EQ(filter.primitives[4].inputs[1].kind, (uint32_t) GSHSCENE_FILTER_INPUT_SOURCE_GRAPHIC) << "the text is over its shadow";
  // several shadows: the first is the top one, so it is merged last, over the others; the offsets are in the list's units (a viewBox that doubles them)
  Lowered two;
  LowerText(f, "x=\"10\" y=\"50\" style=\"text-shadow: 1px 1px red, 2px 2px 0 blue\"", "AB", two, "viewBox=\"0 0 200 100\"");
  ASSERT_TRUE(filter_of(two, &filter));
  ASSERT_EQ(filter.primitive_count, (size_t) 9);
  EXPECT_NEAR(filter.primitives[1].dx, 2.0, 1e-9) << "1px under a viewBox of half the size";
  EXPECT_NEAR(filter.primitives[5].dx, 4.0, 1e-9);
  ASSERT_EQ(filter.primitives[8].input_count, (size_t) 3);
  EXPECT_EQ(filter.primitives[8].inputs[0].index, 7u) << "the last shadow (blue) first, at the bottom";
  EXPECT_EQ(filter.primitives[8].inputs[1].index, 3u);
  // none, and a span of its own
  Lowered none;
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\" style=\"text-shadow: none\"", "AB", none));
  EXPECT_FALSE(filter_of(none, &filter));
  Lowered span;
  LowerText(f, "x=\"10\" y=\"50\"", "A<tspan style=\"text-shadow: 2px 2px green\">B</tspan>", span);
  EXPECT_TRUE(filter_of(span, &filter)) << "a span's own shadow";
}

TEST(LowerText, AnUprightFaceAskedForInItalicOrObliqueIsLeanedAboutItsBaseline) {
  Fonts f;
  const double tan14 = std::tan(14.0 * 3.14159265358979323846 / 180.0), tan20 = std::tan(20.0 * 3.14159265358979323846 / 180.0);
  struct Case {
    const char * attributes;
    double lean; ///< x' = x - lean * (y - baseline); 0 for none
  };
  const Case cases[] = {
      {"x=\"10\" y=\"50\" font-family=\"Vector Test\" font-style=\"italic\"", tan14},
      {"x=\"10\" y=\"50\" font-family=\"Vector Test\" font-style=\"oblique\"", tan14},
      {"x=\"10\" y=\"50\" font-family=\"Vector Test\" font-style=\"oblique 20deg\"", tan20},
      {"x=\"10\" y=\"50\" font-family=\"Vector Test\"", 0},
      {"x=\"10\" y=\"50\" font-family=\"Vector Test\" font-style=\"italic\" style=\"font-synthesis-style: none\"", 0},
      {"x=\"10\" y=\"50\" font-family=\"Vector Test\" font-style=\"italic\" style=\"font-synthesis-style: oblique-only\"", 0},
      {"x=\"10\" y=\"50\" font-family=\"Vector Test\" font-style=\"oblique 20deg\" style=\"font-synthesis-style: oblique-only\"", tan20},
      {"x=\"10\" y=\"50\" font-family=\"Vector Test Variable\" font-style=\"italic\"", 0},  // the face has an ital axis: it leans itself
  };
  for (const Case & c : cases) {
    Lowered l;
    ASSERT_TRUE(LowerText(f, c.attributes, "AB", l)) << c.attributes;
    const GSHGEOM_Map & m = l.Item(0).map;
    EXPECT_NEAR(m.m[0][1], -c.lean, 1e-9) << c.attributes;
    EXPECT_NEAR(m.m[0][1] * 50.0 + m.t[0], 0.0, 1e-9) << c.attributes << ": the baseline stays where it is";
    EXPECT_EQ(m.m[0][0], 1.0) << c.attributes;
    EXPECT_EQ(m.m[1][1], 1.0) << c.attributes;
  }
}

TEST(LowerText, ACharacterIsAGlyphOfTheFaceThatMapsItAtTheFontSize) {
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\"", "AB A", l));
  ASSERT_EQ(l.Items(), (size_t) 1);
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(ReadRun(l, 0, run));
  EXPECT_EQ(run.source, GSHSCENE_GLYPHS_FROM_FONT);
  EXPECT_EQ(run.size, 100.0);
  EXPECT_EQ(run.hint_mode, (uint32_t) GSHSCENE_HINT_NONE);
  ASSERT_EQ(run.glyph_count, (size_t) 4);
  EXPECT_EQ(run.glyphs[0].x, 10.0);    // the glyphs carry their positions in the element's space
  EXPECT_EQ(run.glyphs[1].x, 70.0);
  EXPECT_EQ(run.glyphs[2].x, 130.0);   // the space is 30 wide
  EXPECT_EQ(run.glyphs[3].x, 160.0);
  EXPECT_EQ(run.glyphs[0].y, 50.0);
  EXPECT_EQ(run.glyphs[0].id, run.glyphs[3].id);
  EXPECT_NE(run.glyphs[0].id, run.glyphs[1].id);
  EXPECT_EQ(l.Item(0).map.t[0], 0.0);
  EXPECT_EQ(l.Item(0).paint.rgba[3], 1.0);
}

TEST(LowerText, APositionListIsIndexedByCodePointsSoACharacterBeyondPlaneZeroTakesOneValue) {
  Fonts f;
  Lowered l;
  // SVG 2 counts the characters of the positioning attributes in Unicode code points: U+1F601 is one, so `A` is the second, whose x is 20
  // (a count of UTF-16 code units would make it the third, 30)
  ASSERT_TRUE(LowerText(f, "x=\"10 20 30\" y=\"50\"", "\xF0\x9F\x98\x81" "A", l));
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(ReadRun(l, 0, run));
  ASSERT_GE(run.glyph_count, (size_t) 1);
  EXPECT_EQ(run.glyphs[run.glyph_count - 1].x, 20.0);
  Lowered rotated;
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"50\" rotate=\"0 0 45\"", "\xF0\x9F\x98\x81" "A", rotated));
  bool turned = false;
  for (size_t i = 0; i < rotated.Items(); i++) {
    turned = turned || rotated.Item(i).map.m[0][1] != 0.0;
  }
  EXPECT_FALSE(turned) << "the angle of the second character is the A's, and it is 0; the 45 is of a third";
  Lowered ys;
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"50 70\"", "\xF0\x9F\x98\x81" "A", ys));
  ASSERT_TRUE(ReadRun(ys, 0, run));
  EXPECT_EQ(run.glyphs[run.glyph_count - 1].y, 70.0);
}

TEST(LowerText, TextAnchorMovesTheLineByItsWholeAdvance) {
  Fonts f;
  Lowered start, middle, end;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "text-anchor=\"start\"", "AA", start));
  ASSERT_TRUE(ReadRun(start, 0, run));
  EXPECT_EQ(run.glyphs[0].x, 0.0);
  ASSERT_TRUE(LowerText(f, "text-anchor=\"middle\"", "AA", middle));
  ASSERT_TRUE(ReadRun(middle, 0, run));
  EXPECT_EQ(run.glyphs[0].x, -60.0);
  ASSERT_TRUE(LowerText(f, "text-anchor=\"end\"", "AA", end));
  ASSERT_TRUE(ReadRun(end, 0, run));
  EXPECT_EQ(run.glyphs[0].x, -120.0);
}

TEST(LowerText, ALineBreakInTheTextIsASpaceExceptBetweenWideCharactersOrBesideAZeroWidthSpace) {
  // CSS Text 3, 4.1.3, which SVG 2's white-space takes (SVG 1.1 removed every newline). Both browsers make "the\nwords" two words; Firefox removes the
  // break between two ideographs and beside a zero width space, and Chromium makes those spaces too (probed 2026-11-28; Text 4 leaves the rule to the UA).
  Fonts f;
  auto glyphs = [&](const std::string & body) {
    Lowered l;
    GSHSCENE_Glyph_Run run;
    EXPECT_TRUE(LowerText(f, "", body, l)) << body;
    size_t n = 0;
    for (size_t i = 0; i < l.Items(); i++) {
      if (ReadRun(l, i, run)) {
        n += run.glyph_count;
      }
    }
    return n;
  };
  EXPECT_EQ(glyphs("A\nB"), (size_t) 3);
  EXPECT_EQ(glyphs("A \n  B"), (size_t) 3);
  EXPECT_EQ(glyphs("A\n\nB"), (size_t) 3) << "two breaks in a row are one";
  EXPECT_EQ(glyphs("\u4EBA\n\u4EBA"), (size_t) 2) << "between ideographs: removed";
  EXPECT_EQ(glyphs("\u4EBA \n \u4EBA"), (size_t) 2) << "with the spaces about it";
  EXPECT_EQ(glyphs("\u4EBA\nA"), (size_t) 3) << "an ideograph and a Latin letter: a space";
  EXPECT_EQ(glyphs("A\u200B\nB"), (size_t) 3) << "after a zero width space: removed (A, the zero width space, B)";
  EXPECT_EQ(glyphs("A\n\u200BB"), (size_t) 3) << "before one too";
  EXPECT_EQ(glyphs("\u2E80\n\u4EBA"), (size_t) 2) << "the space-discarding set: a radical beside an ideograph";
  EXPECT_EQ(glyphs("\uD55C\n\uAE00"), (size_t) 3) << "Hangul keeps its space";
  EXPECT_EQ(glyphs("\u201C\n\u4EBA"), (size_t) 3) << "ambiguous punctuation, no content language";
  EXPECT_EQ(glyphs("<tspan xml:lang=\"ja\">\u201C\n\u4EBA</tspan>"), (size_t) 2) << "the same in Japanese";
  EXPECT_EQ(glyphs("\u4EBA\u00AD\n\u4EBA"), glyphs("\u4EBA\u00AD\u4EBA")) << "a soft hyphen is passed over";
  EXPECT_EQ(glyphs("\u4EBA\n<tspan>\u4EBA</tspan>"), (size_t) 2) << "the next character is in another element";
  EXPECT_EQ(glyphs("<tspan>\u4EBA\n</tspan>\u4EBA"), (size_t) 2) << "the break ends its element";
  EXPECT_EQ(glyphs("<tspan>\u4EBA </tspan><tspan>\n</tspan><tspan> \u4EBA</tspan>"), (size_t) 2) << "a run of white space over three";
  EXPECT_EQ(glyphs("<tspan>A\n</tspan>\u4EBA"), (size_t) 3) << "a Latin letter before keeps it";
  EXPECT_EQ(glyphs("\u4EBA<tspan xml:space=\"preserve\"> </tspan>\n\u4EBA"), (size_t) 3) << "a preserved space stays";
  /* The lists of an element that follows a removed break are of its own characters. */
  Lowered moved;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "y=\"50\"", "\u4EBA\n<tspan dy=\"7\">\u4EBA</tspan>", moved));
  std::vector<double> ys;
  for (size_t i = 0; i < moved.Items(); i++) {
    if (ReadRun(moved, i, run)) {
      for (size_t g = 0; g < run.glyph_count; g++) {
        ys.push_back(run.glyphs[g].y);
      }
    }
  }
  ASSERT_EQ(ys.size(), (size_t) 2);
  EXPECT_EQ(ys[1] - ys[0], 7.0);
}

TEST(LowerText, WhiteSpaceIsCollapsedUnlessItIsPreserved) {
  Fonts f;
  Lowered collapsed, preserved;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "", "  A \n\t  B  ", collapsed));
  ASSERT_TRUE(ReadRun(collapsed, 0, run));
  EXPECT_EQ(run.glyph_count, (size_t) 3);  // "A B": the ends are stripped, and the newline and the white space about it are one space
  ASSERT_TRUE(LowerText(f, "xml:space=\"preserve\"", " A  B ", preserved, "xmlns:xml=\"http://www.w3.org/XML/1998/namespace\""));
  ASSERT_TRUE(ReadRun(preserved, 0, run));
  EXPECT_EQ(run.glyph_count, (size_t) 6);
  /* The property says the same as the attribute. */
  Lowered by_style, by_sheet;
  ASSERT_TRUE(LowerText(f, "style=\"white-space: pre\"", " A  B ", by_style));
  ASSERT_TRUE(ReadRun(by_style, 0, run));
  EXPECT_EQ(run.glyph_count, (size_t) 6);
  ASSERT_TRUE(LowerText(f, "style=\"white-space-collapse: preserve-spaces\"", " A  B ", by_sheet));
  ASSERT_TRUE(ReadRun(by_sheet, 0, run));
  EXPECT_EQ(run.glyph_count, (size_t) 6);
}

TEST(LowerText, TheWeightPicksTheFaceAndSoTheAdvance) {
  Fonts f;
  Lowered regular, bold;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "font-weight=\"400\"", "AA", regular));
  ASSERT_TRUE(ReadRun(regular, 0, run));
  EXPECT_EQ(run.glyphs[1].x, 60.0);
  ASSERT_TRUE(LowerText(f, "font-weight=\"bold\"", "AA", bold));
  ASSERT_TRUE(ReadRun(bold, 0, run));
  EXPECT_EQ(run.glyphs[1].x, 70.0);
  EXPECT_NE(gshscene_resource_hash(regular.Item(0).resource), gshscene_resource_hash(bold.Item(0).resource));
}

TEST(LowerText, ANameInTheFamilyListThatTheFontsDoNotHaveIsSkipped) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "font-family=\"Nothing, 'Vector Test'\"", "AA", l));
  ASSERT_TRUE(ReadRun(l, 0, run));
  EXPECT_EQ(run.glyphs[1].x, 60.0);
}

TEST(LowerText, TheFontSizeIsTheSizeOfTheRun) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "font-size=\"50\"", "AA", l));
  ASSERT_TRUE(ReadRun(l, 0, run));
  EXPECT_EQ(run.size, 50.0);
  EXPECT_EQ(run.glyphs[1].x, 30.0);
}

TEST(LowerText, TheFillIsThePaintOfTheItemAndNoneDrawsNothing) {
  Fonts f;
  Lowered green, none;
  ASSERT_TRUE(LowerText(f, "fill=\"green\"", "A", green));
  EXPECT_GT(green.Item(0).paint.rgba[1], 0.4);
  LowerText(f, "fill=\"none\"", "A", none);
  EXPECT_EQ(none.Items(), (size_t) 0);
  EXPECT_EQ(none.Refusals(), (size_t) 0);
}

TEST(LowerText, WithoutFontsTheElementIsRefusedWhole) {
  Lowered l;
  LowerSvg(Svg("width=\"20\" height=\"20\"", "<text>A</text>"), l);
  EXPECT_EQ(l.Items(), (size_t) 0);
  EXPECT_NE(l.Refusal(GVEC_LOWER_TEXT), nullptr);
}

TEST(LowerText, AStrokeIsAnItemOfTheRunAndPaintOrderSaysWhichComesFirst) {
  Fonts f;
  Lowered l, stroke_first;
  ASSERT_TRUE(LowerText(f, "fill=\"green\" stroke=\"red\" stroke-width=\"3\"", "A", l));
  ASSERT_EQ(l.Items(), (size_t) 2);
  EXPECT_EQ(l.Item(0).kind, GSHSCENE_ITEM_FILL);
  EXPECT_EQ(l.Item(1).kind, GSHSCENE_ITEM_STROKE);
  EXPECT_EQ(l.Item(0).resource, l.Item(1).resource);  // one run, filled and stroked
  LowerText(f, "fill=\"green\" stroke=\"red\" paint-order=\"stroke\"", "A", stroke_first);
  ASSERT_EQ(stroke_first.Items(), (size_t) 2);
  EXPECT_EQ(stroke_first.Item(0).kind, GSHSCENE_ITEM_STROKE);
  EXPECT_EQ(stroke_first.Item(1).kind, GSHSCENE_ITEM_FILL);
}

TEST(LowerText, AGradientIsPlacedInTheBoxOfTheWholeText) {
  Fonts f;
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  Lowered l;
  LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\" font-family=\"sans-serif\"",
               "<linearGradient id=\"g\"><stop offset=\"0\" stop-color=\"red\"/><stop offset=\"1\" stop-color=\"blue\"/></linearGradient>"
               "<text x=\"10\" y=\"100\" fill=\"url(#g)\">AA</text>"),
      l, 0, 0, &options);
  ASSERT_EQ(l.Items(), (size_t) 1);
  EXPECT_EQ(l.Item(0).paint.kind, GSHSCENE_PAINT_GRADIENT);
  EXPECT_EQ(l.Refusals(), (size_t) 0);
}

TEST(LowerText, TheOpacityOfASpanIsAGroupAroundItsRuns) {
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerText(f, "", "A<tspan opacity=\"0.5\">B</tspan>", l));
  ASSERT_EQ(l.Items(), (size_t) 4);
  EXPECT_EQ(l.Item(0).kind, GSHSCENE_ITEM_FILL);
  EXPECT_EQ(l.Item(1).kind, GSHSCENE_ITEM_GROUP_PUSH);
  EXPECT_EQ(l.Item(1).group.opacity, 0.5);
  EXPECT_EQ(l.Item(2).kind, GSHSCENE_ITEM_FILL);
}

// An element's opacity applies to it with all it holds, at once: a span inside the span is in its group and may be a group itself.
TEST(LowerText, TheOpacityOfASpanHoldsTheSpansInsideIt) {
  Fonts f;
  Lowered l;
  LowerText(f, "", "<tspan opacity=\"0.5\">A<tspan fill=\"red\">B</tspan><tspan opacity=\"0.25\">C</tspan></tspan>", l);
  ASSERT_EQ(l.Items(), (size_t) 7);
  EXPECT_EQ(l.Item(0).kind, GSHSCENE_ITEM_GROUP_PUSH);
  EXPECT_EQ(l.Item(0).group.opacity, 0.5);
  EXPECT_EQ(l.Item(1).kind, GSHSCENE_ITEM_FILL);
  EXPECT_EQ(l.Item(2).kind, GSHSCENE_ITEM_FILL);
  EXPECT_EQ(l.Item(3).kind, GSHSCENE_ITEM_GROUP_PUSH);
  EXPECT_EQ(l.Item(3).group.opacity, 0.25);
  EXPECT_EQ(l.Item(4).kind, GSHSCENE_ITEM_FILL);
  Lowered line;
  LowerText(f, "", "<tspan opacity=\"0.5\" text-decoration=\"underline\">A</tspan>", line);
  ASSERT_EQ(line.Items(), (size_t) 4);
  EXPECT_EQ(line.Item(0).kind, GSHSCENE_ITEM_GROUP_PUSH);
}

TEST(LowerText, OptimizeSpeedAsksForNoAntialiasing) {
  Fonts f;
  Lowered crisp, plain;
  ASSERT_TRUE(LowerText(f, "text-rendering=\"optimizeSpeed\"", "A", crisp));
  EXPECT_EQ(crisp.Item(0).antialias, (uint32_t) GSHSCENE_ANTIALIAS_NONE);
  ASSERT_TRUE(LowerText(f, "text-rendering=\"geometricPrecision\"", "A", plain));
  EXPECT_EQ(plain.Item(0).antialias, (uint32_t) GSHSCENE_ANTIALIAS_AREA);
}

TEST(LowerText, ASpanWithAnotherStyleIsItsOwnRunAndTheLineContinuesAcrossIt) {
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"50\"", "A<tspan fill=\"green\" font-weight=\"bold\">BB</tspan>A", l));
  ASSERT_EQ(l.Items(), (size_t) 3);
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(ReadRun(l, 0, run));
  EXPECT_EQ(run.glyph_count, (size_t) 1);
  ASSERT_TRUE(ReadRun(l, 1, run));
  EXPECT_EQ(run.glyph_count, (size_t) 2);
  EXPECT_EQ(run.glyphs[0].x, 60.0);    // after the first A
  EXPECT_EQ(run.glyphs[1].x, 130.0);   // the bold advance is 70
  EXPECT_GT(l.Item(1).paint.rgba[1], 0.4);
  EXPECT_EQ(l.Item(0).paint.rgba[1], 0.0);
  ASSERT_TRUE(ReadRun(l, 2, run));
  EXPECT_EQ(run.glyphs[0].x, 200.0);
}

TEST(LowerText, AnAbsoluteXOnASpanStartsAChunkAndTheAnchorIsOfEachChunk) {
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerText(f, "x=\"100\" y=\"20\" text-anchor=\"middle\"", "AA<tspan x=\"300\" y=\"60\">AAAA</tspan>", l));
  ASSERT_EQ(l.Items(), (size_t) 2);
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(ReadRun(l, 0, run));
  EXPECT_EQ(run.glyphs[0].x, 100.0 - 60.0);
  EXPECT_EQ(run.glyphs[0].y, 20.0);
  ASSERT_TRUE(ReadRun(l, 1, run));
  EXPECT_EQ(run.glyphs[0].x, 300.0 - 120.0);
  EXPECT_EQ(run.glyphs[0].y, 60.0);
}

TEST(LowerText, ListsOfPositionsApplyToTheCharactersInOrderAndAnInnerListWins) {
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerText(f, "x=\"10 100 200\" y=\"30\"", "AAAA", l));
  // A chunk begins at each x: three runs' worth of glyphs, the last chunk holding the fourth character after the third.
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(ReadRun(l, 0, run));
  ASSERT_EQ(run.glyph_count, (size_t) 4);
  EXPECT_EQ(run.glyphs[0].x, 10.0);
  EXPECT_EQ(run.glyphs[1].x, 100.0);
  EXPECT_EQ(run.glyphs[2].x, 200.0);
  EXPECT_EQ(run.glyphs[3].x, 260.0);
  Lowered inner;
  ASSERT_TRUE(LowerText(f, "x=\"0 50\"", "A<tspan x=\"400\">AA</tspan>", inner));
  ASSERT_TRUE(ReadRun(inner, 0, run));
  EXPECT_EQ(run.glyphs[0].x, 0.0);
  ASSERT_TRUE(ReadRun(inner, 1, run));
  EXPECT_EQ(run.glyphs[0].x, 400.0);  // the span's list gives the second character x 400, not the text's 50
}

// A mark counts as a character in the lists, and is not parted from its base by the value that is its own.
TEST(LowerText, AMarkIsNotPlacedOrTurnedApartFromItsBase) {
  Fonts f;
  Lowered listed, plain;
  GSHSCENE_Glyph_Run a, b;
  ASSERT_TRUE(LowerText(f, "x=\"10 60 110\" y=\"50 90 50\" rotate=\"0 45 0\"", "A\xCC\x81" "B", listed));
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\"", "A\xCC\x81<tspan x=\"110\">B</tspan>", plain));
  std::vector<double> want, got;
  for (size_t i = 0; ReadRun(plain, i, b); i++) {
    for (size_t k = 0; k < b.glyph_count; k++) {
      want.push_back(b.glyphs[k].x);
      want.push_back(b.glyphs[k].y);
    }
  }
  for (size_t i = 0; ReadRun(listed, i, a); i++) {
    EXPECT_EQ(listed.Item(i).map.m[0][1], 0.0);
    for (size_t k = 0; k < a.glyph_count; k++) {
      got.push_back(a.glyphs[k].x);
      got.push_back(a.glyphs[k].y);
    }
  }
  ASSERT_GE(got.size(), (size_t) 4);
  EXPECT_EQ(got, want);
}

TEST(LowerText, ADecorationOfNoWidthIsNotStroked) {
  Fonts f;
  Lowered one, two;
  LowerText(f, "x=\"10\" y=\"50\" fill=\"none\" stroke=\"black\" text-decoration=\"underline\"", "A", one);
  LowerText(f, "x=\"10\" y=\"50\" fill=\"none\" stroke=\"black\" text-decoration=\"underline\"", "A<tspan x=\"90\">\xE2\x80\x8B</tspan>", two);
  auto paths = [](const Lowered & l) {
    size_t n = 0;
    for (size_t i = 0; i < l.Items(); i++) {
      n += l.Item(i).resource && gshscene_resource_path(l.Item(i).resource) ? 1 : 0;
    }
    return n;
  };
  EXPECT_EQ(paths(one), (size_t) 1);
  EXPECT_EQ(paths(two), (size_t) 1);
  // The spacing takes back all the advance of the letter that has the line.
  Lowered wide, none;
  const std::string line = "x=\"10\" y=\"50\" fill=\"none\" stroke=\"black\" letter-spacing=\"";
  LowerText(f, line + "-50\"", "<tspan text-decoration=\"underline\">A</tspan>B", wide);
  LowerText(f, line + "-60\"", "<tspan text-decoration=\"underline\">A</tspan>B", none);
  EXPECT_EQ(paths(wide), (size_t) 1);
  EXPECT_EQ(paths(none), (size_t) 0);
}

TEST(LowerText, DxAndDyMoveThePenForTheCharactersAfterThem) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"40\" dx=\"0 10\" dy=\"0 5\"", "AAA", l));
  ASSERT_TRUE(ReadRun(l, 0, run));
  EXPECT_EQ(run.glyphs[0].x, 0.0);
  EXPECT_EQ(run.glyphs[1].x, 70.0);    // 60 and the 10 of dx
  EXPECT_EQ(run.glyphs[1].y, 45.0);
  EXPECT_EQ(run.glyphs[2].x, 130.0);
  EXPECT_EQ(run.glyphs[2].y, 45.0);    // dy stays
}

TEST(LowerText, WhiteSpaceRunsAcrossSpansAndASpanThatIsNotDisplayedTakesNoRoom) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "", "A <tspan> B</tspan><tspan display=\"none\">XXXX</tspan> A", l));
  uint64_t glyphs = 0;
  for (size_t i = 0; i < l.Items(); i++) {
    if (ReadRun(l, i, run)) {
      glyphs += run.glyph_count;
    }
  }
  EXPECT_EQ(glyphs, (uint64_t) 5);  // "A B A": the white space collapses across the spans, and the span that is not displayed adds nothing
}

TEST(LowerText, AHiddenSpanKeepsItsRoomAndDrawsNothing) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "x=\"0\"", "A<tspan visibility=\"hidden\">BB</tspan>A", l));
  ASSERT_EQ(l.Items(), (size_t) 2);
  ASSERT_TRUE(ReadRun(l, 1, run));
  EXPECT_EQ(run.glyphs[0].x, 180.0);
}

TEST(LowerText, EachGlyphHasItsRotateAndTheLastValueRepeats) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"50\" rotate=\"0 90\"", "AAA", l));
  ASSERT_EQ(l.Items(), (size_t) 3);  // the first glyph, then one run for each rotated glyph
  ASSERT_TRUE(ReadRun(l, 1, run));
  EXPECT_EQ(run.glyph_count, (size_t) 1);
  EXPECT_EQ(run.glyphs[0].x, 60.0);
  // The map turns the glyph a quarter about its own origin (60, 50): the point (60, 50) stays, (61, 50) goes to (60, 51).
  const GSHGEOM_Map & m = l.Item(1).map;
  EXPECT_DOUBLE_EQ(m.m[0][0], 0.0);
  EXPECT_DOUBLE_EQ(m.m[1][0], 1.0);
  EXPECT_DOUBLE_EQ(m.m[0][0] * 60 + m.m[0][1] * 50 + m.t[0], 60.0);
  EXPECT_DOUBLE_EQ(m.m[1][0] * 60 + m.m[1][1] * 50 + m.t[1], 50.0);
  EXPECT_DOUBLE_EQ(l.Item(2).map.m[1][0], 1.0);
}

TEST(LowerText, UnderlineAndLineThroughAreRectanglesAcrossTheGlyphsInTheFacesMetrics) {
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"100\" text-decoration=\"underline line-through\"", "AA", l));
  // The underline under the text, the glyph run, the line-through over it.
  ASSERT_EQ(l.Items(), (size_t) 3);
  GSHGEOM_Bounds under, strike;
  ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(l.Item(0).resource), &under), GSHGEOM_OK);
  EXPECT_DOUBLE_EQ(under.min.x, 10.0);
  EXPECT_DOUBLE_EQ(under.max.x, 130.0);
  EXPECT_LT(under.min.y, under.max.y);
  EXPECT_GT(under.min.y, 100.0);          // below the baseline
  ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(l.Item(2).resource), &strike), GSHGEOM_OK);
  EXPECT_LT(strike.max.y, 100.0);         // above it
}

TEST(LowerText, TheLookOfADecorationIsItsColorStyleThicknessAndOffset) {
  Fonts f;
  auto under = [&](const std::string & style, Lowered & l, GSHGEOM_Bounds & box) {
    EXPECT_TRUE(LowerText(f, "x=\"10\" y=\"100\" fill=\"#00ff00\" style=\"text-decoration: underline; " + style + "\"", "AA", l)) << style;
    ASSERT_GE(l.Items(), (size_t) 2) << style;
    ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(l.Item(0).resource), &box), GSHGEOM_OK) << style;
  };
  Lowered plain, red, thick, pct, offset, doubled, dotted, dashed, wavy;
  GSHGEOM_Bounds b_plain, b_red, b_thick, b_pct, b_offset, b_double, b_dotted, b_dashed, b_wavy;
  under("", plain, b_plain);
  // the color: the line is that color, not the fill of the text
  under("text-decoration-color: #ff0000", red, b_red);
  EXPECT_EQ(plain.Item(0).paint.rgba[1], 1.0) << "the fill of the text";
  EXPECT_EQ(red.Item(0).paint.rgba[0], 1.0);
  EXPECT_EQ(red.Item(0).paint.rgba[1], 0.0);
  EXPECT_EQ(red.Items(), plain.Items());
  // the thickness: a length, and a percentage of the font size (100)
  under("text-decoration-thickness: 7px", thick, b_thick);
  EXPECT_NEAR(b_thick.max.y - b_thick.min.y, 7.0, 1e-6);
  under("text-decoration-thickness: 10%", pct, b_pct);
  EXPECT_NEAR(b_pct.max.y - b_pct.min.y, 10.0, 1e-6);
  EXPECT_NE(b_plain.max.y - b_plain.min.y, 7.0);
  // the offset: from the baseline to the top of the line
  under("text-underline-offset: 20px; text-decoration-thickness: 4px", offset, b_offset);
  EXPECT_NEAR(b_offset.min.y, 120.0, 1e-6);
  // double: two lines, a thickness apart
  under("text-decoration-style: double; text-decoration-thickness: 4px", doubled, b_double);
  EXPECT_EQ(doubled.Items(), plain.Items() + 1) << "two lines where there was one";
  GSHGEOM_Bounds second;
  ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(doubled.Item(1).resource), &second), GSHGEOM_OK);
  EXPECT_NEAR(second.min.y - b_double.max.y, 4.0, 1e-6) << "a gap of the thickness";
  // dotted and dashed: a row of pieces, of the thickness and a gap of it, and of three thicknesses
  under("text-decoration-style: dotted; text-decoration-thickness: 6px", dotted, b_dotted);
  EXPECT_NEAR(b_dotted.max.x - b_dotted.min.x, 6.0, 1e-6);
  EXPECT_GT(dotted.Items(), (size_t) 10) << "120 across, a dot and a gap of 12";
  under("text-decoration-style: dashed; text-decoration-thickness: 6px", dashed, b_dashed);
  EXPECT_NEAR(b_dashed.max.x - b_dashed.min.x, 18.0, 1e-6);
  EXPECT_LT(dashed.Items(), dotted.Items());
  // wavy: one polygon that rises and falls about the line
  under("text-decoration-style: wavy; text-decoration-thickness: 6px", wavy, b_wavy);
  EXPECT_EQ(wavy.Items(), plain.Items());
  EXPECT_GT(b_wavy.max.y - b_wavy.min.y, 12.0) << "a thickness above and below, and a thickness of band";
  EXPECT_NEAR(b_wavy.min.x, 10.0, 1e-6);
  EXPECT_NEAR(b_wavy.max.x, 130.0, 1e-6);
}

TEST(LowerText, ADecorationHasThePaintOfTheElementThatDeclaredItWhetherAnAncestorOrTheTextOrASpan) {
  Fonts f;
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  Lowered own, outside;
  LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\" font-family=\"sans-serif\"",
               "<text x=\"0\" y=\"100\" fill=\"black\">A<tspan fill=\"green\" text-decoration=\"underline\">A</tspan></text>"),
      own, 0, 0, &options);
  ASSERT_EQ(own.Items(), (size_t) 3);   // the span's underline (under the text), then the two glyph runs
  EXPECT_GT(own.Item(0).paint.rgba[1], 0.4);  // the underline is the span's green
  LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\" font-family=\"sans-serif\"",
               "<g fill=\"green\" text-decoration=\"underline\"><text x=\"0\" y=\"100\" fill=\"red\">A</text></g>"),
      outside, 0, 0, &options);
  ASSERT_EQ(outside.Items(), (size_t) 2);
  EXPECT_EQ(outside.Item(0).paint.rgba[0], 0.0);   // the underline is the g's green (SVG 2: the fill of the text where the decoration is declared) ...
  EXPECT_GT(outside.Item(0).paint.rgba[1], 0.4);
  EXPECT_EQ(outside.Item(1).paint.rgba[0], 1.0);   // ... and the glyphs are the text's red
}

TEST(LowerText, LetterSpacingFollowsEveryCharacterAndWordSpacingEverySpace) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "x=\"0\" letter-spacing=\"10\" word-spacing=\"5\"", "A A", l));
  ASSERT_TRUE(ReadRun(l, 0, run));
  EXPECT_EQ(run.glyphs[0].x, 0.0);
  EXPECT_EQ(run.glyphs[1].x, 70.0);    // 60 and the letter-spacing
  EXPECT_EQ(run.glyphs[2].x, 70.0 + 30.0 + 10.0 + 5.0);  // the space's 30, its letter-spacing and its word-spacing
}

TEST(LowerText, ASpanHasItsOwnLetterSpacingAndAPercentageIsOfTheViewport) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "x=\"0\"", "A<tspan letter-spacing=\"20\">A</tspan>A", l));
  ASSERT_EQ(l.Items(), (size_t) 3);
  ASSERT_TRUE(ReadRun(l, 1, run));
  EXPECT_EQ(run.glyphs[0].x, 60.0);
  Lowered p;
  ASSERT_TRUE(LowerText(f, "x=\"0\" letter-spacing=\"5%\"", "AA", p));
  ASSERT_TRUE(ReadRun(p, 0, run));
  EXPECT_EQ(run.glyphs[1].x, 60.0 + 20.0);  // 5% of the 400 wide viewport
}

TEST(LowerText, TextLengthSpreadsTheGlyphsAndSpacingAndGlyphsStretchesThem) {
  Fonts f;
  Lowered spaced, stretched;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "x=\"0\" textLength=\"300\"", "AAA", spaced));
  ASSERT_TRUE(ReadRun(spaced, 0, run));
  EXPECT_EQ(run.glyphs[0].x, 0.0);
  EXPECT_EQ(run.glyphs[1].x, 60.0 + 60.0);  // 180 wide, 300 asked: 120 more over the two gaps
  EXPECT_EQ(run.glyphs[2].x, 240.0);
  ASSERT_TRUE(LowerText(f, "x=\"10\" textLength=\"360\" lengthAdjust=\"spacingAndGlyphs\"", "AAA", stretched));
  ASSERT_TRUE(ReadRun(stretched, 0, run));
  EXPECT_EQ(run.glyphs[1].x, 70.0);   // the glyphs keep their positions; the map stretches the run about the start of the text
  EXPECT_EQ(stretched.Item(0).map.m[0][0], 2.0);
  EXPECT_EQ(stretched.Item(0).map.t[0], -10.0);
}

TEST(LowerText, KerningCanBeSwitchedOffSmallCapsAskForTheFacesOwnAndAnInvalidLengthIsIgnored) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "style=\"font-kerning: none\"", "AA", l));
  ASSERT_TRUE(ReadRun(l, 0, run));
  EXPECT_EQ(run.glyph_count, (size_t) 2);
  Lowered caps, negative;
  ASSERT_TRUE(LowerText(f, "font-variant=\"small-caps\"", "aA", caps));
  EXPECT_EQ(caps.Refusals(), (size_t) 0);
  ASSERT_TRUE(LowerText(f, "textLength=\"-50\"", "AA", negative));
  ASSERT_TRUE(ReadRun(negative, 0, run));
  EXPECT_EQ(run.glyphs[1].x, 60.0);
}

TEST(LowerText, AFaceWithoutSmallCapitalsHasThemSynthesizedUnlessSynthesisIsForbidden) {
  // CSS Fonts 4, 6.5: the test font has no smcp; its OS/2 gives an x-height of 500 and a cap height of 700, so a synthetic small capital is drawn
  // at 500/700 of the size (11703 in 2.14) and is the uppercase letter's glyph.
  Fonts f;
  Lowered caps, plain, forbidden;
  GSHSCENE_Glyph_Run upper, small, lower;
  ASSERT_TRUE(LowerText(f, "x=\"0\" style=\"font-variant-caps: small-caps\"", "Aa", caps));
  ASSERT_EQ(caps.Refusals(), (size_t) 0);
  ASSERT_EQ(caps.Items(), (size_t) 2);  // the full-size capital, then the smaller one: two sizes, two runs
  ASSERT_TRUE(ReadRun(caps, 0, upper));
  ASSERT_TRUE(ReadRun(caps, 1, small));
  EXPECT_DOUBLE_EQ(upper.size, 100.0);
  EXPECT_NEAR(small.size, 100.0 * 11703 / 16384, 1e-9);
  EXPECT_EQ(small.glyphs[0].id, upper.glyphs[0].id) << "the lowercase letter is drawn as its capital";
  EXPECT_DOUBLE_EQ(small.glyphs[0].x, 60.0);
  ASSERT_TRUE(LowerText(f, "x=\"0\"", "a", plain));
  ASSERT_TRUE(ReadRun(plain, 0, lower));
  ASSERT_TRUE(LowerText(f, "x=\"0\" style=\"font-variant-caps: small-caps; font-synthesis-small-caps: none\"", "a", forbidden));
  GSHSCENE_Glyph_Run kept;
  ASSERT_TRUE(ReadRun(forbidden, 0, kept));
  EXPECT_EQ(kept.glyphs[0].id, lower.glyphs[0].id) << "font-synthesis-small-caps: none leaves the lowercase letter";
  EXPECT_DOUBLE_EQ(kept.size, 100.0);
  Lowered shorthand;
  ASSERT_TRUE(LowerText(f, "x=\"0\" style=\"font-variant-caps: small-caps; font-synthesis: weight style\"", "a", shorthand));
  GSHSCENE_Glyph_Run kept2;
  ASSERT_TRUE(ReadRun(shorthand, 0, kept2));
  EXPECT_EQ(kept2.glyphs[0].id, lower.glyphs[0].id) << "the shorthand without small-caps forbids it too";
}

TEST(LowerText, AFaceWithoutSuperscriptsHasTheRunDrawnSmallerAndRaised) {
  // CSS Fonts 4, 6.4: two thirds of the size at 45 CSS pixels and over, 0.82 at 20 and under; up 0.34 em, down 0.20 em, from the baseline.
  Fonts f;
  Lowered sup, sub, small, forbidden;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"100\" style=\"font-variant-position: super\"", "A", sup));
  ASSERT_EQ(sup.Refusals(), (size_t) 0);
  ASSERT_TRUE(ReadRun(sup, 0, run));
  EXPECT_NEAR(run.size, 100.0 * 10923 / 16384, 1e-9);
  EXPECT_DOUBLE_EQ(run.glyphs[0].y, 66.0);
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"100\" style=\"font-variant-position: sub\"", "A", sub));
  ASSERT_TRUE(ReadRun(sub, 0, run));
  EXPECT_DOUBLE_EQ(run.glyphs[0].y, 120.0);
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"100\" font-size=\"10\" style=\"font-variant-position: super\"", "A", small));
  ASSERT_TRUE(ReadRun(small, 0, run));
  EXPECT_NEAR(run.size, 10.0 * 13435 / 16384, 1e-9);
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"100\" style=\"font-variant-position: super; font-synthesis-position: none\"", "A", forbidden));
  ASSERT_TRUE(ReadRun(forbidden, 0, run));
  EXPECT_DOUBLE_EQ(run.size, 100.0);
  EXPECT_DOUBLE_EQ(run.glyphs[0].y, 100.0);
}

TEST(LowerText, TheUnderlinePositionSetsWhereTheLineStartsAndWhichWayItsOffsetGoes) {
  // CSS Text Decoration 4, "Underline Offset Origin (Zero Position)". The test font, at 100: ascent 80, descent 20 (the text-under edge is 20 below the
  // baseline), and `post` says the underline's top is 10 below it and the line 5 thick.
  Fonts f;
  auto under = [&](const std::string & style, const std::string & body, GSHGEOM_Bounds & box) {
    Lowered l;
    ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"100\" style=\"text-decoration: underline; " + style + "\"", body, l)) << style;
    ASSERT_EQ(l.Refusals(), (size_t) 0) << style;
    ASSERT_GE(l.Items(), (size_t) 2) << style;
    ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(l.Item(0).resource), &box), GSHGEOM_OK) << style;
  };
  GSHGEOM_Bounds b;
  under("", "AA", b);  // auto: this library centers the line on the face's position
  EXPECT_NEAR(b.min.y, 107.5, 1e-9);
  EXPECT_NEAR(b.max.y, 112.5, 1e-9);
  under("text-underline-position: from-font", "AA", b);  // the font's metric is the top of the line
  EXPECT_NEAR(b.min.y, 110.0, 1e-9);
  EXPECT_NEAR(b.max.y, 115.0, 1e-9);
  under("text-underline-position: from-font; text-underline-offset: 5px", "AA", b);  // the offset is from that zero position
  EXPECT_NEAR(b.min.y, 115.0, 1e-9);
  under("text-underline-position: under", "AA", b);  // the text-under edge, the line below it
  EXPECT_NEAR(b.min.y, 120.0, 1e-9);
  EXPECT_NEAR(b.max.y, 125.0, 1e-9);
  under("text-underline-position: under; text-underline-offset: 10px", "AA", b);
  EXPECT_NEAR(b.min.y, 130.0, 1e-9);
  under("text-underline-position: under; text-underline-offset: -10%", "AA", b);  // inward, a percentage of the font size
  EXPECT_NEAR(b.min.y, 110.0, 1e-9);
  // The lowest text-under edge of the text the line is drawn across: a span at twice the size lowers the whole line, its pieces each side included.
  under("text-underline-position: under", "A<tspan font-size=\"200\">A</tspan>A", b);
  EXPECT_NEAR(b.min.y, 140.0, 1e-9);
  // In horizontal text `left` and `right` say nothing: `left` alone is `auto`.
  under("text-underline-position: left", "AA", b);
  EXPECT_NEAR(b.min.y, 107.5, 1e-9);
  under("text-underline-position: under right", "AA", b);
  EXPECT_NEAR(b.min.y, 120.0, 1e-9);
}

TEST(LowerText, InVerticalTextTheUnderlineGoesLeftOrRightAndAnOverlineGivesWayToIt) {
  // A vertical typographic mode: the line-under side is the left. `right` puts the underline outside the text-over (right) edge and sends an overline
  // to the left; `left`, `under` and `under left` are the left edge. Sideways text is a horizontal typographic mode, where `left` and `right` do nothing.
  Fonts f;
  auto line = [&](const std::string & style, GSHGEOM_Bounds & box) {
    Lowered l;
    ASSERT_TRUE(LowerText(f, "x=\"200\" y=\"10\" style=\"writing-mode: vertical-rl; " + style + "\"", "AA", l)) << style;
    ASSERT_EQ(l.Refusals(), (size_t) 0) << style;
    ASSERT_GE(l.Items(), (size_t) 2) << style;
    ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(l.Item(0).resource), &box), GSHGEOM_OK) << style;
  };
  GSHGEOM_Bounds left, under, under_left, right, auto_, over, over_left, over_right, sideways_right, sideways_auto;
  line("text-decoration: underline", auto_);
  line("text-decoration: underline; text-underline-position: left", left);
  line("text-decoration: underline; text-underline-position: under", under);
  line("text-decoration: underline; text-underline-position: under left", under_left);
  line("text-decoration: underline; text-underline-position: right", right);
  line("text-decoration: overline", over);
  line("text-decoration: overline; text-underline-position: left", over_left);
  line("text-decoration: overline; text-underline-position: right", over_right);
  EXPECT_LT(auto_.max.x, 200.0) << "auto: the underline is on the left of the central baseline";
  EXPECT_GT(over.min.x, 200.0) << "an overline is on the right";
  EXPECT_NEAR(left.min.x, under.min.x, 1e-9);
  EXPECT_NEAR(left.min.x, under_left.min.x, 1e-9);
  EXPECT_LT(left.max.x, 200.0);
  EXPECT_GT(right.min.x, 200.0) << "right: outside the text-over edge";
  EXPECT_NEAR(right.min.x - left.max.x, 100.0, 1e-9) << "the edges are an em apart (ascent 80 and descent 20), each line outside its edge";
  EXPECT_NEAR(over_left.min.x, over.min.x, 1e-9) << "an underline on the left leaves the overline where it was";
  EXPECT_LT(over_right.max.x, 200.0) << "an underline on the right sends the overline to the left";
  EXPECT_NEAR(over_right.max.x, left.max.x, 1e-9);
  line("text-orientation: sideways; text-decoration: underline", sideways_auto);
  line("text-orientation: sideways; text-decoration: underline; text-underline-position: right", sideways_right);
  EXPECT_NEAR(sideways_right.min.x, sideways_auto.min.x, 1e-9) << "sideways is a horizontal typographic mode";
}

TEST(LowerText, AnEmphasisMarkSitsOverEachCharacterAtHalfTheSizeAndNotOverPunctuation) {
  // CSS Text Decoration 4. The test font has none of the mark characters, so each mark is the shape drawn here: a circle of 0.3 of the mark's em
  // (half the font size, 50), centered in the em box above the text's over edge (ascent 80: y 20). Over A (0 to 60): centered at (30, 20 - 10 - 15).
  Fonts f;
  auto marks = [&](const std::string & attributes, const std::string & body, Lowered & l) {
    EXPECT_TRUE(LowerText(f, "x=\"0\" y=\"100\" " + attributes, body, l)) << attributes;
    EXPECT_EQ(l.Refusals(), (size_t) 0) << attributes;
  };
  Lowered over, under, skip, red, plain;
  marks("style=\"text-emphasis: filled circle\"", "AB", over);
  ASSERT_EQ(over.Items(), (size_t) 3);  // the run, then a mark for A and one for B
  GSHGEOM_Bounds a, b;
  ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(over.Item(1).resource), &a), GSHGEOM_OK);
  ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(over.Item(2).resource), &b), GSHGEOM_OK);
  EXPECT_NEAR((a.min.x + a.max.x) / 2, 30.0, 1e-9);
  EXPECT_NEAR((a.min.y + a.max.y) / 2, -5.0, 1e-9);
  EXPECT_NEAR(a.max.x - a.min.x, 30.0, 0.1);
  EXPECT_NEAR((b.min.x + b.max.x) / 2, 90.0, 1e-9);
  EXPECT_LT(a.max.y, 20.0) << "outside the over edge";
  marks("style=\"text-emphasis: filled circle; text-emphasis-position: under\"", "AB", under);
  ASSERT_EQ(under.Items(), (size_t) 3);
  ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(under.Item(1).resource), &a), GSHGEOM_OK);
  EXPECT_NEAR((a.min.y + a.max.y) / 2, 145.0, 1e-9);  // under edge 120, then the em box's ascent 40, and up 15 to its middle
  EXPECT_GT(a.min.y, 120.0);
  marks("style=\"text-emphasis: filled circle\"", "A, B", skip);
  EXPECT_EQ(skip.Items(), (size_t) 3) << "no mark for the comma or the space";
  // The paint: text-emphasis-color, not the fill.
  marks("fill=\"#00ff00\" style=\"text-emphasis: filled circle #ff0000\"", "A", red);
  ASSERT_EQ(red.Items(), (size_t) 2);
  EXPECT_EQ(red.Item(0).paint.rgba[1], 1.0);
  EXPECT_EQ(red.Item(1).paint.rgba[0], 1.0);
  EXPECT_EQ(red.Item(1).paint.rgba[1], 0.0);
  marks("", "AB", plain);
  EXPECT_EQ(plain.Items(), (size_t) 1);
}

TEST(LowerText, AnEmphasisStringIsDrawnInTheSpansFontAndAMarkTurnsWithItsCharacter) {
  Fonts f;
  Lowered str, turned;
  GSHSCENE_Glyph_Run run, mark;
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"100\" style=\"text-emphasis-style: 'x'\"", "A", str));
  ASSERT_EQ(str.Items(), (size_t) 2);
  ASSERT_TRUE(ReadRun(str, 0, run));
  ASSERT_TRUE(ReadRun(str, 1, mark));
  EXPECT_DOUBLE_EQ(mark.size, 50.0);
  EXPECT_DOUBLE_EQ(mark.glyphs[0].x, 15.0);  // its advance (30) centered on A's (60)
  EXPECT_DOUBLE_EQ(mark.glyphs[0].y, 10.0);  // the over edge (20) less the mark's descent (10)
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"100\" rotate=\"90\" style=\"text-emphasis: filled circle\"", "A", turned));
  ASSERT_EQ(turned.Items(), (size_t) 2);
  EXPECT_DOUBLE_EQ(turned.Item(1).map.m[1][0], 1.0) << "the mark is turned with A, about A's origin";
}

TEST(LowerText, AnEmphasisStringOfEightCodePointsMarksEveryCharacterOfALongRun) {
  // A string mark is its first grapheme cluster, up to eight code points, each a glyph: here x and seven acute accents over each of 24
  // characters, 8 mark glyphs for each besides its own glyph. That is more than the 4 glyphs for each character that the text itself takes, so
  // the glyphs of the marks need their own room.
  Fonts f;
  Lowered l;
  const std::string acute = "\xCC\x81";
  std::string cluster = "x";
  for (int k = 0; k < 7; k++) {
    cluster += acute;
  }
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"100\" style=\"text-emphasis-style: '" + cluster + "'\"", std::string(24, 'A'), l));
  EXPECT_EQ(l.Refusals(), (size_t) 0);
  ASSERT_EQ(l.Items(), (size_t) (1 + 24 * 8));  // the run, then each glyph of each A's mark
  size_t glyphs = 0;
  for (size_t i = 1; i < l.Items(); i++) {
    GSHSCENE_Glyph_Run mark;
    ASSERT_TRUE(ReadRun(l, i, mark));
    glyphs += mark.glyph_count;
  }
  EXPECT_EQ(glyphs, (size_t) (24 * 8));
}

TEST(LowerText, InVerticalTextEmphasisMarksStandUprightBesideTheColumn) {
  // right (the initial value) puts them to the right of the column, `left` to its left. The text is set on its central baseline at x 200.
  Fonts f;
  Lowered right, left;
  GSHGEOM_Bounds r, l;
  ASSERT_TRUE(LowerText(f, "x=\"200\" y=\"10\" style=\"writing-mode: vertical-rl; text-emphasis: filled triangle\"", "AB", right));
  ASSERT_EQ(right.Refusals(), (size_t) 0);
  ASSERT_EQ(right.Items(), (size_t) 4);  // each glyph on its side is a piece of its own, then the two marks
  ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(right.Item(2).resource), &r), GSHGEOM_OK);
  ASSERT_TRUE(LowerText(f, "x=\"200\" y=\"10\" style=\"writing-mode: vertical-rl; text-emphasis: filled triangle; text-emphasis-position: over left\"", "AB", left));
  ASSERT_EQ(left.Items(), (size_t) 4);
  ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(left.Item(2).resource), &l), GSHGEOM_OK);
  EXPECT_GT(r.min.x, 230.0) << "right of the column's right edge (the em is 100 wide about x 200, Latin on its side)";
  EXPECT_LT(l.max.x, 170.0);
  EXPECT_NEAR((r.min.y + r.max.y) / 2, (l.min.y + l.max.y) / 2, 1e-9);
  // Upright: the triangle points up the page (its apex is its least y).
  EXPECT_NEAR(r.max.x - r.min.x, 0.3 * 50 * 2 * 0.8660254037844386, 0.2);
}

TEST(LowerText, CombinedTextIsOneUprightEmOfTheColumnCompressedToFitIt) {
  // CSS Writing Modes 4, text-combine-upright. The test font's digits are 600 wide of a 1000 em at a size of 100: "12" is 1200, so font compresses
  // it to the em (a scale of 1000/1200) and the two glyphs, 50 wide each, are centered across the column's middle (x 200): at 150 and 200. B after it
  // starts an em further down the column.
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerText(f, "x=\"200\" y=\"0\" style=\"writing-mode: vertical-rl\"", "A<tspan style=\"text-combine-upright: all\">12</tspan>B", l));
  ASSERT_EQ(l.Refusals(), (size_t) 0);
  std::vector<GSHSCENE_Glyph_Run> runs;
  std::vector<size_t> items;
  for (size_t i = 0; i < l.Items(); i++) {
    GSHSCENE_Glyph_Run run;
    if (ReadRun(l, i, run)) {
      runs.push_back(run);
      items.push_back(i);
    }
  }
  // A on its side, then each glyph of the composition a piece of its own (each narrowed about its origin), then B on its side.
  ASSERT_EQ(runs.size(), (size_t) 4);
  EXPECT_NEAR(runs[1].glyphs[0].x, 150.0, 1e-9);
  EXPECT_NEAR(runs[2].glyphs[0].x, 200.0, 1e-9);
  EXPECT_NEAR(runs[1].glyphs[0].y, runs[2].glyphs[0].y, 1e-9) << "side by side across the column";
  EXPECT_NEAR(l.Item(items[1]).map.m[0][0], 13653.0 / 16384.0, 1e-9) << "narrowed by font's scale";
  EXPECT_NEAR(l.Item(items[1]).map.m[1][0], 0.0, 1e-9) << "upright: not turned";
  // B is an em (100) after the composition begins, which begins where A ends.
  EXPECT_NEAR(runs[3].glyphs[0].y - runs[0].glyphs[0].y, 60.0 + 100.0, 1e-9);
  // For emphasis the composition is one character (U+FFFC): A and the composition take a mark each, not three.
  Lowered marked;
  ASSERT_TRUE(LowerText(f, "x=\"200\" y=\"0\" style=\"writing-mode: vertical-rl; text-emphasis: filled circle\"",
      "A<tspan style=\"text-combine-upright: all\">12</tspan>", marked));
  size_t marks = 0;
  for (size_t i = 0; i < marked.Items(); i++) {
    GSHSCENE_Glyph_Run run;
    marks += !ReadRun(marked, i, run);
  }
  EXPECT_EQ(marks, (size_t) 2);
  // ...centered on the composition's em square, which runs down the column from A's end (60) for an em: its middle is at 110.
  GSHGEOM_Bounds mark;
  ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(marked.Item(marked.Items() - 1).resource), &mark), GSHGEOM_OK);
  EXPECT_NEAR((mark.min.y + mark.max.y) / 2, 110.0, 1e-9);
  // A composition narrower than an em (one digit, 60) still takes an em of the column: B starts 60 + 100 after A.
  Lowered one;
  ASSERT_TRUE(LowerText(f, "x=\"200\" y=\"0\" style=\"writing-mode: vertical-rl\"", "A<tspan style=\"text-combine-upright: all\">1</tspan>B", one));
  std::vector<GSHSCENE_Glyph_Run> one_runs;
  for (size_t i = 0; i < one.Items(); i++) {
    GSHSCENE_Glyph_Run run;
    if (ReadRun(one, i, run)) {
      one_runs.push_back(run);
    }
  }
  ASSERT_EQ(one_runs.size(), (size_t) 3);
  EXPECT_NEAR(one_runs[2].glyphs[0].y - one_runs[0].glyphs[0].y, 60.0 + 100.0, 1e-9);
  EXPECT_NEAR(one_runs[1].glyphs[0].x, 170.0, 1e-9) << "60 wide, centered on 200";
}

TEST(LowerText, DigitsCombineOnlyInRunsOfAtMostTheirCountAndNotAcrossABoxBoundary) {
  // Latin and digits lie on their side in vertical text (each glyph a turned piece); combined ones stand upright: count the upright pieces.
  Fonts f;
  auto upright = [&](const std::string & attributes, const std::string & body) {
    Lowered l;
    EXPECT_TRUE(LowerText(f, attributes, body, l)) << body;
    size_t n = 0;
    for (size_t i = 0; i < l.Items(); i++) {
      GSHSCENE_Glyph_Run run;
      if (ReadRun(l, i, run) && l.Item(i).map.m[1][0] == 0.0 && l.Item(i).map.m[0][0] != 1.0) {
        n += run.glyph_count;  // upright and narrowed: a composition's glyph
      }
    }
    return n;
  };
  const std::string v = "x=\"200\" y=\"0\" style=\"writing-mode: vertical-rl\"";
  EXPECT_EQ(upright(v, "A<tspan style=\"text-combine-upright: digits\">12</tspan>"), (size_t) 2);
  EXPECT_EQ(upright(v, "A<tspan style=\"text-combine-upright: digits\">123</tspan>"), (size_t) 0) << "three digits are more than two";
  EXPECT_EQ(upright(v, "A<tspan style=\"text-combine-upright: digits 3\">123</tspan>"), (size_t) 3);
  EXPECT_EQ(upright(v, "A<tspan style=\"text-combine-upright: digits\">12B34</tspan>"), (size_t) 4) << "each run of digits on its own";
  // Two boxes whose digits would be one sequence without the boundary between them: neither combines (the module's `12<span>34</span>`).
  EXPECT_EQ(upright(v, "A<tspan style=\"text-combine-upright: digits 4\">12<tspan>34</tspan></tspan>"), (size_t) 0);
  // Horizontal text: no effect.
  EXPECT_EQ(upright("x=\"0\" y=\"100\"", "A<tspan style=\"text-combine-upright: all\">12</tspan>"), (size_t) 0);
}

TEST(LowerText, ADecorationOnVerticalTextIsASetOfRectsTurnedWithTheLine) {
  Fonts f;
  Lowered tb;
  LowerText(f, "writing-mode=\"tb\" text-decoration=\"underline\"", "A", tb);
  EXPECT_EQ(tb.Refusal(GVEC_LOWER_TEXT), nullptr);
  EXPECT_GE(tb.Items(), (size_t) 2);  // the underline, and the turned glyph
}

TEST(LowerText, FontSizeAdjustKeepsTheXHeightToTheRatioAskedForAndAKerningInAPercentageIsIgnored) {
  // The test font's x-height is half its em, so an adjust of 0.25 draws it at half the size.
  Fonts f;
  Lowered plain, adjust, exheight, none, kerning;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "", "A", plain));
  ASSERT_TRUE(ReadRun(plain, 0, run));
  EXPECT_DOUBLE_EQ(run.size, 100.0);
  ASSERT_TRUE(LowerText(f, "font-size-adjust=\"0.25\"", "AA", adjust));
  EXPECT_EQ(adjust.Refusals(), (size_t) 0);
  ASSERT_TRUE(ReadRun(adjust, 0, run));
  EXPECT_DOUBLE_EQ(run.size, 50.0);
  EXPECT_DOUBLE_EQ(run.glyphs[1].x, 30.0);  // and the advance is that of the smaller size
  ASSERT_TRUE(LowerText(f, "style=\"font-size-adjust: ex-height 0.25\"", "A", exheight));
  ASSERT_TRUE(ReadRun(exheight, 0, run));
  EXPECT_DOUBLE_EQ(run.size, 50.0);
  ASSERT_TRUE(LowerText(f, "font-size-adjust=\"none\"", "A", none));
  ASSERT_TRUE(ReadRun(none, 0, run));
  EXPECT_DOUBLE_EQ(run.size, 100.0);
  ASSERT_TRUE(LowerText(f, "kerning=\"10%\"", "AA", kerning));
  EXPECT_EQ(kerning.Refusals(), (size_t) 0);
  ASSERT_TRUE(ReadRun(kerning, 0, run));
  EXPECT_DOUBLE_EQ(run.glyphs[1].x, 60.0);
}

TEST(LowerText, TheDominantBaselineIsPutAtTheTextPosition) {
  // The test font: ascent 800, descent -200 and x-height 500 in 1000 units, at a size of 100.
  static const struct {
    const char * value;
    double down;
  } cases[] = {{"alphabetic", 0}, {"central", 30}, {"middle", 25}, {"hanging", 64}, {"mathematical", 40}, {"ideographic", -20},
      {"text-before-edge", 80}, {"text-after-edge", -20}};
  Fonts f;
  for (const auto & c : cases) {
    Lowered l;
    GSHSCENE_Glyph_Run run;
    ASSERT_TRUE(LowerText(f, std::string("y=\"50\" dominant-baseline=\"") + c.value + "\"", "A", l)) << c.value;
    ASSERT_TRUE(ReadRun(l, 0, run)) << c.value;
    EXPECT_DOUBLE_EQ(run.glyphs[0].y, 50.0 + c.down) << c.value;
  }
}

TEST(LowerText, AnAlignmentBaselineOfASpanAndABaselineShiftLiftOrLowerIt) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "y=\"50\"", "A<tspan alignment-baseline=\"hanging\">A</tspan><tspan baseline-shift=\"10\">A</tspan><tspan baseline-shift=\"super\">A</tspan>"
                                          "<tspan baseline-shift=\"sub\">A</tspan><tspan baseline-shift=\"50%\">A</tspan>",
      l));
  ASSERT_EQ(l.Items(), (size_t) 6);
  ASSERT_TRUE(ReadRun(l, 1, run));
  EXPECT_DOUBLE_EQ(run.glyphs[0].y, 50.0 + 64.0);
  ASSERT_TRUE(ReadRun(l, 2, run));
  EXPECT_DOUBLE_EQ(run.glyphs[0].y, 40.0);
  ASSERT_TRUE(ReadRun(l, 3, run));
  EXPECT_DOUBLE_EQ(run.glyphs[0].y, 50.0 - 100.0 / 3.0);
  ASSERT_TRUE(ReadRun(l, 4, run));
  EXPECT_DOUBLE_EQ(run.glyphs[0].y, 50.0 + 20.0);
  ASSERT_TRUE(ReadRun(l, 5, run));
  EXPECT_DOUBLE_EQ(run.glyphs[0].y, 0.0);  // 50% of the font size
}

TEST(LowerText, ShiftsOfNestedSpansAddUpAndTheShiftOfTheTextItselfIsIgnored) {
  Fonts f;
  Lowered nested, own;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "y=\"50\"", "<tspan baseline-shift=\"5\"><tspan baseline-shift=\"5\">A</tspan></tspan>", nested));
  ASSERT_TRUE(ReadRun(nested, 0, run));
  EXPECT_DOUBLE_EQ(run.glyphs[0].y, 40.0);
  ASSERT_TRUE(LowerText(f, "y=\"50\" baseline-shift=\"super\"", "A", own));
  ASSERT_TRUE(ReadRun(own, 0, run));
  EXPECT_DOUBLE_EQ(run.glyphs[0].y, 50.0);
}

/* The line is 80 above its baseline and 20 below (the face's ascent and descent at 100), and a span of 20 has 16 and 4 of them. */
TEST(LowerText, ABaselineShiftOfTopAlignsTheSpanWithTheTopOfTheLine) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "y=\"100\"", "A<tspan font-size=\"20\" baseline-shift=\"top\">A</tspan><tspan font-size=\"20\" baseline-shift=\"bottom\">A</tspan>", l));
  ASSERT_TRUE(ReadRun(l, 1, run));
  EXPECT_DOUBLE_EQ(run.glyphs[0].y, 36.0);
  ASSERT_TRUE(ReadRun(l, 2, run));
  EXPECT_DOUBLE_EQ(run.glyphs[0].y, 116.0);
}

/* The same in a column, whose line-over side is to the right. */
TEST(LowerText, ABaselineShiftOfTopAlignsTheSpanWithTheLineOverSideOfAColumn) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "x=\"100\" y=\"20\" writing-mode=\"vertical-rl\"",
      "A<tspan font-size=\"20\" baseline-shift=\"top\">A</tspan><tspan font-size=\"20\" baseline-shift=\"bottom\">A</tspan>", l));
  ASSERT_TRUE(ReadRun(l, 1, run));
  const double over = run.glyphs[0].x;
  ASSERT_TRUE(ReadRun(l, 2, run));
  EXPECT_DOUBLE_EQ(over - run.glyphs[0].x, 80.0);
}

TEST(LowerText, RightToLeftTextStartsAtTheRightEdgeOfItsAnchor) {
  Fonts f;
  Lowered ltr, rtl;
  GSHSCENE_Glyph_Run a, b;
  ASSERT_TRUE(LowerText(f, "x=\"100\" y=\"50\"", "AB", ltr));
  ASSERT_TRUE(LowerText(f, "x=\"100\" y=\"50\" direction=\"rtl\"", "AB", rtl));
  ASSERT_TRUE(ReadRun(ltr, 0, a));
  ASSERT_TRUE(ReadRun(rtl, 0, b));
  ASSERT_GT(a.glyph_count, (size_t) 0);
  EXPECT_DOUBLE_EQ(a.glyphs[0].x, 100.0);       // start is the left edge of left-to-right text
  EXPECT_LT(b.glyphs[b.glyph_count - 1].x, 100.0); // and the right edge of right-to-left text: the text lies to the left of x
}

TEST(LowerText, ABidiOverrideSetsTheCharactersInTheDirectionsOrder) {
  Fonts f;
  Lowered plain, over;
  GSHSCENE_Glyph_Run a, b;
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\"", "AB", plain));
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\" direction=\"rtl\" unicode-bidi=\"bidi-override\" text-anchor=\"end\"", "AB", over));
  ASSERT_TRUE(ReadRun(plain, 0, a));
  ASSERT_TRUE(ReadRun(over, 0, b));
  ASSERT_EQ(a.glyph_count, (size_t) 2);
  ASSERT_EQ(b.glyph_count, (size_t) 2);
  EXPECT_EQ(a.glyphs[0].id, b.glyphs[1].id);  // the glyphs come in the opposite order
  EXPECT_EQ(a.glyphs[1].id, b.glyphs[0].id);
}

// `writing-mode`, `direction` and `unicode-bidi` were read from the attributes and the `style` of the element and its ancestors alone: a sheet that set them was passed over.
TEST(LowerText, TheDirectionsOfTheTextComeFromTheCascade) {
  Fonts f;
  const auto glyphs = [&](const std::string & attributes, const std::string & style) {
    Lowered l;
    EXPECT_TRUE(LowerText(f, "x=\"200\" y=\"50\" " + attributes, "AB<tspan>CD</tspan>", l, "", style));
    std::string out;
    for (size_t i = 0; i < l.Items(); i++) {
      GSHSCENE_Glyph_Run run;
      for (size_t g = 0; ReadRun(l, i, run) && g < run.glyph_count; g++) {
        const GSHGEOM_Map & m = l.Item(i).map;
        char text[64];
        snprintf(text, sizeof text, "%c@%g,%g ", (char) (run.glyphs[g].id + 0x1F), m.m[0][0] * run.glyphs[g].x + m.m[0][1] * run.glyphs[g].y + m.t[0],
            m.m[1][0] * run.glyphs[g].x + m.m[1][1] * run.glyphs[g].y + m.t[1]);
        out += text;
      }
    }
    return out;
  };
  const std::string plain = glyphs("", ""), down = glyphs("writing-mode=\"vertical-rl\"", ""), over = glyphs("direction=\"rtl\" unicode-bidi=\"bidi-override\"", "");
  EXPECT_EQ(plain, "A@200,50 B@260,50 C@320,50 D@380,50 ");
  EXPECT_EQ(over, "D@-40,50 C@20,50 B@80,50 A@140,50 ") << "the span is in the override it is inside of";
  EXPECT_NE(down, plain);
  EXPECT_EQ(glyphs("", "text { writing-mode: vertical-rl }"), down);
  EXPECT_EQ(glyphs("", "text { direction: rtl; unicode-bidi: bidi-override }"), over);
  EXPECT_EQ(glyphs("writing-mode=\"vertical-rl\"", "text { writing-mode: horizontal-tb }"), plain) << "a rule is above a presentation attribute";
  EXPECT_EQ(glyphs("writing-mode=\"tb\"", ""), down) << "SVG 1.1's name";
}

TEST(LowerText, EveryCharacterOfAnElementWithMoreChildrenThanTheDepthLimitIsRoomedAndDrawn) {
  Fonts f;
  // The room the text takes is counted from its elements and their characters before the walk, and was counted on a stack of the depth limit (64) that every
  // child of an element was pushed on, so the children past the 64th were not counted and the walk wrote past the end of the arrays it had made. A flat list of
  // 1000 spans (and 1000 more inside one of them) is far past that, and each span says a character twice; written past its arrays that many times the walk
  // corrupts the heap and the process dies, and under ASan or Valgrind the first character past the end is the failure.
  std::string content = "x";
  for (int i = 0; i < 1000; i++) {
    content += "<tspan>ab</tspan>";
  }
  content += "<tspan>";
  for (int i = 0; i < 1000; i++) {
    content += "<tspan>cd</tspan>";
  }
  content += "</tspan>";
  Lowered l;
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\" font-size=\"2\"", content, l, "", ""));
  size_t glyphs = 0;
  for (size_t i = 0; i < l.Items(); i++) {
    GSHSCENE_Glyph_Run run;
    if (ReadRun(l, i, run)) {
      glyphs += run.glyph_count;
    }
  }
  EXPECT_EQ(glyphs, (size_t) (1 + 1000 * 2 + 1000 * 2)) << "every character is laid out";
  EXPECT_EQ(l.Refusals(), (size_t) 0);
}

TEST(LowerText, VerticalTextRunsDownTheLineAndItsLettersLieOnTheirSide) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run a, b;
  ASSERT_TRUE(LowerText(f, "x=\"50\" y=\"10\" writing-mode=\"tb\"", "AB", l));
  ASSERT_EQ(l.Items(), (size_t) 2);  // each turned glyph is a run of its own
  ASSERT_TRUE(ReadRun(l, 0, a));
  ASSERT_TRUE(ReadRun(l, 1, b));
  EXPECT_DOUBLE_EQ(a.glyphs[0].y, 10.0);          // the first glyph is at the position of the text
  EXPECT_GT(b.glyphs[0].y, a.glyphs[0].y);        // the next one is below it
  EXPECT_DOUBLE_EQ(a.glyphs[0].x, b.glyphs[0].x); // on the same line
  EXPECT_LT(a.glyphs[0].x, 50.0);                 // whose middle is at x: the baseline is left of it
  Lowered h;
  ASSERT_TRUE(LowerText(f, "x=\"50\" y=\"10\" writing-mode=\"lr-tb\"", "AB", h));
  ASSERT_EQ(h.Items(), (size_t) 1);               // the legacy horizontal values change nothing
}

namespace {
// A text whose content has a textPath on a straight path along x from 10 to 110 at y 50.
bool LowerOnPath(Fonts & f, const std::string & path_attributes, const std::string & text_path, const std::string & content, Lowered & l) {
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\" font-family=\"sans-serif\"",
               "<path id=\"p\" d=\"M 10 50 L 110 50\" " + path_attributes + "/><text><textPath href=\"#p\" " + text_path + ">" + content + "</textPath></text>"),
      l, 0, 0, &options);
  return true;
}
}  // namespace

TEST(LowerText, TextOnAPathIsSetAlongItWithEachGlyphCentredOnItsDistance) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerOnPath(f, "", "", "A", l));
  ASSERT_GE(l.Items(), (size_t) 2);  // the path's own stroke, then the text
  ASSERT_TRUE(ReadRun(l, 1, run));
  ASSERT_EQ(run.glyph_count, (size_t) 1);
  EXPECT_NEAR(run.glyphs[0].y, 50.0, 1e-9);  // on the path: the glyph origin is on the line
  EXPECT_NEAR(run.glyphs[0].x, 10.0, 1e-9);  // a glyph that starts at the path's start has its origin there
}

TEST(LowerText, StartOffsetMovesTheTextAlongThePathAndAGlyphPastTheEndIsNotDrawn) {
  Fonts f;
  Lowered shifted, past;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerOnPath(f, "", "startOffset=\"20\"", "A", shifted));
  ASSERT_TRUE(ReadRun(shifted, 1, run));
  EXPECT_NEAR(run.glyphs[0].x, 30.0, 1e-9);
  ASSERT_TRUE(LowerOnPath(f, "", "startOffset=\"500\"", "A", past));
  EXPECT_EQ(past.Items(), (size_t) 1);  // only the path
}

TEST(LowerText, AnAbsoluteXOnAPathIsAddedToItsStartOffset) {
  // SVG 2, 11.5: `mid` is x + advance / 2 + offset. The path starts at 10, so 10 + 20 + 15; and the `y` of its first character is ignored.
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\" font-family=\"sans-serif\"",
               "<text x=\"15\" y=\"99\"><textPath path=\"M 10 50 L 310 50\" startOffset=\"20\">A</textPath></text>"),
      l, 0, 0, &options);
  ASSERT_TRUE(ReadRun(l, 0, run));
  EXPECT_NEAR(run.glyphs[0].x, 45.0, 1e-9);
  EXPECT_NEAR(run.glyphs[0].y, 50.0, 1e-9);
}

TEST(LowerText, ThePathATextPathNamesKeepsItsTransformWhosePercentagesAreOfItsOwnBox) {
  Fonts f;
  Lowered moved;
  GSHSCENE_Glyph_Run run;
  // The path is 100 wide, so half its width is 50: the text starts at 10 + 50 along the moved path.
  ASSERT_TRUE(LowerOnPath(f, "style=\"transform-box:fill-box;transform:translate(50%, 0)\"", "", "A", moved));
  EXPECT_EQ(moved.Refusals(), (size_t) 0);
  ASSERT_TRUE(ReadRun(moved, 1, run));
  EXPECT_NEAR(run.glyphs[0].x, 60.0, 1e-9);
}

namespace {

/** The font set of tests/data/fonts-features: a face whose GSUB has the `f i` ligature (`liga`), the `o o` one (`dlig`) and single
 * substitutions (`ss01`), so that a feature the text asks for changes the glyphs it is shaped to. */
struct FeatureFonts {
  GFNT_FontSet * set = nullptr;
  GVEC_Fonts * fonts = nullptr;
  FeatureFonts() {
    const char * dirs[] = {"tests/data/fonts-features"};
    EXPECT_EQ(gfnt_fontset_scan(dirs, 1, nullptr, 0, nullptr, &set, nullptr), GFNT_OK);
    EXPECT_EQ(gvec_fonts_new(set, nullptr, &fonts), GVEC_OK);
  }
  ~FeatureFonts() {
    gvec_fonts_free(fonts);
    gfnt_fontset_free(set);
  }
};

/** The glyphs the first run of `content` (set at the font size 100 in the face of tests/data/fonts-features) has; `head` is put before the text. */
size_t GlyphsOf(FeatureFonts & f, const std::string & head, const std::string & text_attributes, const std::string & content, Lowered * keep = nullptr,
    const char * family = "Ghoti Fixture Layout GSUB", double * second_x = nullptr) {
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  Lowered local;
  Lowered & l = keep ? *keep : local;
  LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\" font-family=\"" + std::string(family) + "\"",
               head + "<text x=\"10\" y=\"100\" " + text_attributes + ">" + content + "</text>"), l, 0, 0, &options);
  size_t glyphs = 0;
  for (size_t i = 0; i < l.Items(); i++) {
    GSHSCENE_Glyph_Run run;
    if (l.Item(i).kind == GSHSCENE_ITEM_FILL && gshscene_resource_glyph_run(l.Item(i).resource, &run) == GSHSCENE_OK) {
      glyphs += run.glyph_count;
      if (second_x && run.glyph_count > 1) {
        *second_x = run.glyphs[1].x;
      }
    }
  }
  return glyphs;
}

}  // namespace

TEST(LowerText, TheFontFeaturesOfTheCascadeReachTheShaper) {
  FeatureFonts f;
  EXPECT_EQ(GlyphsOf(f, "", "", "fi"), (size_t) 1) << "the face's ligature, as the default";
  EXPECT_EQ(GlyphsOf(f, "", "style=\"font-variant-ligatures: no-common-ligatures\"", "fi"), (size_t) 2);
  EXPECT_EQ(GlyphsOf(f, "", "style=\"font-variant-ligatures: none\"", "fi"), (size_t) 2);
  EXPECT_EQ(GlyphsOf(f, "", "style=\"font-variant: no-common-ligatures\"", "fi"), (size_t) 2) << "the shorthand";
  EXPECT_EQ(GlyphsOf(f, "<style>.n { font-variant-ligatures: none }</style>", "class=\"n\"", "fi"), (size_t) 2) << "a style sheet";
  EXPECT_EQ(GlyphsOf(f, "", "style=\"font-feature-settings: 'liga' 0\"", "fi"), (size_t) 2) << "font-feature-settings";
  EXPECT_EQ(GlyphsOf(f, "", "style=\"font-feature-settings: 'liga' off\"", "fi"), (size_t) 2) << "off is a zero";
  EXPECT_EQ(GlyphsOf(f, "", "style=\"font-variant-ligatures: none; font-feature-settings: 'liga'\"", "fi"), (size_t) 1)
      << "the settings have the last word over the variant, and a tag alone is on";
  EXPECT_EQ(GlyphsOf(f, "", "", "oo"), (size_t) 2);
  EXPECT_EQ(GlyphsOf(f, "", "style=\"font-variant-ligatures: discretionary-ligatures\"", "oo"), (size_t) 1) << "dlig is off until it is asked for";
  // the same ligature has a historical form too, which stops at a mark: an acute between the two o's is skipped only by dlig
  EXPECT_LT(GlyphsOf(f, "", "style=\"font-variant-ligatures: discretionary-ligatures\"", "o&#x301;o"), GlyphsOf(f, "", "style=\"font-variant-ligatures: historical-ligatures\"", "o&#x301;o"))
      << "discretionary ligatures are not the historical ones";
  EXPECT_EQ(GlyphsOf(f, "", "style=\"font-feature-settings: 'dlig'\"", "oo"), (size_t) 1);
}

TEST(LowerText, FontKerningAndTheKernFeatureMoveTheSecondGlyphOfAPair) {
  FeatureFonts f;
  double kerned = 0, plain = 0, settings = 0, again = 0;
  GlyphsOf(f, "", "", "AV", nullptr, "Ghoti Fixture Layout GPOS", &kerned);
  GlyphsOf(f, "", "style=\"font-kerning: none\"", "AV", nullptr, "Ghoti Fixture Layout GPOS", &plain);
  GlyphsOf(f, "", "style=\"font-feature-settings: 'kern' 0\"", "AV", nullptr, "Ghoti Fixture Layout GPOS", &settings);
  GlyphsOf(f, "", "style=\"font-kerning: none; font-feature-settings: 'kern' 1\"", "AV", nullptr, "Ghoti Fixture Layout GPOS", &again);
  EXPECT_NE(kerned, plain) << "the pair is kerned unless font-kerning is none";
  EXPECT_EQ(settings, plain) << "font-feature-settings reaches kern too";
  EXPECT_EQ(again, kerned) << "and has the last word over font-kerning";
}

TEST(LowerText, TheFeaturesAreInheritedAndASpanWithOtherFeaturesIsShapedApart) {
  FeatureFonts f;
  EXPECT_EQ(GlyphsOf(f, "", "style=\"font-variant-ligatures: none\"", "<tspan>f</tspan><tspan>i</tspan>"), (size_t) 2) << "inherited by the spans";
  EXPECT_EQ(GlyphsOf(f, "", "", "<tspan>f</tspan><tspan>i</tspan>"), (size_t) 1) << "spans of one font are shaped together";
  EXPECT_EQ(GlyphsOf(f, "", "", "<tspan>f</tspan><tspan style=\"font-variant-ligatures: none\">i</tspan>"), (size_t) 2)
      << "a span with other features is its own run, and the ligature does not run across";
  EXPECT_EQ(GlyphsOf(f, "", "", "<tspan style=\"font-variant-ligatures: none\">f</tspan><tspan>i</tspan>"), (size_t) 2) << "in either order";
  EXPECT_EQ(GlyphsOf(f, "", "style=\"font-variant-ligatures: none\"", "<tspan style=\"font-variant-ligatures: normal\">fi</tspan>"), (size_t) 1)
      << "normal puts the default back";
}

TEST(LowerText, LetterSpacingSwitchesLigaturesOffUnlessTheTextAsksForThem) {
  FeatureFonts f;
  EXPECT_EQ(GlyphsOf(f, "", "letter-spacing=\"5\"", "fi"), (size_t) 2);
  EXPECT_EQ(GlyphsOf(f, "", "letter-spacing=\"5\" style=\"font-feature-settings: 'liga' 1, 'clig' 1\"", "fi"), (size_t) 1);
}

namespace {

/** The ids of the glyphs of the first run of `content`, as a string (each id and a comma). */
std::string IdsOf(FeatureFonts & f, const std::string & head, const std::string & text_attributes, const std::string & content) {
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  Lowered l;
  LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\" font-family=\"Ghoti Fixture Layout GSUB\"",
               head + "<text x=\"10\" y=\"100\" " + text_attributes + ">" + content + "</text>"), l, 0, 0, &options);
  std::string ids;
  for (size_t i = 0; i < l.Items(); i++) {
    GSHSCENE_Glyph_Run run;
    if (l.Item(i).kind == GSHSCENE_ITEM_FILL && gshscene_resource_glyph_run(l.Item(i).resource, &run) == GSHSCENE_OK) {
      for (size_t g = 0; g < run.glyph_count; g++) {
        ids += std::to_string(run.glyphs[g].id) + ",";
      }
    }
  }
  return ids;
}

}  // namespace

TEST(LowerText, TheAlternatesOfFontVariantAreTheFeaturesTheFeatureValuesRulesNameForThem) {
  FeatureFonts f;
  const std::string rule =
      "<style>@font-feature-values Ghoti Fixture Layout GSUB { @styleset { nice: 1; two: 2; both: 1 2; } @stylistic { alt: 1; } "
      "@character-variant { variant: 1; } }</style>";
  const std::string text = "abcdefghijklmnopqrstuvwxyz";
  const std::string plain = IdsOf(f, "", "", text);
  const std::string ss01 = IdsOf(f, "", "style=\"font-feature-settings: 'ss01'\"", text);
  const std::string ss02 = IdsOf(f, "", "style=\"font-feature-settings: 'ss02'\"", text);
  const std::string salt = IdsOf(f, "", "style=\"font-feature-settings: 'salt'\"", text);
  const std::string cv01 = IdsOf(f, "", "style=\"font-feature-settings: 'cv01'\"", text);
  EXPECT_NE(ss01, plain) << "the face's ss01 changes a glyph of the alphabet";
  EXPECT_EQ(IdsOf(f, rule, "style=\"font-variant-alternates: styleset(nice)\"", text), ss01);
  EXPECT_EQ(IdsOf(f, rule, "style=\"font-variant: styleset(two)\"", text), ss02) << "the shorthand";
  EXPECT_EQ(IdsOf(f, rule, "style=\"font-variant-alternates: stylistic(alt)\"", text), salt);
  EXPECT_EQ(IdsOf(f, rule, "style=\"font-variant-alternates: character-variant(variant)\"", text), cv01);
  EXPECT_EQ(IdsOf(f, rule, "style=\"font-variant-alternates: styleset(both)\"", text),
      IdsOf(f, "", "style=\"font-feature-settings: 'ss01', 'ss02'\"", text))
      << "a name of two integers is two sets";
  EXPECT_EQ(IdsOf(f, rule, "style=\"font-variant-alternates: styleset(nice, two)\"", text),
      IdsOf(f, "", "style=\"font-feature-settings: 'ss01', 'ss02'\"", text))
      << "and so are two names";
  EXPECT_EQ(IdsOf(f, rule, "style=\"font-variant-alternates: styleset(unknown)\"", text), plain) << "a name no rule defines is ignored";
  EXPECT_EQ(IdsOf(f, "", "style=\"font-variant-alternates: styleset(nice)\"", text), plain) << "and with no rule at all nothing is drawn differently";
  Lowered l;
  GlyphsOf(f, rule, "style=\"font-variant: styleset(nice)\"", "fi", &l);
  EXPECT_EQ(l.Refusals(), (size_t) 0) << "an alternate is no longer a refusal";
}

TEST(LowerText, ATextLengthAndAStartOffsetInFontRelativeUnitsAreTheSameLengthInPixels) {
  Fonts f;
  GSHSCENE_Glyph_Run px, other;
  // The font size is 100: an em is 100 pixels, an ex fifty (the face gives no x-height), a ch the advance of "0" in the face (sixty), and a rem the root's.
  Lowered base;
  ASSERT_TRUE(LowerText(f, "x=\"0\" textLength=\"300\"", "AAA", base));
  ASSERT_TRUE(ReadRun(base, 0, px));
  for (const char * length : {"3em", "6ex", "5ch", "3rem"}) {
    Lowered l;
    ASSERT_TRUE(LowerText(f, std::string("x=\"0\" textLength=\"") + length + "\"", "AAA", l)) << length;
    EXPECT_EQ(l.Refusals(), (size_t) 0) << length;
    ASSERT_TRUE(ReadRun(l, 0, other)) << length;
    ASSERT_EQ(other.glyph_count, px.glyph_count);
    for (size_t i = 0; i < px.glyph_count; i++) {
      EXPECT_EQ(other.glyphs[i].x, px.glyphs[i].x) << length << " glyph " << i;
    }
  }
  for (const auto & [position, at] : {std::pair<const char *, double>{"1ch", 60.0}, {"0.5rem", 50.0}}) {
    Lowered l;
    ASSERT_TRUE(LowerText(f, std::string("x=\"") + position + "\" y=\"100\"", "A", l)) << position;
    EXPECT_EQ(l.Refusals(), (size_t) 0) << position;
    ASSERT_TRUE(ReadRun(l, 0, other)) << position;
    EXPECT_EQ(other.glyphs[0].x, at) << position << ": the position of a character in a unit that is not an em or an ex";
  }
  Lowered own;
  ASSERT_TRUE(LowerOnPath(f, "", "font-size=\"50\" startOffset=\"0.2em\"", "A", own));
  ASSERT_TRUE(ReadRun(own, 1, px));
  EXPECT_NEAR(px.glyphs[0].x, 20.0, 1e-9) << "an em of the textPath's own font size (50), not the text's (100)";
  Lowered shifted;
  ASSERT_TRUE(LowerOnPath(f, "", "startOffset=\"0.2em\"", "A", shifted));
  EXPECT_EQ(shifted.Refusals(), (size_t) 0);
  ASSERT_TRUE(ReadRun(shifted, 1, px));
  EXPECT_NEAR(px.glyphs[0].x, 30.0, 1e-9) << "a fifth of an em of 100 pixels along the path";
}

TEST(LowerText, TextOnAPathWithAMethodASideOrATransformIsLowered) {
  Fonts f;
  Lowered stretch, right, moved;
  LowerOnPath(f, "", "method=\"stretch\"", "A", stretch);
  LowerOnPath(f, "", "side=\"right\"", "A", right);
  LowerOnPath(f, "transform=\"translate(5)\"", "", "A", moved);
  EXPECT_EQ(stretch.Refusals() + right.Refusals() + moved.Refusals(), (size_t) 0);
  GSHSCENE_Glyph_Run a, b, c, d;
  Lowered plain;
  ASSERT_TRUE(LowerOnPath(f, "", "", "A", plain));
  ASSERT_TRUE(ReadRun(plain, 1, a));
  ASSERT_TRUE(ReadRun(stretch, 1, b));
  ASSERT_TRUE(ReadRun(moved, 1, c));
  ASSERT_TRUE(ReadRun(right, 1, d));
  EXPECT_DOUBLE_EQ(a.glyphs[0].x, b.glyphs[0].x);          // stretch is read as align
  EXPECT_NEAR(c.glyphs[0].x, a.glyphs[0].x + 5.0, 1e-9);   // the path's own transform moves it
  EXPECT_GT(d.glyphs[0].x, a.glyphs[0].x + 50.0);          // side right starts at the path's far end
}

namespace {
bool LowerBody(Fonts & f, const std::string & body, Lowered & l) {
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\" font-family=\"sans-serif\"", body), l, 0, 0, &options);
  return true;
}
}  // namespace

TEST(LowerText, ATextLengthOverSeveralChunksIsSharedOutOverAllOfThem) {
  // Two chunks of two glyphs (60 wide each, 240 in all) asked to be 300: 20 more after every glyph but the last.
  Fonts f;
  Lowered spaced, stretched;
  GSHSCENE_Glyph_Run first, second;
  LowerBody(f, "<text textLength=\"300\"><tspan x=\"0\" y=\"50\">AA</tspan><tspan x=\"0\" y=\"150\">AA</tspan></text>", spaced);
  EXPECT_EQ(spaced.Refusals(), (size_t) 0);
  ASSERT_TRUE(ReadRun(spaced, 0, first));
  ASSERT_TRUE(ReadRun(spaced, 1, second));
  EXPECT_DOUBLE_EQ(first.glyphs[0].x, 0.0);
  EXPECT_DOUBLE_EQ(first.glyphs[1].x, 80.0);
  EXPECT_DOUBLE_EQ(second.glyphs[0].x, 0.0);  // an absolute x starts the chunk where it says, whatever came before
  EXPECT_DOUBLE_EQ(second.glyphs[1].x, 80.0);
  LowerBody(f, "<text textLength=\"480\" lengthAdjust=\"spacingAndGlyphs\"><tspan x=\"0\" y=\"50\">AA</tspan><tspan x=\"0\" y=\"150\">AA</tspan></text>", stretched);
  EXPECT_EQ(stretched.Refusals(), (size_t) 0);
  EXPECT_DOUBLE_EQ(stretched.Item(0).map.m[0][0], 2.0);
  EXPECT_DOUBLE_EQ(stretched.Item(1).map.m[0][0], 2.0);
}

TEST(LowerText, TextLengthOnVerticalTextSpacesAlongTheLineAndStretchesItsGlyphsAlongIt) {
  Fonts f;
  Lowered spaced, stretched, turned;
  GSHSCENE_Glyph_Run a, b;
  ASSERT_TRUE(LowerText(f, "x=\"50\" y=\"10\" writing-mode=\"tb\" textLength=\"300\"", "AA", spaced));
  EXPECT_EQ(spaced.Refusals(), (size_t) 0);
  ASSERT_TRUE(ReadRun(spaced, 0, a));
  ASSERT_TRUE(ReadRun(spaced, 1, b));
  EXPECT_DOUBLE_EQ(b.glyphs[0].y - a.glyphs[0].y, 60.0 + 180.0);  // 300 asked of 120: the gap between the two takes the 180
  ASSERT_TRUE(LowerText(f, "x=\"50\" y=\"10\" writing-mode=\"tb\" textLength=\"300\" lengthAdjust=\"spacingAndGlyphs\"", "AA", stretched));
  EXPECT_EQ(stretched.Refusals(), (size_t) 0);
  EXPECT_EQ(stretched.Items(), (size_t) 2);
  {
    // 300 asked of 120: the stretch is 2.5 along the line, which is down: the second glyph's origin, 60 below the first, goes to 150 below it.
    GSHSCENE_Glyph_Run second;
    ASSERT_TRUE(ReadRun(stretched, 1, second));
    GSHGEOM_Point origin = {second.glyphs[0].x, second.glyphs[0].y, 0}, moved;
    ASSERT_EQ(gshgeom_map_apply_point(&stretched.Item(1).map, origin, &moved), GSHGEOM_OK);
    EXPECT_NEAR(moved.x, origin.x, 1e-9);
    EXPECT_NEAR(moved.y, 10.0 + (origin.y - 10.0) * 2.5, 1e-9);
  }
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\" rotate=\"10\" textLength=\"300\" lengthAdjust=\"spacingAndGlyphs\"", "AA", turned));
  EXPECT_EQ(turned.Refusals(), (size_t) 0);  // a glyph that is turned and stretched is both
  EXPECT_EQ(turned.Items(), (size_t) 2);
}

TEST(LowerText, AUseOfAGroupThatHoldsTextHasABoxForItsContextGradient) {
  Fonts f;
  Lowered l;
  LowerBody(f,
      "<defs><linearGradient id=\"g\"><stop offset=\"0\" stop-color=\"red\"/><stop offset=\"1\" stop-color=\"blue\"/></linearGradient>"
      "<g id=\"c\"><text x=\"10\" y=\"100\" fill=\"context-fill\">AA</text></g></defs><use href=\"#c\" fill=\"url(#g)\"/>",
      l);
  EXPECT_EQ(l.Refusals(), (size_t) 0);
  // The use is an instance of a picture, and the text's fill is in the picture.
  ASSERT_GE(l.Items(), (size_t) 1);
  const GSHSCENE_List * picture = gshscene_resource_picture(l.Item(0).resource);
  ASSERT_NE(picture, nullptr);
  bool gradient = false;
  for (size_t i = 0; i < gshscene_list_count(picture); i++) {
    const GSHSCENE_Item * item = nullptr;
    ASSERT_EQ(gshscene_list_item(picture, i, &item), GSHSCENE_OK);
    gradient = gradient || (item->kind == GSHSCENE_ITEM_FILL && item->paint.kind == GSHSCENE_PAINT_GRADIENT);
  }
  EXPECT_TRUE(gradient);
}

TEST(LowerText, VerticalTextOnAPathIsPutAlongItWithItsLettersUprightOnAHorizontalOne) {
  Fonts f;
  Lowered l, stretched;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerOnPath(f, "", "", "A", l));
  (void) l;
  Lowered tb, tbstretched;
  LowerBody(f, "<path id=\"p\" d=\"M 10 50 L 110 50\"/><text writing-mode=\"tb\"><textPath href=\"#p\">A</textPath></text>", tb);
  EXPECT_EQ(tb.Refusals(), (size_t) 0);
  ASSERT_GE(tb.Items(), (size_t) 2);
  ASSERT_TRUE(ReadRun(tb, 1, run));
  EXPECT_NEAR(run.glyphs[0].x, 10.0, 1e-9);  // the glyph's middle is at half its advance along the path
  EXPECT_EQ(tb.Item(1).map.kind, tb.Item(0).map.kind);        // a letter on its side, on a path that runs along the line, is not turned at all
  LowerBody(f, "<path id=\"p\" d=\"M 10 50 L 110 50\"/><text writing-mode=\"tb\" textLength=\"90\" lengthAdjust=\"spacingAndGlyphs\"><textPath href=\"#p\">AA</textPath></text>", tbstretched);
  EXPECT_EQ(tbstretched.Refusals(), (size_t) 0);
  (void) stretched;
}


TEST(LowerText, ATrefIsTheCharacterDataOfTheElementItNamesInTheTrefsOwnStyle) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerBody(f, "<defs><text id=\"t\">AB<tspan>A</tspan></text></defs><text y=\"50\"><tref href=\"#t\" x=\"7\" fill=\"#ff0000\"/></text>", l));
  ASSERT_EQ(l.Items(), (size_t) 1);
  ASSERT_TRUE(ReadRun(l, 0, run));
  EXPECT_EQ(run.glyph_count, (size_t) 3);
  EXPECT_DOUBLE_EQ(run.glyphs[0].x, 7.0);       // the tref's own x is read
  EXPECT_GT(l.Item(0).paint.rgba[0], 0.9);      // and its own fill
}

TEST(LowerText, ATrefToATrefOrToNothingDrawsNothing) {
  Fonts f;
  Lowered nested, missing;
  ASSERT_TRUE(LowerBody(f, "<defs><text id=\"a\"><tref href=\"#b\"/></text><text id=\"b\">A</text></defs><text y=\"50\"><tref href=\"#a\"/></text>", nested));
  EXPECT_EQ(nested.Items(), (size_t) 0);
  ASSERT_TRUE(LowerBody(f, "<text y=\"50\"><tref href=\"#nothing\"/></text>", missing));
  EXPECT_EQ(missing.Items(), (size_t) 0);
}

TEST(LowerText, TextInAClipPathIsTheClipOfItsGlyphsOutlines) {
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerBody(f, "<clipPath id=\"c\"><text x=\"0\" y=\"80\">AB</text></clipPath><rect width=\"300\" height=\"100\" clip-path=\"url(#c)\"/>", l));
  EXPECT_EQ(l.Refusals(), (size_t) 0);
  ASSERT_GE(l.Items(), (size_t) 3);
  EXPECT_EQ(l.Item(0).kind, GSHSCENE_ITEM_CLIP_PUSH);
  EXPECT_EQ(l.Item(1).kind, GSHSCENE_ITEM_FILL);
  EXPECT_EQ(l.Item(2).kind, GSHSCENE_ITEM_CLIP_POP);
}

namespace {

/** The inner clips of the first member of the clip union the first push of `l` holds; -1 when it holds no union. */
int InnerClipsOfFirstMember(const Lowered & l) {
  if (l.Items() == 0 || l.Item(0).kind != GSHSCENE_ITEM_CLIP_PUSH || gshscene_resource_clip_union_count(l.Item(0).resource) == 0) {
    return -1;
  }
  GSHSCENE_Clip_Member m;
  if (gshscene_resource_clip_union_member(l.Item(0).resource, 0, &m) != GSHSCENE_OK) {
    return -1;
  }
  return (int) m.inner_count;
}

}  // namespace

TEST(LowerText, TextInAClipPathHasItsOwnClipPathAndSoDoesAUseOfText) {
  Fonts f;
  Lowered plain, own, shape, used, used_clip;
  ASSERT_TRUE(LowerBody(f, "<clipPath id=\"c\"><text x=\"0\" y=\"80\">AB</text></clipPath><rect width=\"300\" height=\"100\" clip-path=\"url(#c)\"/>", plain));
  EXPECT_EQ(InnerClipsOfFirstMember(plain), -1) << "plain text in a clip is a push of its outlines, not a union";
  ASSERT_TRUE(LowerBody(f,
      "<clipPath id=\"o\"><rect width=\"150\" height=\"100\"/></clipPath>"
      "<clipPath id=\"c\"><text x=\"0\" y=\"80\" clip-path=\"url(#o)\">AB</text></clipPath><rect width=\"300\" height=\"100\" clip-path=\"url(#c)\"/>",
      own));
  EXPECT_EQ(own.Refusals(), (size_t) 0);
  EXPECT_EQ(InnerClipsOfFirstMember(own), 1) << "the text's own clip is an inner clip of each of its pieces";
  ASSERT_TRUE(LowerBody(f,
      "<clipPath id=\"c\"><text x=\"0\" y=\"80\" style=\"clip-path: inset(10px) fill-box\">AB</text></clipPath><rect width=\"300\" height=\"100\" clip-path=\"url(#c)\"/>",
      shape));
  EXPECT_EQ(shape.Refusals(), (size_t) 0);
  EXPECT_EQ(InnerClipsOfFirstMember(shape), 1) << "a basic shape on the text";
  ASSERT_TRUE(LowerBody(f,
      "<defs><text id=\"t\">AB</text></defs><clipPath id=\"c\"><use href=\"#t\" x=\"5\" y=\"80\"/></clipPath><rect width=\"300\" height=\"100\" clip-path=\"url(#c)\"/>",
      used));
  EXPECT_EQ(used.Refusals(), (size_t) 0) << "a use of text in a clipPath is the text's outlines";
  ASSERT_GE(used.Items(), (size_t) 3);
  EXPECT_EQ(used.Item(0).kind, GSHSCENE_ITEM_CLIP_PUSH);
  ASSERT_TRUE(LowerBody(f,
      "<defs><text id=\"t\">AB</text></defs><clipPath id=\"c\"><use href=\"#t\" x=\"5\" y=\"80\" style=\"clip-path: inset(10px) fill-box\"/></clipPath>"
      "<rect width=\"300\" height=\"100\" clip-path=\"url(#c)\"/>",
      used_clip));
  EXPECT_EQ(used_clip.Refusals(), (size_t) 0);
  EXPECT_EQ(InnerClipsOfFirstMember(used_clip), 1) << "the use's own clip, around the text it draws";
}

TEST(LowerText, EmAndExInAListOfPositionsAreTheFontSizeAndHalfOfIt) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerText(f, "x=\"0.5em\" y=\"50\" dx=\"1ex\"", "A", l));
  ASSERT_TRUE(ReadRun(l, 0, run));
  EXPECT_DOUBLE_EQ(run.glyphs[0].x, 100.0);  // half of 100, then half of 100
}

TEST(LowerText, ATextPathThatNamesWhatIsNoShapeHasNoCharacters) {
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerBody(f, "<text id=\"t\">A</text><text y=\"50\">B<textPath href=\"#t\">C</textPath></text>", l));
  ASSERT_GE(l.Items(), (size_t) 2);
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(ReadRun(l, 1, run));
  EXPECT_EQ(run.glyph_count, (size_t) 1);  // only the B
}

TEST(LowerText, TheDataOfATextPathsPathAttributeIsThePathAndIsPreferredToItsHref) {
  Fonts f;
  Lowered l;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerBody(f, "<path id=\"p\" d=\"M 0 10 L 100 10\"/><text><textPath href=\"#p\" path=\"M 10 50 L 110 50\">A</textPath></text>", l));
  ASSERT_GE(l.Items(), (size_t) 2);
  ASSERT_TRUE(ReadRun(l, 1, run));
  EXPECT_NEAR(run.glyphs[0].y, 50.0, 1e-9);  // the path attribute's line, not the href's
  EXPECT_NEAR(run.glyphs[0].x, 10.0, 1e-9);
}

TEST(LowerText, TextOnARectIsSetAlongItsOutlineAndADecorationOnAPathIsCutAtEachGlyph) {
  Fonts f;
  Lowered rect, line, plain;
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(LowerBody(f, "<rect id=\"r\" x=\"10\" y=\"50\" width=\"100\" height=\"80\"/><text><textPath href=\"#r\">A</textPath></text>", rect));
  EXPECT_EQ(rect.Refusals(), (size_t) 0);
  ASSERT_GE(rect.Items(), (size_t) 2);
  ASSERT_TRUE(ReadRun(rect, 1, run));
  EXPECT_NEAR(run.glyphs[0].y, 50.0, 1e-9);  // the outline starts at the top left corner and runs right
  ASSERT_TRUE(LowerBody(f, "<path id=\"p\" d=\"M 10 50 L 310 50\"/><text text-decoration=\"underline\"><textPath href=\"#p\">AB</textPath></text>", line));
  EXPECT_EQ(line.Refusals(), (size_t) 0);
  ASSERT_TRUE(LowerBody(f, "<path id=\"p\" d=\"M 10 50 L 310 50\"/><text><textPath href=\"#p\">AB</textPath></text>", plain));
  EXPECT_GT(line.Items(), plain.Items());  // a line for each glyph on the path
}

TEST(LowerText, ADecorationOverGlyphsOnDifferentBaselinesOrTurnedIsAPieceForEachGlyph) {
  Fonts f;
  Lowered flat, dy, turned;
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"50\" text-decoration=\"underline\"", "AB", flat));
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"50\" dy=\"0 10\" text-decoration=\"underline\"", "AB", dy));
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"50\" rotate=\"0 20\" text-decoration=\"underline\"", "AB", turned));
  EXPECT_EQ(flat.Refusals() + dy.Refusals() + turned.Refusals(), (size_t) 0);
  EXPECT_EQ(dy.Items(), flat.Items() + 1);      // one line across both glyphs, or one under each
  EXPECT_GT(turned.Items(), flat.Items() + 1);  // a piece for each glyph, and the turned glyph a run of its own
}

namespace {

/** The font set of tests/data/fonts-color: one face with no outlines whose strike of PNG pictures (CBDT, as Noto Color Emoji is) carries the
 * glyphs of U+0041 to U+0049, and not U+004A (glyph 10), which is in the face and in no strike. */
struct ColorFonts {
  GFNT_FontSet * set = nullptr;
  GVEC_Fonts * fonts = nullptr;
  ColorFonts() {
    const char * dirs[] = {"tests/data/fonts-color"};
    EXPECT_EQ(gfnt_fontset_scan(dirs, 1, nullptr, 0, nullptr, &set, nullptr), GFNT_OK);
    EXPECT_EQ(gvec_fonts_new(set, nullptr, &fonts), GVEC_OK);
  }
  ~ColorFonts() {
    gvec_fonts_free(fonts);
    gfnt_fontset_free(set);
  }
};

size_t ImageFillsOf(const Lowered & l) {
  size_t n = 0;
  for (size_t i = 0; i < l.Items(); i++) {
    n += l.Item(i).kind == GSHSCENE_ITEM_FILL && l.Item(i).paint.kind == GSHSCENE_PAINT_IMAGE;
  }
  return n;
}

void LowerColor(ColorFonts & f, const std::string & content, Lowered & l, const GVEC_Limits * limits = nullptr) {
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  LoadSvg(Svg("width=\"400\" height=\"200\" font-size=\"24\" font-family=\"Ghoti Fixture Color Strikes\"", "<text x=\"10\" y=\"50\">" + content + "</text>"),
      l.loaded, 0, 0, limits);
  LowerBoth(l.loaded, l, &options);
}

}  // namespace

TEST(LowerText, AGlyphOfAColourStrikeIsAnImageFillAndAGlyphTheStrikeLacksIsBlankNotMissing) {
  ColorFonts f;
  Lowered l;
  LowerColor(f, "AB", l);
  EXPECT_EQ(ImageFillsOf(l), (size_t) 2) << "one picture for each glyph";
  EXPECT_EQ(l.Refusals(), (size_t) 0);
  Lowered blank;
  LowerColor(f, "J", blank);
  EXPECT_EQ(blank.Items(), (size_t) 0) << "glyph 10 is in no strike: nothing to draw";
  EXPECT_EQ(blank.Refusals(), (size_t) 0) << "and not a missing glyph";
  Lowered mixed;
  LowerColor(f, "AJA", mixed);
  EXPECT_EQ(ImageFillsOf(mixed), (size_t) 2) << "the blank glyph between is skipped, the pictures around it drawn";
  EXPECT_EQ(mixed.Refusals(), (size_t) 0);
}

TEST(LowerText, ThePicturesOfColourGlyphsCountAgainstTheDecodedBytesBudget) {
  ColorFonts f;
  Lowered whole;
  LowerColor(f, "A", whole);
  ASSERT_EQ(ImageFillsOf(whole), (size_t) 1);
  GVEC_Limits limits;
  gvec_limits_default(&limits);
  limits.max_image_decoded_bytes = 1;
  Lowered tiny;
  LowerColor(f, "A", tiny, &limits);
  EXPECT_NE(tiny.Refusal(GVEC_LOWER_LIMIT), nullptr);
  EXPECT_EQ(ImageFillsOf(tiny), (size_t) 0);
}

namespace {

struct ColorPlace {
  uint32_t width = 0, height = 0;
  double scale_x = 0, scale_y = 0, tx = 0, ty = 0;
};

/** The picture of the first glyph of "A" at @p size (the origin is (10, 50)): its pixels and the map of them into the text's space. */
ColorPlace PlaceOfA(ColorFonts & f, const char * size, const char * family = "Ghoti Fixture Color Strikes") {
  ColorPlace out;
  Lowered l;
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  LoadSvg(Svg(std::string("width=\"400\" height=\"200\" font-size=\"") + size + "\" font-family=\"" + family + "\"",
                "<text x=\"10\" y=\"50\">A</text>"), l.loaded, 0, 0, nullptr);
  LowerBoth(l.loaded, l, &options);
  GSHSCENE_Image_Paint ip;
  GSHSCENE_Image_Info info;
  if (l.Items() >= 1 && gshscene_resource_image_paint(l.Item(0).paint.resource, &ip) == GSHSCENE_OK &&
      gshscene_resource_image(ip.image, &info) == GSHSCENE_OK) {
    out.width = info.width;
    out.height = info.height;
    out.scale_x = ip.map.m[0][0];
    out.scale_y = ip.map.m[1][1];
    out.tx = ip.map.t[0];
    out.ty = ip.map.t[1];
  }
  return out;
}

}  // namespace

TEST(LowerText, AColourGlyphsPictureIsScaledByTheSizeOverThePpemOfItsStrikeAndPlacedByItsBearings) {
  ColorFonts f;
  // The strikes are 16 and 24 ppem; A's bearings are (1, 11) in the first and (2, 17) in the second.
  ColorPlace at16 = PlaceOfA(f, "16");
  EXPECT_EQ(at16.width, 10u);
  EXPECT_EQ(at16.height, 12u);
  EXPECT_EQ(at16.scale_x, 1.0);
  EXPECT_EQ(at16.scale_y, 1.0);
  EXPECT_EQ(at16.tx, 11.0) << "x plus the bearing";
  EXPECT_EQ(at16.ty, 39.0) << "y minus the bearing above the baseline";
  ColorPlace at24 = PlaceOfA(f, "24");
  EXPECT_EQ(at24.width, 16u) << "the strike nearest the size";
  EXPECT_EQ(at24.scale_x, 1.0);
  EXPECT_EQ(at24.tx, 12.0);
  EXPECT_EQ(at24.ty, 33.0);
  ColorPlace at32 = PlaceOfA(f, "32");
  EXPECT_EQ(at32.width, 16u) << "past the largest strike, the largest";
  EXPECT_NEAR(at32.scale_x, 32.0 / 24.0, 1e-12);
  EXPECT_NEAR(at32.scale_y, 32.0 / 24.0, 1e-12);
  EXPECT_NEAR(at32.tx, 10.0 + 2.0 * 32.0 / 24.0, 1e-12);
  EXPECT_NEAR(at32.ty, 50.0 - 17.0 * 32.0 / 24.0, 1e-12);
  ColorPlace odd = PlaceOfA(f, "19.9");
  EXPECT_EQ(odd.width, 16u) << "19.9 rounds to a ppem of 20, nearer the 24 ppem strike (a tie goes to the larger) than 19 is the 16";
  // A strike whose ppem differs by axis (24 by 12 at a size of 12): each axis is scaled by the size over its own ppem.
  ColorPlace wide = PlaceOfA(f, "12", "Ghoti Fixture CBDT Sizes");
  EXPECT_EQ(wide.width, 8u);
  EXPECT_NEAR(wide.scale_x, 0.5, 1e-12);
  EXPECT_NEAR(wide.scale_y, 1.0, 1e-12);
  ColorPlace at12 = PlaceOfA(f, "12");
  EXPECT_EQ(at12.width, 10u) << "under the smallest strike, the smallest";
  EXPECT_NEAR(at12.scale_x, 0.75, 1e-12);
  EXPECT_NEAR(at12.tx, 10.0 + 0.75, 1e-12);
  EXPECT_NEAR(at12.ty, 50.0 - 11.0 * 0.75, 1e-12);
}

TEST(LowerText, TheDecodedBytesBudgetIsExactAndEveryColourGlyphDrawnTakesFromIt) {
  ColorFonts f;
  // The smallest budget a lone glyph lowers under is the bytes of its RGBA8 picture.
  size_t one = 0;
  for (size_t b = 1; b < ((size_t) 1 << 20) && one == 0; b++) {
    GVEC_Limits limits;
    gvec_limits_default(&limits);
    limits.max_image_decoded_bytes = b;
    Lowered l;
    LowerColor(f, "A", l, &limits);
    if (ImageFillsOf(l) == 1u) {
      one = b;
    }
  }
  ASSERT_NE(one, (size_t) 0);
  const ColorPlace place = PlaceOfA(f, "24");
  EXPECT_EQ(one, (size_t) place.width * place.height * 4u) << "a picture of exactly the budget is drawn";
  GVEC_Limits limits;
  gvec_limits_default(&limits);
  limits.max_image_decoded_bytes = one;
  Lowered twice;
  LowerColor(f, "AA", twice, &limits);
  EXPECT_EQ(ImageFillsOf(twice), (size_t) 1) << "the second picture is past the budget the first used";
  EXPECT_NE(twice.Refusal(GVEC_LOWER_LIMIT), nullptr);
  limits.max_image_decoded_bytes = 2 * one;
  Lowered both;
  LowerColor(f, "AA", both, &limits);
  EXPECT_EQ(ImageFillsOf(both), (size_t) 2);
  EXPECT_EQ(both.Refusals(), (size_t) 0);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

namespace {

/** The region of the filter of the first filtered group of the list. */
bool RegionOf(const Lowered & l, double region[4]) {
  for (size_t i = 0; i < l.Items(); i++) {
    const GSHSCENE_Item & it = l.Item(i);
    GSHSCENE_Filter f;
    if (it.kind == GSHSCENE_ITEM_GROUP_PUSH && it.group.filter && gshscene_resource_filter(it.group.filter, &f) == GSHSCENE_OK) {
      for (int k = 0; k < 4; k++) {
        region[k] = f.region[k];
      }
      return true;
    }
  }
  return false;
}

bool LowerFiltered(Fonts & f, const std::string & text_attributes, Lowered & l) {
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\" font-family=\"sans-serif\"",
               "<defs><filter id=\"f\" x=\"0\" y=\"0\" width=\"1\" height=\"1\"><feFlood flood-color=\"green\"/></filter></defs>"
               "<text x=\"10\" y=\"150\" filter=\"url(#f)\" " + text_attributes + ">AB</text>"),
           l, 0, 0, &options);
  return l.Refusals() == 0;
}

}  // namespace

TEST(LowerText, AFilterInTheUnitsOfTheBoxIsPlacedInTheBoxOfTheTextsGlyphs) {
  // The box of a `text` is its glyphs' cells; a filter at x=0 y=0 width=1 height=1 of it is that box. The text used to have no inner box, so
  // the region had no size and the text, filter and all, was not rendered (text/text/filter-bbox: every engine draws the flood over the text).
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerFiltered(f, "", l));
  double region[4];
  ASSERT_TRUE(RegionOf(l, region)) << "the text is drawn through its filter";
  EXPECT_EQ(region[0], 10.0);
  EXPECT_EQ(region[2], 120.0) << "two glyphs of 60";
}

TEST(LowerText, TheBoxOfTextHoldsTheSpacingBetweenGlyphsAndNotAfterTheLastOne) {
  // CSS Text: letter-spacing adds no space before or after the text, only between (text/letter-spacing/filter-bbox).
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerFiltered(f, "letter-spacing=\"20\"", l));
  double region[4];
  ASSERT_TRUE(RegionOf(l, region));
  EXPECT_EQ(region[0], 10.0);
  EXPECT_EQ(region[2], 140.0) << "120 of glyphs and 20 between them, not 160";
}

TEST(LowerText, TheBoxOfVerticalTextHoldsTheSpacingBetweenGlyphsAndNotAfterTheLastOne) {
  Fonts f;
  Lowered plain, spaced;
  ASSERT_TRUE(LowerFiltered(f, "writing-mode=\"tb\"", plain));
  ASSERT_TRUE(LowerFiltered(f, "writing-mode=\"tb\" letter-spacing=\"20\"", spaced));
  double a[4], b[4];
  ASSERT_TRUE(RegionOf(plain, a));
  ASSERT_TRUE(RegionOf(spaced, b));
  EXPECT_EQ(b[3] - a[3], 20.0) << "one gap between two glyphs, not two";
  EXPECT_EQ(b[2], a[2]);
}

namespace {

/** A text with a filter (a flood in the units of the box) on the part of it that `inner` is. */
bool LowerSpanFiltered(Fonts & f, const std::string & inner, Lowered & l, const std::string & more_defs = "") {
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\" font-family=\"sans-serif\"",
               "<defs><filter id=\"f\" x=\"0\" y=\"0\" width=\"1\" height=\"1\"><feFlood flood-color=\"green\"/></filter>" + more_defs + "</defs>" +
               "<text x=\"10\" y=\"150\">" + inner + "</text>"),
           l, 0, 0, &options);
  return l.Refusals() == 0;
}

size_t FilteredGroups(const Lowered & l) {
  size_t n = 0;
  for (size_t i = 0; i < l.Items(); i++) {
    const GSHSCENE_Item & it = l.Item(i);
    if (it.kind == GSHSCENE_ITEM_GROUP_PUSH && it.group.filter) {
      n++;
    }
  }
  return n;
}

}  // namespace

namespace {

/** The font size of the run of `<text font-size=VALUE>A</text>` under a root of 100 (the test face: 1000 units to the em, a glyph 600 wide). */
double SizeOf(Fonts & f, const std::string & value) {
  Lowered l;
  if (!LowerText(f, "font-size=\"" + value + "\"", "A", l)) {
    return -1;
  }
  GSHSCENE_Glyph_Run run;
  return ReadRun(l, 0, run) ? run.size : -2;
}

}  // namespace

TEST(LowerText, TheAdvanceOfZeroIsTheFacesAndNotHalfAnEm) {
  // `ch` is the advance of "0" in the font the parent has (CSS Values 4); the test face's is 600 units, and half an em is the fallback for a font that has none.
  Fonts f;
  EXPECT_DOUBLE_EQ(SizeOf(f, "2ch"), 120.0);
}

TEST(LowerText, TheNormalLineHeightIsTheFacesAscentDescentAndGap) {
  // `lh` of a `normal` line height: 800 and 200 units of the test face make one em, where the fallback is 1.2.
  Fonts f;
  EXPECT_DOUBLE_EQ(SizeOf(f, "1lh"), 100.0);
}

TEST(LowerText, TheXHeightAndTheCapHeightAreTheFaces) {
  Fonts f;
  EXPECT_DOUBLE_EQ(SizeOf(f, "1ex"), 50.0);
  EXPECT_DOUBLE_EQ(SizeOf(f, "1cap"), 70.0);
}

namespace {

/** Copies of the test face, each with `OS/2` and `hmtx` changed, as the font set of a directory of their own, with `sans-serif` for their family. */
struct PatchedFonts {
  struct Face {
    const char * file;
    unsigned selection;  ///< `fsSelection`
    unsigned advance;    ///< Of every glyph.
    unsigned x_height, cap_height;
  };
  GFNT_FontSet * set = nullptr;
  GVEC_Fonts * fonts = nullptr;
  std::string dir;
  PatchedFonts(const std::string & name, const std::vector<Face> & faces) : dir("build/" + name) {
    std::ifstream in("tests/data/fonts/vector-test.ttf", std::ios::binary);
    const std::vector<unsigned char> upright((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_FALSE(upright.empty());
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    for (const Face & face : faces) {
      std::vector<unsigned char> b = upright;
      const auto get16 = [&](size_t at) { return (size_t) ((b[at] << 8) | b[at + 1]); };
      const auto put16 = [&](size_t at, unsigned v) {
        b[at] = (unsigned char) (v >> 8);
        b[at + 1] = (unsigned char) v;
      };
      const auto table = [&](const char * tag) {
        for (size_t i = 0; i < get16(4); i++) {
          const size_t record = 12 + 16 * i;
          if (memcmp(&b[record], tag, 4) == 0) {
            return (get16(record + 8) << 16) | get16(record + 10);
          }
        }
        ADD_FAILURE() << "no table " << tag;
        return (size_t) 0;
      };
      const size_t os2 = table("OS/2"), hmtx = table("hmtx"), hhea = table("hhea");
      put16(os2, 4);  // the version that has the oblique bit
      put16(os2 + 62, face.selection);
      put16(os2 + 86, face.x_height);
      put16(os2 + 88, face.cap_height);
      for (size_t g = 0; g < get16(hhea + 34); g++) {
        put16(hmtx + 4 * g, face.advance);
      }
      std::ofstream(dir + "/" + face.file, std::ios::binary).write((const char *) b.data(), (std::streamsize) b.size());
    }
    const char * dirs[] = {dir.c_str()};
    static const GFNT_FontAlias aliases[] = {{"sans-serif", "Vector Test"}};
    EXPECT_EQ(gfnt_fontset_scan(dirs, 1, aliases, 1, nullptr, &set, nullptr), GFNT_OK);
    EXPECT_EQ(gvec_fonts_new(set, nullptr, &fonts), GVEC_OK);
  }
  ~PatchedFonts() {
    gvec_fonts_free(fonts);
    gfnt_fontset_free(set);
    std::filesystem::remove_all(dir);
  }
  /** The font size of the run of `<text font-size=VALUE>A</text>` under a root of 100 with the attributes `root`. */
  double SizeOf(const std::string & value, const std::string & root = "") {
    GVEC_Lower_Options options;
    memset(&options, 0, sizeof options);
    options.fonts = fonts;
    Lowered l;
    LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\" font-family=\"sans-serif\" " + root, "<text font-size=\"" + value + "\">A</text>"), l, 0, 0, &options);
    GSHSCENE_Glyph_Run run;
    return ReadRun(l, 0, run) ? run.size : -1;
  }
};

}  // namespace

TEST(LowerText, TheCapHeightOfAFaceThatHasNoneIsItsAscentAndTheXHeightHalfAnEm) {
  // CSS Values 4, 6.1.1: the ascent, 800 units of the test face, stands for the cap height.
  PatchedFonts f("nocap-fixture", {{"nocap.ttf", 0x0040, 600, 0, 0}});
  EXPECT_DOUBLE_EQ(f.SizeOf("1cap"), 80.0);
  EXPECT_DOUBLE_EQ(f.SizeOf("1ex"), 50.0);
}

TEST(LowerText, AMetricOfAnObliqueTextIsReadOfTheObliqueFaceAndNotOfTheItalic) {
  // Three faces of one family that differ in the advance of every glyph.
  PatchedFonts f("slant-fixture", {{"upright.ttf", 0x0040, 600, 500, 700}, {"italic.ttf", 0x0001, 700, 500, 700}, {"oblique.ttf", 0x0200, 800, 500, 700}});
  EXPECT_DOUBLE_EQ(f.SizeOf("1ch", "font-style=\"normal\""), 60.0);
  EXPECT_DOUBLE_EQ(f.SizeOf("1ch", "font-style=\"italic\""), 70.0);
  EXPECT_DOUBLE_EQ(f.SizeOf("1ch", "font-style=\"oblique\""), 80.0);
}

TEST(LowerText, TheAdvanceOfZeroSetUprightInAVerticalLineIsOneEm) {
  // `text-orientation` is CSS only (SVG 2 has no presentation attribute of that name).
  Fonts f;
  const struct {
    const char * root;
    double size;
  } rows[] = {{"writing-mode=\"vertical-rl\" style=\"text-orientation: upright\"", 100.0},
      {"writing-mode=\"vertical-lr\" style=\"text-orientation: upright\"", 100.0},
      {"writing-mode=\"vertical-rl\" style=\"text-orientation: mixed\"", 60.0},
      {"writing-mode=\"horizontal-tb\" style=\"text-orientation: upright\"", 60.0}};
  for (const auto & row : rows) {
    Lowered l;
    ASSERT_TRUE(LowerText(f, "font-size=\"1ch\"", "A", l, row.root)) << row.root;
    GSHSCENE_Glyph_Run run;
    ASSERT_TRUE(ReadRun(l, 0, run)) << row.root;
    EXPECT_NEAR(run.size, row.size, 1e-9) << row.root;
  }
}

TEST(LowerText, TheAdvanceOfAnIdeographTheFaceLacksIsOneEm) {
  Fonts f;
  EXPECT_DOUBLE_EQ(SizeOf(f, "1ic"), 100.0);
}

TEST(LowerText, AFilterOnASpanIsPlacedInTheBoxOfThatSpansGlyphsOnly) {
  // A filter on a `tspan` is applied to the span's own glyphs, in the units of their box (text/tspan/with-filter: Chromium and the corpus's
  // reference blur the span; it used to be dropped and the span drawn as it was).  "A" is outside the filter: the region starts at "B".
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerSpanFiltered(f, "A<tspan filter=\"url(#f)\">B</tspan>", l));
  EXPECT_EQ(FilteredGroups(l), (size_t) 1);
  double region[4];
  ASSERT_TRUE(RegionOf(l, region));
  EXPECT_EQ(region[0], 70.0) << "after the 60 of \"A\", from x 10";
  EXPECT_EQ(region[2], 60.0) << "one glyph";
}

TEST(LowerText, AFilterOnASpanHoldsTheSpansInsideIt) {
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerSpanFiltered(f, "A<tspan filter=\"url(#f)\">B<tspan>C</tspan></tspan>", l));
  EXPECT_EQ(FilteredGroups(l), (size_t) 1) << "one group for the span and the span inside it";
  double region[4];
  ASSERT_TRUE(RegionOf(l, region));
  EXPECT_EQ(region[0], 70.0);
  EXPECT_EQ(region[2], 120.0) << "two glyphs";
}

TEST(LowerText, TheOpacityOfAFilteredSpanIsOnTheGroupOfItsFilter) {
  // The opacity applies to the filtered result (Filter Effects 1), not to the glyphs under the filter.
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerSpanFiltered(f, "A<tspan filter=\"url(#f)\" opacity=\"0.5\">B</tspan>", l));
  bool found = false;
  for (size_t i = 0; i < l.Items(); i++) {
    const GSHSCENE_Item & it = l.Item(i);
    if (it.kind == GSHSCENE_ITEM_GROUP_PUSH && it.group.filter) {
      EXPECT_DOUBLE_EQ(it.group.opacity, 0.5);
      found = true;
    }
  }
  EXPECT_TRUE(found);
}

TEST(LowerText, AFilterOnATextPathIsPlacedInTheBoxOfTheGlyphsWhereThePathPutsThem) {
  // The glyphs' cells are along the line, unplaced; on a path the box is of the cells turned to the path (text/textPath/with-filter).
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerSpanFiltered(f, "<textPath href=\"#p\" filter=\"url(#f)\">AB</textPath>", l, "<path id=\"p\" d=\"M 10 100 L 210 100\"/>"));
  EXPECT_EQ(FilteredGroups(l), (size_t) 1);
  double region[4];
  ASSERT_TRUE(RegionOf(l, region));
  EXPECT_NEAR(region[0], 20.0, 1e-6) << "the path starts at x 10, and the text's x of 10 is along it";
  EXPECT_NEAR(region[2], 120.0, 1e-6) << "two glyphs of 60 along a line";
}

TEST(LowerText, AFilterOnASpanInsideASpanThatHasOneIsRefused) {
  Fonts f;
  Lowered l;
  EXPECT_FALSE(LowerSpanFiltered(f, "<tspan filter=\"url(#f)\">A<tspan filter=\"url(#f)\">B</tspan></tspan>", l));
  EXPECT_EQ(l.Refusals(), (size_t) 1);
}

TEST(LowerText, AMarkShapedAsAGlyphOfItsOwnTurnsAboutTheOriginOfItsBase) {
  // The face shapes "A" and U+0301 as two glyphs of one cluster; the rotate list gives the cluster one angle, and both turn about the base's
  // origin, so they are one run under one map (text/text/rotate-with-multiple-values-and-complex-text: the mark used to turn about its own origin).
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\" rotate=\"30\"", "A\xCC\x81", l));
  size_t fills = 0;
  for (size_t i = 0; i < l.Items(); i++) {
    fills += l.Item(i).kind == GSHSCENE_ITEM_FILL ? 1 : 0;
  }
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(ReadRun(l, 0, run));
  ASSERT_EQ(run.glyph_count, (size_t) 2) << "the face has a glyph for the mark";
  EXPECT_EQ(fills, (size_t) 1) << "the base and its mark are one run, turned about one origin";
}

TEST(LowerText, ADescendantWithATextLengthOfItsOwnIsOneUnitOfTheSpacingOfItsAncestorsAndKeepsItsOwnGlyphsTogether) {
  // SVG 2, 11.5 step 5: a resolved descendant "is treated as if it were a single typographic character", and 11.2.1: its own textLength controls its
  // characters. "BC" is 120 wide and takes 30, so C starts 90 before where it would; "A" and the span are two units, and the 300 asked of the text
  // is the 120 of the glyphs' extent and 180 between the two units, which moves both glyphs of the span together (text/textLength/on-text-and-tspan:
  // this used to spread the span's glyphs too and so undo its length).
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"50\" textLength=\"300\"", "A<tspan textLength=\"30\">BC</tspan>", l));
  std::vector<double> xs;
  for (size_t i = 0; i < l.Items(); i++) {
    GSHSCENE_Glyph_Run run;
    if (ReadRun(l, i, run)) {
      for (size_t g = 0; g < run.glyph_count; g++) {
        xs.push_back(run.glyphs[g].x);
      }
    }
  }
  ASSERT_EQ(xs.size(), (size_t) 3);
  EXPECT_EQ(xs[0], 0.0);
  EXPECT_EQ(xs[1], 240.0) << "B: 60 on, and the 180 of the one gap";
  EXPECT_EQ(xs[2], 210.0) << "C: 30 behind B, as the span's own textLength made it";
}

TEST(LowerText, TheSpacingATextLengthSpreadsIsTakenByTheLastGlyphOfTheSpanToo) {
  // "BB" is 120 wide; textLength 300 spreads 180 between the two (the second B starts 180 on) and the last B's advance takes it too, so the C after
  // the span starts 180 further than the span's own end, as Chromium, resvg and the corpus's reference place it (textLength/on-a-single-tspan).
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"50\"", "A<tspan textLength=\"300\">BB</tspan>C", l));
  std::vector<double> xs;
  for (size_t i = 0; i < l.Items(); i++) {
    GSHSCENE_Glyph_Run run;
    if (ReadRun(l, i, run)) {
      for (size_t g = 0; g < run.glyph_count; g++) {
        xs.push_back(run.glyphs[g].x);
      }
    }
  }
  ASSERT_EQ(xs.size(), (size_t) 4);
  EXPECT_EQ(xs[0], 0.0);
  EXPECT_EQ(xs[1], 60.0);
  EXPECT_EQ(xs[2], 300.0);
  EXPECT_EQ(xs[3], 540.0) << "60 + 120 of glyphs + 180 between + 180 after the last";
}


TEST(LowerText, TextTransformMapsTheCharactersBeforeTheyAreShaped) {
  Fonts f;
  GSHSCENE_Glyph_Run a, b;
  auto glyphs = [&](const std::string & attributes, const std::string & content, GSHSCENE_Glyph_Run & run, Lowered & l) {
    ASSERT_TRUE(LowerText(f, attributes, content, l));
    ASSERT_TRUE(ReadRun(l, 0, run));
  };
  Lowered la, lb, lc, ld, le, lf;
  glyphs("style=\"text-transform: uppercase\"", "ab cd", a, la);
  glyphs("", "AB CD", b, lb);
  ASSERT_EQ(a.glyph_count, b.glyph_count);
  for (size_t i = 0; i < a.glyph_count; i++) {
    EXPECT_EQ(a.glyphs[i].id, b.glyphs[i].id) << i;
  }
  glyphs("style=\"text-transform: lowercase\"", "AB CD", a, lc);
  glyphs("", "ab cd", b, ld);
  for (size_t i = 0; i < a.glyph_count; i++) {
    EXPECT_EQ(a.glyphs[i].id, b.glyphs[i].id) << i;
  }
  // capitalize makes the first letter of each word a capital and leaves the rest
  glyphs("style=\"text-transform: capitalize\"", "ab cD", a, le);
  glyphs("", "Ab CD", b, lf);
  ASSERT_EQ(a.glyph_count, b.glyph_count);
  for (size_t i = 0; i < a.glyph_count; i++) {
    EXPECT_EQ(a.glyphs[i].id, b.glyphs[i].id) << i;
  }
  // a mapping can make more characters than it had: the full mappings, not the simple ones
  Lowered sharp;
  glyphs("style=\"text-transform: uppercase\"", "stra\xC3\x9F" "e", a, sharp);
  EXPECT_EQ(a.glyph_count, (size_t) 7) << "straSSe";
  // full-width puts the ASCII characters at U+FF01..U+FF5E, which the test face does not have: they are drawn as the box of a missing glyph (the exact offset is not testable without a face that has them, and none is in the repository)
  Lowered full;
  glyphs("style=\"text-transform: full-width\"", "ab", a, full);
  ASSERT_EQ(a.glyph_count, (size_t) 2);
  EXPECT_EQ(a.glyphs[0].id, (uint32_t) 0);
  EXPECT_EQ(a.glyphs[1].id, (uint32_t) 0);
}

// A span whose characters no font has was refused, and the whole text with it, though the same characters beside one the font has were drawn as missing glyphs.
TEST(LowerText, ACharacterNoFontHasIsAMissingGlyphAlsoWhereItsSpanHasNoOther) {
  Fonts f;
  Lowered together, apart, whole;
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\"", "A&#x5D1;B", together));
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\"", "A<tspan fill=\"red\">&#x5D1;</tspan>B", apart));
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\"", "&#x5D1;&#x4ECA;", whole));
  EXPECT_EQ(together.Refusals() + apart.Refusals() + whole.Refusals(), (size_t) 0);
  ASSERT_EQ(apart.Items(), (size_t) 3) << "the letters and the box between them";
  EXPECT_EQ(whole.Items(), (size_t) 1);
}

// The capital of U+0390, two bytes of UTF-8, is three characters: the room the text's characters are given was one for each byte, and the ones past it were
// written over what comes after them in memory, the decorations of the text first.
TEST(LowerText, ATextHasRoomForAllTheCharactersItsCapitalsAre) {
  Fonts f;
  std::string small = "A", capital = "A";
  for (int i = 0; i < 200; i++) {
    small += "\xCE\x90";
    capital += "\xCE\x99\xCC\x88\xCC\x81";
  }
  Lowered mapped, written;
  ASSERT_TRUE(LowerText(f, "text-decoration=\"underline\" style=\"text-transform: uppercase\"", "<tspan text-decoration=\"overline\">" + small + "</tspan>", mapped));
  ASSERT_TRUE(LowerText(f, "text-decoration=\"underline\"", "<tspan text-decoration=\"overline\">" + capital + "</tspan>", written));
  ASSERT_EQ(mapped.Items(), written.Items());
  size_t runs = 0;
  for (size_t i = 0; i < mapped.Items(); i++) {
    GSHSCENE_Glyph_Run a, b;
    if (gshscene_resource_glyph_run(mapped.Item(i).resource, &a) != GSHSCENE_OK) {
      EXPECT_EQ(mapped.Item(i).kind, written.Item(i).kind) << i;
      continue;
    }
    ASSERT_TRUE(ReadRun(written, i, b));
    ASSERT_EQ(a.glyph_count, b.glyph_count);
    for (size_t g = 0; g < a.glyph_count; g++) {
      ASSERT_EQ(a.glyphs[g].id, b.glyphs[g].id) << g;
      ASSERT_EQ(a.glyphs[g].x, b.glyphs[g].x) << g;
    }
    runs++;
  }
  EXPECT_GE(runs, (size_t) 1);
}

namespace {

std::vector<unsigned char> FileBytes(const std::string & path) {
  std::vector<unsigned char> bytes;
  FILE * f = std::fopen(path.c_str(), "rb");
  if (!f) {
    ADD_FAILURE() << "cannot open " << path;
    return bytes;
  }
  unsigned char buffer[4096];
  size_t n;
  while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) {
    bytes.insert(bytes.end(), buffer, buffer + n);
  }
  std::fclose(f);
  return bytes;
}

std::string Base64(const std::vector<unsigned char> & bytes) {
  static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (size_t i = 0; i < bytes.size(); i += 3) {
    unsigned v = (unsigned) bytes[i] << 16 | (i + 1 < bytes.size() ? (unsigned) bytes[i + 1] << 8 : 0) | (i + 2 < bytes.size() ? bytes[i + 2] : 0u);
    out += table[v >> 18 & 63];
    out += table[v >> 12 & 63];
    out += i + 1 < bytes.size() ? table[v >> 6 & 63] : '=';
    out += i + 2 < bytes.size() ? table[v & 63] : '=';
  }
  return out;
}

/** The advance of the second glyph of "AA" in `font-size` 100: 60 in the regular face of the test font, 70 in the bold one. */
bool SecondAdvance(Fonts & f, const std::string & style, const std::string & attributes, double * advance) {
  Lowered l;
  if (!LowerText(f, attributes, "AA", l, "", style)) {
    return false;
  }
  GSHSCENE_Glyph_Run run;
  if (!ReadRun(l, 0, run) || run.glyph_count != 2) {
    return false;
  }
  *advance = run.glyphs[1].x - run.glyphs[0].x;
  return true;
}

}  // namespace

TEST(LowerText, AFontFaceRuleOfTheDocumentGivesTheFaceOfAFamilyTheFontsDoNotHave) {
  Fonts f;
  const std::string bold = Base64(FileBytes("tests/data/fonts/vector-test-bold.ttf"));
  double advance = 0;
  // the family `Embedded` is in no font of the caller: its text is the fonts' own serif (60)
  ASSERT_TRUE(SecondAdvance(f, "", "font-family=\"Embedded\"", &advance));
  EXPECT_EQ(advance, 60.0);
  // the document's rule gives it the bold face of the test font, from a data: URI (70)
  const std::string rule = "@font-face { font-family: Embedded; src: url(data:font/ttf;base64," + bold + ") format(\"truetype\"); }";
  ASSERT_TRUE(SecondAdvance(f, rule, "font-family=\"Embedded\"", &advance));
  EXPECT_EQ(advance, 70.0);
  // a family named after it in a list comes first, and the name is matched without regard to case
  ASSERT_TRUE(SecondAdvance(f, rule, "font-family=\"embedded, sans-serif\"", &advance));
  EXPECT_EQ(advance, 70.0);
  // a source that is not a font is passed over for the next
  const std::string second = "@font-face { font-family: Embedded; src: url(data:font/ttf;base64,AAAA), url(data:font/ttf;base64," + bold + "); }";
  ASSERT_TRUE(SecondAdvance(f, second, "font-family=\"Embedded\"", &advance));
  EXPECT_EQ(advance, 70.0);
  // a rule with a unicode-range that does not hold the character is not used for it
  const std::string ranged = "@font-face { font-family: Embedded; unicode-range: U+0061-007A; src: url(data:font/ttf;base64," + bold + "); }";
  ASSERT_TRUE(SecondAdvance(f, ranged, "font-family=\"Embedded\"", &advance));
  EXPECT_EQ(advance, 60.0) << "the range is the lowercase letters, and the text is `AA`";
  // among the rules of a family the one nearest the weight asked for is used
  const std::string regular = Base64(FileBytes("tests/data/fonts/vector-test.ttf"));
  const std::string two = "@font-face { font-family: Embedded; font-weight: 400; src: url(data:font/ttf;base64," + regular + "); }"
                          "@font-face { font-family: Embedded; font-weight: 700; src: url(data:font/ttf;base64," + bold + "); }";
  ASSERT_TRUE(SecondAdvance(f, two, "font-family=\"Embedded\" font-weight=\"400\"", &advance));
  EXPECT_EQ(advance, 60.0);
  ASSERT_TRUE(SecondAdvance(f, two, "font-family=\"Embedded\" font-weight=\"700\"", &advance));
  EXPECT_EQ(advance, 70.0);
}

TEST(LowerText, AFaceLighterThanTheWeightAskedForIsEmboldenedByAStrokeInTheFillsPaint) {
  Fonts f;
  const std::string regular = Base64(FileBytes("tests/data/fonts/vector-test.ttf"));
  const std::string only_regular = "@font-face { font-family: Embedded; font-weight: 400; src: url(data:font/ttf;base64," + regular + "); }";
  auto items = [&](const std::string & attributes, const std::string & style, double * width) {
    Lowered l;
    EXPECT_TRUE(LowerText(f, attributes, "AB", l, "", style)) << attributes;
    if (width && l.Items() >= 2) {
      GSHSCENE_Stroke_Style stroke;
      EXPECT_EQ(gshscene_resource_stroke_style(l.Item(1).style, &stroke), GSHSCENE_OK);
      *width = stroke.width;
      EXPECT_EQ(l.Item(1).kind, GSHSCENE_ITEM_STROKE);
      EXPECT_EQ(l.Item(1).paint.rgba[0], l.Item(0).paint.rgba[0]) << "the fill's paint";
    }
    return l.Items();
  };
  double width = 0;
  EXPECT_EQ(items("font-family=\"Embedded\" font-weight=\"700\"", only_regular, &width), (size_t) 2) << "the fill and the stroke that grows it";
  EXPECT_NEAR(width, 100.0 / 32.0, 1e-9) << "at a size of 100 the fraction is 1/32";
  EXPECT_EQ(items("font-family=\"Embedded\" font-weight=\"700\" font-size=\"20\"", only_regular, &width), (size_t) 2);
  EXPECT_NEAR(width, 20.0 * (1.0 / 24.0 + (1.0 / 32.0 - 1.0 / 24.0) * 11.0 / 27.0), 1e-9) << "between 9 and 36 the fraction is interpolated";
  EXPECT_EQ(items("font-family=\"Embedded\" font-weight=\"400\"", only_regular, nullptr), (size_t) 1) << "the weight asked for is the face's";
  EXPECT_EQ(items("font-family=\"Embedded\" font-weight=\"700\" style=\"font-synthesis-weight: none\"", only_regular, nullptr), (size_t) 1);
  EXPECT_EQ(items("font-family=\"Vector Test\" font-weight=\"700\"", "", nullptr), (size_t) 1) << "the family has a bold face, which is chosen";
  EXPECT_EQ(items("font-family=\"Vector Test Variable\" font-weight=\"700\"", "", nullptr), (size_t) 1) << "the weight axis moves";
}

// The variable face of the test font has the capital letters only; its advance is 60 at the default weight (400), 70 more at 700 less... see the
// generator: +200 units at the top of `wght` (900), -100 at the bottom (100), linear between, and the default instance in between.
TEST(LowerText, AWeightMovesTheWghtAxisOfAVariableFace) {
  Fonts f;
  double advance = 0;
  ASSERT_TRUE(SecondAdvance(f, "", "font-family=\"Vector Test Variable\"", &advance));
  EXPECT_EQ(advance, 60.0) << "the default weight is the default instance";
  ASSERT_TRUE(SecondAdvance(f, "", "font-family=\"Vector Test Variable\" font-weight=\"900\"", &advance));
  EXPECT_NEAR(advance, 80.0, 0.01) << "the top of the axis adds 200 units";
  ASSERT_TRUE(SecondAdvance(f, "", "font-family=\"Vector Test Variable\" font-weight=\"100\"", &advance));
  EXPECT_NEAR(advance, 50.0, 0.01) << "the bottom takes 100 away";
  ASSERT_TRUE(SecondAdvance(f, "", "font-family=\"Vector Test Variable\" font-weight=\"650\"", &advance));
  EXPECT_NEAR(advance, 60.0 + 0.5 * 20.0, 0.05) << "halfway up the upper half";
  // a weight beyond the axis is clamped to it
  ASSERT_TRUE(SecondAdvance(f, "", "font-family=\"Vector Test Variable\" font-weight=\"1000\"", &advance));
  EXPECT_NEAR(advance, 80.0, 0.01);
}

TEST(LowerText, FontVariationSettingsHaveTheLastWordOnAnAxis) {
  Fonts f;
  double advance = 0;
  ASSERT_TRUE(SecondAdvance(f, "", "font-family=\"Vector Test Variable\" style=\"font-variation-settings: 'wght' 900\"", &advance));
  EXPECT_NEAR(advance, 80.0, 0.01);
  // over the weight the font matching sets
  ASSERT_TRUE(SecondAdvance(f, "", "font-family=\"Vector Test Variable\" font-weight=\"100\" style=\"font-variation-settings: 'wght' 900\"", &advance));
  EXPECT_NEAR(advance, 80.0, 0.01);
  // an axis the face does not have is ignored
  ASSERT_TRUE(SecondAdvance(f, "", "font-family=\"Vector Test Variable\" style=\"font-variation-settings: 'XQRY' 5\"", &advance));
  EXPECT_EQ(advance, 60.0);
  // `normal` sets nothing
  ASSERT_TRUE(SecondAdvance(f, "", "font-family=\"Vector Test Variable\" style=\"font-variation-settings: normal\"", &advance));
  EXPECT_EQ(advance, 60.0);
}

TEST(LowerText, EachFaceOfAFallbackIsDrawnAtItsOwnLocation) {
  Fonts f;
  Lowered l;
  // `A` is in the variable face, `b` only in the static one: the static face has no axes, and the weight of 900 must not reach it
  ASSERT_TRUE(LowerText(f, "font-family=\"Vector Test Variable, Vector Test\" font-weight=\"900\"", "AbA", l));
  // a glyph run is of one face, so the three letters are three runs
  ASSERT_EQ(l.Items(), (size_t) 3);
  GSHSCENE_Glyph_Run a, b, c;
  ASSERT_TRUE(ReadRun(l, 0, a));
  ASSERT_TRUE(ReadRun(l, 1, b));
  ASSERT_TRUE(ReadRun(l, 2, c));
  EXPECT_NEAR(b.glyphs[0].x - a.glyphs[0].x, 80.0, 0.01) << "the variable face at its top weight";
  // the static face is the bold one of the test font at a weight of 900: 70, not moved by an axis it lacks
  EXPECT_NEAR(c.glyphs[0].x - b.glyphs[0].x, 70.0, 0.01);
  EXPECT_NE(a.face, b.face);
  EXPECT_EQ(a.face, c.face) << "the same face at the same location is one resource";
}

TEST(LowerText, TheFaceOfAFallbackThatIsNotTheFirstIsShapedAtItsOwnLocationToo) {
  Fonts f;
  Lowered l;
  // `b` is in the static face only, so the static face is the first the text needs; `A` is in the variable face, the second
  ASSERT_TRUE(LowerText(f, "font-family=\"Vector Test Variable, Vector Test\" font-weight=\"900\"", "bAb", l));
  ASSERT_EQ(l.Items(), (size_t) 3);
  GSHSCENE_Glyph_Run a, b, c;
  ASSERT_TRUE(ReadRun(l, 0, a));
  ASSERT_TRUE(ReadRun(l, 1, b));
  ASSERT_TRUE(ReadRun(l, 2, c));
  EXPECT_NEAR(b.glyphs[0].x - a.glyphs[0].x, 70.0, 0.01) << "the static face's advance";
  EXPECT_NEAR(c.glyphs[0].x - b.glyphs[0].x, 80.0, 0.01) << "the variable face, at its own weight though the first face has no axes";
}

TEST(LowerText, TheSameFaceAtTwoLocationsIsTwoFaceResources) {
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerText(f, "font-family=\"Vector Test Variable\"", "A<tspan font-weight=\"900\">A</tspan>A", l));
  ASSERT_EQ(l.Items(), (size_t) 3);
  GSHSCENE_Glyph_Run a, b, c;
  ASSERT_TRUE(ReadRun(l, 0, a));
  ASSERT_TRUE(ReadRun(l, 1, b));
  ASSERT_TRUE(ReadRun(l, 2, c));
  EXPECT_NE(a.face, b.face);
  EXPECT_EQ(a.face, c.face);
}

// The face's axes move the advance by (units at the end of the axis, in thousandths of the em): wdth +100 at 200 and -50 at 50, slnt -400 at -90,
// ital +300 at 1, opsz -100 at 6 (from 72, so a text of a large size is at the default).
TEST(LowerText, TheMatchedStyleMovesTheWdthSlntItalAndOpszAxes) {
  Fonts f;
  double advance = 0;
  const std::string family = "font-family=\"Vector Test Variable\" ";
  ASSERT_TRUE(SecondAdvance(f, "", family + "font-stretch=\"200%\"", &advance));
  EXPECT_NEAR(advance, 70.0, 0.01) << "wdth is the stretch";
  ASSERT_TRUE(SecondAdvance(f, "", family + "font-stretch=\"50%\"", &advance));
  EXPECT_NEAR(advance, 55.0, 0.01);
  ASSERT_TRUE(SecondAdvance(f, "", family + "font-stretch=\"ultra-expanded\"", &advance));
  EXPECT_NEAR(advance, 70.0, 0.01) << "a keyword is its percentage";
  ASSERT_TRUE(SecondAdvance(f, "", family + "font-style=\"oblique 20deg\"", &advance));
  EXPECT_NEAR(advance, 60.0 - 40.0 * 20.0 / 90.0, 0.05) << "slnt is the negated angle";
  ASSERT_TRUE(SecondAdvance(f, "", family + "font-style=\"oblique\"", &advance));
  EXPECT_NEAR(advance, 60.0 - 40.0 * 14.0 / 90.0, 0.05) << "an oblique with no angle is 14 degrees";
  // italic is the ital axis where the face has one, and then the slant is left alone
  ASSERT_TRUE(SecondAdvance(f, "", family + "font-style=\"italic\"", &advance));
  EXPECT_NEAR(advance, 90.0, 0.01);
  // the optical size is the font size, clamped to the axis: at 42 it is 30 of the 66 units below the default
  ASSERT_TRUE(SecondAdvance(f, "", family + "font-size=\"42\"", &advance));
  EXPECT_NEAR(advance, 0.042 * (600.0 - 100.0 * 30.0 / 66.0), 0.03) << "the advance is a whole number of font units";
  ASSERT_TRUE(SecondAdvance(f, "", family + "font-size=\"42\" style=\"font-optical-sizing: none\"", &advance));
  EXPECT_NEAR(advance, 0.042 * 600.0, 0.01) << "`none` leaves the axis at its default";
  ASSERT_TRUE(SecondAdvance(f, "", family, &advance));
  EXPECT_NEAR(advance, 60.0, 0.01) << "at 100 the axis is at its default";
}

TEST(LowerText, MoreVariationSettingsThanTheLoweringKeepsIsRefused) {
  Fonts f;
  Lowered l;
  std::string settings;
  for (int i = 0; i < 17; i++) {
    settings += std::string(i ? "," : "") + "'a" + char('a' + i) + "bc' 1";
  }
  EXPECT_FALSE(LowerText(f, "font-family=\"Vector Test Variable\" style=\"font-variation-settings: " + settings + "\"", "AA", l));
  EXPECT_NE(l.Refusal(GVEC_LOWER_LIMIT), nullptr);
}

TEST(LowerText, TextOrientationStandsLatinLettersUprightInVerticalText) {
  Fonts f;
  Lowered mixed, upright, sideways, legacy, legacy_sideways, horizontal;
  ASSERT_TRUE(LowerText(f, "x=\"50\" y=\"10\" writing-mode=\"tb\"", "AB", mixed));
  EXPECT_EQ(mixed.Items(), (size_t) 2) << "mixed: the letters lie on their side, one turned run each";
  ASSERT_TRUE(LowerText(f, "x=\"50\" y=\"10\" writing-mode=\"tb\" style=\"text-orientation: upright\"", "AB", upright));
  ASSERT_EQ(upright.Items(), (size_t) 1) << "upright: the letters are not turned, so they are one run";
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(ReadRun(upright, 0, run));
  ASSERT_EQ(run.glyph_count, (size_t) 2);
  EXPECT_GT(run.glyphs[1].y, run.glyphs[0].y) << "down the line";
  EXPECT_EQ(run.glyphs[0].x, run.glyphs[1].x);
  ASSERT_TRUE(LowerText(f, "x=\"50\" y=\"10\" writing-mode=\"tb\" style=\"text-orientation: sideways\"", "AB", sideways));
  EXPECT_EQ(sideways.Items(), (size_t) 2);
  // the SVG 1.1 property: 0 is upright, 90 is on the side
  ASSERT_TRUE(LowerText(f, "x=\"50\" y=\"10\" writing-mode=\"tb\" glyph-orientation-vertical=\"0\"", "AB", legacy));
  EXPECT_EQ(legacy.Items(), (size_t) 1);
  ASSERT_TRUE(LowerText(f, "x=\"50\" y=\"10\" writing-mode=\"tb\" glyph-orientation-vertical=\"90\"", "AB", legacy_sideways));
  EXPECT_EQ(legacy_sideways.Items(), (size_t) 2);
  // It is a shorthand of text-orientation (CSS Writing Modes 4), so the cascade orders the two: a style declaration of
  // text-orientation beats the presentation attribute, and `mixed` is a value like another.
  Lowered beaten, shorthand_wins, invalid;
  ASSERT_TRUE(LowerText(f, "x=\"50\" y=\"10\" writing-mode=\"tb\" glyph-orientation-vertical=\"0\" style=\"text-orientation: mixed\"", "AB", beaten));
  EXPECT_EQ(beaten.Items(), sideways.Items()) << "mixed lays Latin letters on their side";
  ASSERT_TRUE(LowerText(f, "x=\"50\" y=\"10\" writing-mode=\"tb\" style=\"text-orientation: sideways; glyph-orientation-vertical: 0deg\"", "AB", shorthand_wins));
  EXPECT_EQ(shorthand_wins.Items(), (size_t) 1) << "the later declaration wins";
  // any other angle is no value of it, so the declaration before it stands
  ASSERT_TRUE(LowerText(f, "x=\"50\" y=\"10\" writing-mode=\"tb\" style=\"text-orientation: upright; glyph-orientation-vertical: 180deg\"", "AB", invalid));
  EXPECT_EQ(invalid.Items(), (size_t) 1);
  // in horizontal text it changes nothing
  ASSERT_TRUE(LowerText(f, "x=\"50\" y=\"10\" style=\"text-orientation: upright\"", "AB", horizontal));
  EXPECT_EQ(horizontal.Items(), (size_t) 1);
}

// The variable face of the test font turns `A` into `B` (glyph 1 into glyph 2) under the Turkish language system of the Latin script.
TEST(LowerText, TheLangOfATextSelectsTheLanguageSystemOfTheShaper) {
  Fonts f;
  Lowered plain, turkish, english, inherited, overridden, xml, empty;
  GSHSCENE_Glyph_Run a, b;
  ASSERT_TRUE(LowerText(f, "font-family=\"Vector Test Variable\"", "A", plain));
  ASSERT_TRUE(ReadRun(plain, 0, a));
  ASSERT_TRUE(LowerText(f, "font-family=\"Vector Test Variable\" lang=\"tr\"", "A", turkish));
  ASSERT_TRUE(ReadRun(turkish, 0, b));
  EXPECT_NE(a.glyphs[0].id, b.glyphs[0].id) << "`locl` of TRK";
  ASSERT_TRUE(LowerText(f, "font-family=\"Vector Test Variable\" lang=\"en-US\"", "A", english));
  ASSERT_TRUE(ReadRun(english, 0, b));
  EXPECT_EQ(a.glyphs[0].id, b.glyphs[0].id);
  // the language is inherited from the root, an element's own replaces it, and `xml:lang` is read too
  ASSERT_TRUE(LowerText(f, "font-family=\"Vector Test Variable\"", "A", inherited, "lang=\"tr-TR\""));
  ASSERT_TRUE(ReadRun(inherited, 0, b));
  EXPECT_NE(a.glyphs[0].id, b.glyphs[0].id);
  ASSERT_TRUE(LowerText(f, "font-family=\"Vector Test Variable\" lang=\"en\"", "A", overridden, "lang=\"tr\""));
  ASSERT_TRUE(ReadRun(overridden, 0, b));
  EXPECT_EQ(a.glyphs[0].id, b.glyphs[0].id);
  ASSERT_TRUE(LowerText(f, "font-family=\"Vector Test Variable\" xml:lang=\"tr\"", "A", xml, "xmlns:xml=\"http://www.w3.org/XML/1998/namespace\""));
  ASSERT_TRUE(ReadRun(xml, 0, b));
  EXPECT_NE(a.glyphs[0].id, b.glyphs[0].id);
  // an empty lang says there is none, whatever an ancestor says
  ASSERT_TRUE(LowerText(f, "font-family=\"Vector Test Variable\" lang=\"\"", "A", empty, "lang=\"tr\""));
  ASSERT_TRUE(ReadRun(empty, 0, b));
  EXPECT_EQ(a.glyphs[0].id, b.glyphs[0].id);
}

// Sideways text was set on the central baseline as other vertical text is, `dominant-baseline: alphabetic` was read as `auto` in a column, and an upright character stayed on the axis whatever the baseline.
TEST(LowerText, AColumnIsSetOnTheCentralBaselineAndASidewaysOneOnTheAlphabetic) {
  Fonts f;
  // the page's x of the first glyph's origin
  auto across = [&f](const std::string & attributes, const std::string & content = "A", size_t item = 0) {
    Lowered l;
    GSHSCENE_Glyph_Run run;
    EXPECT_TRUE(LowerText(f, "x=\"50\" y=\"10\" writing-mode=\"tb\" " + attributes, content, l) && ReadRun(l, item, run)) << attributes;
    const GSHGEOM_Map & m = l.Item(item).map;
    return m.m[0][0] * run.glyphs[0].x + m.m[0][1] * run.glyphs[0].y + m.t[0];
  };
  const double mixed = across(""), upright = across("style=\"text-orientation: upright\"");
  EXPECT_NEAR(across("style=\"text-orientation: sideways\""), 50, 1e-9) << "the alphabetic baseline is at x";
  EXPECT_LT(mixed, 49) << "the central one is, so the alphabetic one is left of it";
  EXPECT_NEAR(across("style=\"text-orientation: sideways\" dominant-baseline=\"central\""), mixed, 1e-9);
  EXPECT_NEAR(across("dominant-baseline=\"alphabetic\""), 50, 1e-9);
  EXPECT_NEAR(across("style=\"text-orientation: upright\" dominant-baseline=\"alphabetic\"") - upright, 50 - mixed, 1e-9) << "upright characters move as far";
  // a span is on the baseline of the text it is in
  EXPECT_NEAR(across("", "A<tspan style=\"text-orientation: sideways\">B</tspan>", 1), mixed, 1e-9);
  EXPECT_NEAR(across("style=\"text-orientation: sideways\"", "A<tspan style=\"text-orientation: mixed\">B</tspan>", 1), 50, 1e-9);
  EXPECT_NEAR(across("", "A<tspan alignment-baseline=\"alphabetic\">B</tspan>", 1), mixed, 1e-9);
}

TEST(LowerText, TheLangOfATextTailorsItsCaseMappings) {
  Fonts f;
  Lowered english, turkish, azeri, french;
  // the dotless i of Turkish is not in the test face: a text that needs it is drawn as a missing glyph, as any character no face has
  auto missing = [&f](const std::string & attributes, const std::string & letter, Lowered & l) {
    GSHSCENE_Glyph_Run run;
    EXPECT_TRUE(LowerText(f, attributes, letter, l) && ReadRun(l, 0, run));
    return run.glyph_count == 1 && run.glyphs[0].id == 0;
  };
  EXPECT_FALSE(missing("lang=\"en\" style=\"text-transform: lowercase\"", "I", english));
  EXPECT_TRUE(missing("lang=\"tr\" style=\"text-transform: lowercase\"", "I", turkish));
  EXPECT_TRUE(missing("lang=\"az-Latn\" style=\"text-transform: uppercase\"", "i", azeri)) << "the dotted capital I";
  EXPECT_FALSE(missing("lang=\"fr\" style=\"text-transform: uppercase\"", "i", french));
}

TEST(LowerText, LithuanianKeepsTheDotOfALowercaseIBeforeAnAccent) {
  Fonts f;
  Lowered en, lt;
  GSHSCENE_Glyph_Run a, b;
  // I followed by a combining acute: Lithuanian lowercases it to i, the combining dot above, and the acute (SpecialCasing.txt, More_Above)
  ASSERT_TRUE(LowerText(f, "lang=\"en\" style=\"text-transform: lowercase\"", "I\xCC\x81", en));
  ASSERT_TRUE(LowerText(f, "lang=\"lt\" style=\"text-transform: lowercase\"", "I\xCC\x81", lt));
  ASSERT_TRUE(ReadRun(en, 0, a));
  ASSERT_TRUE(ReadRun(lt, 0, b));
  EXPECT_EQ(b.glyph_count, a.glyph_count + 1);
}

// The text layout is the paragraph layout's (`lower_text_shape.c`): what it adds to the lowering's own shaping is the CSS Text 4 properties that
// space characters apart by script, and the rules of a line that is not wrapped.

namespace {

/** The x of each glyph of a text at `x=0`, in the order the runs are drawn, in a font size of 100 (so the test font's advance is 60). */
std::vector<double> GlyphXs(Fonts & f, const std::string & attributes, const std::string & content) {
  Lowered l;
  std::vector<double> xs;
  EXPECT_TRUE(LowerText(f, "x=\"0\" y=\"50\" " + attributes, content, l)) << attributes << " " << content;
  GSHSCENE_Glyph_Run run;
  for (size_t at = 0; ReadRun(l, at, run); at++) {
    for (size_t i = 0; i < run.glyph_count; i++) {
      xs.push_back(run.glyphs[i].x);
    }
  }
  return xs;
}

const char * const kIdeograph = "\xE4\xBA\xBA"; // U+4EBA, the one ideograph of the test font, as wide as a letter

}  // namespace

TEST(LowerText, AnIdeographBesideALetterOrADigitIsSpacedApartByDefaultAndTheValueAsksForWhichSides) {
  Fonts f;
  const std::string ideograph = kIdeograph;
  // the initial value is `normal`, the specification's (the browsers compute `no-autospace` for SVG text, which the style oracle records)
  const auto letter = GlyphXs(f, "", ideograph + "A");
  ASSERT_EQ(letter.size(), (size_t) 2);
  const double gap = letter[1] - 60.0;
  EXPECT_GT(gap, 0.0) << "an ideograph and a letter are spaced apart";
  EXPECT_LE(gap, 25.0) << "by a small part of the em (an eighth of the ideograph's advance measure)";
  EXPECT_EQ(GlyphXs(f, "", "A" + ideograph)[1], 60.0 + gap) << "on either side";
  EXPECT_EQ(GlyphXs(f, "", ideograph + "1")[1], 60.0 + gap) << "and a digit";
  EXPECT_EQ(GlyphXs(f, "", "AB")[1], 60.0) << "two letters are not";
  EXPECT_EQ(GlyphXs(f, "", ideograph + " A")[2], 90.0) << "a space between the two is the gap already: its own 30 and nothing more";
  EXPECT_EQ(GlyphXs(f, "style=\"text-autospace: no-autospace\"", ideograph + "A")[1], 60.0) << "`no-autospace` sets none";
  EXPECT_EQ(GlyphXs(f, "style=\"text-autospace: normal\"", ideograph + "A")[1], 60.0 + gap);
  EXPECT_EQ(GlyphXs(f, "style=\"text-autospace: ideograph-alpha\"", ideograph + "A")[1], 60.0 + gap) << "letters only";
  EXPECT_EQ(GlyphXs(f, "style=\"text-autospace: ideograph-alpha\"", ideograph + "1")[1], 60.0) << "and not digits";
  EXPECT_EQ(GlyphXs(f, "style=\"text-autospace: ideograph-numeric\"", ideograph + "1")[1], 60.0 + gap) << "digits only";
  EXPECT_EQ(GlyphXs(f, "style=\"text-autospace: ideograph-numeric\"", ideograph + "A")[1], 60.0) << "and not letters";
  EXPECT_EQ(GlyphXs(f, "style=\"text-autospace: auto\"", ideograph + "A")[1], 60.0 + gap) << "`auto` is the user agent's: `normal`";
  // a span boundary that changes only the paint is no boundary: the characters beside it are spaced as they are anywhere
  EXPECT_EQ(GlyphXs(f, "", ideograph + "<tspan fill=\"red\">A</tspan>")[1], 60.0 + gap);
  // the space is that of the text's own value, on the element that is the text
  EXPECT_EQ(GlyphXs(f, "", ideograph + "<tspan style=\"text-autospace: no-autospace\">A</tspan>")[1], 60.0 + gap);
}

TEST(LowerText, TheSpacingAnIdeographTakesIsInTheBoxOfItsGlyphAndNotTheAdvance) {
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"50\"", std::string(kIdeograph) + "A", l));
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(ReadRun(l, 0, run));
  ASSERT_EQ(run.glyph_count, (size_t) 2);
  // the glyph's own advance is the face's; what the text adds after it is the spacing, which a textLength and a text-anchor count in the line
  Lowered anchored;
  ASSERT_TRUE(LowerText(f, "x=\"200\" y=\"50\" text-anchor=\"end\"", std::string(kIdeograph) + "A", anchored));
  GSHSCENE_Glyph_Run end;
  ASSERT_TRUE(ReadRun(anchored, 0, end));
  EXPECT_NEAR(end.glyphs[0].x, 200.0 - run.glyphs[1].x - 60.0, 1e-9) << "the line ends at x, the space inside it counted";
}

namespace {

/** The font set of tests/data/fonts and the fixture that has the CJK punctuation `text-spacing-trim` is about (every glyph of it a full em wide, with a half-width form). */
struct CjkFonts {
  GFNT_FontSet * set = nullptr;
  GVEC_Fonts * fonts = nullptr;
  CjkFonts() {
    const char * dirs[] = {"tests/data/fonts", "tests/data/lang-fonts"};
    static const GFNT_FontAlias aliases[] = {{"sans-serif", "Vector Test"}, {"serif", "Vector Test"}};
    EXPECT_EQ(gfnt_fontset_scan(dirs, 2, aliases, 2, nullptr, &set, nullptr), GFNT_OK);
    EXPECT_EQ(gvec_fonts_new(set, nullptr, &fonts), GVEC_OK);
  }
  ~CjkFonts() {
    gvec_fonts_free(fonts);
    gfnt_fontset_free(set);
  }
};

/** The box of the first item, the line of a decoration, of `text` set at 100 in `families`. */
GSHGEOM_Bounds LineOf(const GVEC_Fonts * fonts, const std::string & families, const std::string & kind, const std::string & text) {
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = fonts;
  Lowered l;
  LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\"", "<text x=\"10\" y=\"100\" style=\"font-family: " + families + "; text-decoration: " + kind + "\">" + text + "</text>"),
      l, 0, 0, &options);
  GSHGEOM_Bounds box{};
  EXPECT_GE(l.Items(), (size_t) 2) << text;
  EXPECT_TRUE(l.Items() && l.Item(0).resource && gshscene_resource_path(l.Item(0).resource) &&
              gshgeom_path_bounds(gshscene_resource_path(l.Item(0).resource), &box) == GSHGEOM_OK) << text << " has no line";
  return box;
}

std::vector<double> CjkXs(CjkFonts & f, const std::string & style, const std::string & content) {
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  Lowered l;
  LowerSvg(Svg("width=\"600\" height=\"200\" font-size=\"40\" font-family=\"Ghoti Fixture Vertical Text\"",
               "<text x=\"10\" y=\"50\" style=\"" + style + "\">" + content + "</text>"),
      l, 0, 0, &options);
  std::vector<double> xs;
  GSHSCENE_Glyph_Run run;
  if (l.Items() >= 1 && ReadRun(l, 0, run)) {
    for (size_t i = 0; i < run.glyph_count; i++) {
      xs.push_back(run.glyphs[i].x);
    }
  }
  return xs;
}

}  // namespace

// The place and the thickness of a line were those of the font that has the first character it covers: where no font has that (a zero width space, which the test font lacks), there was no line.
TEST(LowerText, ALineIsPlacedByTheFirstAvailableFontWhateverItsFirstCharacter) {
  CjkFonts f;
  const std::string primary = "'Vector Test', 'Ghoti Fixture Vertical Text'";
  auto same = [](const GSHGEOM_Bounds & a, const GSHGEOM_Bounds & b) {
    EXPECT_EQ(a.min.y, b.min.y);
    EXPECT_EQ(a.max.y, b.max.y);
  };
  const GSHGEOM_Bounds a = LineOf(f.fonts, primary, "underline", "AA"), zero = LineOf(f.fonts, primary, "underline", "&#x200B;AA");
  same(a, zero);
  EXPECT_EQ(a.min.x, zero.min.x);
  EXPECT_EQ(a.max.x, zero.max.x);
  same(a, LineOf(f.fonts, primary, "underline", "&#x5D1;")); // a character no font has
  // U+672C is in the second font alone, whose ascent is 88 and not 80
  const GSHGEOM_Bounds over = LineOf(f.fonts, primary, "overline", "A"), second = LineOf(f.fonts, "'Ghoti Fixture Vertical Text'", "overline", "&#x672C;");
  EXPECT_NEAR(over.min.y - second.min.y, 8, 1e-9);
  same(over, LineOf(f.fonts, primary, "overline", "&#x672C;"));
  // with no space in any font it is the font of the glyphs
  ColorFonts color;
  const GSHGEOM_Bounds strikes = LineOf(color.fonts, "'Ghoti Fixture Color Strikes'", "underline", "A");
  EXPECT_LT(strikes.min.y, strikes.max.y);
  EXPECT_GT(strikes.min.y, 100);
}

TEST(LowerText, FullWidthPunctuationBesideOtherPunctuationIsTrimmedByDefaultAndSpaceAllKeepsItWhole) {
  CjkFonts f;
  // U+65E5 U+672C U+3001 U+3002: a comma then a full stop, each a full em wide
  const std::string text = "&#x65E5;&#x672C;&#x3001;&#x3002;";
  const auto normal = CjkXs(f, "text-autospace: no-autospace", text);
  ASSERT_EQ(normal.size(), (size_t) 4);
  EXPECT_EQ(normal[2] - normal[1], 40.0) << "an ideograph is not trimmed";
  EXPECT_EQ(normal[3] - normal[2], 20.0) << "the comma next to the full stop gives up half of its em";
  const auto whole = CjkXs(f, "text-autospace: no-autospace; text-spacing-trim: space-all", text);
  ASSERT_EQ(whole.size(), (size_t) 4);
  EXPECT_EQ(whole[3] - whole[2], 40.0) << "`space-all` trims nothing";
  // an opening bracket at the start of the line: `normal` keeps its em, `trim-start` gives up half
  const std::string opened = "&#x300C;&#x65E5;";
  EXPECT_EQ(CjkXs(f, "text-autospace: no-autospace", opened)[1] - 10.0, 40.0);
  EXPECT_EQ(CjkXs(f, "text-autospace: no-autospace; text-spacing-trim: trim-start", opened)[1] - 10.0, 20.0);
  EXPECT_EQ(CjkXs(f, "text-autospace: no-autospace; text-spacing-trim: auto", text)[3], normal[3]) << "`auto` is the user agent's: `normal`";
}

TEST(LowerText, ACharacterThatBreaksALineIsASpaceInTextThatIsNotWrapped) {
  Fonts f;
  // U+2028 and U+2029 (from character references): one space each (30 wide at this size in the test font), and nothing breaks
  for (const char * separator : {"&#x2028;", "&#x2029;"}) {
    const auto xs = GlyphXs(f, "xml:space=\"preserve\"", std::string("A") + separator + "B");
    ASSERT_EQ(xs.size(), (size_t) 3) << separator;
    EXPECT_EQ(xs[1] - xs[0], 60.0) << separator;
    EXPECT_EQ(xs[2] - xs[1], 30.0) << separator << " takes the room of a space and draws no line";
  }
  // a control (NEL) is drawn as a glyph of its own, the missing-glyph box, 60 wide
  const auto nel = GlyphXs(f, "xml:space=\"preserve\"", "A&#x85;B");
  ASSERT_EQ(nel.size(), (size_t) 3);
  EXPECT_EQ(nel[2] - nel[1], 60.0);
}

TEST(LowerText, AnOverrideOrdersItsOwnTextAndTheTextAroundItIsWhereItWas) {
  Fonts f;
  Lowered plain, over;
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\"", "AB<tspan fill=\"red\">CD</tspan>EF", plain));
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\"", "AB<tspan fill=\"red\" direction=\"rtl\" unicode-bidi=\"bidi-override\">CD</tspan>EF", over));
  auto glyphs = [](const Lowered & l, std::vector<uint32_t> & ids, std::vector<double> & xs) {
    GSHSCENE_Glyph_Run run;
    for (size_t at = 0; ReadRun(l, at, run); at++) {
      for (size_t i = 0; i < run.glyph_count; i++) {
        ids.push_back(run.glyphs[i].id);
        xs.push_back(run.glyphs[i].x);
      }
    }
  };
  std::vector<uint32_t> a, b;
  std::vector<double> ax, bx;
  glyphs(plain, a, ax);
  glyphs(over, b, bx);
  ASSERT_EQ(a.size(), (size_t) 6);
  ASSERT_EQ(b.size(), (size_t) 6);
  const size_t order[6] = {0, 1, 3, 2, 4, 5}; // the span's two letters in the opposite order, the others in theirs
  for (size_t i = 0; i < 6; i++) {
    EXPECT_EQ(b[i], a[order[i]]) << i;
    EXPECT_EQ(bx[i], 10.0 + 60.0 * (double) i) << "the pen runs on across the span's edges";
  }
}

TEST(LowerText, SizesFurtherApartThanTheParagraphLayoutTakesAreRefusedAsALimitAndNearerOnesAreDrawn) {
  Fonts f;
  // 100 and 0.0001: a span a million times smaller than the largest cannot be told from nothing on the layout's grid (its design, section 3)
  Lowered far;
  EXPECT_FALSE(LowerText(f, "x=\"10\" y=\"50\"", "A<tspan font-size=\"0.0001\">B</tspan>", far));
  EXPECT_NE(far.Refusal(GVEC_LOWER_LIMIT), nullptr);
  EXPECT_EQ(far.Refusal(GVEC_LOWER_TEXT), nullptr) << "a limit, not a failure to shape";
  // nor is a length past the layout's range drawn shortened: a drawing may be scaled until it shows
  for (const char * property : {"letter-spacing", "word-spacing"}) {
    Lowered wide;
    EXPECT_FALSE(LowerText(f, std::string(property) + "=\"1000000000000\"", "A A", wide)) << property;
    EXPECT_NE(wide.Refusal(GVEC_LOWER_LIMIT), nullptr) << property;
  }
  // a thousandfold is drawn, with the small span's advance
  Lowered near;
  ASSERT_TRUE(LowerText(f, "x=\"10\" y=\"50\" font-size=\"100\"", "A<tspan font-size=\"0.1\">B</tspan>", near));
  GSHSCENE_Glyph_Run run;
  ASSERT_TRUE(ReadRun(near, 0, run));
  EXPECT_NEAR(run.glyphs[0].x, 10.0, 1e-9);
}

TEST(LowerText, CharactersOfASizeOfNothingTakeNoRoomAndDrawNothingAndTheRestIsSetAsIfTheyWereNotThere) {
  Fonts f;
  const auto xs = GlyphXs(f, "", "A<tspan font-size=\"0\">B</tspan>C");
  ASSERT_EQ(xs.size(), (size_t) 2) << "the glyph of the character of size 0 is not drawn";
  EXPECT_EQ(xs[0], 0.0);
  EXPECT_EQ(xs[1], 60.0) << "and it takes no room: C follows A";
  // between spans of one style, the characters on either side are still one stretch
  const auto spaced = GlyphXs(f, "style=\"letter-spacing: 5px\"", "A<tspan font-size=\"0\">B</tspan>C");
  ASSERT_EQ(spaced.size(), (size_t) 2);
  EXPECT_EQ(spaced[1], 65.0);
}

TEST(LowerText, TheDxOfACharacterMovesThePenAndSoTheLineAnchorAndWhatFollows) {
  Fonts f;
  // x = 200, `text-anchor: end`: the line is 60 + (20 + 60) wide, so it begins at 200 - 140
  const auto xs = GlyphXs(f, "text-anchor=\"end\"", "A<tspan dx=\"20\">B</tspan>");
  ASSERT_EQ(xs.size(), (size_t) 2);
  Lowered l;
  ASSERT_TRUE(LowerText(f, "x=\"200\" y=\"50\" text-anchor=\"end\"", "A<tspan dx=\"20\">B</tspan>", l));
  GSHSCENE_Glyph_Run a, b;
  ASSERT_TRUE(ReadRun(l, 0, a));
  ASSERT_TRUE(ReadRun(l, 1, b));
  EXPECT_NEAR(a.glyphs[0].x, 60.0, 1e-9);
  EXPECT_NEAR(b.glyphs[0].x, 140.0, 1e-9) << "A's 60, B's dx of 20";
  // and the text after it goes on from where it ended
  const auto after = GlyphXs(f, "", "A<tspan dx=\"20\">B</tspan>C");
  ASSERT_EQ(after.size(), (size_t) 3);
  EXPECT_EQ(after[2], 140.0);
}

/* Every glyph of the runs, in order. */
static std::string GlyphPlaces(const Lowered & l) {
  std::string out;
  for (size_t i = 0; i < l.Items(); i++) {
    GSHSCENE_Glyph_Run run;
    if (ReadRun(l, i, run)) {
      for (uint64_t g = 0; g < run.glyph_count; g++) {
        out += std::to_string((int) run.glyphs[g].x) + "," + std::to_string((int) run.glyphs[g].y) + " ";
      }
    }
    else {
      out += "other ";
    }
  }
  return out;
}

TEST(LowerText, ASpanWithDisplayContentsHasNoPositionsDecorationOrShiftOfItsOwn) {
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"40\"",
      "A<tspan style=\"display:contents;opacity:0\" x=\"50\" dx=\"200\" dy=\"30\" rotate=\"40\" baseline-shift=\"super\" text-decoration=\"underline\" textLength=\"300\">A</tspan>A", l));
  EXPECT_EQ(GlyphPlaces(l), "0,40 60,40 120,40 ") << "its characters stand where they would without it, and there is no line under them and no group";
}

TEST(LowerText, ATextPathWithDisplayContentsSetsItsCharactersInTheText) {
  Fonts f;
  Lowered l;
  ASSERT_TRUE(LowerText(f, "x=\"0\" y=\"40\"", "A<textPath style=\"display:contents\" href=\"#nothing\">A</textPath>", l));
  EXPECT_EQ(GlyphPlaces(l), "0,40 60,40 ");
}
