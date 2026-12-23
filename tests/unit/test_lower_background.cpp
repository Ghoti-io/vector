/**
 * @file
 *
 * The background of the root element: its `background-color` is the color of the whole viewport and its `background-image` layers are over it, under everything else.
 */

#include <ghoti.io/shape-scene/filter.h>
#include <ghoti.io/shape-scene/resource.h>
#include "../lower_helpers.h"

using namespace gvec_test;

namespace {

std::string Doc(const std::string & root_attributes, const std::string & body = "<rect width=\"10\" height=\"10\" fill=\"red\"/>") {
  return Svg("width=\"100\" height=\"50\" " + root_attributes, body);
}

}  // namespace

TEST(LowerBackground, TheRootsBackgroundColorFillsTheViewportUnderTheDrawing) {
  Lowered plain, painted;
  LowerSvg(Doc(""), plain);
  LowerSvg(Doc("style=\"background-color: #00ff00\""), painted);
  ASSERT_EQ(painted.Items(), plain.Items() + 1);
  const GSHSCENE_Item & first = painted.Item(0);
  EXPECT_EQ(first.kind, GSHSCENE_ITEM_FILL);
  EXPECT_EQ(first.paint.kind, GSHSCENE_PAINT_SOLID);
  EXPECT_NEAR(first.paint.rgba[1], 1.0, 1e-6);
  EXPECT_NEAR(first.paint.rgba[0], 0.0, 1e-6);
  GSHGEOM_Bounds box;
  box.empty = 1;
  const GSHGEOM_Path * path = gshscene_resource_path(first.resource);
  ASSERT_NE(path, nullptr);
  ASSERT_EQ(gshgeom_path_bounds(path, &box), GSHGEOM_OK);
  EXPECT_EQ(box.min.x, 0.0);
  EXPECT_EQ(box.min.y, 0.0);
  EXPECT_EQ(box.max.x, 100.0) << "the whole width of the viewport";
  EXPECT_EQ(box.max.y, 50.0) << "the whole height of the viewport";
  // it is the whole viewport, drawn first: the drawing's own fill is the second item
  EXPECT_EQ(painted.Item(1).kind, GSHSCENE_ITEM_FILL);
  EXPECT_NEAR(painted.Item(1).paint.rgba[0], 1.0, 1e-6);
}

TEST(LowerBackground, TheShorthandSetsItAndTheDrawingsViewBoxDoesNotMoveIt) {
  Lowered l;
  LowerSvg(Doc("viewBox=\"0 0 10 5\" style=\"background: rgba(0, 0, 255, 0.5) url(x.png) no-repeat\""), l);
  ASSERT_GE(l.Items(), (size_t) 2);
  EXPECT_EQ(l.Item(0).paint.kind, GSHSCENE_PAINT_SOLID);
  EXPECT_NEAR(l.Item(0).paint.rgba[2], 1.0, 1e-6);
  EXPECT_NEAR(l.Item(0).paint.rgba[3], 0.5, 1e-6);
  EXPECT_EQ(l.Item(0).map.m[0][0], 1.0) << "the viewport's own space, not the viewBox's";
}

TEST(LowerBackground, NoBackgroundATransparentOneAndANestedOneDrawNothingExtra) {
  Lowered plain, transparent, nested, none;
  LowerSvg(Doc(""), plain);
  LowerSvg(Doc("style=\"background-color: transparent\""), transparent);
  LowerSvg(Doc("", "<svg width=\"5\" height=\"5\" style=\"background-color: red\"><rect width=\"1\" height=\"1\"/></svg>"), nested);
  LowerSvg(Doc("", "<g style=\"background-color: red\"><rect width=\"1\" height=\"1\"/></g>"), none);
  Lowered base_nested, base_none;
  LowerSvg(Doc("", "<svg width=\"5\" height=\"5\"><rect width=\"1\" height=\"1\"/></svg>"), base_nested);
  LowerSvg(Doc("", "<g><rect width=\"1\" height=\"1\"/></g>"), base_none);
  EXPECT_EQ(transparent.Items(), plain.Items());
  EXPECT_EQ(nested.Items(), base_nested.Items());
  EXPECT_EQ(none.Items(), base_none.Items());
}

TEST(LowerBackground, CurrentColorIsTheForeground) {
  Lowered l;
  LowerSvg(Doc("style=\"background-color: currentcolor\""), l);
  ASSERT_GE(l.Items(), (size_t) 2);
  EXPECT_EQ(l.Item(0).paint.kind, GSHSCENE_PAINT_FOREGROUND);
}

