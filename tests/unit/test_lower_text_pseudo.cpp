/**
 * @file
 *
 * `::first-line` and `::first-letter` of a `text` (SVG 2, 11.3 "the ::first-line and ::first-letter pseudo-elements must be supported on 'text' elements"; CSS
 * Pseudo-Elements 4). The font of tests/data/fonts has boxes 600 units wide for its glyphs, a space of 300, an ascent of 800 and a descent of 200: at a font
 * size of 100 a letter is 60 wide, a space 30 and a line 100 tall.
 */

#include <ghoti.io/shape-scene/glyph.h>
#include <ghoti.io/shape-scene/glyph_provider.h>

#include <cmath>
#include <string>
#include <vector>

#include "../lower_helpers.h"

using namespace gvec_test;

namespace {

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

const char * const kBase = "text { font: 100px sans-serif; fill: black } ";

/** The glyphs of `<text attributes>content</text>` under `style`, each as "r@x,y*size ", where r is the color's letter (k, r, g, b). */
std::string Glyphs(const std::string & style, const std::string & content, const std::string & attributes = "x=\"0\" y=\"0\"", Lowered * keep = nullptr) {
  Fonts f;
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  Lowered own;
  Lowered & l = keep ? *keep : own;
  LowerSvg(Svg("width=\"400\" height=\"400\"", "<style>" + (kBase + style) + "</style><text " + attributes + ">" + content + "</text>"), l, 0, 0, &options);
  std::string out;
  for (size_t i = 0; i < l.Items(); i++) {
    GSHSCENE_Glyph_Run run;
    const GSHSCENE_Item & item = l.Item(i);
    if (item.kind != GSHSCENE_ITEM_FILL || gshscene_resource_glyph_run(item.resource, &run) != GSHSCENE_OK) {
      continue;
    }
    const double * c = item.paint.rgba;
    const char color = c[0] > 0.5 ? 'r' : c[2] > 0.5 ? 'b' : c[1] > 0.1 ? 'g' : 'k';
    for (size_t g = 0; g < run.glyph_count; g++) {
      char text[96];
      const double lx = run.glyphs[g].x, ly = run.glyphs[g].y;
      const double x = item.map.m[0][0] * lx + item.map.m[0][1] * ly + item.map.t[0], y = item.map.m[1][0] * lx + item.map.m[1][1] * ly + item.map.t[1];
      snprintf(text, sizeof text, "%s%c@%g,%g*%g", out.empty() ? "" : " ", color, std::round(x * 100) / 100 + 0.0, std::round(y * 100) / 100 + 0.0,
          std::round(run.size * 100) / 100);
      out += text;
    }
  }
  return out;
}

const char * const kLetter = "text::first-letter { fill: red } ";
const char * const kLine = "text::first-line { fill: blue } ";

}  // namespace

TEST(LowerTextPseudo, TheFirstLetterHasItsOwnStyle) {
  EXPECT_EQ(Glyphs(kLetter, "ABC"), "r@0,0*100 k@60,0*100 k@120,0*100");
  EXPECT_EQ(Glyphs("text::first-letter { fill: red; font-size: 200% }", "AB"), "r@0,0*200 k@120,0*100") << "of the text's size, and what follows is after it";
  EXPECT_EQ(Glyphs(kLetter, "  \n AB"), "r@0,0*100 k@60,0*100") << "white space before it is passed over";
  EXPECT_EQ(Glyphs("", "AB"), "k@0,0*100 k@60,0*100");
  EXPECT_EQ(Glyphs("tspan::first-letter { fill: red }", "<tspan>AB</tspan>"), "k@0,0*100 k@60,0*100") << "a tspan is inline: it has none";
}

TEST(LowerTextPseudo, TheFirstLettersPunctuationIsInIt) {
  EXPECT_EQ(Glyphs(kLetter, "(A)B"), "r@0,0*100 r@60,0*100 r@120,0*100 k@180,0*100");
  EXPECT_EQ(Glyphs(kLetter, "A(B"), "r@0,0*100 k@60,0*100 k@120,0*100") << "opening punctuation after the letter is not";
  EXPECT_EQ(Glyphs(kLetter, "(<tspan>AB</tspan>"), "r@0,0*100 k@60,0*100 k@120,0*100") << "punctuation in a node of its own: the element is made from that one";
  EXPECT_EQ(Glyphs(kLetter, "(("), "k@0,0*100 k@60,0*100") << "punctuation with no letter is no first letter";
  EXPECT_EQ(Glyphs(std::string("text { white-space: pre } ") + kLetter, "&#13;AB"), "r@0,0*100 k@60,0*100") << "a carriage return is no end of the line";
}

