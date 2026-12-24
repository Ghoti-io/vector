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
 * White space that takes room and draws nothing: a tab and a line feed that `white-space` keeps, a forced break, spaces that collapsing removed, and a
 * space no font given has. Whatever the face's space is (blank, missing, or with an outline, as in a handwriting face that rules its lines), nothing is
 * drawn for them, the characters around them keep their places, no part of the text is refused, and every glyph the scene is given is one the face
 * has: a renderer reports any other, and a strict one stops at it.
 *
 * Then where a kept line feed and a kept tab put what follows them (SVG 2, 11.5 and 11.6.1; CSS Text 3, 4.1.2 and 4.2).
 *
 * In the test face a letter is 600 units wide, the space 300 and the missing-glyph box 600, and a line is 1000 high. So at a font size of 100 a tab stop, which
 * is every eight spaces, is every 240, and every 480 in the face without a space, whose space takes the box's room. A line is 100 below the one before.
 */

#include "../lower_helpers.h"

#include <cstring>
#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <ghoti.io/font/discover.h>
#include <ghoti.io/shape-scene/glyph.h>

namespace {

using gvec_test::Describe;
using gvec_test::Lowered;
using gvec_test::LowerSvg;
using gvec_test::Svg;

enum class Space { BLANK, MISSING, OUTLINED };

/** The test face as it is, without U+0020 in its `cmap`, or with an outline for it, as the only face of a font set. */
struct BlankFont {
  GFNT_FontSet * set = nullptr;
  GVEC_Fonts * fonts = nullptr;
  std::string dir;
  explicit BlankFont(Space space) : dir(std::string("build/blank-fixture-") + std::to_string((long) getpid()) + "-" + std::to_string((int) space)) {
    std::ifstream in("tests/data/fonts/vector-test.ttf", std::ios::binary);
    std::vector<unsigned char> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto get16 = [&](size_t at) { return (size_t) ((b[at] << 8) | b[at + 1]); };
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
    if (space == Space::MISSING) {
      // The first segment of the only subtable (format 4) is U+0020..U+007E. Its glyphs are a difference from the code point, so a later start moves none.
      const size_t subtable = table("cmap") + 12;
      const size_t start = subtable + 16 + get16(subtable + 6);
      EXPECT_EQ(get16(subtable), (size_t) 4);
      EXPECT_EQ(get16(start), (size_t) 0x20);
      b[start + 1] = 0x21;
    }
    if (space == Space::OUTLINED) {
      // Glyph 0 has a box and glyph 1, the space, nothing. A short `loca` with 0 where glyph 1 starts gives the box to the space.
      const size_t loca = table("loca");
      EXPECT_NE(get16(loca + 2), (size_t) 0);
      EXPECT_EQ(get16(loca + 2), get16(loca + 4));
      b[loca + 2] = b[loca + 3] = 0;
    }
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    std::ofstream(dir + "/blank.ttf", std::ios::binary).write((const char *) b.data(), (std::streamsize) b.size());
    const char * dirs[] = {dir.c_str()};
    static const GFNT_FontAlias aliases[] = {{"sans-serif", "Vector Test"}};
    EXPECT_EQ(gfnt_fontset_scan(dirs, 1, aliases, 1, nullptr, &set, nullptr), GFNT_OK);
    EXPECT_EQ(gvec_fonts_new(set, nullptr, &fonts), GVEC_OK);
  }
  ~BlankFont() {
    gvec_fonts_free(fonts);
    gfnt_fontset_free(set);
    std::filesystem::remove_all(dir);
  }
};

/**
 * What a document draws, one part for each item: `fill` or `stroke`, then each glyph with something to draw as its letter and its place, or a path. A
 * glyph the face does not have is `!`, and a refusal of the lowering is counted in front.
 */
std::string Drawn(Space space, const std::string & body) {
  BlankFont f(space);
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  Lowered l;
  LowerSvg(Svg("width=\"1000\" height=\"400\" font-size=\"100\" font-family=\"sans-serif\"", body), l, 0, 0, &options);
  std::string out;
  if (l.by_list.count) {
    out = std::to_string(l.by_list.count) + " reports: ";
  }
  for (size_t i = 0; i < l.Items(); i++) {
    const GSHSCENE_Item & item = l.Item(i);
    if (item.kind != GSHSCENE_ITEM_FILL && item.kind != GSHSCENE_ITEM_STROKE) {
      continue;
    }
    GSHSCENE_Glyph_Run run;
    std::string part;
    if (gshscene_resource_glyph_run(item.resource, &run) == GSHSCENE_OK) {
      for (size_t g = 0; g < run.glyph_count; g++) {
        GSHSCENE_Glyph_Note note;
        GSHGEOM_Path * outline = nullptr;
        EXPECT_EQ(gshscene_glyph_outline(item.resource, g, nullptr, nullptr, &outline, &note), GSHSCENE_OK);
        const bool has = outline && gshgeom_path_element_count(outline) > 0;
        gshgeom_path_destroy(outline);
        if (note.reason) {
          part += " !";
        }
        if (has) {
          const GSHGEOM_Map & m = item.map;
          char place[64];
          std::snprintf(place, sizeof place, " %c@%g,%g", (char) (run.glyphs[g].id + 0x1F), m.m[0][0] * run.glyphs[g].x + m.m[0][1] * run.glyphs[g].y + m.t[0],
              m.m[1][0] * run.glyphs[g].x + m.m[1][1] * run.glyphs[g].y + m.t[1]);
          part += place;
        }
      }
    }
    else {
      part = " " + Describe(item.resource);
    }
    if (!part.empty()) {
      out += (item.kind == GSHSCENE_ITEM_FILL ? "fill" : "stroke") + part + "; ";
    }
  }
  return out;
}

/** The same without the cuts between glyph runs of one kind of paint: where everything is, whatever run it is in. */
std::string Places(std::string drawn) {
  for (const char * cut : {"; fill", "; stroke"}) {
    for (size_t at; (at = drawn.find(cut)) != std::string::npos;) {
      drawn.erase(at, strlen(cut));
    }
  }
  return drawn;
}

struct Case {
  const char * name;
  const char * body;
  const char * drawn;    ///< With a space in the face, blank or not.
  const char * without = nullptr;  ///< With none, where a space takes the missing-glyph box's room.
};

void Check(const std::vector<Case> & cases) {
  for (const Case & c : cases) {
    EXPECT_EQ(Drawn(Space::BLANK, c.body), c.drawn) << c.name;
    EXPECT_EQ(Drawn(Space::OUTLINED, c.body), c.drawn) << c.name << ", a space with an outline";
    EXPECT_EQ(Drawn(Space::MISSING, c.body), c.without) << c.name << ", no space in the face";
  }
}

} // namespace