namespace {
/** The boxes of the picture's gradient and image fills, in the order they are drawn: "x,y WxH" each. */
void Tiles(const Lowered & l, std::string & out) {
  for (size_t i = 0; i < l.Items(); i++) {
    const GSHSCENE_Item item = l.Item(i);
    if (item.kind != GSHSCENE_ITEM_FILL || item.paint.kind == GSHSCENE_PAINT_SOLID) {
      continue;
    }
    GSHGEOM_Bounds box;
    box.empty = 1;
    EXPECT_EQ(gshgeom_path_bounds(gshscene_resource_path(item.resource), &box), GSHGEOM_OK);
    char text[96];
    std::snprintf(text, sizeof text, "%g,%g %gx%g;", box.min.x, box.min.y, box.max.x - box.min.x, box.max.y - box.min.y);
    out += text;
  }
}
}  // namespace

// The layers of `background-image` are over the color, the first the topmost, positioned in the viewport and not in the viewBox.
TEST(LowerBackground, TheImagesOfTheRootAreDrawnOverItsColor) {
  const std::string png = "url(data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAQAAAACCAIAAADwyuo0AAAAD0lEQVR42mNgYPiPhJA4AF+6B/nwq1KlAAAAAElFTkSuQmCC)", gradient = "linear-gradient(red, blue)";
  struct Case {
    std::string style, tiles;
  } cases[] = {
      {"background-image: " + gradient, "0,0 100x50;"},
      {"background: lime " + gradient + " no-repeat 10px 100% / 20px 10px", "10,40 20x10;"},
      {"background: " + gradient + " repeat-x right 10px top 5px / 50px 10px", "-10,5 50x10;40,5 50x10;90,5 50x10;"},
      {"background: " + gradient + " no-repeat 1px 2px / 3px 4px, " + gradient + " no-repeat 5px 6px / 7px 8px", "5,6 7x8;1,2 3x4;"},
      {"background: " + png + " no-repeat 10px 20px", "10,20 4x2;"},
      {"background: " + png + " no-repeat center / contain", "0,0 100x50;"},
      {"background: url(#g) lime", ""},
      {"background: none lime", ""},
  };
  for (const Case & c : cases) {
    Lowered l;
    LowerSvg(Doc("viewBox=\"0 0 10 5\" style=\"" + c.style + "\""), l);
    std::string tiles;
    Tiles(l, tiles);
    EXPECT_EQ(tiles, c.tiles) << c.style;
    EXPECT_EQ(l.Refusals(), (size_t) 0) << c.style << (l.by_list.count ? l.by_list.items[0].message : "");
  }
}

namespace {
/** The structure of the list: `(op` for a group with its operator, `[` for a clip, `s` and `g` for a fill with a color and with anything else. */
std::string Shape(const Lowered & l) {
  std::string out;
  for (size_t i = 0; i < l.Items(); i++) {
    const GSHSCENE_Item item = l.Item(i);
    switch (item.kind) {
    case GSHSCENE_ITEM_GROUP_PUSH: out += "(" + std::to_string(item.group.composite); break;
    case GSHSCENE_ITEM_GROUP_POP: out += ")"; break;
    case GSHSCENE_ITEM_CLIP_PUSH: out += "["; break;
    case GSHSCENE_ITEM_CLIP_POP: out += "]"; break;
    case GSHSCENE_ITEM_FILL: out += item.paint.kind == GSHSCENE_PAINT_SOLID ? "s" : "g"; break;
    default: out += "?"; break;
    }
  }
  return out;
}
}  // namespace

// Compositing and Blending 1, "background-blend-mode": the layers blend with each other and the color as if in an isolated group, the first word is the
// topmost layer's, and a list that is too short is repeated.
TEST(LowerBackground, ALayerBlendsWithTheOnesUnderItAndTheColorInAGroupOfTheirOwn) {
  const std::string a = "linear-gradient(red, blue)";
  const std::string multiply = std::to_string(GSHSCENE_COMPOSITE_MULTIPLY), screen = std::to_string(GSHSCENE_COMPOSITE_SCREEN);
  struct Case {
    std::string style, shape;
  } cases[] = {
      {"background: " + a + " lime; background-blend-mode: normal", "s[g]s"},
      {"background: " + a + " lime; background-blend-mode: multiply", "(0s(" + multiply + "[g]))s"},
      {"background: " + a + "; background-blend-mode: multiply", "(0(" + multiply + "[g]))s"},
      {"background: " + a + ", " + a + " lime; background-blend-mode: multiply, normal", "(0s[g](" + multiply + "[g]))s"},
      {"background: " + a + ", " + a + ", " + a + "; background-blend-mode: multiply, screen", "(0(" + multiply + "[g])(" + screen + "[g])(" + multiply + "[g]))s"},
      {"background: lime; background-blend-mode: multiply", "ss"},
  };
  for (const Case & c : cases) {
    Lowered l;
    LowerSvg(Doc("style=\"" + c.style + "\""), l);
    EXPECT_EQ(Shape(l), c.shape) << c.style;
    EXPECT_EQ(l.Refusals(), (size_t) 0) << c.style;
  }
}

