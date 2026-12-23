/**
 * @file
 *
 * `text-autospace`, `text-autospace-size` and `text-spacing-trim` (CSS Text 4, the pinned Editors' Draft) applied to the four ways the lowering lays text out: a line of text
 * that is not wrapped, text wrapped by an `inline-size`, the same justified, and vertical text. The properties are the paragraph layout's; what these tests hold is that the
 * lowering hands it each value the style layer computes, to the span of the element it is the value of and to the boundary the element contains, and nothing else: every expected number is
 * arithmetic on the fixture font's advances.
 *
 * The font is `Ghoti Fixture Vertical Text` of tests/data/lang-fonts (that of tests/data/text-diff/fonts with half-width forms of its marks, `halt` and `vhal`): an ideograph (U+65E5) and the CJK brackets and full stop are 100 wide at the size 100 of these
 * tests, the letter A is 70, the digit 1 is 56, a space is 25, and the font has no U+6C34, so 1ic is the em and the gap `text-autospace` inserts is 12.5 (0.125 ic). A
 * position is read as how far a glyph has moved from where `no-autospace` (or `space-all`, for the trim) puts it, which takes out each glyph's own offset from its pen.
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

/** The four ways the lowering lays a text out. */
enum class Way { Plain, Wrapped, Justified, Vertical };

const Way kWays[] = {Way::Plain, Way::Wrapped, Way::Justified, Way::Vertical};

const char * Name(Way way) {
  switch (way) {
  case Way::Plain: return "plain";
  case Way::Wrapped: return "wrapped";
  case Way::Justified: return "justified";
  case Way::Vertical: return "vertical";
  }
  return "";
}

/** A glyph of the laid out text: how far along the line it is (x, or y in vertical text) and which line (y, or x in vertical text). */
struct Placed {
  double along, line;
};

/** What a text laid out gave: the glyphs in the order they are drawn, and how many refusals and diagnostics of the style there were. */
struct Laid {
  std::vector<Placed> glyphs;
  size_t refusals = 0;
};

/**
 * Lower `<text>` with `style` and `content`, at font size 100, in the way `way` says. The wrapped way has a line wider than any of the texts, so each is one line; the
 * justified way has `inline_size`, and the text wraps and its lines but the last are justified; the vertical way is `vertical-rl` with the text's start at the top.
 */
Laid Lay(Fonts & f, Way way, const std::string & style, const std::string & content, double inline_size = 2000, const std::string & anchor = "") {
  std::string attrs, extra;
  switch (way) {
  case Way::Plain: attrs = "x=\"0\" y=\"100\""; break;
  case Way::Wrapped: attrs = "x=\"0\" y=\"100\""; extra = "inline-size: 2000px; "; break;
  case Way::Justified: attrs = "x=\"0\" y=\"100\""; extra = "inline-size: " + std::to_string((int) inline_size) + "px; text-align: justify; "; break;
  case Way::Vertical: attrs = "x=\"300\" y=\"0\" writing-mode=\"vertical-rl\""; break;
  }
  if (!anchor.empty()) {
    attrs += " text-anchor=\"" + anchor + "\"";
  }
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  Lowered l;
  LowerSvg(Svg("width=\"4000\" height=\"4000\" font-size=\"100\" font-family=\"Ghoti Fixture Vertical Text\"",
               "<text " + attrs + " style=\"" + extra + style + "\">" + content + "</text>"), l, 0, 0, &options);
  Laid out;
  out.refusals = l.Refusals();
  for (size_t i = 0; i < l.Items(); i++) {
    GSHSCENE_Glyph_Run run;
    if (gshscene_resource_glyph_run(l.Item(i).resource, &run) != GSHSCENE_OK) {
      continue;
    }
    for (size_t g = 0; g < run.glyph_count; g++) {
      if (way == Way::Vertical) {
        out.glyphs.push_back({run.glyphs[g].y, run.glyphs[g].x});
      }
      else {
        out.glyphs.push_back({run.glyphs[g].x, run.glyphs[g].y});
      }
    }
  }
  return out;
}

/** How far each glyph of `got` is from the same glyph of `base`. */
std::vector<double> Moved(const Laid & got, const Laid & base) {
  std::vector<double> out;
  EXPECT_EQ(got.glyphs.size(), base.glyphs.size());
  for (size_t i = 0; i < got.glyphs.size() && i < base.glyphs.size(); i++) {
    out.push_back(got.glyphs[i].along - base.glyphs[i].along);
  }
  return out;
}

/** How many glyphs are on the first line. */
size_t FirstLine(const Laid & laid) {
  size_t n = 0;
  while (n < laid.glyphs.size() && laid.glyphs[n].line == laid.glyphs[0].line) {
    n++;
  }
  return n;
}

#define EXPECT_MOVED(got, base, ...)                                                                                                                       \
  do {                                                                                                                                                     \
    const std::vector<double> moved = Moved(got, base);                                                                                                    \
    const std::vector<double> want = __VA_ARGS__;                                                                                                          \
    ASSERT_EQ(moved.size(), want.size()) << Name(way);                                                                                                     \
    for (size_t i = 0; i < want.size(); i++) {                                                                                                             \
      EXPECT_NEAR(moved[i], want[i], 1e-6) << Name(way) << " glyph " << i;                                                                                 \
    }                                                                                                                                                      \
  } while (0)

