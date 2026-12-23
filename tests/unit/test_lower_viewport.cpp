/**
 * @file
 *
 * The root map and the viewports (P3, P4): the map from a viewBox to its viewport for all nineteen forms of
 * preserveAspectRatio against an independent exact reference, the size of the viewport, the nested `svg` and its clip.
 */

#include "../lower_helpers.h"

#include <cstdlib>
#include <fstream>
#include <sstream>

#include "../../src/codec/svg/lower/lower_internal.h"

using namespace gvec_test;

namespace {

struct Vector {
  std::string vx, vy, vw, vh, w, h, align;
  int slice;
  double a, d, tx, ty;
};

std::vector<Vector> ReadVectors() {
  std::vector<Vector> rows;
  std::ifstream in("tests/data/svg-lower-vectors/viewbox.tsv");
  EXPECT_TRUE(in.good());
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') {
      continue;
    }
    std::vector<std::string> f;
    std::stringstream ss(line);
    std::string cell;
    while (std::getline(ss, cell, '\t')) {
      f.push_back(cell);
    }
    EXPECT_EQ(f.size(), (size_t) 12);
    if (f.size() != 12) {
      continue;
    }
    Vector v{f[0], f[1], f[2], f[3], f[4], f[5], f[6], std::atoi(f[7].c_str()), std::strtod(f[8].c_str(), nullptr),
        std::strtod(f[9].c_str(), nullptr), std::strtod(f[10].c_str(), nullptr), std::strtod(f[11].c_str(), nullptr)};
    rows.push_back(v);
  }
  return rows;
}

GVEC_Svg_Align AlignOf(const std::string & name) {
  static const char * const names[] = {"none", "xMinYMin", "xMidYMin", "xMaxYMin", "xMinYMid", "xMidYMid", "xMaxYMid", "xMinYMax", "xMidYMax", "xMaxYMax"};
  for (int i = 0; i < 10; i++) {
    if (name == names[i]) {
      return (GVEC_Svg_Align) i;
    }
  }
  ADD_FAILURE() << name;
  return GVEC_SVG_ALIGN_NONE;
}

uint64_t Bits(double d) {
  uint64_t b;
  std::memcpy(&b, &d, sizeof b);
  return b;
}

std::string Where(const Vector & v) {
  return v.vx + " " + v.vy + " " + v.vw + " " + v.vh + " in " + v.w + "x" + v.h + " " + v.align + (v.slice ? " slice" : " meet");
}

}  // namespace

TEST(LowerViewport, TheMapIsTheExactValueRoundedOnceForEveryVector) {
  std::vector<Vector> rows = ReadVectors();
  ASSERT_GT(rows.size(), (size_t) 200);
  for (const Vector & v : rows) {
    GVEC_Svg_View_Box box{std::strtod(v.vx.c_str(), nullptr), std::strtod(v.vy.c_str(), nullptr), std::strtod(v.vw.c_str(), nullptr),
        std::strtod(v.vh.c_str(), nullptr)};
    GVEC_Svg_Preserve_Aspect_Ratio par{AlignOf(v.align), (uint8_t) v.slice, 0};
    GSHGEOM_Map map;
    ASSERT_TRUE(gvec_lw_viewbox_map(&box, &par, std::strtod(v.w.c_str(), nullptr), std::strtod(v.h.c_str(), nullptr), &map)) << Where(v);
    EXPECT_EQ(Bits(map.m[0][0]), Bits(v.a)) << Where(v);
    EXPECT_EQ(Bits(map.m[1][1]), Bits(v.d)) << Where(v);
    EXPECT_EQ(Bits(map.t[0]), Bits(v.tx)) << Where(v);
    EXPECT_EQ(Bits(map.t[1]), Bits(v.ty)) << Where(v);
    EXPECT_EQ(map.m[0][1], 0.0);
    EXPECT_EQ(map.m[1][0], 0.0);
  }
}

