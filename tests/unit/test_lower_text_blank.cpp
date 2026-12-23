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
 * In the test face a letter is 600 units wide, the space 300 and the missing-glyph box 600. So at a font size of 100 a tab, which is one space in SVG text,
 * takes 30, and 60 (the box's advance) in the face without a space.
 */

#include "../lower_helpers.h"

#include <cstring>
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
  explicit BlankFont(Space space) : dir(std::string("build/blank-fixture-") + std::to_string((int) space)) {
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

struct Case {
  const char * name;
  const char * body;
  const char * drawn;    ///< With a space in the face, blank or not.
  const char * without;  ///< With none, where a space takes the missing-glyph box's room.
};

void Check(const std::vector<Case> & cases) {
  for (const Case & c : cases) {
    EXPECT_EQ(Drawn(Space::BLANK, c.body), c.drawn) << c.name;
    EXPECT_EQ(Drawn(Space::OUTLINED, c.body), c.drawn) << c.name << ", a space with an outline";
    EXPECT_EQ(Drawn(Space::MISSING, c.body), c.without) << c.name << ", no space in the face";
  }
}

} // namespace

TEST(LowerTextBlank, AKeptTabDrawsNothingAndTakesTheRoomOfASpace) {
  Check({
      {"plain", "<text y=\"100\" style=\"white-space: pre\">A\tB</text>", "fill A@0,100 B@90,100; ", "fill A@0,100 B@120,100; "},
      {"rotate", "<text y=\"100\" rotate=\"0 0 0\" style=\"white-space: pre\">A\tB</text>", "fill A@0,100 B@90,100; ", "fill A@0,100 B@120,100; "},
      {"alone in its span", "<text y=\"100\" style=\"white-space: pre\">A<tspan fill=\"red\">\t</tspan>B</text>", "fill A@0,100; fill B@90,100; ", "fill A@0,100; fill B@120,100; "},
      {"stroke", "<text y=\"100\" fill=\"none\" stroke=\"red\" style=\"white-space: pre\">A\tB</text>", "stroke A@0,100 B@90,100; ", "stroke A@0,100 B@120,100; "},
      {"synthetic bold", "<text y=\"100\" font-weight=\"bold\" style=\"white-space: pre\">A\tB</text>", "fill A@0,100 B@90,100; stroke A@0,100 B@90,100; ", "fill A@0,100 B@120,100; stroke A@0,100 B@120,100; "},
      {"letter-spacing", "<text y=\"100\" letter-spacing=\"10\" style=\"white-space: pre\">A\tB</text>", "fill A@0,100 B@110,100; ", "fill A@0,100 B@140,100; "},
      {"decoration", "<text y=\"100\" text-decoration=\"underline\" style=\"white-space: pre\">A\tB</text>", "fill M0,107.5 L150,107.5 L150,112.5 L0,112.5 Z; fill A@0,100 B@90,100; ", "fill M0,107.5 L180,107.5 L180,112.5 L0,112.5 Z; fill A@0,100 B@120,100; "},
      {"path", "<path id=\"p\" fill=\"none\" d=\"M0 200H900\"/><text style=\"white-space: pre\"><textPath href=\"#p\">A\tB</textPath></text>", "fill A@0,200 B@90,200; ", "fill A@0,200 B@120,200; "},
      {"emphasis", "<text y=\"100\" style=\"white-space: pre; text-emphasis: 'x'\">A\tB</text>", "fill A@0,100 B@90,100; fill x@15,10; fill x@105,10; ", "fill A@0,100 B@120,100; fill x@15,10; fill x@135,10; "},
      {"column", "<text x=\"100\" writing-mode=\"tb\" style=\"white-space: pre\">A\tB</text>", "fill A@70,0; fill B@70,90; ", "fill A@70,0; fill B@70,120; "},
  });
}

TEST(LowerTextBlank, AKeptLineFeedInTextThatIsNotWrappedDrawsNothing) {
  Check({
      {"plain", "<text y=\"100\" style=\"white-space: pre\">A\nB</text>", "fill A@0,100 B@90,100; ", "fill A@0,100 B@120,100; "},
      {"rotate", "<text y=\"100\" rotate=\"0 0 0\" style=\"white-space: pre\">A\nB</text>", "fill A@0,100 B@90,100; ", "fill A@0,100 B@120,100; "},
      {"alone in its span", "<text y=\"100\" style=\"white-space: pre\">A<tspan fill=\"red\">\n</tspan>B</text>", "fill A@0,100; fill B@90,100; ", "fill A@0,100; fill B@120,100; "},
      {"stroke", "<text y=\"100\" fill=\"none\" stroke=\"red\" style=\"white-space: pre\">A\nB</text>", "stroke A@0,100 B@90,100; ", "stroke A@0,100 B@120,100; "},
      {"synthetic bold", "<text y=\"100\" font-weight=\"bold\" style=\"white-space: pre\">A\nB</text>", "fill A@0,100 B@90,100; stroke A@0,100 B@90,100; ", "fill A@0,100 B@120,100; stroke A@0,100 B@120,100; "},
      {"letter-spacing", "<text y=\"100\" letter-spacing=\"10\" style=\"white-space: pre\">A\nB</text>", "fill A@0,100 B@110,100; ", "fill A@0,100 B@140,100; "},
      {"decoration", "<text y=\"100\" text-decoration=\"underline\" style=\"white-space: pre\">A\nB</text>", "fill M0,107.5 L150,107.5 L150,112.5 L0,112.5 Z; fill A@0,100 B@90,100; ", "fill M0,107.5 L180,107.5 L180,112.5 L0,112.5 Z; fill A@0,100 B@120,100; "},
      {"path", "<path id=\"p\" fill=\"none\" d=\"M0 200H900\"/><text style=\"white-space: pre\"><textPath href=\"#p\">A\nB</textPath></text>", "fill A@0,200 B@90,200; ", "fill A@0,200 B@120,200; "},
      {"emphasis", "<text y=\"100\" style=\"white-space: pre; text-emphasis: 'x'\">A\nB</text>", "fill A@0,100 B@90,100; fill x@15,10; fill x@105,10; ", "fill A@0,100 B@120,100; fill x@15,10; fill x@135,10; "},
      {"column", "<text x=\"100\" writing-mode=\"tb\" style=\"white-space: pre\">A\nB</text>", "fill A@70,0; fill B@70,90; ", "fill A@70,0; fill B@70,120; "},
  });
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

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
