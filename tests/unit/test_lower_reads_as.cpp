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
 * Documents that are read as another, plainer document says: both are lowered, and the two lists are the same.
 */

#include "../lower_helpers.h"

using namespace gvec_test;

namespace {

constexpr const char * kSize = "width=\"100\" height=\"100\"";

/** `body` is lowered to the list `plain` is lowered to. */
void ReadsAs(const std::string & body, const std::string & plain, const GVEC_Lower_Options * options = nullptr, size_t refusals = 0) {
  SCOPED_TRACE(body);
  Lowered a, b;
  LowerSvg(Svg(kSize, body), a, 0, 0, options);
  LowerSvg(Svg(kSize, plain), b, 0, 0, options);
  ASSERT_NE(a.list, nullptr);
  ASSERT_NE(b.list, nullptr);
  EXPECT_EQ(a.Refusals(), refusals);
  EXPECT_EQ(a.Items(), b.Items());
  EXPECT_EQ(gshscene_list_hash(a.list), gshscene_list_hash(b.list));
}

const std::string kStops = "<stop stop-color='blue'/><stop offset='1' stop-color='yellow'/>";

std::string Painted(const std::string & fill) {
  return "<rect width='10' height='10' fill='" + fill + "'/>";
}

}  // namespace

TEST(LowerReadsAs, APathUnderABearing) {
  const struct {
    const char * bearing;
    const char * plain;
  } cases[] = {
      {"M20 90B-90h80B0h60B90h80z", "M20 90v-80h60v80z"},
      {"M20 90b-90h80b90h60b90h80z", "M20 90v-80h60v80z"},
      {"M5 5B90l10 20v30H40V50", "M5 5l-20 10h-30H40V50"},
      {"M5 5B90m10 0q1 2 3 4t5 6", "M5 5m0 10q-2 1 -4 3t-6 5"},
      {"M5 5B90c1 2 3 4 5 6s1 2 3 4", "M5 5c-2 1 -4 3 -6 5s-2 1 -4 3"},
      {"M5 5B180a10 5 0 0 1 20 0", "M5 5a10 5 180 0 1 -20 0"},
      {"M5 5C5 9 9 5 9 15b0h10", "M5 5C5 9 9 5 9 15v10"},
      {"M5 5Q9 5 9 15b0h10", "M5 5Q9 5 9 15v10"},
      {"M5 5L5 25b0h10b0 90h10", "M5 5L5 25v10h-10"},
      {"M5 5h10b180b-90h10", "M5 5h10v10"},
      {"M5 5h10B0m10 0h10b0m10 0h10", "M5 5h10m10 0h10m10 0h10"},
  };
  for (const auto & c : cases) {
    ReadsAs(std::string("<path d='") + c.bearing + "'/>", std::string("<path d='") + c.plain + "'/>");
  }
}

TEST(LowerReadsAs, APathThatGoesOnFromTheEndOfAnArc) {
  // A quarter of a circle from the top to the right ends going down; the other way around it ends going up.
  Lowered down, up;
  LowerSvg(Svg(kSize, "<path d='M50 40A10 10 0 0 1 60 50b0h10'/>"), down);
  LowerSvg(Svg(kSize, "<path d='M60 50A10 10 0 0 0 50 40b0h10'/>"), up);
  ASSERT_EQ(down.Items(), (size_t) 1);
  ASSERT_EQ(up.Items(), (size_t) 1);
  GSHGEOM_Element e;
  ASSERT_EQ(gshgeom_path_element(gshscene_resource_path(down.Item(0).resource), 2, &e), GSHGEOM_OK);
  EXPECT_NEAR(e.curve.p[1].x, 60, 1e-9);
  EXPECT_NEAR(e.curve.p[1].y, 60, 1e-9);
  ASSERT_EQ(gshgeom_path_element(gshscene_resource_path(up.Item(0).resource), 2, &e), GSHGEOM_OK);
  EXPECT_NEAR(e.curve.p[1].x, 40, 1e-9);
  EXPECT_NEAR(e.curve.p[1].y, 40, 1e-9);
}