/** An ideograph, A, an ideograph, 1, an ideograph: four boundaries, two of an ideograph and a letter and two of an ideograph and a digit. */
const char * const kMixed = "&#x65E5;A&#x65E5;1&#x65E5;";
/** The same and three ideographs more, which the justified way breaks into two lines. */
const char * const kMixedLong = "&#x65E5;A&#x65E5;1&#x65E5;&#x65E5;&#x65E5;&#x65E5;";
const double kJustifiedMixed = 560;  // the first line is 6 glyphs of 526 without a gap, 551 with the two of ideograph-alpha, 576 with the four of normal

}  // namespace

TEST(LowerTextSpacingApplied, TextAutospaceInsertsAnEighthOfAnIcBetweenAnIdeographAndALetterOrADigit) {
  Fonts f;
  struct Row {
    const char * value;
    double alpha, numeric;     // the gap of each kind of boundary
    size_t justified_count;    // the glyphs of the first line of the justified way
  };
  const Row rows[] = {
      {"no-autospace", 0, 0, 6},
      {"ideograph-alpha", 12.5, 0, 6},
      {"ideograph-numeric", 0, 12.5, 6},
      {"ideograph-alpha ideograph-numeric", 12.5, 12.5, 5},
      {"normal", 12.5, 12.5, 5},
      {"auto", 12.5, 12.5, 5},  // the user agent's choice, and normal is one
  };
  for (const Way way : kWays) {
    const bool justified = way == Way::Justified;
    const Laid base = Lay(f, way, "text-autospace: no-autospace", justified ? kMixedLong : kMixed, kJustifiedMixed);
    ASSERT_FALSE(base.glyphs.empty()) << Name(way);
    for (const Row & row : rows) {
      const Laid got = Lay(f, way, std::string("text-autospace: ") + row.value, justified ? kMixedLong : kMixed, kJustifiedMixed);
      if (justified) {
        EXPECT_EQ(FirstLine(got), row.justified_count) << row.value << ": the gaps take room from the line";
        const Placed & last = got.glyphs[row.justified_count - 1];
        EXPECT_NEAR(last.along + 100, kJustifiedMixed, 1e-6) << row.value << ": the line is justified";
        continue;
      }
      SCOPED_TRACE(row.value);
      EXPECT_MOVED(got, base, (std::vector<double>{0, row.alpha, 2 * row.alpha, 2 * row.alpha + row.numeric, 2 * row.alpha + 2 * row.numeric}));
    }
  }
}

TEST(LowerTextSpacingApplied, TheInitialValueOfTextAutospaceIsNormal) {
  Fonts f;
  for (const Way way : kWays) {
    const bool justified = way == Way::Justified;
    const char * text = justified ? kMixedLong : kMixed;
    const Laid initial = Lay(f, way, "", text, kJustifiedMixed);
    const Laid normal = Lay(f, way, "text-autospace: normal", text, kJustifiedMixed);
    ASSERT_EQ(initial.glyphs.size(), normal.glyphs.size()) << Name(way);
    for (size_t i = 0; i < initial.glyphs.size(); i++) {
      EXPECT_EQ(initial.glyphs[i].along, normal.glyphs[i].along) << Name(way) << " " << i;
    }
  }
}

TEST(LowerTextSpacingApplied, TextAutospaceSizeIsTheGapAsAMultipleOfTheIc) {
  Fonts f;
  struct Row {
    const char * value;
    double gap;
    size_t justified_count;
  };
  // 4 boundaries of gap each: the first line of the justified way is 526 and four gaps, and holds as many of the glyphs as fit in 560
  const Row rows[] = {{"0", 0, 6}, {"0.125", 12.5, 5}, {"0.25", 25, 5}, {"0.5", 50, 4}, {"1", 100, 3}, {"initial", 12.5, 5}, {"1e-1", 10, 5}};
  for (const Way way : kWays) {
    const bool justified = way == Way::Justified;
    const char * text = justified ? kMixedLong : kMixed;
    const Laid base = Lay(f, way, "text-autospace: no-autospace", text, kJustifiedMixed);
    for (const Row & row : rows) {
      const Laid got = Lay(f, way, std::string("text-autospace-size: ") + row.value, text, kJustifiedMixed);
      SCOPED_TRACE(row.value);
      if (justified) {
        EXPECT_EQ(FirstLine(got), row.justified_count) << Name(way);
        continue;
      }
      EXPECT_MOVED(got, base, (std::vector<double>{0, row.gap, 2 * row.gap, 3 * row.gap, 4 * row.gap}));
    }
  }
}

TEST(LowerTextSpacingApplied, TextAutospaceSizeIsInheritedFromTheRootByTheText) {
  Fonts f;
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  Lowered l;
  // the size is the root's, inherited by the text and by the spans in it, each of which hands the layout its own element's
  LowerSvg(Svg("width=\"4000\" height=\"4000\" font-size=\"100\" font-family=\"Ghoti Fixture Vertical Text\" style=\"text-autospace-size: 0.5\"",
               "<text x=\"0\" y=\"100\">&#x65E5;A</text>"), l, 0, 0, &options);
  GSHSCENE_Glyph_Run run;
  ASSERT_GE(l.Items(), (size_t) 1);
  ASSERT_EQ(gshscene_resource_glyph_run(l.Item(0).resource, &run), GSHSCENE_OK);
  ASSERT_EQ(run.glyph_count, (size_t) 2);
  EXPECT_NEAR(run.glyphs[1].x, 150, 1e-6) << "the gap of 0.5 ic after the ideograph of 100";
}