TEST(LowerViewport, EveryVectorThroughTheWholeLoweringIsTheSameMap) {
  // The numbers are written into a document, read by the grammar, and the fill's map is the vector: the load, the
  // style layer, the viewport maths and the composition agree with the reference.
  for (const Vector & v : ReadVectors()) {
    std::string par = v.align + (v.slice ? " slice" : "");
    Lowered l;
    LowerSvg(Svg("width=\"" + v.w + "\" height=\"" + v.h + "\" viewBox=\"" + v.vx + " " + v.vy + " " + v.vw + " " + v.vh +
                     "\" preserveAspectRatio=\"" + par + "\"",
                 "<path d=\"M0 0H1V1Z\"/>"),
        l);
    ASSERT_EQ(l.Items(), (size_t) 1) << Where(v);
    const GSHGEOM_Map & m = l.Item(0).map;
    EXPECT_EQ(Bits(m.m[0][0]), Bits(v.a)) << Where(v);
    EXPECT_EQ(Bits(m.m[1][1]), Bits(v.d)) << Where(v);
    EXPECT_EQ(Bits(m.t[0]), Bits(v.tx)) << Where(v);
    EXPECT_EQ(Bits(m.t[1]), Bits(v.ty)) << Where(v);
    EXPECT_EQ(l.Count(GSHSCENE_ITEM_GROUP_PUSH) + l.Count(GSHSCENE_ITEM_CLIP_PUSH), (size_t) 0) << Where(v);
  }
}

TEST(LowerViewport, NineteenCombinationsAreNineAlignmentsTimesMeetAndSliceAndNone) {
  std::set<std::string> forms;
  for (const Vector & v : ReadVectors()) {
    forms.insert(v.align + (v.slice ? " slice" : " meet"));
  }
  EXPECT_EQ(forms.size(), (size_t) 19);
}

TEST(LowerViewport, ADegenerateOrHugeBoxHasNoMap) {
  GSHGEOM_Map map;
  GVEC_Svg_Preserve_Aspect_Ratio par{GVEC_SVG_ALIGN_X_MID_Y_MID, 0, 0};
  GVEC_Svg_View_Box zero{0, 0, 0, 10};
  EXPECT_FALSE(gvec_lw_viewbox_map(&zero, &par, 10, 10, &map));
  GVEC_Svg_View_Box ok{0, 0, 10, 10};
  EXPECT_FALSE(gvec_lw_viewbox_map(&ok, &par, 0, 10, &map));
  EXPECT_FALSE(gvec_lw_viewbox_map(&ok, &par, -1, 10, &map));
  EXPECT_FALSE(gvec_lw_viewbox_map(&ok, &par, 1e300, 10, &map));
  GVEC_Svg_View_Box tiny{0, 0, 1e-300, 1};
  EXPECT_FALSE(gvec_lw_viewbox_map(&tiny, &par, 10, 10, &map));
  GVEC_Svg_View_Box far{1e250, 0, 1, 1};
  EXPECT_FALSE(gvec_lw_viewbox_map(&far, &par, 10, 10, &map));
}

TEST(LowerViewport, WithoutAViewBoxTheMapIsTheIdentityAndNothingIsGrouped) {
  Lowered l;
  LowerSvg(Svg("width=\"40\" height=\"30\"", "<path d=\"M1 1H5V5Z\"/>"), l);
  ASSERT_EQ(l.Items(), (size_t) 1);
  EXPECT_TRUE(IsIdentity(l.Item(0).map));
  EXPECT_EQ(l.Refusals(), (size_t) 0);
}

TEST(LowerViewport, TheDocumentSizeIsTheOutermostSvgsUsedSize) {
  struct Case {
    const char * attributes;
    double viewport;
    double width;
    double height;
  } const cases[] = {
      {"width=\"200\" height=\"100\" viewBox=\"0 0 200 200\"", 0, 200, 100},
      {"viewBox=\"0 0 10 10\"", 0, 300, 150},                  // the default viewport
      {"viewBox=\"0 0 10 10\"", 500, 500, 500},                // the load's viewport
      {"width=\"50%\" height=\"auto\"", 400, 200, 400},       // a percentage is of the viewport
      {"width=\"2in\"", 0, 192, 150},
  };
  for (const Case & c : cases) {
    Loaded loaded;
    LoadSvg(Svg(c.attributes, ""), loaded, c.viewport, c.viewport);
    ASSERT_EQ(loaded.result, GVEC_OK) << c.attributes;
    double w = -1, h = -1;
    ASSERT_EQ(gvec_doc_size(loaded.doc, &w, &h), GVEC_OK) << c.attributes;
    EXPECT_EQ(w, c.width) << c.attributes;
    EXPECT_EQ(h, c.height) << c.attributes;
  }
  double w, h;
  EXPECT_EQ(gvec_doc_size(nullptr, &w, &h), GVEC_ERR_INVALID);
}