// `filter()` (Filter Effects 1, the image function): the image at its drawn size, filtered in a picture whose origin is the tile's and cut to it; the lengths are not scaled.
TEST(LowerBackground, AFilterImageIsTheImageFilteredInThePictureOfItsTile) {
  struct Case {
    std::string image, primitives;
  } cases[] = {
      {"filter(linear-gradient(red, blue), blur(2px))", "blur 2 duplicate;"},
      {"filter(filter(linear-gradient(red, blue), drop-shadow(3px 4px 0 lime)), blur(2px) invert(1))", "shadow 3,4;blur 2 duplicate;other;"},
  };
  for (const Case & c : cases) {
    Lowered l;
    LowerSvg(Doc("style=\"background: " + c.image + " no-repeat 10px 20px / 30px 8px\""), l);
    EXPECT_EQ(l.Refusals(), (size_t) 0) << c.image;
    size_t instances = 0;
    for (size_t i = 0; i < l.Items(); i++) {
      const GSHSCENE_Item item = l.Item(i);
      if (item.kind != GSHSCENE_ITEM_INSTANCE) {
        continue;
      }
      instances++;
      EXPECT_EQ(item.map.t[0], 10.0);
      EXPECT_EQ(item.map.t[1], 20.0);
      const GSHSCENE_List * picture = gshscene_resource_picture(item.resource);
      ASSERT_NE(picture, nullptr);
      const GSHSCENE_Item *clip, *group;
      ASSERT_EQ(gshscene_list_item(picture, 0, &clip), GSHSCENE_OK);
      ASSERT_EQ(gshscene_list_item(picture, 1, &group), GSHSCENE_OK);
      EXPECT_EQ(clip->kind, GSHSCENE_ITEM_CLIP_PUSH);
      GSHGEOM_Bounds box;
      box.empty = 1;
      ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(clip->resource), &box), GSHGEOM_OK);
      EXPECT_EQ(box.min.x, 0.0);
      EXPECT_EQ(box.max.x, 30.0);
      EXPECT_EQ(box.max.y, 8.0);
      GSHSCENE_Filter filter;
      ASSERT_EQ(gshscene_resource_filter(group->group.filter, &filter), GSHSCENE_OK);
      EXPECT_EQ(filter.region_mode, (uint32_t) GSHSCENE_FILTER_REGION_EXPLICIT);
      EXPECT_EQ(filter.region[2], 30.0);
      EXPECT_EQ(filter.region[3], 8.0);
      std::string made;
      for (size_t k = 0; k < filter.primitive_count; k++) {
        const GSHSCENE_Filter_Primitive & p = filter.primitives[k];
        char text[64];
        if (p.kind == GSHSCENE_FILTER_GAUSSIAN_BLUR) {
          std::snprintf(text, sizeof text, "blur %g%s;", p.sx, p.edge_mode == GSHSCENE_FILTER_EDGE_DUPLICATE ? " duplicate" : "");
        }
        else if (p.kind == GSHSCENE_FILTER_DROP_SHADOW) {
          std::snprintf(text, sizeof text, "shadow %g,%g;", p.dx, p.dy);
        }
        else {
          std::snprintf(text, sizeof text, "other;");
        }
        made += text;
      }
      EXPECT_EQ(made, c.primitives);
    }
    EXPECT_EQ(instances, (size_t) 1) << c.image;
  }
  // an empty list is the image itself, each tile of a repeated one is filtered, and a filter element is refused by name
  Lowered plain, tiles, named;
  LowerSvg(Doc("style=\"background: filter(linear-gradient(red, blue), none)\""), plain);
  LowerSvg(Doc("style=\"background: filter(linear-gradient(red, blue), invert(1)) 0 0 / 50px 25px\""), tiles);
  LowerSvg(Doc("style=\"background: filter(linear-gradient(red, blue), url(#f))\""), named);
  size_t of_plain = 0, of_tiles = 0;
  for (size_t i = 0; i < plain.Items(); i++) {
    of_plain += plain.Item(i).kind == GSHSCENE_ITEM_INSTANCE;
  }
  for (size_t i = 0; i < tiles.Items(); i++) {
    of_tiles += tiles.Item(i).kind == GSHSCENE_ITEM_INSTANCE;
  }
  EXPECT_EQ(of_plain, (size_t) 0);
  EXPECT_EQ(plain.Refusals(), (size_t) 0);
  EXPECT_EQ(of_tiles, (size_t) 4);
  EXPECT_EQ(named.Refusals(), (size_t) 1);
}

// `plus-lighter` is a value of `mix-blend-mode` too; it was drawn as `normal`.
TEST(LowerBackground, PlusLighterIsAnOperatorOfMixBlendMode) {
  Lowered l;
  LowerSvg(Doc("", "<rect width=\"10\" height=\"10\" style=\"mix-blend-mode: plus-lighter\"/>"), l);
  EXPECT_EQ(Shape(l), "(" + std::to_string(GSHSCENE_COMPOSITE_PLUS) + "s)");
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