TEST(LowerTextSpacingApplied, InsertKeepsASpaceAndReplaceTakesItsPlaceWithTheGap) {
  Fonts f;
  // an ideograph, a space and A, then an ideograph: `insert` puts a gap only where there is no space (after A), and `replace` also where there is one, and removes it
  const char * text = "&#x65E5; A&#x65E5;";
  const char * justified_text = "&#x65E5; A&#x65E5; A&#x65E5;&#x65E5;&#x65E5;&#x65E5;";
  for (const Way way : kWays) {
    const bool justified = way == Way::Justified;
    const Laid base = Lay(f, way, "text-autospace: no-autospace", justified ? justified_text : text, 380);
    const Laid insert = Lay(f, way, "text-autospace: insert", justified ? justified_text : text, 380);
    const Laid replace = Lay(f, way, "text-autospace: replace", justified ? justified_text : text, 380);
    const Laid normal = Lay(f, way, "text-autospace: normal", justified ? justified_text : text, 380);
    if (justified) {
      EXPECT_EQ(FirstLine(insert), (size_t) 4) << "the space is kept";
      EXPECT_EQ(FirstLine(replace), (size_t) 6) << "the space is a gap of an eighth, which is less";
      EXPECT_EQ(FirstLine(normal), FirstLine(insert)) << "insert is what normal does";
      continue;
    }
    EXPECT_MOVED(insert, base, (std::vector<double>{0, 0, 0, 12.5}));
    EXPECT_MOVED(replace, base, (std::vector<double>{0, 0, -12.5, 0}));
    EXPECT_MOVED(normal, insert, (std::vector<double>{0, 0, 0, 0}));
  }
}

TEST(LowerTextSpacingApplied, ReplaceWithOtherKeywordsKeepsThem) {
  Fonts f;
  const char * text = "&#x65E5; A&#x65E5; 1";
  for (const Way way : {Way::Plain, Way::Wrapped, Way::Vertical}) {
    const Laid base = Lay(f, way, "text-autospace: no-autospace", text);
    const Laid alpha = Lay(f, way, "text-autospace: ideograph-alpha replace", text);
    // only the space before the letter is replaced; the one before the digit is no boundary of an ideograph and a letter, so it stays
    EXPECT_MOVED(alpha, base, (std::vector<double>{0, 0, -12.5, 0, 0, 0}));
  }
}

TEST(LowerTextSpacingApplied, PunctuationIsRefusedWithItsReasonAndDrawsNothing) {
  Fonts f;
  for (const Way way : kWays) {
    for (const char * value : {"text-autospace: punctuation", "text-autospace: ideograph-alpha punctuation", "text-autospace: ideograph-alpha ideograph-numeric punctuation replace",
             "text-spacing: punctuation insert", "text-spacing: ideograph-alpha punctuation"}) {
      GVEC_Lower_Options options;
      memset(&options, 0, sizeof options);
      options.fonts = f.fonts;
      Lowered l;
      std::string extra = way == Way::Wrapped ? "inline-size: 2000px; " : way == Way::Justified ? "inline-size: 300px; text-align: justify; " : "";
      LowerSvg(Svg("width=\"4000\" height=\"4000\" font-size=\"100\" font-family=\"Ghoti Fixture Vertical Text\"",
                   std::string("<text x=\"0\" y=\"100\"") + (way == Way::Vertical ? " writing-mode=\"vertical-rl\"" : "") + " style=\"" + extra + value + "\">&#x65E5;A&#x65E5;</text>"),
               l, 0, 0, &options);
      const GVEC_Diagnostic * refusal = l.Refusal(GVEC_LOWER_TEXT);
      ASSERT_NE(refusal, nullptr) << Name(way) << ": " << value;
      EXPECT_EQ(l.Refusals(), (size_t) 1) << Name(way) << ": " << value;
      EXPECT_EQ(l.Items(), (size_t) 0) << Name(way) << ": " << value << ": the text is not drawn as another value would draw it";
    }
  }
}

TEST(LowerTextSpacingApplied, ThePunctuationRefusalIsOfTheTextThatHasItAndNoOther) {
  Fonts f;
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  Lowered l;
  LowerSvg(Svg("width=\"4000\" height=\"4000\" font-size=\"100\" font-family=\"Ghoti Fixture Vertical Text\"",
               "<text x=\"0\" y=\"100\" style=\"text-autospace: punctuation\">A</text><text x=\"0\" y=\"300\">A</text>"), l, 0, 0, &options);
  EXPECT_EQ(l.Refusals(), (size_t) 1);
  EXPECT_EQ(l.Items(), (size_t) 1) << "the other text is drawn";
}