TEST(LowerTextBlank, AKeptTabDrawsNothingAndGoesToItsStop) {
  Check({
      {"plain", "<text y=\"100\" style=\"white-space: pre\">A\tB</text>", "fill A@0,100 B@240,100; ", "fill A@0,100 B@480,100; "},
      {"rotate", "<text y=\"100\" rotate=\"0 0 0\" style=\"white-space: pre\">A\tB</text>", "fill A@0,100 B@240,100; ", "fill A@0,100 B@480,100; "},
      {"alone in its span", "<text y=\"100\" style=\"white-space: pre\">A<tspan fill=\"red\">\t</tspan>B</text>", "fill A@0,100; fill B@240,100; ", "fill A@0,100; fill B@480,100; "},
      {"stroke", "<text y=\"100\" fill=\"none\" stroke=\"red\" style=\"white-space: pre\">A\tB</text>", "stroke A@0,100 B@240,100; ", "stroke A@0,100 B@480,100; "},
      {"synthetic bold", "<text y=\"100\" font-weight=\"bold\" style=\"white-space: pre\">A\tB</text>", "fill A@0,100 B@240,100; stroke A@0,100 B@240,100; ", "fill A@0,100 B@480,100; stroke A@0,100 B@480,100; "},
      {"letter-spacing", "<text y=\"100\" letter-spacing=\"10\" style=\"white-space: pre\">A\tB</text>", "fill A@0,100 B@320,100; ", "fill A@0,100 B@560,100; "},
      {"decoration", "<text y=\"100\" text-decoration=\"underline\" style=\"white-space: pre\">A\tB</text>", "fill M0,107.5 L300,107.5 L300,112.5 L0,112.5 Z; fill A@0,100 B@240,100; ", "fill M0,107.5 L540,107.5 L540,112.5 L0,112.5 Z; fill A@0,100 B@480,100; "},
      {"path", "<path id=\"p\" fill=\"none\" d=\"M0 200H900\"/><text style=\"white-space: pre\"><textPath href=\"#p\">A\tB</textPath></text>", "fill A@0,200 B@240,200; ", "fill A@0,200 B@480,200; "},
      {"emphasis", "<text y=\"100\" style=\"white-space: pre; text-emphasis: 'x'\">A\tB</text>", "fill A@0,100 B@240,100; fill x@15,10; fill x@255,10; ", "fill A@0,100 B@480,100; fill x@15,10; fill x@495,10; "},
      {"column", "<text x=\"100\" writing-mode=\"tb\" style=\"white-space: pre\">A\tB</text>", "fill A@70,0; fill B@70,240; ", "fill A@70,0; fill B@70,480; "},
  });
}