TEST(LowerViewport, ADocumentWithNoSizeAndNoViewBoxIsAsLargeAsItsDrawingReachesWithItsStrokes) {
  struct Case {
    const char * attributes;
    const char * body;
    double width, height;
  } const cases[] = {
      // right and down, from the origin: the stroke of the frame reaches half its width past 199
      {"", "<rect x=\"20\" y=\"20\" width=\"160\" height=\"160\" fill=\"green\"/><rect x=\"1\" y=\"1\" width=\"198\" height=\"198\" fill=\"none\" stroke=\"black\"/>", 199.5, 199.5},
      {"", "<rect width=\"10\" height=\"20\"/>", 10, 20},                                  // no stroke, none counted
      {"", "<rect width=\"10\" height=\"20\" stroke=\"red\" stroke-width=\"4\"/>", 12, 22},   // half the width on each side
      {"", "<g transform=\"translate(5 5)\"><rect width=\"10\" height=\"10\"/></g>", 15, 15},
      // an element whose transform is in its own box does not take the strokes out of the size of its later siblings
      {"", "<rect width=\"10\" height=\"20\" style=\"transform-box:fill-box;transform:translate(100%, 0)\"/><rect x=\"30\" width=\"10\" height=\"20\" stroke=\"red\" stroke-width=\"4\"/>", 42, 22},
      {"", "<rect width=\"10\" height=\"20\" display=\"none\"/>", 400, 300},                  // nothing to size it: the viewport
      {"width=\"50\"", "<rect width=\"10\" height=\"20\"/>", 50, 20},                         // a size that is given is kept
      {"viewBox=\"0 0 8 8\"", "<rect width=\"10\" height=\"20\"/>", 400, 300},                // a viewBox gives the size by the viewport
  };
  for (const Case & c : cases) {
    Loaded loaded;
    LoadSvg(Svg(c.attributes, c.body), loaded, 400, 300);
    ASSERT_EQ(loaded.result, GVEC_OK) << c.attributes << c.body;
    double w = -1, h = -1;
    ASSERT_EQ(gvec_doc_size(loaded.doc, &w, &h), GVEC_OK) << c.attributes << c.body;
    EXPECT_EQ(w, c.width) << c.attributes << c.body;
    EXPECT_EQ(h, c.height) << c.attributes << c.body;
  }
}

TEST(LowerViewport, ASizeNeedsNoBoxAndAMissingSizeIsTheOptionsViewport) {
  {
    Lowered l;
    LowerSvg(Svg("viewBox=\"0 0 10 10\"", "<path d=\"M0 0H1V1Z\"/>"), l, 300, 150);
    ASSERT_EQ(l.Items(), (size_t) 1);
    EXPECT_EQ(l.Item(0).map.m[0][0], 15.0);
    EXPECT_EQ(l.Item(0).map.t[0], 75.0);
    EXPECT_EQ(l.Item(0).map.t[1], 0.0);
  }
  {
    Lowered l;  // the default viewport is 300 by 150
    LowerSvg(Svg("viewBox=\"0 0 10 10\"", "<path d=\"M0 0H1V1Z\"/>"), l);
    ASSERT_EQ(l.Items(), (size_t) 1);
    EXPECT_EQ(l.Item(0).map.m[0][0], 15.0);
  }
  {
    Lowered l;  // percentages are of the viewport
    LowerSvg(Svg("width=\"50%\" height=\"50%\" viewBox=\"0 0 10 10\"", "<path d=\"M0 0H1V1Z\"/>"), l, 200, 100);
    ASSERT_EQ(l.Items(), (size_t) 1);
    EXPECT_EQ(l.Item(0).map.m[0][0], 5.0);
    EXPECT_EQ(l.Item(0).map.t[0], 25.0);
  }
}

TEST(LowerViewport, AZeroSizedBoxOrViewportDisablesRenderingWithANoticeAndNoRefusal) {
  for (const char * attributes : {"width=\"10\" height=\"10\" viewBox=\"0 0 0 10\"", "width=\"10\" height=\"10\" viewBox=\"0 0 10 0\"",
           "width=\"0\" height=\"10\"", "width=\"10\" height=\"0\" viewBox=\"0 0 10 10\""}) {
    Lowered l;
    LowerSvg(Svg(attributes, "<path d=\"M0 0H1V1Z\"/>"), l);
    EXPECT_EQ(l.Items(), (size_t) 0) << attributes;
    EXPECT_EQ(l.Refusals(), (size_t) 0) << attributes;
    ASSERT_EQ(gvec_diagnostics_count_code(&l.by_list, GVEC_DIAG_RENDERING_DISABLED), (size_t) 1) << attributes;
    EXPECT_EQ(gvec_diagnostics_count_code(&l.by_edit, GVEC_DIAG_RENDERING_DISABLED), (size_t) 1) << attributes;
  }
}

