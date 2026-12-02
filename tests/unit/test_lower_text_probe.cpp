/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Vector.
 *
 * Ghoti.io Vector is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * Ghoti.io Vector is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
 * or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
 * License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file
 *
 * The probe of the text layout (gvec_lw_text_probe): the hook the text-diff gate reads the layout through. Its contract is that it only observes,
 * that it sees a wrapped text's lines before the glyphs and the glyphs before the runs, and that a lowering with a probe set makes the list a
 * lowering without one makes. The probe also shows the style of each glyph's span, which is how the tests of the spacing properties (`text-autospace`,
 * `text-spacing-trim`) see the value the lowering read; test_lower_text_spacing.cpp holds what the layout does with them.
 */

#include "../lower_helpers.h"

#include <algorithm>
#include <string>
#include <vector>

#include <ghoti.io/font/discover.h>

#include "../../src/codec/svg/lower/lower_text_types.h"

namespace {

using gvec_test::Lowered;
using gvec_test::LowerSvg;
using gvec_test::Svg;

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

struct Seen {
  std::vector<std::string> order;
  std::vector<gvec_lw_text_probe_line> lines;
  std::vector<uint32_t> code_points; ///< The code point of each glyph's character, in glyph order.
  std::vector<double> xs;
  size_t pieces = 0;
  const GVEC_Svg_Element * text = nullptr;
};

/** The lowering helper lowers a document twice (into a list and into an edit), so what the probe sees comes twice, the second time exactly as the first. */
template <typename T>
bool TwiceTheSame(const std::vector<T> & v) {
  return v.size() % 2 == 0 && std::equal(v.begin(), v.begin() + v.size() / 2, v.begin() + v.size() / 2);
}

void OnLines(void * user, const GVEC_Svg_Element * text, const tctx *, const gvec_lw_text_probe_line * lines, size_t count) {
  Seen * s = static_cast<Seen *>(user);
  s->order.push_back("lines");
  s->text = text;
  s->lines.assign(lines, lines + count);
}

void OnGlyphs(void * user, const GVEC_Svg_Element * text, const tctx * t, const tglyph * glyphs, size_t count) {
  Seen * s = static_cast<Seen *>(user);
  s->order.push_back("glyphs");
  EXPECT_TRUE(s->text == nullptr || s->text == text) << "the lines and the glyphs are of one element";
  s->text = text;
  for (size_t i = 0; i < count; i++) {
    s->code_points.push_back(glyphs[i].ch < t->count ? t->chars[glyphs[i].ch].cp : 0);
    s->xs.push_back(glyphs[i].x);
  }
}

void OnPieces(void * user, const GVEC_Svg_Element * text, const gvec_lw_text * out) {
  Seen * s = static_cast<Seen *>(user);
  s->order.push_back("pieces");
  EXPECT_TRUE(s->text == nullptr || s->text == text);
  s->pieces += out->count;
  s->text = nullptr; // the next layout is of a text of its own
}

/** Lower `<text attrs>content</text>` at font size 100 with the probe `probe` set (or none), keeping the list. */
void Lower(Fonts & f, const std::string & attrs, const std::string & content, const gvec_lw_text_probe * probe, Lowered & l) {
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  gvec_lw_text_probe_set(probe);
  LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\" font-family=\"sans-serif\"", "<text " + attrs + ">" + content + "</text>"), l, 0, 0, &options);
  gvec_lw_text_probe_set(nullptr);
}


/** What a span kept of `text-autospace` and `text-spacing-trim`. */
struct Spacing {
  unsigned autospace;
  int kind, start, adjacent, end;
  bool operator==(const Spacing & o) const {
    return autospace == o.autospace && kind == o.kind && start == o.start && adjacent == o.adjacent && end == o.end;
  }
};

struct SpacingSeen {
  std::vector<Spacing> glyphs; ///< The style of each glyph's span, in glyph order (the list's layout and then the edit's).
  std::vector<double> xs;
};

void OnSpacingGlyphs(void * user, const GVEC_Svg_Element *, const tctx * t, const tglyph * glyphs, size_t count) {
  SpacingSeen * s = static_cast<SpacingSeen *>(user);
  for (size_t i = 0; i < count; i++) {
    const tstyle & st = t->styles[glyphs[i].style];
    s->glyphs.push_back({st.autospace, st.trim_kind, st.trim_start, st.trim_adjacent, st.trim_end});
    s->xs.push_back(glyphs[i].x);
  }
}