// A piece of a text was given room for two nodes, and an emboldened one that is stroked has three: the third was written over the first, whose fill was then not drawn.
TEST(LowerTextBlank, AnEmboldenedTextThatIsStrokedHasItsFillItsEmboldeningAndItsStroke) {
  Check({
      {"stroke last", "<text y=\"100\" font-weight=\"bold\" stroke=\"red\">AB</text>", "fill A@0,100 B@60,100; stroke A@0,100 B@60,100; stroke A@0,100 B@60,100; ", "fill A@0,100 B@60,100; stroke A@0,100 B@60,100; stroke A@0,100 B@60,100; "},
      {"stroke first", "<text y=\"100\" font-weight=\"bold\" stroke=\"red\" paint-order=\"stroke\">AB</text>", "stroke A@0,100 B@60,100; fill A@0,100 B@60,100; stroke A@0,100 B@60,100; ", "stroke A@0,100 B@60,100; fill A@0,100 B@60,100; stroke A@0,100 B@60,100; "},
      {"in a faded span", "<text y=\"100\" font-weight=\"bold\" stroke=\"red\"><tspan opacity=\"0.5\">AB</tspan></text>", "fill A@0,100 B@60,100; stroke A@0,100 B@60,100; stroke A@0,100 B@60,100; ", "fill A@0,100 B@60,100; stroke A@0,100 B@60,100; stroke A@0,100 B@60,100; "},
  });
}

TEST(LowerTextBlank, AKeptLineFeedInTextThatIsNotWrappedDrawsNothingAndBeginsALine) {
  const Case cases[] = {
      {"plain", "<text y=\"100\" style=\"white-space: pre\">A\nB</text>", "fill A@0,100; fill B@0,200; "},
      {"rotate", "<text y=\"100\" rotate=\"0 0 0\" style=\"white-space: pre\">A\nB</text>", "fill A@0,100; fill B@0,200; "},
      {"alone in its span", "<text y=\"100\" style=\"white-space: pre\">A<tspan fill=\"red\">\n</tspan>B</text>", "fill A@0,100; fill B@0,200; "},
      {"stroke", "<text y=\"100\" fill=\"none\" stroke=\"red\" style=\"white-space: pre\">A\nB</text>", "stroke A@0,100; stroke B@0,200; "},
      {"letter-spacing", "<text y=\"100\" letter-spacing=\"10\" style=\"white-space: pre\">A\nB</text>", "fill A@0,100; fill B@0,200; "},
      {"decoration", "<text y=\"100\" text-decoration=\"underline\" style=\"white-space: pre\">A\nB</text>", "fill M0,107.5 L60,107.5 L60,112.5 L0,112.5 Z; fill M0,207.5 L60,207.5 L60,212.5 L0,212.5 Z; fill A@0,100; fill B@0,200; "},
      {"path", "<path id=\"p\" fill=\"none\" d=\"M0 200H900\"/><text style=\"white-space: pre\"><textPath href=\"#p\">A\nB</textPath></text>", "fill A@0,200; fill B@0,300; "},
      {"emphasis", "<text y=\"100\" style=\"white-space: pre; text-emphasis: 'x'\">A\nB</text>", "fill A@0,100; fill B@0,250; fill x@15,10; fill x@15,160; "},
      {"column", "<text x=\"100\" writing-mode=\"tb\" style=\"white-space: pre\">A\nB</text>", "fill A@70,0; fill B@-30,0; "},
  };
  for (const Case & c : cases) {
    for (Space space : {Space::BLANK, Space::OUTLINED, Space::MISSING}) {
      EXPECT_EQ(Places(Drawn(space, c.body)), Places(c.drawn)) << c.name << ", face " << (int) space;
    }
  }
}