namespace {

/** Corner brackets, ideographs, and a full stop: an opening mark, an ideograph, a closing mark, an opening one, an ideograph, a closing one, a full stop. */
const char * const kBrackets = "&#x300C;&#x65E5;&#x300D;&#x300C;&#x672C;&#x300D;&#x3002;";

}  // namespace

TEST(LowerTextSpacingApplied, TextSpacingTrimAppliesTheStartAndTheAdjacentPositionsToTheLine) {
  Fonts f;
  struct Row {
    const char * value;
    std::vector<double> moved;  // from space-all, which trims nothing
  };
  // Glyphs: an opening mark at the start, a closing mark and an opening one adjacent, two closing ones adjacent. A trim is half an ic, 50: of an opening
  // mark the half before its ink, so the mark itself moves back, and of a closing one the half after it.
  const Row rows[] = {
      {"space-all", {0, 0, 0, 0, 0, 0, 0}},
      {"normal", {0, 0, 0, -50, -50, -50, -100}},
      {"space-start trim-adjacent allow-end", {0, 0, 0, -50, -50, -50, -100}},
      {"auto", {0, 0, 0, -50, -50, -50, -100}},
      {"trim-start", {-50, -50, -50, -100, -100, -100, -150}},
      {"trim-both", {-50, -50, -50, -100, -100, -100, -150}},
      {"space-first", {0, 0, 0, -50, -50, -50, -100}},
      {"space-adjacent", {-50, -50, -50, -50, -50, -50, -50}},
      {"trim-start space-adjacent", {-50, -50, -50, -50, -50, -50, -50}},
      {"space-start space-adjacent", {0, 0, 0, 0, 0, 0, 0}},
      {"trim-adjacent", {-50, -50, -50, -100, -100, -100, -150}},
      {"trim-all", {-50, -50, -50, -150, -150, -150, -200}},
  };
  for (const Way way : {Way::Plain, Way::Wrapped, Way::Vertical}) {
    const Laid base = Lay(f, way, "text-spacing-trim: space-all", kBrackets);
    ASSERT_EQ(base.glyphs.size(), (size_t) 7) << Name(way);
    for (const Row & row : rows) {
      const Laid got = Lay(f, way, std::string("text-spacing-trim: ") + row.value, kBrackets);
      SCOPED_TRACE(row.value);
      EXPECT_MOVED(got, base, row.moved);
    }
  }
}

TEST(LowerTextSpacingApplied, TextSpacingTrimGivesAJustifiedLineTheRoomItTrims) {
  Fonts f;
  // the seven glyphs of the brackets and the full stop are 700 wide with no trim, and the line is 700: each 100 that a position trims lets one more ideograph in
  // (the ideographs after the full stop). A justified line is as wide as its box, so the last glyph's end is at 700 whatever is trimmed.
  const std::string text = std::string(kBrackets) + "&#x65E5;&#x65E5;&#x65E5;&#x65E5;&#x65E5;&#x65E5;&#x65E5;&#x65E5;";
  struct Row {
    const char * value;
    size_t first_line;
  };
  const Row rows[] = {
      {"space-all", 7}, {"space-start space-adjacent", 7}, {"normal", 8}, {"auto", 8}, {"space-first", 8}, {"trim-start", 8},
      {"trim-both", 8}, {"space-adjacent", 7}, {"trim-all", 9},
  };
  for (const Row & row : rows) {
    const Laid got = Lay(f, Way::Justified, std::string("text-spacing-trim: ") + row.value, text, 700);
    EXPECT_EQ(FirstLine(got), row.first_line) << row.value;
    ASSERT_GE(got.glyphs.size(), row.first_line) << row.value;
    EXPECT_NEAR(got.glyphs[row.first_line - 1].along + 100, 700, 1e-6) << row.value << ": the line is justified";
  }
}

TEST(LowerTextSpacingApplied, TextSpacingTrimTrimsTheClosingMarkAtTheEndOfALineOnlyWhenThePositionSaysSo) {
  Fonts f;
  // six ideographs and a full stop, 700 wide, anchored at its end where there is a line of its own: the full stop is half trimmed (50) under trim-end
  const char * text = "&#x65E5;&#x65E5;&#x65E5;&#x65E5;&#x65E5;&#x65E5;&#x3002;";
  struct Row {
    const char * value;
    double shifted;
  };
  const Row rows[] = {{"space-end", 0}, {"space-all", 0}, {"trim-end", 50}, {"trim-both", 50}, {"allow-end", 0}, {"normal", 0}};
  for (const Way way : {Way::Plain, Way::Vertical}) {
    const Laid base = Lay(f, way, "text-spacing-trim: space-all", text, 0, "end");
    for (const Row & row : rows) {
      const Laid got = Lay(f, way, std::string("text-spacing-trim: ") + row.value, text, 0, "end");
      SCOPED_TRACE(row.value);
      EXPECT_MOVED(got, base, (std::vector<double>{row.shifted, row.shifted, row.shifted, row.shifted, row.shifted, row.shifted, row.shifted}));
    }
  }
  // wrapped and justified: a line of 650, and allow-end trims the mark only so that it fits. 700 do not, 650 with the mark trimmed do.
  struct Fit {
    const char * value;
    size_t first_line;
  };
  const Fit fits[] = {{"space-end", 5}, {"space-all", 5}, {"trim-end", 7}, {"trim-both", 7}, {"allow-end", 7}, {"normal", 7}};
  for (const Way way : {Way::Wrapped, Way::Justified}) {
    const std::string longer = std::string(text) + "&#x65E5;&#x65E5;&#x65E5;";
    for (const Fit & fit : fits) {
      std::string style = std::string("text-spacing-trim: ") + fit.value + (way == Way::Wrapped ? "; inline-size: 650px" : "");
      // the wrapped way sets its own inline-size to 2000, which the later declaration of the style overrides
      const Laid got = Lay(f, way, style, way == Way::Wrapped ? text : longer.c_str(), 650);
      SCOPED_TRACE(fit.value);
      if (way == Way::Wrapped) {
        EXPECT_EQ(FirstLine(got), fit.first_line);
      }
      else {
        EXPECT_EQ(FirstLine(got), fit.first_line);
        if (fit.first_line == 5) {
          EXPECT_NEAR(got.glyphs[4].along + 100, 650, 1e-6) << "the line is justified";
        }
      }
    }
  }
}