TEST(LowerViewport, ANegativeWidthOrHeightOfTheRootDisablesRenderingWithANotice) {
  for (const char * attributes : {"width=\"-50\" height=\"100\"", "width=\"50\" height=\"-0.5\"", "width=\" -5px\" height=\"10\""}) {
    Lowered l;
    LowerSvg(Svg(attributes, "<path d=\"M0 0H1V1Z\"/>"), l);
    EXPECT_EQ(l.Items(), (size_t) 0) << attributes;
    EXPECT_EQ(l.Refusals(), (size_t) 0) << attributes;
    EXPECT_EQ(gvec_diagnostics_count_code(&l.by_list, GVEC_DIAG_RENDERING_DISABLED), (size_t) 1) << attributes;
  }
  Lowered zero;  // minus zero is zero
  LowerSvg(Svg("width=\"-0\" height=\"10\"", "<path d=\"M0 0H1V1Z\"/>"), zero);
  EXPECT_EQ(gvec_diagnostics_count_code(&zero.by_list, GVEC_DIAG_RENDERING_DISABLED), (size_t) 1) << "a zero size disables it all the same";
}

TEST(LowerViewport, ANegativeBoxIsAnInvalidAttributeAndIsIgnored) {
  Lowered l;
  LowerSvg(Svg("width=\"10\" height=\"10\" viewBox=\"0 0 -5 10\"", "<path d=\"M0 0H1V1Z\"/>"), l);
  ASSERT_EQ(l.Items(), (size_t) 1);
  EXPECT_TRUE(IsIdentity(l.Item(0).map));
  EXPECT_EQ(gvec_diagnostics_count_code(&l.by_list, GVEC_DIAG_RENDERING_DISABLED), (size_t) 0);
}

TEST(LowerViewport, ANestedSvgClipsToItsViewportByDefault) {
  Lowered l;
  LowerSvg(Svg("width=\"100\" height=\"100\"",
               "<svg x=\"10\" y=\"20\" width=\"30\" height=\"40\"><path d=\"M0 0H5V5Z\"/></svg>"),
      l);
  ASSERT_EQ(l.Items(), (size_t) 3);
  EXPECT_EQ(l.Item(0).kind, GSHSCENE_ITEM_CLIP_PUSH);
  EXPECT_EQ(l.Item(1).kind, GSHSCENE_ITEM_FILL);
  EXPECT_EQ(l.Item(2).kind, GSHSCENE_ITEM_CLIP_POP);
  EXPECT_EQ(Describe(l.Item(0).resource), "M10,20 L40,20 L40,60 L10,60 Z");
  EXPECT_TRUE(IsIdentity(l.Item(0).map));
  EXPECT_EQ(l.Item(1).map.t[0], 10.0);
  EXPECT_EQ(l.Item(1).map.t[1], 20.0);
  EXPECT_EQ(l.Item(1).map.m[0][0], 1.0);
}

TEST(LowerViewport, OverflowDecidesTheClipForEachValue) {
  struct Case {
    const char * overflow;
    bool clipped;
  } cases[] = {{"visible", false}, {"auto", false}, {"hidden", true}, {"scroll", true}, {"clip", true}};
  for (const Case & c : cases) {
    Lowered l;
    LowerSvg(Svg("width=\"100\" height=\"100\"", std::string("<svg x=\"10\" y=\"20\" width=\"30\" height=\"40\" overflow=\"") + c.overflow +
                                                     "\"><path d=\"M0 0H5V5Z\"/></svg>"),
        l);
    EXPECT_EQ(l.Count(GSHSCENE_ITEM_CLIP_PUSH), c.clipped ? (size_t) 1 : (size_t) 0) << c.overflow;
    EXPECT_EQ(l.Count(GSHSCENE_ITEM_CLIP_POP), c.clipped ? (size_t) 1 : (size_t) 0) << c.overflow;
    EXPECT_EQ(l.Count(GSHSCENE_ITEM_FILL), (size_t) 1) << c.overflow;
  }
}