TEST(LowerTextBlank, AForcedBreakDrawsNothing) {
  Check({
      {"plain", "<text y=\"100\" style=\"inline-size: 900px; white-space: pre\">A\nB</text>", "fill A@0,100 B@0,200; ", "fill A@0,100 B@0,200; "},
      {"stroke", "<text y=\"100\" fill=\"none\" stroke=\"red\" style=\"inline-size: 900px; white-space: pre\">A\nB</text>", "stroke A@0,100 B@0,200; ", "stroke A@0,100 B@0,200; "},
      {"letter-spacing", "<text y=\"100\" letter-spacing=\"10\" style=\"inline-size: 900px; white-space: pre\">A\nB</text>", "fill A@0,100 B@0,200; ", "fill A@0,100 B@0,200; "},
      {"decoration", "<text y=\"100\" text-decoration=\"underline\" style=\"inline-size: 900px; white-space: pre\">A\nB</text>", "fill M0,107.5 L60,107.5 L60,112.5 L0,112.5 Z; fill M0,207.5 L60,207.5 L60,212.5 L0,212.5 Z; fill A@0,100 B@0,200; ", "fill M0,107.5 L60,107.5 L60,112.5 L0,112.5 Z; fill M0,207.5 L60,207.5 L60,212.5 L0,212.5 Z; fill A@0,100 B@0,200; "},
  });
}

TEST(LowerTextBlank, ARemovedSpaceDrawsNothing) {
  Check({
      {"plain", "<text y=\"100\" style=\"inline-size: 900px; white-space: pre-line\">A  \n  B</text>", "fill A@0,100 B@0,200; ", "fill A@0,100 B@0,200; "},
      {"stroke", "<text y=\"100\" fill=\"none\" stroke=\"red\" style=\"inline-size: 900px; white-space: pre-line\">A  \n  B</text>", "stroke A@0,100 B@0,200; ", "stroke A@0,100 B@0,200; "},
      {"letter-spacing", "<text y=\"100\" letter-spacing=\"10\" style=\"inline-size: 900px; white-space: pre-line\">A  \n  B</text>", "fill A@0,100 B@0,200; ", "fill A@0,100 B@0,200; "},
      {"decoration", "<text y=\"100\" text-decoration=\"underline\" style=\"inline-size: 900px; white-space: pre-line\">A  \n  B</text>", "fill M0,107.5 L60,107.5 L60,112.5 L0,112.5 Z; fill M0,207.5 L60,207.5 L60,212.5 L0,212.5 Z; fill A@0,100 B@0,200; ", "fill M0,107.5 L60,107.5 L60,112.5 L0,112.5 Z; fill M0,207.5 L60,207.5 L60,212.5 L0,212.5 Z; fill A@0,100 B@0,200; "},
      {"at the start of a path", "<path id=\"p\" fill=\"none\" d=\"M0 200H900\"/><text><textPath href=\"#p\">  A</textPath></text>", "fill A@0,200; ", "fill A@0,200; "},
      {"at the start", "<text y=\"100\">  A</text>", "fill A@0,100; ", "fill A@0,100; "},
      {"where a line is broken", "<text y=\"100\" style=\"inline-size: 100px\">A B</text>", "fill A@0,100 B@0,200; ", "fill A@0,100 B@0,200; "},
  });
}

TEST(LowerTextBlank, ASpaceDrawsTheOutlineItsFaceHasForItAndNeverTheMissingGlyphBox) {
  // The control of the cases above: a space, and a tab that is turned into one, do draw. Chromium 159 and Firefox 162 both draw it.
  const std::string bodies[] = {"<text y=\"100\">A B</text>", "<text y=\"100\">A\tB</text>", "<text y=\"100\" style=\"white-space-collapse: preserve-spaces\">A\tB</text>"};
  for (const std::string & body : bodies) {
    EXPECT_EQ(Drawn(Space::BLANK, body), "fill A@0,100 B@90,100; ") << body;
    EXPECT_EQ(Drawn(Space::OUTLINED, body), "fill A@0,100  @60,100 B@90,100; ") << body;
    EXPECT_EQ(Drawn(Space::MISSING, body), "fill A@0,100 B@120,100; ") << body;
  }
}