TEST(LowerTextPseudo, TheFirstLetterIsInTheElementItsTextIsIn) {
  EXPECT_EQ(Glyphs(kLetter, "<tspan fill=\"green\">AB</tspan>C"), "r@0,0*100 g@60,0*100 k@120,0*100") << "over the tspan's own fill";
  EXPECT_EQ(Glyphs("text::first-letter { font-size: 2em }", "<tspan fill=\"green\" font-size=\"50\">AB</tspan>"), "g@0,0*100 g@60,0*50") << "it inherits from the tspan";
}

TEST(LowerTextPseudo, TheListsOfPositionsAreOfTheCharacters) {
  EXPECT_EQ(Glyphs(kLetter, "ABC", "x=\"10 100 200\" y=\"5 6\""), "r@10,5*100 k@100,6*100 k@200,6*100");
}

TEST(LowerTextPseudo, TheFirstLetterIsMappedAsAWordOfTheText) {
  EXPECT_EQ(Glyphs("text::first-letter { fill: red; text-transform: uppercase }", "\xC3\x9F" "a"), "r@0,0*100 r@60,0*100 k@120,0*100") << "the capital of one letter is two";
}

TEST(LowerTextPseudo, TheFirstLineIsAllOfATextThatIsNotWrapped) {
  EXPECT_EQ(Glyphs(kLine, "AB"), "b@0,0*100 b@60,0*100");
  EXPECT_EQ(Glyphs(kLine, "A<tspan fill=\"green\">B</tspan><tspan>C</tspan>"), "b@0,0*100 g@60,0*100 b@120,0*100") << "a tspan's own fill is over what it inherits";
  EXPECT_EQ(Glyphs(kLine + std::string("tspan { fill: inherit }"), "A<tspan>B</tspan>"), "b@0,0*100 b@60,0*100");
  EXPECT_EQ(Glyphs("text::first-line { fill: blue; font-size: 50px } text::first-letter { font-size: 2em }", "AB"), "b@0,0*100 b@60,0*50") << "the letter inherits from the line";
}

TEST(LowerTextPseudo, AKeptLineFeedEndsTheFirstLine) {
  const std::string pre = "text { white-space: pre } ";
  EXPECT_EQ(Glyphs(pre + kLine, "AB\nC"), "b@0,0*100 b@60,0*100 k@0,100*100");
  EXPECT_EQ(Glyphs(pre + kLine, "A<tspan>B\nC</tspan>"), "b@0,0*100 b@60,0*100 k@0,100*100") << "inside a tspan, which is on both lines";
  EXPECT_EQ(Glyphs(pre + kLetter, "\nAB"), "k@0,100*100 k@60,100*100") << "an empty first line has no letter";
  // the box of the first line is of its own style: half of what a font of 200 has below its baseline, and what one of 100 has above
  EXPECT_EQ(Glyphs(pre + "text::first-line { fill: blue; font-size: 200px }", "A\nC"), "b@0,0*200 k@0,120*100");
  EXPECT_EQ(Glyphs(pre + "text::first-line { font-size: 200px } tspan { fill: blue; font-size: 100px }", "<tspan>A\n</tspan>C"), "b@0,0*100 k@0,120*100")
      << "whether or not anything on the line has that size";
}

TEST(LowerTextPseudo, TheFirstLineOfAWrappedTextIsWhereItBreaksInItsStyle) {
  const std::string wrap = "text { inline-size: 200px } ";
  EXPECT_EQ(Glyphs(wrap, "AB CD EF"), "k@0,0*100 k@60,0*100 k@0,100*100 k@60,100*100 k@0,200*100 k@60,200*100");
  EXPECT_EQ(Glyphs(wrap + kLine, "AB CD EF"), "b@0,0*100 b@60,0*100 k@0,100*100 k@60,100*100 k@0,200*100 k@60,200*100");
  // 30 a letter and 15 a space: two words and the space between are 135, and the third would make it 240
  EXPECT_EQ(Glyphs(wrap + "text::first-line { fill: blue; font-size: 50px }", "AB CD EFG"), "b@0,0*50 b@30,0*50 b@60,0*50 b@75,0*50 b@105,0*50 k@0,90*100 k@60,90*100 k@120,90*100");
  EXPECT_EQ(Glyphs(wrap + kLetter, "AB CD"), "r@0,0*100 k@60,0*100 k@0,100*100 k@60,100*100") << "a letter alone";
  // capitals that are more characters than the letters they are of: the second line goes on from the right one
  EXPECT_EQ(Glyphs(wrap + "text::first-line { fill: blue; text-transform: uppercase }", "\xC3\x9F" "a cd ef"), "b@0,0*100 b@60,0*100 b@120,0*100 k@0,100*100 k@60,100*100 k@0,200*100 k@60,200*100");
}