TEST(LowerReadsAs, AServerWithNoAreaIsItsFallback) {
  const char * servers[] = {
      "<linearGradient id='s' gradientTransform='scale(0)'>",
      "<radialGradient id='s' gradientTransform='scale(0 1)'>",
      "<linearGradient id='s' gradientUnits='userSpaceOnUse' gradientTransform='matrix(1 1 1 1 0 0)'>",
  };
  for (const char * server : servers) {
    const std::string body = server + kStops + (server[1] == 'l' ? "</linearGradient>" : "</radialGradient>");
    ReadsAs(body + Painted("url(#s) lime"), Painted("lime"));
    ReadsAs(body + Painted("url(#s)"), "");
    ReadsAs(body + Painted("url(#s) none"), "");
  }
  const char * patterns[] = {
      "width='5' height='5' patternTransform='scale(0)'",
      "width='0' height='5'",
      "width='-1' height='5'",
      "width='5' height='5' viewBox='0 0 0 5'",
  };
  for (const char * pattern : patterns) {
    const std::string body = std::string("<pattern id='s' patternUnits='userSpaceOnUse' ") + pattern + "><rect width='3' height='3'/></pattern>";
    ReadsAs(body + Painted("url(#s) lime"), Painted("lime"));
    ReadsAs(body + Painted("url(#s)"), "");
  }
}

TEST(LowerReadsAs, ATransformThatIsNoTransformIsTheTemplates) {
  const std::string base = "<linearGradient id='b' gradientTransform='rotate(90)'>" + kStops + "</linearGradient>";
  const std::string plain = "<linearGradient id='s' gradientTransform='rotate(90)'>" + kStops + "</linearGradient>";
  for (const char * transform : {"", "none", "foo", "rotate(4"}) {
    ReadsAs(base + "<linearGradient id='s' href='#b' gradientTransform='" + transform + "'/>" + Painted("url(#s)"), plain + Painted("url(#s)"));
  }
}

TEST(LowerReadsAs, ANegativeRadiusIsNotGiven) {
  const std::string open = "<radialGradient id='s' ";
  const std::string rest = ">" + kStops + "</radialGradient>" + Painted("url(#s)");
  ReadsAs(open + "r='-1'" + rest, open + rest);
  ReadsAs(open + "fr='-10%'" + rest, open + rest);
  ReadsAs("<radialGradient id='b' r='20%' fr='10%'/>" + open + "href='#b' r='-1' fr='-1'" + rest, open + "r='20%' fr='10%'" + rest);
}

TEST(LowerReadsAs, AColorOfTheContextPaintIsTheKeyword) {
  const std::string marker = "<marker id='m' overflow='visible' color='lime'><rect width='9' height='9' fill='";
  const std::string rest = "'/></marker><path d='M9 9H50' marker-start='url(#m)' color='red' fill='";
  ReadsAs(marker + "context-fill" + rest + "currentcolor'/>", marker + "lime" + rest + "red'/>");
  ReadsAs(marker + "context-fill" + rest + "blue'/>", marker + "blue" + rest + "blue'/>");
}

TEST(LowerReadsAs, AMarkerOnEveryClose) {
  const std::string marker = "<marker id='m' overflow='visible' orient='0'><rect width='9' height='9'/></marker>";
  Lowered one, three;
  LowerSvg(Svg(kSize, marker + "<path d='M9 9H50Z' stroke='red' marker-mid='url(#m)'/>"), one);
  LowerSvg(Svg(kSize, marker + "<path d='M9 9H50ZZZ' stroke='red' marker-mid='url(#m)'/>"), three);
  EXPECT_EQ(three.Items(), one.Items() + 2);
}

TEST(LowerReadsAs, AMarkerWhereThePathTurnsBack) {
  // The quarter turn before the way in, on both ends of a closed line.
  const std::string marker = "<marker id='m' overflow='visible' orient='";
  const std::string rest = "'><rect width='9' height='9'/></marker><path d='M50 0v50z' fill='none' marker-start='url(#m)'/>";
  Lowered turned, plain;
  LowerSvg(Svg(kSize, marker + "auto" + rest), turned);
  LowerSvg(Svg(kSize, marker + "180" + rest), plain);
  ASSERT_EQ(turned.Items(), plain.Items());
  ASSERT_GT(turned.Items(), (size_t) 0);
  for (int i = 0; i < 2; i++) {
    for (int j = 0; j < 2; j++) {
      EXPECT_NEAR(turned.Item(0).map.m[i][j], plain.Item(0).map.m[i][j], 1e-12);
    }
  }
}