/** The style of the glyphs of `<text attrs>content</text>`, once (the helper lowers twice, and the second is the same). */
SpacingSeen SpacingOf(Fonts & f, const std::string & attrs, const std::string & content) {
  SpacingSeen seen;
  gvec_lw_text_probe probe = {&seen, nullptr, OnSpacingGlyphs, nullptr};
  Lowered l;
  Lower(f, attrs, content, &probe, l);
  EXPECT_EQ(seen.glyphs.size() % 2, (size_t) 0);
  seen.glyphs.resize(seen.glyphs.size() / 2);
  seen.xs.resize(seen.xs.size() / 2);
  return seen;
}

const unsigned kAlpha = AUTOSPACE_IDEOGRAPH_ALPHA, kNumeric = AUTOSPACE_IDEOGRAPH_NUMERIC;
const Spacing kNormalTrim = {kAlpha | kNumeric, TRIM_KEYWORDS, TRIM_START_SPACE, TRIM_ADJACENT_TRIM, TRIM_END_ALLOW};

}  // namespace

TEST(LowerTextProbe, AWrappedTextShowsItsLinesBeforeItsGlyphsAndItsGlyphsBeforeItsRuns) {
  Fonts f;
  Seen seen;
  gvec_lw_text_probe probe = {&seen, OnLines, OnGlyphs, OnPieces};
  Lowered l;
  // "AA BB" is 270 wide in a 300 wide area and " CC" would make 420: two lines, the space between them hanging
  Lower(f, "style=\"inline-size: 300px\"", "AA BB CC", &probe, l);
  ASSERT_EQ(seen.order.size(), (size_t) 6) << "once for the list and once for the edit";
  EXPECT_EQ(seen.order[0], "lines");
  EXPECT_EQ(seen.order[1], "glyphs");
  EXPECT_EQ(seen.order[2], "pieces");
  EXPECT_TRUE(TwiceTheSame(seen.order));
  EXPECT_TRUE(TwiceTheSame(seen.xs));
  ASSERT_EQ(seen.lines.size(), (size_t) 2) << "the second layout's lines replace the first's";
  EXPECT_EQ(seen.lines[0].from, (size_t) 0);
  EXPECT_EQ(seen.lines[0].to, (size_t) 5);
  EXPECT_EQ(seen.lines[0].dropped, (size_t) 1) << "the space at the end of the first line is on no line";
  EXPECT_EQ(seen.lines[0].width, 300.0);
  EXPECT_FALSE(seen.lines[0].last);
  EXPECT_EQ(seen.lines[1].from, (size_t) 5) << "the numbering is of the characters that are kept, which the glyphs' `ch` indexes";
  EXPECT_EQ(seen.lines[1].to, (size_t) 7);
  EXPECT_TRUE(seen.lines[1].last);
  EXPECT_EQ(seen.lines[1].baseline - seen.lines[0].baseline, 100.0);
  ASSERT_EQ(seen.code_points.size(), (size_t) 14);
  EXPECT_EQ(seen.code_points[5], (uint32_t) 'C');
  EXPECT_EQ(seen.pieces, (size_t) 2) << "one run for each layout";
}

TEST(LowerTextProbe, TheLineFeedThatEndsALineIsOnNoLine) {
  Fonts f;
  Seen seen;
  gvec_lw_text_probe probe = {&seen, OnLines, OnGlyphs, nullptr};
  Lowered l;
  // preserved white space: the line feed is a forced break, the first line is "AA" and ends the paragraph's first line, and the break itself is dropped from it
  Lower(f, "style=\"inline-size: 300px; white-space-collapse: preserve\"", "AA\nBB", &probe, l);
  ASSERT_EQ(seen.lines.size(), (size_t) 2);
  EXPECT_EQ(seen.lines[0].from, (size_t) 0);
  EXPECT_EQ(seen.lines[0].to, (size_t) 2) << "the line feed is not on the line it ends";
  EXPECT_EQ(seen.lines[0].dropped, (size_t) 1);
  EXPECT_TRUE(seen.lines[0].last) << "a forced break ends a paragraph";
  EXPECT_EQ(seen.lines[1].from, (size_t) 2) << "the numbering is of the characters that are kept, and the line feed is not one of them";
  // the same where the spaces do not hang (nowrap is `pre` to the layout): the line feed is still on no line
  Seen pre;
  gvec_lw_text_probe pre_probe = {&pre, OnLines, OnGlyphs, nullptr};
  Lowered m;
  Lower(f, "style=\"inline-size: 300px; white-space-collapse: preserve; text-wrap-mode: nowrap\"", "AA\nBB", &pre_probe, m);
  ASSERT_EQ(pre.lines.size(), (size_t) 2);
  EXPECT_EQ(pre.lines[0].to, (size_t) 2) << "the line feed is not on the line it ends, whether or not it hangs";
  EXPECT_EQ(pre.lines[1].from, (size_t) 2);
}