TEST(LowerTextSpacingApplied, SpaceFirstSpacesTheFirstLineAndTrimsTheLinesAfterItAtTheirStart) {
  Fonts f;
  // two lines of 300: the second begins with an opening bracket, which is trimmed at its start under trim-start and spaced under space-start; space-first trims it
  // (it is not the first line, and no forced break comes before it)
  const char * text = "&#x65E5;&#x65E5;&#x65E5;&#x300C;&#x65E5;";
  struct Row {
    const char * value;
    double second_line_first;  // where the ideograph after the bracket is, on the second line
  };
  const Row rows[] = {{"space-start", 100}, {"space-first", 50}, {"trim-start", 50}};
  for (const Way way : {Way::Wrapped, Way::Justified}) {
    for (const Row & row : rows) {
      const Laid got = Lay(f, way, std::string("inline-size: 300px; text-spacing-trim: ") + row.value, text, 300);
      ASSERT_EQ(got.glyphs.size(), (size_t) 5) << Name(way) << " " << row.value;
      EXPECT_EQ(FirstLine(got), (size_t) 3) << Name(way) << " " << row.value;
      EXPECT_NEAR(got.glyphs[4].along, row.second_line_first, 1e-6) << Name(way) << " " << row.value;
    }
  }
  // the first line: the same bracket at the start of the text is spaced under space-first and space-start and trimmed under trim-start
  for (const Way way : {Way::Plain, Way::Wrapped, Way::Vertical}) {
    const std::string start = "&#x300C;&#x65E5;";
    const Laid spaced = Lay(f, way, "text-spacing-trim: space-first", start);
    const Laid trimmed = Lay(f, way, "text-spacing-trim: trim-start", start);
    EXPECT_NEAR(spaced.glyphs[1].along - spaced.glyphs[0].along, 100, 12.5 + 1e-6) << Name(way);
    EXPECT_NEAR(Moved(trimmed, spaced)[1], -50, 1e-6) << Name(way);
  }
}

TEST(LowerTextSpacingApplied, TextSpacingTrimAllIsTheTrimOfEveryMarkWhereverItIs) {
  Fonts f;
  for (const Way way : {Way::Plain, Way::Wrapped, Way::Vertical}) {
    const Laid spaced = Lay(f, way, "text-spacing-trim: space-all", kBrackets);
    const Laid all = Lay(f, way, "text-spacing-trim: trim-all", kBrackets);
    // the marks at 0, 2, 3, 5 and 6 each lose 50, an opening one before its ink and a closing one after it
    EXPECT_MOVED(all, spaced, (std::vector<double>{-50, -50, -50, -150, -150, -150, -200}));
  }
}

TEST(LowerTextSpacingApplied, TheShorthandSetsTheLonghandsItNamesAndLeavesTheSize) {
  Fonts f;
  for (const Way way : {Way::Plain, Way::Wrapped, Way::Vertical}) {
    const Laid base = Lay(f, way, "text-autospace: no-autospace; text-spacing-trim: space-all", kMixed);
    const Laid none = Lay(f, way, "text-spacing: none", kMixed);
    EXPECT_MOVED(none, base, (std::vector<double>{0, 0, 0, 0, 0}));
    const Laid size_kept = Lay(f, way, "text-autospace-size: 0.5; text-spacing: ideograph-alpha", kMixed);
    // text-spacing does not set text-autospace-size: the 0.5 stands
    EXPECT_MOVED(size_kept, base, (std::vector<double>{0, 50, 100, 100, 100}));
  }
}

// ---- The spacing properties per span (CSS Text 4: the spacing at an element boundary is the innermost element's that contains it) -----------------------------------------