TEST(LowerTextBlank, AKeptLineFeedStacksItsLinesAndKeepsWhatXAndYMoved) {
  // The places are SVG 2's algorithm (11.5), worked by hand; Firefox 162 has the same ones for the same documents, except where a case says otherwise.
  const Case cases[] = {
      {"middle", "<text x=\"300\" y=\"100\" style=\"white-space: pre; text-anchor: middle\">AAA\nB</text>", "fill A@210,100 A@270,100 A@330,100; fill B@270,200; "},
      {"end", "<text x=\"300\" y=\"100\" style=\"white-space: pre; text-anchor: end\">AAA\nB</text>", "fill A@120,100 A@180,100 A@240,100; fill B@240,200; "},
      {"line-height", "<text y=\"100\" style=\"white-space: pre; line-height: 1.5\">A\nB</text>", "fill A@0,100; fill B@0,250; "},
      {"an empty line", "<text y=\"100\" style=\"white-space: pre\">A\n\nB</text>", "fill A@0,100; fill B@0,300; "},
      {"a line feed first", "<text y=\"100\" style=\"white-space: pre\">\nA</text>", "fill A@0,200; "},
      {"a line feed last", "<text x=\"300\" y=\"100\" style=\"white-space: pre; text-anchor: end\">A\n</text>", "fill A@240,100; "},
      {"a larger span makes its line higher", "<text y=\"100\" style=\"white-space: pre\">A\nB<tspan font-size=\"200\">C</tspan></text>", "fill A@0,100; fill B@0,280; fill C@60,280; "},
      {"x moves the characters after it, on the next line too", "<text x=\"0 200\" y=\"100\" style=\"white-space: pre\">AAA\nB</text>", "fill A@0,100; fill A@200,100 A@260,100; fill B@140,200; "},
      {"the line feed has its place in the list", "<text x=\"0 100 200 300\" y=\"100\" style=\"white-space: pre\">AA\nBB</text>", "fill A@0,100; fill A@100,100; fill B@300,200 B@360,200; "},
      {"y list", "<text y=\"100 130\" style=\"white-space: pre\">AA\nB</text>", "fill A@0,100; fill A@60,130; fill B@0,230; "},
      {"x and y of a span in the second line", "<text y=\"100\" style=\"white-space: pre\">A\nB<tspan x=\"300\" y=\"400\">C</tspan>D\nE</text>", "fill A@0,100; fill B@0,200; fill C@300,400; fill D@360,400; fill E@240,500; "},
      {"dx and dy", "<text y=\"100\" dx=\"10\" dy=\"20\" style=\"white-space: pre\">A\nB</text>", "fill A@10,120; fill B@10,220; "},
      {"textLength is not applied over a break (11.5; Firefox applies it)", "<text y=\"100\" textLength=\"400\" style=\"white-space: pre\">AA\nB</text>", "fill A@0,100 A@60,100; fill B@0,200; "},
      {"textLength of a span in one line (Firefox has none)", "<text y=\"100\" style=\"white-space: pre\"><tspan textLength=\"300\">AA</tspan>\nB</text>", "fill A@0,100 A@240,100; fill B@0,200; "},
      {"on a path the lines are beside it", "<text  style=\"white-space: pre\"><textPath path=\"M0 200H900\" startOffset=\"50\">A\nB</textPath></text>", "fill A@50,200; fill B@50,300; "},
      {"on a path x is from the offset", "<text x=\"20\" style=\"white-space: pre\"><textPath path=\"M0 200H900\" startOffset=\"50\">A\nB</textPath></text>", "fill A@70,200; fill B@70,300; "},
      {"a path that begins inside the line", "<text y=\"100\" style=\"white-space: pre\">A<textPath path=\"M0 300H900\">B\nC</textPath></text>", "fill A@0,100; fill B@0,300; fill C@0,400; "},
      {"a line after a path goes back to the lines of the text, and the y of its first character was ignored (Firefox adds the width of the path's text)", "<text x=\"30\" y=\"100\" style=\"white-space: pre\"><textPath path=\"M0 400H900\">A</textPath>\nB</text>", "fill A@30,400; fill B@30,100; "},
      {"columns to the left", "<text x=\"300\" style=\"white-space: pre; writing-mode: vertical-rl\">A\nB</text>", "fill A@270,0; fill B@170,0; "},
      {"columns to the right", "<text x=\"300\" style=\"white-space: pre; writing-mode: vertical-lr\">A\nB</text>", "fill A@270,0; fill B@370,0; "},
      {"right to left: Latin letters start where CSS has them in the box", "<text x=\"500\" y=\"100\" style=\"white-space: pre; direction: rtl\">AA\nB</text>", "fill A@380,100 A@440,100; fill B@500,200; "},
      {"text-indent moves the first line, which x puts back", "<text y=\"100\" style=\"white-space: pre; text-indent: 40px\">A\nB</text>", "fill A@0,100; fill B@-40,200; "},
      {"text-indent of each line", "<text y=\"100\" style=\"white-space: pre; text-indent: 40px each-line\">A\nB</text>", "fill A@0,100; fill B@0,200; "},
      {"pre-line", "<text y=\"100\" style=\"white-space: pre-line\">A  \n  B</text>", "fill A@0,100; fill B@0,200; "},
      {"pre-wrap", "<text y=\"100\" style=\"white-space: pre-wrap\">A\nB</text>", "fill A@0,100; fill B@0,200; "},
      {"break-spaces", "<text y=\"100\" style=\"white-space: break-spaces\">A\nB</text>", "fill A@0,100; fill B@0,200; "},
      {"xml:space makes it a space (11.10.3.2)", "<text y=\"100\" xml:space=\"preserve\">A\nB</text>", "fill A@0,100 B@90,100; "},
      {"nowrap collapses it", "<text y=\"100\" style=\"white-space: nowrap\">A\nB</text>", "fill A@0,100 B@90,100; "},
  };
  for (const Case & c : cases) {
    EXPECT_EQ(Places(Drawn(Space::BLANK, c.body)), Places(c.drawn)) << c.name;
  }
}