TEST(LowerTextProbe, TheMarksOfEmphasisTakeRoomInTheLinesOfAWrappedText) {
  Fonts f;
  Seen plain, marked;
  gvec_lw_text_probe plain_probe = {&plain, OnLines, nullptr, nullptr};
  gvec_lw_text_probe marked_probe = {&marked, OnLines, nullptr, nullptr};
  Lowered a, b;
  Lower(f, "style=\"inline-size: 300px\"", "AA BB CC", &plain_probe, a);
  Lower(f, "style=\"inline-size: 300px; text-emphasis-style: dot\"", "AA BB CC", &marked_probe, b);
  ASSERT_EQ(plain.lines.size(), (size_t) 2);
  ASSERT_EQ(marked.lines.size(), (size_t) 2);
  EXPECT_EQ(plain.lines[1].baseline - plain.lines[0].baseline, 100.0);
  // the mark is half the size, 50 tall in this font (800 + 200 over 1000), and its track is added to the line box (CSS Text Decoration 4: the effect is that of ruby)
  EXPECT_EQ(marked.lines[1].baseline - marked.lines[0].baseline, 150.0);
}

TEST(LowerTextProbe, TheSpaceOfASpanOfSizeZeroIsStillAPlaceToBreakAWrappedLine) {
  Fonts f;
  Seen seen;
  gvec_lw_text_probe probe = {&seen, OnLines, nullptr, nullptr};
  Lowered l;
  // "AA" and "BB" are 120 wide each in a stretch of 150: the one space between them is in a span of size 0, takes no room, and is where the line breaks
  Lower(f, "style=\"inline-size: 150px\"", "AA<tspan font-size=\"0\"> </tspan>BB", &probe, l);
  ASSERT_EQ(seen.lines.size(), (size_t) 2);
  EXPECT_EQ(seen.lines[0].to, (size_t) 2);
  EXPECT_EQ(seen.lines[0].dropped, (size_t) 1) << "the space hangs, and is dropped from the line it ends";
  EXPECT_EQ(seen.lines[1].from, (size_t) 2) << "the numbering is of the characters that are kept, and the space is not";
}

TEST(LowerTextProbe, AnUnwrappedTextHasNoLinesAndItsGlyphsAreAtTheirPlaces) {
  Fonts f;
  Seen seen;
  gvec_lw_text_probe probe = {&seen, OnLines, OnGlyphs, OnPieces};
  Lowered l;
  Lower(f, "x=\"10\" y=\"50\"", "AB", &probe, l);
  ASSERT_EQ(seen.order.size(), (size_t) 4);
  EXPECT_EQ(seen.order[0], "glyphs");
  EXPECT_EQ(seen.order[1], "pieces");
  EXPECT_TRUE(seen.lines.empty());
  ASSERT_EQ(seen.xs.size(), (size_t) 4);
  EXPECT_EQ(seen.xs[0], 10.0);
  EXPECT_EQ(seen.xs[1], 70.0) << "the test font's letters are 600 units of a 1000 unit em";
}

TEST(LowerTextProbe, ALoweringWithAProbeMakesTheListALoweringWithoutOneMakes) {
  Fonts f;
  Seen seen;
  gvec_lw_text_probe probe = {&seen, OnLines, OnGlyphs, OnPieces};
  for (const char * attrs : {"x=\"10\" y=\"50\"", "style=\"inline-size: 300px; text-align: justify\"", "style=\"writing-mode: vertical-rl\" x=\"200\" y=\"10\""}) {
    Lowered with, without;
    Lower(f, attrs, "AA BB CC", &probe, with);
    Lower(f, attrs, "AA BB CC", nullptr, without);
    EXPECT_EQ(gshscene_list_hash(with.list), gshscene_list_hash(without.list)) << attrs;
    EXPECT_FALSE(seen.order.empty()) << attrs;
    seen.order.clear();
    seen.text = nullptr;
  }
}