TEST(LowerReadsAs, ASelectorDoesNotSeeOutOfAUse) {
  const std::string use = "<g class='o'><use href='#r'/></g>";
  const std::string plain = "<defs><rect id='r' width='9' height='9' fill='lime'/></defs>" + use;
  ReadsAs("<style>.o rect { fill: red } #r { fill: lime }</style><defs><rect id='r' width='9' height='9'/></defs>" + use, plain);
  // Inside the clone the relations are the referenced tree's own, whatever is around the original.
  ReadsAs("<style>defs rect { fill: red } #r { fill: lime }</style><defs><rect id='r' width='9' height='9'/></defs>" + use, plain);
}

TEST(LowerReadsAs, AReferenceWithEncodedAndPaddedText) {
  const std::string target = "<defs><rect id='a b' width='9' height='9' fill='lime'/></defs>";
  ReadsAs(target + "<use href='#a%20b'/>", target + "<use href='#a b'/>");
  const std::string server = "<linearGradient id='s'>" + kStops + "</linearGradient>";
  ReadsAs(server + Painted("url(\" #s \")"), server + Painted("url(#s)"));
}

TEST(LowerReadsAs, AReferencedElementThatIsNotDisplayed) {
  struct {
    std::string open, close, use;
    bool own, group;  // whether `display: none` of its own, and of a `g` above it, turns it off
  } rows[] = {
      {"<linearGradient id='s'", ">" + kStops + "</linearGradient>", Painted("url(#s) lime"), true, false},
      {"<pattern id='s' width='1' height='1'", "><rect width='3' height='3'/></pattern>", Painted("url(#s) lime"), true, false},
      {"<clipPath id='s'", "><rect width='3' height='3'/></clipPath>", "<rect width='9' height='9' clip-path='url(#s)'/>", true, true},
      {"<mask id='s'", "><rect width='3' height='3' fill='#fff'/></mask>", "<rect width='9' height='9' mask='url(#s)'/>", true, true},
      {"<filter id='s'", "><feFlood/></filter>", "<rect width='9' height='9' filter='url(#s)'/>", true, true},
      {"<marker id='s' overflow='visible'", "><rect width='3' height='3'/></marker>", "<path d='M9 9H50' fill='none' marker-start='url(#s)'/>", false, false},
  };
  for (const auto & row : rows) {
    const std::string on = row.open + row.close + row.use, off = row.use;
    ReadsAs(row.open + " display='none'" + row.close + row.use, row.own ? off : on);
    ReadsAs("<g style='display: none'>" + row.open + row.close + "</g>" + row.use, row.group ? off : on);
    ReadsAs("<g visibility='hidden'><defs>" + row.open + " visibility='visible'" + row.close + "</defs></g>" + row.use, on);
    ReadsAs("<defs display='none'>" + row.open + row.close + "</defs>" + row.use, off);
    ReadsAs("<style>svg svg { display: none }</style><svg>" + row.open + row.close + "</svg>" + row.use, off);
  }
}

TEST(LowerReadsAs, ASymbolThatIsNotDisplayed) {
  const std::string rest = "<rect width='9' height='9'/></symbol><use href='#s'/>";
  ReadsAs("<symbol id='s' display='none'>" + rest, "");
}

TEST(LowerReadsAs, HiddenTextWithAVisibleChild) {
  const std::string font = "font-size='20' y='50'";
  Lowered hidden, plain;
  LowerSvg(Svg(kSize, "<text visibility='hidden' " + font + ">ab<tspan visibility='visible'>cd</tspan></text>"), hidden);
  LowerSvg(Svg(kSize, "<text visibility='hidden' " + font + ">abcd</text>"), plain);
  EXPECT_EQ(plain.Refusals(), (size_t) 0) << "text that is hidden throughout asks for no fonts";
  EXPECT_GT(hidden.Refusals() + hidden.Items(), (size_t) 0) << "the visible part is drawn, or its want of fonts is said";
}