TEST(LowerViewport, ANestedViewBoxScalesIntoItsViewport) {
  Lowered l;
  LowerSvg(Svg("width=\"100\" height=\"100\"",
               "<svg x=\"10\" y=\"20\" width=\"30\" height=\"40\" viewBox=\"0 0 3 4\"><path d=\"M0 0H1V1Z\"/></svg>"),
      l);
  ASSERT_EQ(l.Items(), (size_t) 3);
  const GSHGEOM_Map & m = l.Item(1).map;
  EXPECT_EQ(m.m[0][0], 10.0);
  EXPECT_EQ(m.m[1][1], 10.0);
  EXPECT_EQ(m.t[0], 10.0);
  EXPECT_EQ(m.t[1], 20.0);
  // The clip stays the viewport rectangle in the parent's space, not the box.
  EXPECT_EQ(Describe(l.Item(0).resource), "M10,20 L40,20 L40,60 L10,60 Z");
}

TEST(LowerViewport, ANestedSvgsPercentagesAreOfItsParentsViewport) {
  Lowered l;
  LowerSvg(Svg("width=\"200\" height=\"100\"", "<svg x=\"10%\" y=\"10%\" width=\"50%\" height=\"50%\"><path d=\"M0 0H5V5Z\"/></svg>"), l);
  ASSERT_EQ(l.Items(), (size_t) 3);
  EXPECT_EQ(Describe(l.Item(0).resource), "M20,10 L120,10 L120,60 L20,60 Z");
}

// SVG 2, 6.6: `width` and `height` are properties of the outermost `svg`, `foreignObject`, `image` and `rect`, and attributes alone elsewhere.
TEST(LowerViewport, NoStyleSizesANestedSvgASymbolOrAUse) {
  const char * const body = "<path d=\"M0 0H5V5Z\"/>";
  struct Case {
    std::string inner;
    const char * clip; // the viewport drawn
  } cases[] = {
      {std::string("<svg width=\"30\" height=\"40\" style=\"width:auto;height:7px\">") + body + "</svg>", "M0,0 L30,0 L30,40 L0,40 Z"},
      {std::string("<svg width=\"30\" height=\"40\" style=\"width:9px!important\">") + body + "</svg>", "M0,0 L30,0 L30,40 L0,40 Z"},
      {std::string("<svg style=\"width:5px;height:5px\">") + body + "</svg>", "M0,0 L100,0 L100,80 L0,80 Z"},
      {std::string("<style>svg svg{width:5px;height:5px}</style><svg height=\"50%\">") + body + "</svg>", "M0,0 L100,0 L100,40 L0,40 Z"},
      {std::string("<svg width=\"3em\" height=\"calc(1em + 2px)\" font-size=\"8\" style=\"width:1px;height:1px\">") + body + "</svg>",
          "M0,0 L24,0 L24,10 L0,10 Z"},
      {std::string("<svg width=\"none\" height=\"inherit\" style=\"height:1px\">") + body + "</svg>", "M0,0 L100,0 L100,80 L0,80 Z"},
      {std::string("<defs><svg id=\"s\" width=\"50\" height=\"60\">") + body +
              "</svg></defs><use href=\"#s\" width=\"30\" height=\"40\" style=\"width:9px;height:auto\"/>",
          "M0,0 L30,0 L30,40 L0,40 Z"},
      {std::string("<symbol id=\"s\" width=\"30\" height=\"40\" style=\"width:9px;height:9px\">") + body +
              "</symbol><use href=\"#s\" style=\"width:1px;height:1px\"/>",
          "M0,0 L30,0 L30,40 L0,40 Z"},
  };
  for (const Case & c : cases) {
    Lowered l;
    LowerSvg(Svg("width=\"100\" height=\"80\"", c.inner), l);
    EXPECT_EQ(l.Refusals(), (size_t) 0) << c.inner;
    std::string clip;
    for (size_t i = 0; i < l.Items(); i++) {
      if (l.Item(i).kind == GSHSCENE_ITEM_CLIP_PUSH) {
        clip = Describe(l.Item(i).resource);
      }
      else if (l.Item(i).kind == GSHSCENE_ITEM_INSTANCE) {
        const GSHSCENE_Item * first = nullptr;
        ASSERT_EQ(gshscene_list_item(gshscene_resource_picture(l.Item(i).resource), 0, &first), GSHSCENE_OK);
        clip = Describe(first->resource);
      }
    }
    EXPECT_EQ(clip, c.clip) << c.inner;
  }
  // The outermost one is sized by its style, and so is a percentage of it.
  Lowered l;
  LowerSvg(Svg("width=\"100\" height=\"80\" style=\"width:60px\"", std::string("<svg width=\"50%\">") + body + "</svg>"), l);
  EXPECT_EQ(Describe(l.Item(0).resource), "M0,0 L30,0 L30,80 L0,80 Z");
}