TEST(LowerTextProbe, WithNoProbeSetNothingIsCalled) {
  Fonts f;
  Seen seen;
  gvec_lw_text_probe probe = {&seen, OnLines, OnGlyphs, OnPieces};
  gvec_lw_text_probe_set(&probe);
  EXPECT_EQ(gvec_lw_text_probe_get(), &probe);
  gvec_lw_text_probe_set(nullptr);
  EXPECT_EQ(gvec_lw_text_probe_get(), nullptr);
  Lowered l;
  Lower(f, "x=\"10\" y=\"50\"", "AB", nullptr, l);
  EXPECT_TRUE(seen.order.empty());
}

TEST(LowerTextProbe, AProbeWithOnlySomeOfItsFunctionsIsCalledWhereItHasThem) {
  Fonts f;
  Seen seen;
  gvec_lw_text_probe probe = {&seen, nullptr, OnGlyphs, nullptr};
  Lowered l;
  Lower(f, "style=\"inline-size: 300px\"", "AA BB CC", &probe, l);
  ASSERT_EQ(seen.order.size(), (size_t) 2);
  EXPECT_EQ(seen.order[0], "glyphs");
  EXPECT_EQ(seen.order[1], "glyphs");
}

TEST(LowerTextSpacing, TheInitialValuesAreNormal) {
  Fonts f;
  const SpacingSeen seen = SpacingOf(f, "x=\"10\" y=\"50\"", "AB");
  ASSERT_EQ(seen.glyphs.size(), (size_t) 2);
  EXPECT_EQ(seen.glyphs[0], kNormalTrim);
  EXPECT_EQ(seen.glyphs[1], kNormalTrim);
}

TEST(LowerTextSpacing, TextAutospaceKeepsEveryValueOfItsGrammar) {
  Fonts f;
  struct Row {
    const char * value;
    unsigned bits;
  };
  const Row rows[] = {
      {"normal", kAlpha | kNumeric},
      {"no-autospace", 0},
      {"auto", AUTOSPACE_AUTO},
      {"ideograph-alpha", kAlpha},
      {"ideograph-numeric", kNumeric},
      {"ideograph-numeric ideograph-alpha", kAlpha | kNumeric},
      {"insert", kAlpha | kNumeric},
      {"replace", kAlpha | kNumeric | AUTOSPACE_REPLACE},
      {"replace ideograph-alpha", kAlpha | AUTOSPACE_REPLACE},
      {"ideograph-numeric insert", kNumeric},
      {"Ideograph-Alpha REPLACE", kAlpha | AUTOSPACE_REPLACE},
  };
  for (const Row & row : rows) {
    const SpacingSeen seen = SpacingOf(f, std::string("style=\"text-autospace: ") + row.value + "\"", "A");
    ASSERT_EQ(seen.glyphs.size(), (size_t) 1) << row.value;
    EXPECT_EQ(seen.glyphs[0].autospace, row.bits) << row.value;
    EXPECT_EQ(seen.glyphs[0].kind, TRIM_KEYWORDS) << "the other property is untouched: " << row.value;
  }
}