namespace {

/** `body` with each of `{1}` and `{2}` (the two characters a boundary lies between) and `{P}`, `{Q}` and `{R}` (the styles of three spans) replaced. */
std::string Fill(std::string body, const std::string & first, const std::string & second, const std::string & p, const std::string & q, const std::string & r) {
  const std::pair<const char *, const std::string *> tokens[] = {{"{1}", &first}, {"{2}", &second}, {"{P}", &p}, {"{Q}", &q}, {"{R}", &r}};
  for (const auto & token : tokens) {
    for (size_t at = body.find(token.first); at != std::string::npos; at = body.find(token.first, at + token.second->size())) {
      body.replace(at, 3, *token.second);
    }
  }
  return body;
}

/** Where the boundary between the first and the second character of a body lies in the element tree, and so whose values decide it. */
struct Nesting {
  const char * name;
  const char * body;      ///< Two characters, {1} and {2}, in spans of the styles {P}, {Q} and {R}, in the text of the style `text_style`.
  char decides;           ///< The element whose value decides the boundary: 'T' the text, or 'P', 'Q' or 'R'.
};

const Nesting kNestings[] = {
    {"sibling spans: their parent, the text", "<tspan style=\"{P}\">{1}</tspan><tspan style=\"{Q}\">{2}</tspan>", 'T'},
    {"the text's own text, then a child span: the text", "{1}<tspan style=\"{P}\">{2}</tspan>", 'T'},
    {"a child span, then the text's own text: the text", "<tspan style=\"{P}\">{1}</tspan>{2}", 'T'},
    {"two spans inside one: that one", "<tspan style=\"{P}\"><tspan style=\"{Q}\">{1}</tspan><tspan style=\"{R}\">{2}</tspan></tspan>", 'P'},
    {"a span's own text, then a span inside it: the outer", "<tspan style=\"{P}\">{1}<tspan style=\"{Q}\">{2}</tspan></tspan>", 'P'},
    {"a span inside a span, then that span's own text: the outer", "<tspan style=\"{P}\"><tspan style=\"{Q}\">{1}</tspan>{2}</tspan>", 'P'},
    {"the end of a nested span and a sibling of its parent: the text", "<tspan style=\"{P}\"><tspan style=\"{Q}\">{1}</tspan></tspan><tspan style=\"{R}\">{2}</tspan>", 'T'},
    {"the text's own text, then a span nested twice: the text", "{1}<tspan style=\"{P}\"><tspan style=\"{Q}\">{2}</tspan></tspan>", 'T'},
    {"two spans that are siblings of different depth: their parent", "<tspan style=\"{P}\"><tspan style=\"{Q}\">{1}</tspan></tspan><tspan style=\"{R}\"><tspan style=\"{P}\">{2}</tspan></tspan>", 'T'},
    {"one span's whole text: its own", "<tspan style=\"{P}\">{1}{2}</tspan>", 'P'},
};

/**
 * Each nesting, once with the value that decides the boundary set on the element that decides it and the other value on all the others, and once the other way round:
 * the boundary has the value of the element that contains it and no other's. `on` is the value that has an effect and `off` the one that has none, and `moves` is how far
 * each glyph of the text is moved by the effect, from where `off` puts it (`tail` is a character after the two, in the text's own text, which a mark that gives up room shows in).
 */
void ExpectTheContainingElementDecides(Fonts & f, const char * property, const char * on, const char * off, const std::string & first, const std::string & second,
    const std::vector<double> & moves, const std::string & tail = "", const std::string & text_extra = "") {
  for (const Way way : {Way::Plain, Way::Wrapped, Way::Vertical}) {  // justification does not enter into where a boundary lies
    for (const Nesting & nesting : kNestings) {
      const std::string off_style = std::string(property) + ": " + off;
      const Laid base = Lay(f, way, text_extra + off_style, Fill(nesting.body, first, second, off_style, off_style, off_style) + tail);
      for (const bool effect : {true, false}) {
        const std::string yes = std::string(property) + ": " + (effect ? on : off);
        const std::string no = std::string(property) + ": " + (effect ? off : on);
        // the deciding element has `yes`; every other element has `no`
        auto value = [&](char who) { return who == nesting.decides ? yes : no; };
        const std::string text_style = text_extra + value('T');
        const std::string body = Fill(nesting.body, first, second, value('P'), value('Q'), value('R')) + tail;
        const Laid got = Lay(f, way, text_style, body);
        SCOPED_TRACE(std::string(Name(way)) + ", " + nesting.name + ", " + property + ": " + on + " against " + off + (effect ? ", on at its element" : ", off at its element"));
        EXPECT_MOVED(got, base, (effect ? moves : std::vector<double>(moves.size(), 0)));
      }
    }
  }
}

}  // namespace

TEST(LowerTextSpacingSpans, TheGapBetweenAnIdeographAndALetterIsTheContainingElementsAndNoOthers) {
  Fonts f;
  ExpectTheContainingElementDecides(f, "text-autospace", "normal", "no-autospace", "&#x65E5;", "A", {0, 12.5});
  ExpectTheContainingElementDecides(f, "text-autospace", "ideograph-alpha", "no-autospace", "&#x65E5;", "A", {0, 12.5});
  ExpectTheContainingElementDecides(f, "text-autospace", "ideograph-numeric", "no-autospace", "&#x65E5;", "1", {0, 12.5});
}

TEST(LowerTextSpacingSpans, TheGapAtABoundaryReadsTheLetterFirstToo) {
  Fonts f;
  ExpectTheContainingElementDecides(f, "text-autospace", "normal", "no-autospace", "A", "&#x65E5;", {0, 12.5});
}