TEST(LowerViewport, ANestedSvgWithATransformAndOpacityGroupsOutsideTheClip) {
  Lowered l;
  LowerSvg(Svg("width=\"100\" height=\"100\"",
               "<svg x=\"10\" y=\"20\" width=\"30\" height=\"40\" opacity=\".5\" transform=\"translate(1 2)\"><path d=\"M0 0H5V5Z\"/></svg>"),
      l);
  ASSERT_EQ(l.Items(), (size_t) 5);
  EXPECT_EQ(l.Item(0).kind, GSHSCENE_ITEM_GROUP_PUSH);
  EXPECT_EQ(l.Item(0).group.opacity, 0.5);
  EXPECT_EQ(l.Item(1).kind, GSHSCENE_ITEM_CLIP_PUSH);
  EXPECT_EQ(l.Item(1).map.t[0], 1.0);
  EXPECT_EQ(l.Item(2).map.t[0], 11.0);
  EXPECT_EQ(l.Item(2).map.t[1], 22.0);
}

TEST(LowerViewport, ATransformOnTheRootIsAppliedAndAnEmptyViewportIsNoGroup) {
  Lowered l;
  LowerSvg(Svg("width=\"100\" height=\"100\" transform=\"scale(2)\" opacity=\".5\"", ""), l);
  EXPECT_EQ(l.Items(), (size_t) 0);
}