TEST(LowerTextSpacing, TextSpacingTrimKeepsEveryValueOfItsGrammar) {
  Fonts f;
  struct Row {
    const char * value;
    int kind, start, adjacent, end;
  };
  const Row rows[] = {
      {"normal", TRIM_KEYWORDS, TRIM_START_SPACE, TRIM_ADJACENT_TRIM, TRIM_END_ALLOW},
      {"auto", TRIM_AUTO, 0, 0, 0},
      {"trim-all", TRIM_ALL, 0, 0, 0},
      {"space-all", TRIM_KEYWORDS, TRIM_START_SPACE, TRIM_ADJACENT_SPACE, TRIM_END_SPACE},
      {"trim-both", TRIM_KEYWORDS, TRIM_START_TRIM, TRIM_ADJACENT_TRIM, TRIM_END_TRIM},
      {"trim-start", TRIM_KEYWORDS, TRIM_START_TRIM, TRIM_ADJACENT_TRIM, TRIM_END_ALLOW},
      {"space-start", TRIM_KEYWORDS, TRIM_START_SPACE, TRIM_ADJACENT_TRIM, TRIM_END_ALLOW},
      {"space-first", TRIM_KEYWORDS, TRIM_START_SPACE_FIRST, TRIM_ADJACENT_TRIM, TRIM_END_ALLOW},
      {"trim-adjacent", TRIM_KEYWORDS, TRIM_START_TRIM, TRIM_ADJACENT_TRIM, TRIM_END_ALLOW},
      {"space-adjacent", TRIM_KEYWORDS, TRIM_START_TRIM, TRIM_ADJACENT_SPACE, TRIM_END_ALLOW},
      {"trim-end", TRIM_KEYWORDS, TRIM_START_TRIM, TRIM_ADJACENT_TRIM, TRIM_END_TRIM},
      {"space-end", TRIM_KEYWORDS, TRIM_START_TRIM, TRIM_ADJACENT_TRIM, TRIM_END_SPACE},
      {"allow-end", TRIM_KEYWORDS, TRIM_START_TRIM, TRIM_ADJACENT_TRIM, TRIM_END_ALLOW},
      {"trim-start trim-end", TRIM_KEYWORDS, TRIM_START_TRIM, TRIM_ADJACENT_TRIM, TRIM_END_TRIM},
      {"trim-end trim-start", TRIM_KEYWORDS, TRIM_START_TRIM, TRIM_ADJACENT_TRIM, TRIM_END_TRIM},
      {"space-first space-adjacent allow-end", TRIM_KEYWORDS, TRIM_START_SPACE_FIRST, TRIM_ADJACENT_SPACE, TRIM_END_ALLOW},
      {"space-adjacent space-end space-start", TRIM_KEYWORDS, TRIM_START_SPACE, TRIM_ADJACENT_SPACE, TRIM_END_SPACE},
      {"TRIM-ALL", TRIM_ALL, 0, 0, 0},
  };
  for (const Row & row : rows) {
    const SpacingSeen seen = SpacingOf(f, std::string("style=\"text-spacing-trim: ") + row.value + "\"", "A");
    ASSERT_EQ(seen.glyphs.size(), (size_t) 1) << row.value;
    const Spacing & got = seen.glyphs[0];
    EXPECT_EQ(got.kind, row.kind) << row.value;
    if (row.kind == TRIM_KEYWORDS) {
      EXPECT_EQ(got.start, row.start) << row.value;
      EXPECT_EQ(got.adjacent, row.adjacent) << row.value;
      EXPECT_EQ(got.end, row.end) << row.value;
    }
    EXPECT_EQ(got.autospace, kAlpha | kNumeric) << "the other property is untouched: " << row.value;
  }
}

TEST(LowerTextSpacing, AValueOutsideTheGrammarIsDroppedAndTheInheritedValueStands) {
  Fonts f;
  for (const char * bad : {"text-autospace: bogus", "text-autospace: normal replace", "text-autospace: ideograph-alpha ideograph-alpha",
           "text-autospace: no-autospace insert", "text-autospace: punctuation insert ideograph-numeric", "text-autospace: insert replace", "text-autospace: 1",
           "text-spacing-trim: bogus", "text-spacing-trim: trim-all trim-start", "text-spacing-trim: space-all trim-end", "text-spacing-trim: normal trim-end",
           "text-spacing-trim: trim-start space-start", "text-spacing-trim: auto trim-start", "text-spacing-trim: 1px"}) {
    const SpacingSeen seen = SpacingOf(f, "style=\"text-autospace: no-autospace; text-spacing-trim: trim-all\"", std::string("<tspan style=\"") + bad + "\">A</tspan>");
    ASSERT_EQ(seen.glyphs.size(), (size_t) 1) << bad;
    EXPECT_EQ(seen.glyphs[0].autospace, 0u) << bad << ": the declaration is dropped, so the parent's value is inherited";
    EXPECT_EQ(seen.glyphs[0].kind, TRIM_ALL) << bad;
  }
}

TEST(LowerTextSpacing, BothAreInheritedAndASpanMayChangeThem) {
  Fonts f;
  const SpacingSeen seen = SpacingOf(f, "style=\"text-autospace: no-autospace; text-spacing-trim: space-all\"",
      "A<tspan style=\"text-autospace: ideograph-numeric\">B<tspan style=\"text-spacing-trim: trim-all\">C</tspan></tspan>"
      "<tspan style=\"text-autospace: initial; text-spacing-trim: inherit\">D</tspan>");
  ASSERT_EQ(seen.glyphs.size(), (size_t) 4);
  const Spacing spaced = {0, TRIM_KEYWORDS, TRIM_START_SPACE, TRIM_ADJACENT_SPACE, TRIM_END_SPACE};
  EXPECT_EQ(seen.glyphs[0], spaced);
  EXPECT_EQ(seen.glyphs[1], (Spacing{kNumeric, TRIM_KEYWORDS, TRIM_START_SPACE, TRIM_ADJACENT_SPACE, TRIM_END_SPACE}));
  EXPECT_EQ(seen.glyphs[2].autospace, kNumeric);
  EXPECT_EQ(seen.glyphs[2].kind, TRIM_ALL);
  EXPECT_EQ(seen.glyphs[3], (Spacing{kAlpha | kNumeric, TRIM_KEYWORDS, TRIM_START_SPACE, TRIM_ADJACENT_SPACE, TRIM_END_SPACE}));
}