TEST(LowerReadsAs, WillChangeIsolatesAsThePropertyItNames) {
  const std::string shape = "<rect width='9' height='9' fill='lime'/>";
  Lowered none, opacity, other;
  LowerSvg(Svg(kSize, "<g>" + shape + "</g>"), none);
  LowerSvg(Svg(kSize, "<g style='will-change: top, opacity'>" + shape + "</g>"), opacity);
  LowerSvg(Svg(kSize, "<g style='will-change: top'>" + shape + "</g>"), other);
  EXPECT_NE(gshscene_list_hash(none.list), gshscene_list_hash(opacity.list));
  EXPECT_EQ(gshscene_list_hash(none.list), gshscene_list_hash(other.list));
  ReadsAs("<g style='will-change: top, opacity'>" + shape + "</g>", "<g style='isolation: isolate'>" + shape + "</g>");
}

// The draft of SVG 2, 9.6.2.
TEST(LowerReadsAs, ThePropertyPathLengthAndItsAttribute) {
  const auto rect = [](const char * attributes) {
    return "<rect width='20' height='20' fill='none' stroke='red' " + std::string(attributes) + "/>";
  };
  ReadsAs(rect("style='path-length: 8px' stroke-dasharray='1'"), rect("stroke-dasharray='10'"));
  ReadsAs(rect("pathLength='8' stroke-dasharray='1'"), rect("stroke-dasharray='10'"));
  ReadsAs(rect("pathLength='100' style='path-length: 8px' stroke-dasharray='1'"), rect("stroke-dasharray='10'"));
  ReadsAs(rect("pathLength='8' style='path-length: none' stroke-dasharray='1'"), rect("stroke-dasharray='1'"));
  ReadsAs(rect("pathLength='-8' stroke-dasharray='1'"), rect("stroke-dasharray='1'"));
  ReadsAs(rect("style='path-length: 0px' stroke-dasharray='1'"), rect(""));
}

// SVG 2, 3.8: `auto` is `hidden` on an `svg` that is not the root and on a `symbol`.
TEST(LowerReadsAs, AnAutomaticOverflowOfAnInnerViewport) {
  const auto inner = [](const char * overflow) { return "<svg width='20' height='20' " + std::string(overflow) + "><rect width='40' height='40'/></svg>"; };
  ReadsAs(inner("overflow='auto'"), inner("overflow='hidden'"));
  const auto symbol = [](const char * overflow) {
    return "<symbol id='s' " + std::string(overflow) + "><rect width='40' height='40'/></symbol><use href='#s' width='20' height='20'/>";
  };
  ReadsAs(symbol("overflow='auto'"), symbol("overflow='hidden'"));
}

// Both pinned browsers: a server where the content model has none is as one that is not there.
TEST(LowerReadsAs, AReferenceToAnElementThatStandsNowhere) {
  const auto server = [](const std::string & open, const std::string & close) { return open + "<linearGradient id='s'>" + kStops + "</linearGradient>" + close; };
  const std::string found = server("", "");
  for (const char * e : {"g", "a", "switch", "clipPath", "defs", "foo", "linearGradient"}) {
    ReadsAs(server("<" + std::string(e) + ">", "</" + std::string(e) + ">") + Painted("url(#s) lime"), found + Painted("url(#s) lime"));
  }
  for (const char * e : {"text", "rect", "title", "image", "filter", "foreignObject"}) {
    const size_t unread = std::string(e) == "text" || std::string(e) == "foreignObject"; /* no fonts and no host here: refused, with the server or without it */
    const std::string gone = server("<" + std::string(e) + ">", "</" + std::string(e) + ">");
    ReadsAs(gone + Painted("url(#s) lime"), Painted("lime"), nullptr, unread);
    ReadsAs(gone + "<linearGradient id='t' href='#s'/>" + Painted("url(#t) lime"), "<linearGradient id='t'/>" + Painted("url(#t) lime"), nullptr, unread);
  }
  ReadsAs(server("<text><a>", "</a></text>") + Painted("url(#s) lime"), Painted("lime"), nullptr, 1);
  ReadsAs("<text><clipPath id='c'><rect width='2' height='2'/></clipPath></text><rect width='10' height='10' clip-path='url(#c)'/>", "<rect width='10' height='10'/>", nullptr, 1);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