TEST(LowerViewport, ASymbolHasNoTransformOfItsOwn) {
  Lowered with, without;
  LowerSvg(Svg("width=\"100\" height=\"100\"",
      "<symbol id=\"s\" transform=\"scale(3)\"><rect width=\"10\" height=\"10\" fill=\"red\"/></symbol>"
      "<use href=\"#s\"/>"), with);
  LowerSvg(Svg("width=\"100\" height=\"100\"",
      "<symbol id=\"s\"><rect width=\"10\" height=\"10\" fill=\"red\"/></symbol><use href=\"#s\"/>"), without);
  ASSERT_EQ(with.Items(), without.Items());
  ASSERT_GE(with.Items(), (size_t) 1);
  // The drawing is the same: the transform of a symbol is SVG 2's, and a use's own transform is what moves it.
  EXPECT_EQ(Describe(with.Item(0).resource), Describe(without.Item(0).resource));
  EXPECT_EQ(with.Item(0).map.m[0][0], without.Item(0).map.m[0][0]);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

namespace {
/** The map of the first fill of the document as an image of `w` by `h`, the fragment `f` selecting its view. */
GSHGEOM_Map ImageMap(const std::string & svg, double w, double h, const char * f, std::string * path = nullptr, bool image = true) {
  GVEC_Load_Options options;
  std::memset(&options, 0, sizeof options);
  options.viewport_width = w;
  options.viewport_height = h;
  options.fragment = f;
  options.image = image;
  options.fills_viewport = !image;
  Lowered l;
  LoadSvgWith(svg, l.loaded, options);
  LowerBoth(l.loaded, l);
  EXPECT_EQ(l.Refusals(), (size_t) 0) << svg;
  for (size_t i = 0; i < l.Items(); i++) {
    if (l.Item(i).kind == GSHSCENE_ITEM_FILL) {
      if (path) {
        *path = Describe(l.Item(i).resource);
      }
      return l.Item(i).map;
    }
  }
  ADD_FAILURE() << "nothing is drawn: " << svg;
  return GSHGEOM_Map{};
}
} // namespace

// An image is the size it is drawn at. One with a viewBox fits it there; one without is stretched from its own used size.
TEST(LowerViewport, ADocumentDrawnAsAnImageFillsItsViewport) {
  const std::string rect = "<path d=\"M0 0H1V1Z\"/>";
  struct Case {
    const char * root;
    const char * fragment;
    double a, d, tx, ty;
  } cases[] = {
      {"width=\"40\" height=\"20\"", nullptr, 5, 5, 0, 0},                                     // the used size is the viewBox
      {"width=\"40\" height=\"50\"", nullptr, 5, 2, 0, 0},                                     // stretched
      {"width=\"40\" height=\"50\" preserveAspectRatio=\"xMinYMin\"", nullptr, 5, 2, 0, 0},   // its own is not read
      {"width=\"40\"", nullptr, 5, 1, 0, 0},                                                  // the other side is the viewport
      {"", nullptr, 1, 1, 0, 0},
      {"width=\"50%\"", nullptr, 2, 1, 0, 0},
      {"width=\"7\" height=\"7\" viewBox=\"0 0 10 10\"", nullptr, 10, 10, 50, 0},
      {"width=\"40\" height=\"20\"", "svgView(viewBox(0,0,10,10))", 10, 10, 50, 0},
      {"width=\"40\" height=\"20\"", "svgView(preserveAspectRatio(xMinYMin))", 5, 5, 0, 0},
      {"width=\"40\" height=\"40\"", "svgView(preserveAspectRatio(xMaxYMin))", 2.5, 2.5, 100, 0},
      {"viewBox=\"0 0 200 100\"", "svgView(transform(translate(3,4)))", 1, 1, 3, 4},
      {"width=\"40\" height=\"20\"", "xywh=20,0,20,20", 5, 5, -50, 0},
  };
  for (const Case & c : cases) {
    const std::string name = std::string(c.root) + " #" + (c.fragment ? c.fragment : "");
    const GSHGEOM_Map m = ImageMap(Svg(c.root, rect), 200, 100, c.fragment);
    EXPECT_DOUBLE_EQ(m.m[0][0], c.a) << name;
    EXPECT_DOUBLE_EQ(m.m[1][1], c.d) << name;
    EXPECT_DOUBLE_EQ(m.t[0], c.tx) << name;
    EXPECT_DOUBLE_EQ(m.t[1], c.ty) << name;
  }
  // The viewport units are of the image, and the percentages of what stands for its viewBox.
  std::string path;
  ImageMap(Svg("width=\"40\" height=\"20\"", "<rect width=\"10vw\" height=\"10vh\"/>"), 200, 100, nullptr, &path);
  EXPECT_EQ(path, "M0,0 L20,0 L20,10 L0,10 Z");
  ImageMap(Svg("width=\"40\" height=\"20\"", "<rect width=\"50%\" height=\"50%\"/>"), 200, 100, nullptr, &path);
  EXPECT_EQ(path, "M0,0 L20,0 L20,10 L0,10 Z");
}

// The document of an `object` or an `embed` is as large as its frame, and has no viewBox but its own (both pinned browsers).
TEST(LowerViewport, ADocumentThatFillsItsViewportIsNotStretched) {
  std::string path;
  const std::string rect = "<rect width=\"50%\" height=\"50%\"/>";
  for (const char * root : {"width=\"40\" height=\"20\"", "width=\"400\"", "style=\"height: 7px\"", "width=\"-1\"", ""}) {
    const GSHGEOM_Map m = ImageMap(Svg(root, rect), 200, 100, nullptr, &path, false);
    EXPECT_DOUBLE_EQ(m.m[0][0], 1) << root;
    EXPECT_EQ(path, "M0,0 L100,0 L100,50 L0,50 Z") << root;
  }
  const GSHGEOM_Map boxed = ImageMap(Svg("width=\"7\" height=\"7\" viewBox=\"0 0 10 10\"", rect), 200, 100, nullptr, &path, false);
  EXPECT_DOUBLE_EQ(boxed.m[0][0], 10);
  EXPECT_DOUBLE_EQ(boxed.t[0], 50);
}

// Media Fragments, 4.2.1: a time in the fragment is where the document starts.
TEST(LowerViewport, ATimeInTheFragmentIsTheTimeTheDocumentIsDrawnAt) {
  const std::string svg = Svg("width=\"9\" height=\"9\"",
      "<rect width=\"1\" height=\"1\"><animate attributeName=\"width\" from=\"0\" to=\"10\" dur=\"10s\"/></rect>");
  std::string path;
  ImageMap(svg, 9, 9, "t=5", &path);
  EXPECT_EQ(path, "M0,0 L5,0 L5,1 L0,1 Z");
  ImageMap(svg, 9, 9, "t=npt:2,8", &path);
  EXPECT_EQ(path, "M0,0 L2,0 L2,1 L0,1 Z");
}