TEST(LowerTextSpacing, TheShorthandSetsBothLonghands) {
  Fonts f;
  struct Row {
    const char * value;
    unsigned autospace;
    int kind;
  };
  const Row rows[] = {
      {"none", 0, TRIM_KEYWORDS},       // space-all and no-autospace
      {"auto", AUTOSPACE_AUTO, TRIM_AUTO},
      {"trim-both ideograph-alpha", kAlpha, TRIM_KEYWORDS},
  };
  for (const Row & row : rows) {
    const SpacingSeen seen = SpacingOf(f, std::string("style=\"text-spacing: ") + row.value + "\"", "A");
    ASSERT_EQ(seen.glyphs.size(), (size_t) 1) << row.value;
    EXPECT_EQ(seen.glyphs[0].autospace, row.autospace) << row.value;
    EXPECT_EQ(seen.glyphs[0].kind, row.kind) << row.value;
  }
  const SpacingSeen none = SpacingOf(f, "style=\"text-spacing: none\"", "A");
  EXPECT_EQ(none.glyphs[0].start, TRIM_START_SPACE);
  EXPECT_EQ(none.glyphs[0].adjacent, TRIM_ADJACENT_SPACE);
  EXPECT_EQ(none.glyphs[0].end, TRIM_END_SPACE);
  const SpacingSeen both = SpacingOf(f, "style=\"text-spacing: trim-both ideograph-alpha\"", "A");
  EXPECT_EQ(both.glyphs[0].start, TRIM_START_TRIM);
  EXPECT_EQ(both.glyphs[0].end, TRIM_END_TRIM);
}

TEST(LowerTextSpacing, ValuesWithNothingToActOnChangeNeitherTheLayoutNorTheList) {
  // Latin letters and spaces have no ideograph beside them and no CJK punctuation: the spacing properties have nothing to act on, whatever their values.
  Fonts f;
  const char * styles[] = {"text-autospace: no-autospace", "text-autospace: auto; text-spacing-trim: auto", "text-spacing-trim: trim-all",
      "text-autospace: ideograph-alpha replace; text-spacing-trim: space-first trim-adjacent trim-end", "text-spacing: none", "text-autospace-size: 3"};
  struct Shape {
    const char * geometry;
    const char * style;
  };
  for (const Shape & shape : {Shape{"x=\"10\" y=\"50\"", ""}, Shape{"", "inline-size: 300px; text-align: justify; "}, Shape{"x=\"200\" y=\"10\"", "writing-mode: vertical-rl; "}}) {
    Lowered without;
    Lower(f, std::string(shape.geometry) + " style=\"" + shape.style + "\"", "AA BB CC", nullptr, without);
    for (const char * style : styles) {
      Lowered with;
      Lower(f, std::string(shape.geometry) + " style=\"" + shape.style + style + "\"", "AA BB CC", nullptr, with);
      EXPECT_EQ(gshscene_list_hash(with.list), gshscene_list_hash(without.list)) << shape.geometry << shape.style << " with " << style;
    }
  }
}

TEST(LowerTextSpacing, SpansThatDifferOnlyInThemAreShapedTogether) {
  Fonts f;
  const SpacingSeen one = SpacingOf(f, "x=\"10\" y=\"50\"", "AB");
  const SpacingSeen two = SpacingOf(f, "x=\"10\" y=\"50\"", "<tspan style=\"text-autospace: no-autospace\">A</tspan><tspan style=\"text-spacing-trim: trim-all\">B</tspan>");
  ASSERT_EQ(two.glyphs.size(), (size_t) 2);
  EXPECT_NE(two.glyphs[0].autospace, two.glyphs[1].autospace);
  EXPECT_EQ(one.xs, two.xs);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