TEST(LowerTextPseudo, ADecorationOfTheLineIsOnTheLine) {
  Lowered plain, line;
  const std::string pre = "text { white-space: pre } ";
  Glyphs(pre + kLine, "AB\nC", "x=\"0\" y=\"0\"", &plain);
  Glyphs(pre + "text::first-line { fill: blue; text-decoration: underline }", "AB\nC", "x=\"0\" y=\"0\"", &line);
  EXPECT_EQ(line.Items(), plain.Items() + 1) << "one line, under the first line";
}

TEST(LowerTextPseudo, ASpanThatCrossesTheEndOfAWrappedFirstLineIsStyledOnBoth) {
  const std::string wrap = "text { inline-size: 200px } ";
  EXPECT_EQ(Glyphs(wrap + kLine, "A<tspan>B CD</tspan>"), "b@0,0*100 b@60,0*100 k@0,100*100 k@60,100*100");
  EXPECT_EQ(Glyphs(wrap + kLine + "tspan { fill: green }", "A<tspan>B CD</tspan>"), "b@0,0*100 g@60,0*100 g@0,100*100 g@60,100*100");
  Lowered plain, under;
  Glyphs(wrap + kLine, "A<tspan>B CD</tspan>", "x=\"0\" y=\"0\"", &plain);
  EXPECT_EQ(Glyphs(wrap + kLine + "tspan { text-decoration: underline }", "A<tspan>B CD</tspan>", "x=\"0\" y=\"0\"", &under), "b@0,0*100 b@60,0*100 k@0,100*100 k@60,100*100");
  EXPECT_EQ(under.Items(), plain.Items() + 2) << "its line under each of its two parts";
  Lowered faint;
  Glyphs(wrap + kLine + "tspan { opacity: 0.5 }", "A<tspan>B CD</tspan>", "x=\"0\" y=\"0\"", &faint);
  EXPECT_EQ(faint.Count(GSHSCENE_ITEM_GROUP_PUSH), (size_t) 1) << "one element, and one group";
}

TEST(LowerTextPseudo, TheFirstLineOfAVerticalTextIsAColumn) {
  // A letter's baseline is 0.3 em left of the middle of its column. The first column is 200 wide and the next 100, so their middles are 150 apart.
  const std::string rl = Glyphs("text { white-space: pre; writing-mode: vertical-rl } text::first-line { fill: blue; font-size: 200px } ", "A\nB", "x=\"300\" y=\"0\"");
  const std::string lr = Glyphs("text { white-space: pre; writing-mode: vertical-lr } text::first-line { fill: blue; font-size: 200px } ", "A\nB", "x=\"0\" y=\"0\"");
  EXPECT_EQ(rl, "b@240,0*200 k@120,0*100");
  EXPECT_EQ(lr, "b@-60,0*200 k@120,0*100");
}

TEST(LowerTextPseudo, APseudoElementsOpacityIsAGroup) {
  Lowered l;
  Glyphs("text::first-letter { opacity: 0.5 } tspan { opacity: 0.5 }", "<tspan>AB</tspan>", "x=\"0\" y=\"0\"", &l);
  EXPECT_EQ(l.Count(GSHSCENE_ITEM_GROUP_PUSH), (size_t) 2) << "the letter's inside the tspan's";
  Lowered both;
  Glyphs("text { white-space: pre } tspan { opacity: 0.5 } text::first-line { fill: blue }", "<tspan>A\nB</tspan>", "x=\"0\" y=\"0\"", &both);
  EXPECT_EQ(both.Count(GSHSCENE_ITEM_GROUP_PUSH), (size_t) 1) << "a tspan that crosses the end of the line is one group";
}

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
