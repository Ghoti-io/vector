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
 * lowering without one makes.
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

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