TEST(LowerTextSpacingSpans, TheSizeOfTheGapIsTheContainingElementsToo) {
  Fonts f;
  ExpectTheContainingElementDecides(f, "text-autospace-size", "0.5", "0", "&#x65E5;", "A", {0, 50});
  ExpectTheContainingElementDecides(f, "text-autospace-size", "1", "0.125", "&#x65E5;", "1", {0, 87.5});
}

TEST(LowerTextSpacingSpans, WithinOneSpanItsOwnValueSpacesTwoOfItsCharacters) {
  Fonts f;
  for (const Way way : kWays) {
    const Laid base = Lay(f, way, "text-autospace: no-autospace", "<tspan>&#x65E5;A</tspan>");
    const Laid spaced = Lay(f, way, "text-autospace: no-autospace", "<tspan style=\"text-autospace: normal\">&#x65E5;A</tspan>");
    const Laid unspaced = Lay(f, way, "text-autospace: normal", "<tspan style=\"text-autospace: no-autospace\">&#x65E5;A</tspan>");
    EXPECT_NEAR(Moved(spaced, base)[1], 12.5, 1e-6) << Name(way);
    EXPECT_NEAR(Moved(unspaced, base)[1], 0, 1e-6) << Name(way);
  }
}

TEST(LowerTextSpacingSpans, AValueNoElementGivesIsTheInitialOne) {
  Fonts f;
  for (const Way way : kWays) {
    const Laid base = Lay(f, way, "text-autospace: no-autospace", "&#x65E5;A");
    // nothing is declared anywhere: the initial `normal`, between spans as within one
    EXPECT_NEAR(Moved(Lay(f, way, "", "<tspan>&#x65E5;</tspan><tspan>A</tspan>"), base)[1], 12.5, 1e-6) << Name(way);
    EXPECT_NEAR(Moved(Lay(f, way, "", "<tspan>&#x65E5;A</tspan>"), base)[1], 12.5, 1e-6) << Name(way);
    // `initial` on the span that has the second character is `normal` for the span, and the text's own value stays the boundary's
    EXPECT_NEAR(Moved(Lay(f, way, "text-autospace: no-autospace", "&#x65E5;<tspan style=\"text-autospace: initial\">A</tspan>"), base)[1], 0, 1e-6) << Name(way);
    EXPECT_NEAR(Moved(Lay(f, way, "text-autospace: no-autospace", "<tspan style=\"text-autospace: initial\">&#x65E5;A</tspan>"), base)[1], 12.5, 1e-6) << Name(way);
  }
}

TEST(LowerTextSpacingSpans, TheTrimOfTwoMarksBesideEachOtherIsTheContainingElementsAndNoOthers) {
  Fonts f;
  const std::string off = "text-autospace: no-autospace; ";
  // a full stop and an opening bracket: the bracket gives up the half ic before its ink where the pair collapses, which moves it and what follows it (an ideograph, in the text's own text)
  ExpectTheContainingElementDecides(f, "text-spacing-trim", "trim-adjacent", "space-adjacent", "&#x3002;", "&#x300C;", {0, -50, -50}, "&#x65E5;", off);
  ExpectTheContainingElementDecides(f, "text-spacing-trim", "normal", "space-all", "&#x3002;", "&#x300C;", {0, -50, -50}, "&#x65E5;", off);
  // and a closing mark beside a closing one: the first gives up half an ic, which moves the second and what follows it
  ExpectTheContainingElementDecides(f, "text-spacing-trim", "trim-adjacent", "space-adjacent", "&#x300D;", "&#x3002;", {0, -50, -50}, "&#x65E5;", off);
}

namespace {

/** How far the ideograph is from where a spaced bracket is, in a text of an opening bracket and an ideograph, the bracket in a span of `inner` (or the text's own, when `inner` is empty), the text of `outer`. */
double SecondGlyphAtTheStart(Fonts & f, Way way, const std::string & outer, const std::string & inner, bool ideograph_in_span = false) {
  std::string body = inner.empty() ? "&#x300C;&#x65E5;" : "<tspan style=\"" + inner + "\">&#x300C;</tspan>&#x65E5;";
  if (ideograph_in_span) {
    body = "&#x300C;<tspan style=\"" + inner + "\">&#x65E5;</tspan>";
  }
  const Laid got = Lay(f, way, "text-autospace: no-autospace; " + outer, body);
  const Laid spaced = Lay(f, way, "text-autospace: no-autospace; text-spacing-trim: space-all", "&#x300C;&#x65E5;");
  EXPECT_EQ(got.glyphs.size(), (size_t) 2) << Name(way);
  EXPECT_EQ(spaced.glyphs.size(), (size_t) 2) << Name(way);
  return got.glyphs.size() == 2 && spaced.glyphs.size() == 2 ? got.glyphs[1].along - spaced.glyphs[0].along : -1;
}

}  // namespace