TEST(LowerTextBlank, AKeptTabGoesToTheNextStopOfItsLine) {
  // A stop is a multiple of `tab-size` from the start of the line CSS lays out, wherever `x` and `dx` have moved the characters since (as in Firefox 162).
  const Case cases[] = {
      {"tab-size: 4", "<text y=\"100\" style=\"white-space: pre; tab-size: 4\">A\tB</text>", "fill A@0,100 B@120,100; "},
      {"tab-size: 0, but for two steps of the grid", "<text y=\"100\" style=\"white-space: pre; tab-size: 0\">A\tB</text>", "fill A@0,100 B@60.1,100; "},
      {"tab-size: 100px", "<text y=\"100\" style=\"white-space: pre; tab-size: 100px\">A\tB</text>", "fill A@0,100 B@100,100; "},
      {"a stop nearer than half a digit is passed", "<text y=\"100\" style=\"white-space: pre; tab-size: 2.5\">A\tB</text>", "fill A@0,100 B@150,100; "},
      {"two tabs", "<text y=\"100\" style=\"white-space: pre\">A\t\tB</text>", "fill A@0,100 B@480,100; "},
      {"a stop is of the spaces of the text and not of the span", "<text y=\"100\" style=\"white-space: pre\">A<tspan font-size=\"200\">B\tC</tspan></text>", "fill A@0,100; fill B@60,100 C@240,100; "},
      {"tab-size is of the span", "<text y=\"100\" style=\"white-space: pre\">A<tspan style=\"tab-size: 4\">\tB</tspan>\tC</text>", "fill A@0,100 B@120,100 C@240,100; "},
      {"x", "<text x=\"0 300\" y=\"100\" style=\"white-space: pre\">AA\tB</text>", "fill A@0,100; fill A@300,100 B@480,100; "},
      {"dx", "<text y=\"100\" dx=\"0 10\" style=\"white-space: pre\">AA\tB</text>", "fill A@0,100 A@70,100 B@250,100; "},
      {"middle", "<text x=\"300\" y=\"100\" style=\"white-space: pre; text-anchor: middle\">A\tB</text>", "fill A@150,100 B@390,100; "},
      {"textLength", "<text y=\"100\" textLength=\"400\" style=\"white-space: pre\">A\tB</text>", "fill A@0,100 B@340,100; "},
      {"in the second line", "<text y=\"100\" style=\"white-space: pre\">AB\nA\tB</text>", "fill A@0,100 B@60,100; fill A@0,200 B@240,200; "},
      {"on a path that begins inside the line", "<text y=\"100\" style=\"white-space: pre\">A<textPath path=\"M0 200H900\">A\tB</textPath></text>", "fill A@0,100; fill A@0,200 B@180,200; "},
      {"wrapped", "<text y=\"100\" style=\"white-space: pre-wrap; inline-size: 900px\">A\tB</text>", "fill A@0,100 B@240,100; "},
      {"xml:space makes it a space (11.10.3.2)", "<text y=\"100\" xml:space=\"preserve\">A\tB</text>", "fill A@0,100 B@90,100; "},
      {"pre-line collapses it", "<text y=\"100\" style=\"white-space: pre-line\">A\tB</text>", "fill A@0,100 B@90,100; "},
  };
  for (const Case & c : cases) {
    EXPECT_EQ(Places(Drawn(Space::BLANK, c.body)), Places(c.drawn)) << c.name;
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