TEST(LowerTextSpacingSpans, AnOpeningMarkAtTheStartOfALineIsTrimmedByTheValueOfItsOwnSpan) {
  Fonts f;
  for (const Way way : {Way::Plain, Way::Wrapped, Way::Vertical}) {
    SCOPED_TRACE(Name(way));
    EXPECT_NEAR(SecondGlyphAtTheStart(f, way, "text-spacing-trim: space-start", ""), 100, 1e-6);
    EXPECT_NEAR(SecondGlyphAtTheStart(f, way, "text-spacing-trim: trim-start", ""), 50, 1e-6);
    // the mark's own span decides, not the text's
    EXPECT_NEAR(SecondGlyphAtTheStart(f, way, "text-spacing-trim: space-start", "text-spacing-trim: trim-start"), 50, 1e-6);
    EXPECT_NEAR(SecondGlyphAtTheStart(f, way, "text-spacing-trim: trim-start", "text-spacing-trim: space-start"), 100, 1e-6);
    // and not that of the span of the character after it
    EXPECT_NEAR(SecondGlyphAtTheStart(f, way, "text-spacing-trim: space-start", "text-spacing-trim: trim-start", true), 100, 1e-6);
    EXPECT_NEAR(SecondGlyphAtTheStart(f, way, "text-spacing-trim: trim-start", "text-spacing-trim: space-start", true), 50, 1e-6);
  }
}

TEST(LowerTextSpacingSpans, TheStartOfASecondLineIsTrimmedByTheValueOfTheSpanTheMarkIsIn) {
  Fonts f;
  // two lines of 300: the second begins with the opening bracket, in a span of its own
  const std::string a = "&#x65E5;&#x65E5;&#x65E5;";
  for (const Way way : {Way::Wrapped, Way::Justified}) {
    SCOPED_TRACE(Name(way));
    const Laid trimmed = Lay(f, way, "inline-size: 300px; text-spacing-trim: space-start", a + "<tspan style=\"text-spacing-trim: trim-start\">&#x300C;</tspan>&#x65E5;", 300);
    const Laid spaced = Lay(f, way, "inline-size: 300px; text-spacing-trim: trim-start", a + "<tspan style=\"text-spacing-trim: space-start\">&#x300C;</tspan>&#x65E5;", 300);
    ASSERT_EQ(trimmed.glyphs.size(), (size_t) 5);
    ASSERT_EQ(spaced.glyphs.size(), (size_t) 5);
    EXPECT_EQ(FirstLine(trimmed), (size_t) 3);
    EXPECT_NEAR(trimmed.glyphs[4].along, 50, 1e-6);
    EXPECT_NEAR(spaced.glyphs[4].along, 100, 1e-6);
  }
}

TEST(LowerTextSpacingSpans, AClosingMarkAtTheEndOfALineIsTrimmedByTheValueOfItsOwnSpan) {
  Fonts f;
  const std::string six = "&#x65E5;&#x65E5;&#x65E5;&#x65E5;&#x65E5;&#x65E5;";
  for (const Way way : {Way::Plain, Way::Vertical}) {
    SCOPED_TRACE(Name(way));
    // the line is anchored at its end, so a mark trimmed at the end moves all of it by half an ic
    const Laid base = Lay(f, way, "text-spacing-trim: space-all", six + "&#x3002;", 0, "end");
    const Laid mark = Lay(f, way, "text-spacing-trim: space-end", six + "<tspan style=\"text-spacing-trim: trim-end\">&#x3002;</tspan>", 0, "end");
    const Laid text = Lay(f, way, "text-spacing-trim: trim-end", six + "<tspan style=\"text-spacing-trim: space-end\">&#x3002;</tspan>", 0, "end");
    const Laid before = Lay(f, way, "text-spacing-trim: space-end", "<tspan style=\"text-spacing-trim: trim-end\">" + six + "</tspan>&#x3002;", 0, "end");
    EXPECT_MOVED(mark, base, (std::vector<double>{50, 50, 50, 50, 50, 50, 50}));
    EXPECT_MOVED(text, base, (std::vector<double>{0, 0, 0, 0, 0, 0, 0}));
    EXPECT_MOVED(before, base, (std::vector<double>{0, 0, 0, 0, 0, 0, 0}));
  }
  // wrapped: a line of 650, and allow-end trims the mark only so that it fits: 700 do not, 650 with the mark trimmed do, and space-end never trims
  const std::string text = six + "&#x3002;";
  for (const Way way : {Way::Wrapped, Way::Justified}) {
    SCOPED_TRACE(Name(way));
    const std::string longer = way == Way::Wrapped ? text : text + "&#x65E5;&#x65E5;&#x65E5;";
    const std::string size = way == Way::Wrapped ? "; inline-size: 650px" : "";
    EXPECT_EQ(FirstLine(Lay(f, way, "text-spacing-trim: allow-end" + size, six + "<tspan style=\"text-spacing-trim: space-end\">&#x3002;</tspan>" + (way == Way::Wrapped ? "" : "&#x65E5;&#x65E5;&#x65E5;"), 650)), (size_t) 5);
    EXPECT_EQ(FirstLine(Lay(f, way, "text-spacing-trim: space-end" + size, six + "<tspan style=\"text-spacing-trim: allow-end\">&#x3002;</tspan>" + (way == Way::Wrapped ? "" : "&#x65E5;&#x65E5;&#x65E5;"), 650)), (size_t) 7);
    EXPECT_EQ(FirstLine(Lay(f, way, "text-spacing-trim: allow-end" + size, longer, 650)), (size_t) 7);
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
