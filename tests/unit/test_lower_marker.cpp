/**
 * @file
 *
 * Markers (K7 to K10): the vertices and the direction at each come from the geometry library, and a marker's content is a picture
 * placed once for each vertex under the map of the vertex, the direction, the scale and the reference point.
 */

#include "../lower_helpers.h"

#include <functional>

#include <cmath>

using namespace gvec_test;

namespace {

/** A square marker of `size` user units with no viewBox and the reference point at its corner, with `attributes`. */
std::string Marker(const std::string & attributes, const std::string & body = "<path d=\"M0 0H4V4H0Z\"/>", const std::string & id = "m") {
  return "<marker id=\"" + id + "\" markerWidth=\"4\" markerHeight=\"4\" markerUnits=\"userSpaceOnUse\" " + attributes + ">" + body +
         "</marker>";
}

/** The instance items of a lowering, in order. */
std::vector<GSHSCENE_Item> Instances(const Lowered & l) {
  std::vector<GSHSCENE_Item> out;
  for (size_t i = 0; i < l.Items(); i++) {
    if (l.Item(i).kind == GSHSCENE_ITEM_INSTANCE) {
      out.push_back(l.Item(i));
    }
  }
  return out;
}

/** The items of the picture an instance draws. */
std::vector<GSHSCENE_Item> Picture(const GSHSCENE_Item & instance) {
  std::vector<GSHSCENE_Item> out;
  const GSHSCENE_List * picture = gshscene_resource_picture(instance.resource);
  for (size_t i = 0; picture && i < gshscene_list_count(picture); i++) {
    const GSHSCENE_Item * item = nullptr;
    EXPECT_EQ(gshscene_list_item(picture, i, &item), GSHSCENE_OK);
    if (item) {
      out.push_back(*item);
    }
  }
  return out;
}

/** The document: the defs, then one shape that draws only its markers. */
std::string OnlyMarkers(const std::string & defs, const std::string & shape) {
  return Svg("width=\"60\" height=\"60\"", "<defs>" + defs + "</defs>" + shape);
}

const char * kPath =
    "<path d=\"M10 10L30 10L30 30\" fill=\"none\" stroke=\"none\" marker-start=\"url(#m)\" marker-mid=\"url(#m)\" marker-end=\"url(#m)\"/>";

}  // namespace

TEST(LowerMarker, AnOpenPathHasAStartAMidAndAnEndAtItsVertices) {
  Lowered l;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""), kPath), l);
  EXPECT_EQ(l.Refusals(), (size_t) 0);
  std::vector<GSHSCENE_Item> in = Instances(l);
  ASSERT_EQ(in.size(), (size_t) 3);
  EXPECT_EQ(in[0].map.t[0], 10.0);
  EXPECT_EQ(in[0].map.t[1], 10.0);
  EXPECT_EQ(in[1].map.t[0], 30.0);
  EXPECT_EQ(in[1].map.t[1], 10.0);
  EXPECT_EQ(in[2].map.t[0], 30.0);
  EXPECT_EQ(in[2].map.t[1], 30.0);
  EXPECT_EQ(l.Count(GSHSCENE_ITEM_FILL), (size_t) 0);  // the shape itself draws nothing
}

TEST(LowerMarker, TheStartMidAndEndMarkersAreTheOnesTheirPropertiesName) {
  Lowered l;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\"") + Marker("orient=\"0\"", "<path d=\"M0 0H3V3H0Z\"/>", "n"),
               "<path d=\"M10 10L30 10L30 30\" fill=\"none\" marker-start=\"url(#m)\" marker-end=\"url(#n)\"/>"),
      l);
  std::vector<GSHSCENE_Item> in = Instances(l);
  ASSERT_EQ(in.size(), (size_t) 2);  // no mid marker
  EXPECT_EQ(in[0].map.t[0], 10.0);
  EXPECT_EQ(in[1].map.t[0], 30.0);
  EXPECT_NE(in[0].resource, in[1].resource);  // two markers, two pictures
}

TEST(LowerMarker, TheMarkerShorthandNamesAllThree) {
  Lowered l;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""), "<path d=\"M10 10L30 10L30 30\" fill=\"none\" style=\"marker: url(#m)\"/>"), l);
  EXPECT_EQ(Instances(l).size(), (size_t) 3);
}

TEST(LowerMarker, EverySubpathVertexIsAMidExceptTheFirstAndLastOfThePath) {
  Lowered l;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""),
               "<path d=\"M10 10L20 10M30 30L40 30\" fill=\"none\" marker-start=\"url(#m)\" marker-mid=\"url(#m)\" marker-end=\"url(#m)\"/>"),
      l);
  std::vector<GSHSCENE_Item> in = Instances(l);
  ASSERT_EQ(in.size(), (size_t) 4);  // the start, the end of the first subpath, the start of the second, the end
  EXPECT_EQ(in[1].map.t[0], 20.0);
  EXPECT_EQ(in[2].map.t[0], 30.0);
  EXPECT_EQ(in[3].map.t[0], 40.0);
}

TEST(LowerMarker, AClosedSubpathHasAVertexForTheCloseAtItsStart) {
  Lowered l;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""),
               "<path d=\"M10 10L30 10L30 30Z\" fill=\"none\" marker-start=\"url(#m)\" marker-mid=\"url(#m)\" marker-end=\"url(#m)\"/>"),
      l);
  std::vector<GSHSCENE_Item> in = Instances(l);
  ASSERT_EQ(in.size(), (size_t) 4);
  EXPECT_EQ(in[3].map.t[0], 10.0);  // the end marker is where the close ends
  EXPECT_EQ(in[3].map.t[1], 10.0);
}

TEST(LowerMarker, EveryShapeHasMarkersAtItsVertices) {
  const char * shapes[] = {"<line x1=\"10\" y1=\"10\" x2=\"30\" y2=\"10\" stroke=\"none\"",
      "<polyline points=\"10,10 30,10 30,30\" fill=\"none\"", "<polygon points=\"10,10 30,10 30,30\" fill=\"none\"",
      "<rect x=\"10\" y=\"10\" width=\"20\" height=\"20\" fill=\"none\"",
      "<circle cx=\"20\" cy=\"20\" r=\"10\" fill=\"none\""};
  // A polygon and a rect are closed. A circle's path is four arcs and a close, so the start, three arc ends, the fourth arc's
  // end and the close's, which are all the start point (SVG 2, 13.7 and the equivalent path of a circle in 9.2).
  const size_t expected[] = {2, 3, 4, 5, 6};
  for (int i = 0; i < 5; i++) {
    Lowered l;
    LowerSvg(OnlyMarkers(Marker("orient=\"0\""),
                 std::string(shapes[i]) + " marker-start=\"url(#m)\" marker-mid=\"url(#m)\" marker-end=\"url(#m)\"/>"),
        l);
    EXPECT_EQ(Instances(l).size(), expected[i]) << shapes[i];
    EXPECT_EQ(l.Refusals(), (size_t) 0) << shapes[i];
  }
}

TEST(LowerMarker, AutoTakesTheDirectionOfTheVertexFromTheGeometry) {
  Lowered l;
  LowerSvg(OnlyMarkers(Marker("orient=\"auto\""), kPath), l);
  std::vector<GSHSCENE_Item> in = Instances(l);
  ASSERT_EQ(in.size(), (size_t) 3);
  // The start looks along +x: no turn. The end looks along +y: a quarter turn, whose entries are exact.
  EXPECT_EQ(in[0].map.m[0][0], 1.0);
  EXPECT_EQ(in[0].map.m[1][0], 0.0);
  EXPECT_EQ(in[2].map.m[0][0], 0.0);
  EXPECT_EQ(in[2].map.m[0][1], -1.0);
  EXPECT_EQ(in[2].map.m[1][0], 1.0);
  EXPECT_EQ(in[2].map.m[1][1], 0.0);
  // The mid vertex is a corner: the bisector of +x and +y.
  EXPECT_NEAR(in[1].map.m[0][0], std::sqrt(0.5), 1e-15);
  EXPECT_NEAR(in[1].map.m[1][0], std::sqrt(0.5), 1e-15);
}

TEST(LowerMarker, TheEndsOfAClosedPathAreOrientedLikeThoseOfAnOpenOneOnlyWhenAsked) {
  const char * closed =
      "<path d=\"M10 10L30 10L30 30Z\" fill=\"none\" stroke=\"none\" marker-start=\"url(#m)\" marker-mid=\"url(#m)\" marker-end=\"url(#m)\"/>";
  const double h = std::sqrt(0.5);
  Lowered by_default;  // half way between the closing segment and the first
  LowerSvg(OnlyMarkers(Marker("orient=\"auto\""), closed), by_default);
  std::vector<GSHSCENE_Item> d = Instances(by_default);
  ASSERT_EQ(d.size(), (size_t) 4);
  EXPECT_NE(d.front().map.m[0][0], 1.0);
  EXPECT_NEAR(d.front().map.m[0][0], d.back().map.m[0][0], 1e-15) << "both are the one vertex";
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.flags = GVEC_LOWER_MARKER_CLOSED_ENDS_OPEN;
  Lowered open;
  LowerSvg(OnlyMarkers(Marker("orient=\"auto\""), closed), open, 0, 0, &options);
  std::vector<GSHSCENE_Item> o = Instances(open);
  ASSERT_EQ(o.size(), (size_t) 4);
  EXPECT_EQ(o.front().map.m[0][0], 1.0) << "the start looks along the first segment";
  EXPECT_EQ(o.front().map.m[1][0], 0.0);
  EXPECT_NEAR(o.back().map.m[0][0], -h, 1e-15) << "the end looks along the closing segment";
  EXPECT_NEAR(o.back().map.m[1][0], -h, 1e-15);
  EXPECT_NEAR(o[1].map.m[0][0], d[1].map.m[0][0], 1e-15) << "a mid vertex is as it was";
  Lowered still_open;  // an open path is the same either way
  LowerSvg(OnlyMarkers(Marker("orient=\"auto\""), kPath), still_open, 0, 0, &options);
  std::vector<GSHSCENE_Item> so = Instances(still_open);
  ASSERT_EQ(so.size(), (size_t) 3);
  EXPECT_EQ(so[0].map.m[0][0], 1.0);
  EXPECT_EQ(so[2].map.m[1][0], 1.0);
}

TEST(LowerMarker, EachCloseAfterACloseIsAVertex) {
  const char * once =
      "<path d=\"M10 10L30 10L30 30Z\" fill=\"none\" stroke=\"none\" marker-start=\"url(#m)\" marker-mid=\"url(#m)\" marker-end=\"url(#m)\"/>";
  const char * repeated =
      "<path d=\"M10 10L30 10L30 30Z Z Z\" fill=\"none\" stroke=\"none\" marker-start=\"url(#m)\" marker-mid=\"url(#m)\" marker-end=\"url(#m)\"/>";
  Lowered one;
  LowerSvg(OnlyMarkers(Marker("orient=\"auto\""), once), one);
  Lowered many;
  LowerSvg(OnlyMarkers(Marker("orient=\"auto\""), repeated), many);
  std::vector<GSHSCENE_Item> o = Instances(one);
  std::vector<GSHSCENE_Item> m = Instances(many);
  ASSERT_EQ(o.size(), (size_t) 4);
  ASSERT_EQ(m.size(), o.size() + 2) << "a close that closes nothing is a segment of no length, whose end is a vertex (SVG 2, 13.7.4)";
  for (size_t i = 0; i < 3; i++) {
    EXPECT_EQ(m[i].map.m[0][0], o[i].map.m[0][0]);
    EXPECT_EQ(m[i].map.m[1][0], o[i].map.m[1][0]);
  }
  for (size_t i = 3; i < m.size(); i++) {
    EXPECT_EQ(m[i].map.t[0], 10.0) << i;
    EXPECT_EQ(m[i].map.t[1], 10.0) << i;
  }
}

TEST(LowerMarker, ANumberIsAnAngleInDegreesAndAutoStartReverseTurnsTheStart) {
  Lowered number;
  LowerSvg(OnlyMarkers(Marker("orient=\"90\""), kPath), number);
  std::vector<GSHSCENE_Item> n = Instances(number);
  ASSERT_EQ(n.size(), (size_t) 3);
  for (const GSHSCENE_Item & item : n) {
    EXPECT_EQ(item.map.m[0][1], -1.0);
    EXPECT_EQ(item.map.m[1][0], 1.0);
  }
  Lowered reverse;
  LowerSvg(OnlyMarkers(Marker("orient=\"auto-start-reverse\""), kPath), reverse);
  std::vector<GSHSCENE_Item> r = Instances(reverse);
  ASSERT_EQ(r.size(), (size_t) 3);
  EXPECT_EQ(r[0].map.m[0][0], -1.0);  // the start is turned half way round
  EXPECT_EQ(r[2].map.m[1][0], 1.0);   // the end is as auto has it
}

TEST(LowerMarker, MarkerUnitsScaleByTheStrokeWidthByDefaultAndNotWithUserSpaceOnUse) {
  const std::string shape =
      "<path d=\"M10 10L30 10\" fill=\"none\" stroke=\"#000\" stroke-width=\"3\" marker-start=\"url(#m)\"/>";
  Lowered units;
  LowerSvg(OnlyMarkers("<marker id=\"m\" markerWidth=\"4\" markerHeight=\"4\" orient=\"0\"><path d=\"M0 0H4V4H0Z\"/></marker>", shape), units);
  std::vector<GSHSCENE_Item> u = Instances(units);
  ASSERT_EQ(u.size(), (size_t) 1);
  EXPECT_EQ(u[0].map.m[0][0], 3.0);
  EXPECT_EQ(u[0].map.m[1][1], 3.0);
  Lowered user;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""), shape), user);
  std::vector<GSHSCENE_Item> w = Instances(user);
  ASSERT_EQ(w.size(), (size_t) 1);
  EXPECT_EQ(w[0].map.m[0][0], 1.0);
  Lowered zero;  // a stroke of no width scales the marker to nothing, which is not drawn
  LowerSvg(OnlyMarkers("<marker id=\"m\" markerWidth=\"4\" markerHeight=\"4\"><path d=\"M0 0H4V4H0Z\"/></marker>",
               "<path d=\"M10 10L30 10\" fill=\"none\" stroke=\"#000\" stroke-width=\"0\" marker-start=\"url(#m)\"/>"),
      zero);
  EXPECT_EQ(Instances(zero).size(), (size_t) 0);
}

TEST(LowerMarker, TheReferencePointMovesTheMarkerAndItsKeywordsAreOfTheViewBox) {
  // refX and refY are in the content's coordinates: the point (2, 1) of the viewBox is put on the vertex, scaled by 2.
  Lowered l;
  LowerSvg(OnlyMarkers("<marker id=\"m\" markerWidth=\"20\" markerHeight=\"20\" markerUnits=\"userSpaceOnUse\" viewBox=\"0 0 10 10\" "
                       "refX=\"2\" refY=\"1\" orient=\"0\"><path d=\"M0 0H4V4H0Z\"/></marker>",
               "<path d=\"M10 10L30 10\" fill=\"none\" marker-start=\"url(#m)\"/>"),
      l);
  std::vector<GSHSCENE_Item> in = Instances(l);
  ASSERT_EQ(in.size(), (size_t) 1);
  EXPECT_EQ(in[0].map.t[0], 10.0 - 4.0);  // the vertex, less the reference point's place in the viewport (2 * 2)
  EXPECT_EQ(in[0].map.t[1], 10.0 - 2.0);
  Lowered right;  // `right` and `bottom` are the viewBox's far edges
  LowerSvg(OnlyMarkers("<marker id=\"m\" markerWidth=\"20\" markerHeight=\"20\" markerUnits=\"userSpaceOnUse\" viewBox=\"5 5 10 10\" "
                       "refX=\"right\" refY=\"bottom\" orient=\"0\"><path d=\"M0 0H4V4H0Z\"/></marker>",
               "<path d=\"M10 10L30 10\" fill=\"none\" marker-start=\"url(#m)\"/>"),
      right);
  std::vector<GSHSCENE_Item> rin = Instances(right);
  ASSERT_EQ(rin.size(), (size_t) 1);
  EXPECT_EQ(rin[0].map.t[0], 10.0 - 20.0);  // the viewBox's right edge is x = 15, which the viewport puts at 20
  EXPECT_EQ(rin[0].map.t[1], 10.0 - 20.0);
}

TEST(LowerMarker, PreserveAspectRatioMapsTheViewBoxToTheViewport) {
  const std::string body = "<path d=\"M0 0H4V4H0Z\"/>";
  Lowered none;
  LowerSvg(OnlyMarkers("<marker id=\"m\" markerWidth=\"20\" markerHeight=\"20\" markerUnits=\"userSpaceOnUse\" viewBox=\"0 0 10 5\" "
                       "preserveAspectRatio=\"none\" overflow=\"visible\" orient=\"0\">" + body + "</marker>",
               "<path d=\"M10 10L30 10\" fill=\"none\" marker-start=\"url(#m)\"/>"),
      none);
  std::vector<GSHSCENE_Item> n = Instances(none);
  ASSERT_EQ(n.size(), (size_t) 1);
  std::vector<GSHSCENE_Item> c = Picture(n[0]);
  ASSERT_EQ(c.size(), (size_t) 1);
  EXPECT_EQ(c[0].map.m[0][0], 2.0);  // the box's 10 by 5 stretched to 20 by 20
  EXPECT_EQ(c[0].map.m[1][1], 4.0);
  Lowered meet;
  LowerSvg(OnlyMarkers("<marker id=\"m\" markerWidth=\"20\" markerHeight=\"20\" markerUnits=\"userSpaceOnUse\" viewBox=\"0 0 10 5\" "
                       "overflow=\"visible\" orient=\"0\">" + body + "</marker>",
               "<path d=\"M10 10L30 10\" fill=\"none\" marker-start=\"url(#m)\"/>"),
      meet);
  std::vector<GSHSCENE_Item> m = Instances(meet);
  ASSERT_EQ(m.size(), (size_t) 1);
  std::vector<GSHSCENE_Item> mc = Picture(m[0]);
  ASSERT_EQ(mc.size(), (size_t) 1);
  EXPECT_EQ(mc[0].map.m[0][0], 2.0);  // meet: the smaller scale on both axes, centered
  EXPECT_EQ(mc[0].map.m[1][1], 2.0);
  EXPECT_EQ(mc[0].map.t[1], 5.0);
}

TEST(LowerMarker, TheContentIsClippedToTheViewportUnlessOverflowIsVisible) {
  Lowered clipped;
  LowerSvg(OnlyMarkers("<marker id=\"m\" markerWidth=\"6\" markerHeight=\"4\" markerUnits=\"userSpaceOnUse\" orient=\"0\">"
                       "<path d=\"M0 0H40V40H0Z\"/></marker>",
               kPath),
      clipped);
  std::vector<GSHSCENE_Item> in = Instances(clipped);
  ASSERT_EQ(in.size(), (size_t) 3);
  std::vector<GSHSCENE_Item> picture = Picture(in[0]);
  ASSERT_GE(picture.size(), (size_t) 3);
  EXPECT_EQ(picture[0].kind, GSHSCENE_ITEM_CLIP_PUSH);
  EXPECT_EQ(Describe(picture[0].resource), "M0,0 L6,0 L6,4 L0,4 Z");  // the marker's viewport, in its own coordinates
  EXPECT_EQ(picture[2].kind, GSHSCENE_ITEM_CLIP_POP);
  Lowered open;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\" overflow=\"visible\"", "<path d=\"M0 0H40V40H0Z\"/>"), kPath), open);
  std::vector<GSHSCENE_Item> o = Instances(open);
  ASSERT_EQ(o.size(), (size_t) 3);
  std::vector<GSHSCENE_Item> content = Picture(o[0]);
  ASSERT_EQ(content.size(), (size_t) 1);
  EXPECT_EQ(content[0].kind, GSHSCENE_ITEM_FILL);
}

TEST(LowerMarker, TheContentInheritsFromWhereTheMarkerIsDefinedNotFromTheShape) {
  Lowered l;
  LowerSvg(Svg("width=\"60\" height=\"60\"",
               "<g fill=\"#0000ff\"><defs>" + Marker("orient=\"0\" overflow=\"visible\"") +
                   "</defs></g><path d=\"M10 10L30 10\" fill=\"#ff0000\" stroke=\"none\" marker-start=\"url(#m)\"/>"),
      l);
  std::vector<GSHSCENE_Item> in = Instances(l);
  ASSERT_EQ(in.size(), (size_t) 1);
  std::vector<GSHSCENE_Item> content = Picture(in[0]);
  ASSERT_EQ(content.size(), (size_t) 1);
  EXPECT_EQ(content[0].paint.rgba[2], 1.0);  // blue
  EXPECT_EQ(content[0].paint.rgba[0], 0.0);
}

TEST(LowerMarker, ContextPaintIsTheReferencingElementsAndMakesAPicturePerPair) {
  const std::string marker = Marker("orient=\"0\" overflow=\"visible\"", "<path d=\"M0 0H4V4H0Z\" fill=\"context-fill\" stroke=\"context-stroke\"/>");
  Lowered l;
  LowerSvg(OnlyMarkers(marker,
               "<path d=\"M10 10L30 10\" fill=\"#ff0000\" stroke=\"#00ff00\" marker-start=\"url(#m)\"/>"
               "<path d=\"M10 40L30 40\" fill=\"#0000ff\" stroke=\"#00ff00\" marker-start=\"url(#m)\"/>"
               "<path d=\"M10 50L30 50\" fill=\"#ff0000\" stroke=\"#00ff00\" marker-start=\"url(#m)\"/>"),
      l);
  std::vector<GSHSCENE_Item> in = Instances(l);
  ASSERT_EQ(in.size(), (size_t) 3);
  EXPECT_EQ(l.Refusals(), (size_t) 0);
  EXPECT_NE(in[0].resource, in[1].resource);  // a different fill, a different picture
  EXPECT_EQ(in[0].resource, in[2].resource);  // the same pair, the same picture
  std::vector<GSHSCENE_Item> first = Picture(in[0]);
  ASSERT_GE(first.size(), (size_t) 2);
  EXPECT_EQ(first[0].kind, GSHSCENE_ITEM_FILL);
  EXPECT_EQ(first[0].paint.rgba[0], 1.0);
  EXPECT_EQ(first[1].kind, GSHSCENE_ITEM_STROKE);
  EXPECT_EQ(first[1].paint.rgba[1], 1.0);
}

TEST(LowerMarker, ContextPaintInAUseIsTheUsesPaint) {
  Lowered l;
  LowerSvg(Svg("width=\"60\" height=\"60\"",
               "<defs><path id=\"p\" d=\"M0 0H4V4H0Z\" fill=\"context-fill\" stroke=\"context-stroke\"/></defs>"
               "<use href=\"#p\" fill=\"#ff0000\" stroke=\"#00ff00\"/><use href=\"#p\" fill=\"#0000ff\" stroke=\"#00ff00\"/>"),
      l);
  EXPECT_EQ(l.Refusals(), (size_t) 0);
  std::vector<GSHSCENE_Item> in = Instances(l);
  ASSERT_EQ(in.size(), (size_t) 2);
  EXPECT_NE(in[0].resource, in[1].resource);
  std::vector<GSHSCENE_Item> first = Picture(in[0]);
  ASSERT_GE(first.size(), (size_t) 2);
  EXPECT_EQ(first[0].paint.rgba[0], 1.0);
  EXPECT_EQ(first[1].paint.rgba[1], 1.0);
}

TEST(LowerMarker, ContextPaintOutsideAMarkerIsNone) {
  Lowered l;
  LowerSvg(Svg("width=\"60\" height=\"60\"", "<path d=\"M10 10L30 10\" fill=\"context-fill\"/>"), l);
  EXPECT_EQ(l.Refusals(), (size_t) 0);
  EXPECT_EQ(l.Items(), (size_t) 0);
}

// A `use` that is itself outside any context has a context paint that names nothing, which is none (SVG 2, 13.5): what it gives to its
// referent is none too, and a `use` inside a context takes its own context paint from that one, so that the paints nest.
TEST(LowerMarker, AUseWhoseOwnPaintIsAContextPaintOutsideAContextIsNoneAndInsideOneItResolves) {
  Lowered l;
  LowerSvg(Svg("width=\"60\" height=\"60\"",
               "<defs><rect id=\"r\" width=\"10\" height=\"10\" fill=\"context-stroke\" stroke=\"context-fill\"/></defs>"
               "<use id=\"u2\" href=\"#r\" stroke=\"context-stroke\" fill=\"context-fill\"/>"
               "<use href=\"#u2\" stroke=\"green\" fill=\"blue\"/>"),
      l);
  EXPECT_EQ(l.Refusals(), (size_t) 0);
  // the first `use` is outside any context: its referent draws with no paint; the second takes the context of its own paints through it, so
  // the rect's fill (context-stroke) is green and its stroke (context-fill) is blue
  std::function<bool(const GSHSCENE_List *)> has_green = [&](const GSHSCENE_List * list) {
    for (size_t i = 0; i < gshscene_list_count(list); i++) {
      const GSHSCENE_Item * it = nullptr;
      if (gshscene_list_item(list, i, &it) != GSHSCENE_OK) {
        return false;
      }
      if (it->kind == GSHSCENE_ITEM_FILL && it->paint.rgba[1] > it->paint.rgba[0] && it->paint.rgba[1] > it->paint.rgba[2]) {
        return true;
      }
      if (it->kind == GSHSCENE_ITEM_INSTANCE && has_green(gshscene_resource_picture(it->resource))) {
        return true;
      }
    }
    return false;
  };
  const bool green = has_green(l.list);
  EXPECT_TRUE(green);
}

TEST(LowerMarker, AMissingMarkerAndAnElementThatIsNoMarkerDrawNoneAndTheSecondIsSaid) {
  Lowered missing;
  LowerSvg(OnlyMarkers("", "<path d=\"M10 10L30 10\" fill=\"none\" marker-start=\"url(#nothing)\"/>"), missing);
  EXPECT_EQ(Instances(missing).size(), (size_t) 0);
  EXPECT_EQ(missing.Refusals(), (size_t) 0);
  Lowered wrong;
  LowerSvg(OnlyMarkers("<g id=\"g\"/>", "<path d=\"M10 10L30 10\" fill=\"none\" marker-start=\"url(#g)\"/>"), wrong);
  EXPECT_EQ(Instances(wrong).size(), (size_t) 0);
  EXPECT_EQ(gvec_diagnostics_count_code(&wrong.by_list, GVEC_DIAG_REFERENCE_MISSING), (size_t) 1);
}

TEST(LowerMarker, AMarkerOfNoSizeDisablesItAndIsSaid) {
  Lowered l;
  LowerSvg(OnlyMarkers("<marker id=\"m\" markerWidth=\"0\" markerHeight=\"4\"><path d=\"M0 0H4V4H0Z\"/></marker>",
               "<path d=\"M10 10L30 10\" fill=\"none\" marker-start=\"url(#m)\"/>"),
      l);
  EXPECT_EQ(Instances(l).size(), (size_t) 0);
  EXPECT_EQ(gvec_diagnostics_count_code(&l.by_list, GVEC_DIAG_RENDERING_DISABLED), (size_t) 1);
  EXPECT_EQ(l.Refusals(), (size_t) 0);
}

TEST(LowerMarker, AMarkerThatIsInItsOwnContentIsCutNotLoopedOn) {
  Lowered l;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\"", "<path d=\"M0 0H4V4H0Z\" marker-start=\"url(#m)\"/>"),
               "<path d=\"M10 10L30 10\" fill=\"none\" marker-start=\"url(#m)\"/>"),
      l);
  EXPECT_EQ(Instances(l).size(), (size_t) 1);  // the outer one only
  Lowered two;  // through a second marker
  LowerSvg(OnlyMarkers(Marker("orient=\"0\"", "<path d=\"M0 0H4V4H0Z\" marker-start=\"url(#n)\"/>") +
                           Marker("orient=\"0\"", "<path d=\"M0 0H3V3H0Z\" marker-start=\"url(#m)\"/>", "n"),
               "<path d=\"M10 10L30 10\" fill=\"none\" marker-start=\"url(#m)\"/>"),
      two);
  EXPECT_LE(Instances(two).size(), (size_t) 2);
  // Through a `use` of a shape that has the marker: a cycle of two kinds of reference.
  Lowered through_use;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\"", "<use href=\"#p\"/>") +
                           "<path id=\"p\" d=\"M0 0L2 0\" fill=\"none\" marker-start=\"url(#m)\"/>",
               "<path d=\"M10 10L30 10\" fill=\"none\" marker-start=\"url(#m)\"/>"),
      through_use);
  // The document's graph cuts it and says so when it loads; nothing recurses.
  EXPECT_GE(gvec_diagnostics_count_code(&through_use.by_list, GVEC_DIAG_REFERENCE_CYCLE), (size_t) 1);
  EXPECT_LE(Instances(through_use).size(), (size_t) 1);
}

TEST(LowerMarker, AMarkerThatNamesItselfThroughAnotherIsCutByAWalkOfTheMarkersInDocumentOrder) {
  // resvg's painting/marker/recursive-5: marker1 and marker2 both draw path1, which names both. Walking marker1 first, path1 in marker1 loses
  // marker-start (marker1 is on the walk) and keeps marker-end, whose marker2 is walked from there and loses both of its own (both are on the
  // walk). So marker1 draws marker2, and marker2 draws nothing more, wherever it is drawn from.
  Lowered l;
  LowerSvg(Svg("viewBox=\"0 0 200 200\"",
               "<defs><marker id=\"m1\" markerWidth=\"6\" markerHeight=\"6\" orient=\"auto\" refX=\"1\" refY=\"3\"><use href=\"#p1\"/></marker>"
               "<marker id=\"m2\" markerWidth=\"6\" markerHeight=\"6\" orient=\"auto\" refX=\"5\" refY=\"3\"><use href=\"#p1\"/></marker>"
               "<path id=\"p1\" d=\"M1 1 5 3 1 5\" fill=\"none\" stroke=\"blue\" marker-start=\"url(#m1)\" marker-end=\"url(#m2)\"/></defs>"
               "<path d=\"M10 10L190 190\" fill=\"none\" stroke=\"green\" stroke-width=\"5\" marker-start=\"url(#m1)\" marker-end=\"url(#m2)\"/>"),
      l);
  // The strokes drawn, counted through every picture: path2's, marker1's path1, the marker2 inside marker1 (its path1 is bare), and marker2's own path1
  // (bare). Cut as one element at load, marker1's path1 would lose both markers and there would be three; drawn by a stack of the markers open, marker2's
  // own path1 would draw marker1 again and there would be more.
  std::function<size_t(const GSHSCENE_List *)> strokes = [&](const GSHSCENE_List * list) {
    size_t n = 0;
    for (size_t i = 0; list && i < gshscene_list_count(list); i++) {
      const GSHSCENE_Item * item = nullptr;
      EXPECT_EQ(gshscene_list_item(list, i, &item), GSHSCENE_OK);
      if (item && item->kind == GSHSCENE_ITEM_STROKE) {
        n++;
      }
      if (item && item->kind == GSHSCENE_ITEM_INSTANCE) {
        n += strokes(gshscene_resource_picture(item->resource));
      }
    }
    return n;
  };
  EXPECT_EQ(strokes(l.list), (size_t) 4);
}

TEST(LowerMarker, TheShapesTransformMovesItsMarkers) {
  Lowered l;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""), "<path d=\"M10 10L30 10\" fill=\"none\" transform=\"translate(5 7)\" marker-start=\"url(#m)\"/>"), l);
  std::vector<GSHSCENE_Item> in = Instances(l);
  ASSERT_EQ(in.size(), (size_t) 1);
  EXPECT_EQ(in[0].map.t[0], 15.0);
  EXPECT_EQ(in[0].map.t[1], 17.0);
}

TEST(LowerMarker, MarkersInMarkerContentAreDrawnWhenNothingCloses) {
  Lowered l;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\" overflow=\"visible\"", "<path d=\"M0 0L4 0\" fill=\"none\" marker-end=\"url(#n)\"/>") +
                           Marker("orient=\"0\"", "<path d=\"M0 0H1V1H0Z\"/>", "n"),
               "<path d=\"M10 10L30 10\" fill=\"none\" marker-start=\"url(#m)\"/>"),
      l);
  std::vector<GSHSCENE_Item> outer = Instances(l);
  ASSERT_EQ(outer.size(), (size_t) 1);
  std::vector<GSHSCENE_Item> content = Picture(outer[0]);
  size_t nested = 0;
  for (const GSHSCENE_Item & item : content) {
    nested += item.kind == GSHSCENE_ITEM_INSTANCE;
  }
  EXPECT_EQ(nested, (size_t) 1);
}

TEST(LowerMarker, MarkersNestedPastThePictureDepthAreRefusedWhereTheyAre) {
  GSHSCENE_Limits limits;
  gshscene_limits_default(&limits);
  limits.max_picture_depth = 1;
  Lowered l;
  l.scene_limits = &limits;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\" overflow=\"visible\"", "<path d=\"M0 0L4 0\" fill=\"none\" marker-end=\"url(#n)\"/>") +
                           Marker("orient=\"0\"", "<path d=\"M0 0H1V1H0Z\"/>", "n"),
               "<path d=\"M10 10L30 10\" fill=\"none\" marker-start=\"url(#m)\"/>"),
      l);
  EXPECT_NE(l.Refusal(GVEC_LOWER_LIMIT), nullptr);
  EXPECT_EQ(Instances(l).size(), (size_t) 0);  // the outer marker has no content left, so it draws nothing
}

TEST(LowerMarker, TheLimitRefusesTheWholeElementAndCountsTheDocument) {
  GVEC_Lower_Options options;
  std::memset(&options, 0, sizeof options);
  options.max_marker_instances = 2;
  Lowered l;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""),
               "<path d=\"M10 10L30 10L30 30\" fill=\"#ff0000\" stroke=\"#00ff00\" marker-start=\"url(#m)\" marker-mid=\"url(#m)\" "
               "marker-end=\"url(#m)\"/>"),
      l, 0, 0, &options);
  EXPECT_NE(l.Refusal(GVEC_LOWER_LIMIT), nullptr);
  EXPECT_EQ(l.Items(), (size_t) 0);  // not even its fill and stroke
  Lowered fits;
  options.max_marker_instances = 3;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""), kPath), fits, 0, 0, &options);
  EXPECT_EQ(Instances(fits).size(), (size_t) 3);
  Lowered twice;  // the count is the document's: a second shape past the bound is refused
  options.max_marker_instances = 4;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""), std::string(kPath) + kPath), twice, 0, 0, &options);
  EXPECT_EQ(Instances(twice).size(), (size_t) 3);
  EXPECT_NE(twice.Refusal(GVEC_LOWER_LIMIT), nullptr);
}

TEST(LowerMarker, PaintOrderPlacesTheMarkersAmongTheFillAndTheStroke) {
  const std::string shape =
      "<path d=\"M10 10L30 10L30 30\" fill=\"#ff0000\" stroke=\"#00ff00\" marker-start=\"url(#m)\" style=\"paint-order: ";
  Lowered normal;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""), shape + "normal\"/>"), normal);
  ASSERT_EQ(normal.Items(), (size_t) 3);
  EXPECT_EQ(normal.Item(0).kind, GSHSCENE_ITEM_FILL);
  EXPECT_EQ(normal.Item(1).kind, GSHSCENE_ITEM_STROKE);
  EXPECT_EQ(normal.Item(2).kind, GSHSCENE_ITEM_INSTANCE);
  Lowered first;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""), shape + "markers\"/>"), first);
  ASSERT_EQ(first.Items(), (size_t) 3);
  EXPECT_EQ(first.Item(0).kind, GSHSCENE_ITEM_INSTANCE);
  EXPECT_EQ(first.Item(1).kind, GSHSCENE_ITEM_FILL);
  Lowered middle;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""), shape + "stroke markers fill\"/>"), middle);
  ASSERT_EQ(middle.Items(), (size_t) 3);
  EXPECT_EQ(middle.Item(0).kind, GSHSCENE_ITEM_STROKE);
  EXPECT_EQ(middle.Item(1).kind, GSHSCENE_ITEM_INSTANCE);
  EXPECT_EQ(middle.Item(2).kind, GSHSCENE_ITEM_FILL);
}

TEST(LowerMarker, TheElementsOpacityIsOneGroupOverItsFillStrokeAndMarkers) {
  Lowered l;
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""),
               "<path d=\"M10 10L30 10\" fill=\"#ff0000\" stroke=\"#00ff00\" opacity=\".5\" marker-start=\"url(#m)\"/>"),
      l);
  ASSERT_EQ(l.Items(), (size_t) 5);
  EXPECT_EQ(l.Item(0).kind, GSHSCENE_ITEM_GROUP_PUSH);
  EXPECT_EQ(l.Item(3).kind, GSHSCENE_ITEM_INSTANCE);
  EXPECT_EQ(l.Item(4).kind, GSHSCENE_ITEM_GROUP_POP);
}

TEST(LowerMarker, ADegenerateAndAnArcPathAreHandledByTheirRules) {
  Lowered arc;  // an arc is one segment that ends one vertex, at its authoritative end
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""), "<path d=\"M10 10A5 5 0 0 1 20 10\" fill=\"none\" marker-start=\"url(#m)\" marker-end=\"url(#m)\"/>"), arc);
  EXPECT_EQ(arc.Refusals(), (size_t) 0);
  EXPECT_EQ(Instances(arc).size(), (size_t) 2);
  Lowered point;  // a path of one point has no marker position to speak of
  LowerSvg(OnlyMarkers(Marker("orient=\"0\""), "<path d=\"M10 10\" fill=\"none\" marker-start=\"url(#m)\"/>"), point);
  EXPECT_EQ(Instances(point).size(), (size_t) 0);
}

namespace {

const char * kRamp = "<linearGradient id=\"g\"><stop offset=\"0\" stop-color=\"red\"/><stop offset=\"1\" stop-color=\"blue\"/></linearGradient>";

/** The gradient of the first fill of the picture of the first instance of `l`. */
bool InstanceGradient(const Lowered & l, GSHSCENE_Gradient & g) {
  std::vector<GSHSCENE_Item> in = Instances(l);
  if (in.empty()) {
    return false;
  }
  std::vector<GSHSCENE_Item> content = Picture(in[0]);
  return !content.empty() && content[0].paint.kind == GSHSCENE_PAINT_GRADIENT && gshscene_resource_gradient(content[0].paint.resource, &g) == GSHSCENE_OK;
}

}  // namespace

TEST(LowerMarker, AGradientContextPaintIsPlacedInTheBoxOfTheShapeTheMarkerIsOn) {
  const std::string content = "<path d=\"M0 0H4V4H0Z\" fill=\"context-fill\"/>";
  const std::string host = "<path d=\"M10 10L30 10L30 30\" fill=\"url(#g)\" stroke=\"none\" marker-start=\"url(#m)\"/>";
  Lowered l;
  LowerSvg(OnlyMarkers(std::string(kRamp) + Marker("orient=\"0\" overflow=\"visible\"", content), host), l);
  EXPECT_EQ(l.Refusals(), (size_t) 0);
  GSHSCENE_Gradient g;
  ASSERT_TRUE(InstanceGradient(l, g));
  EXPECT_EQ(g.map.m[0][0], 20.0) << "the host's box is 20 by 20, and the marker's picture is not scaled";
  EXPECT_EQ(g.map.m[1][1], 20.0);
  EXPECT_EQ(g.map.t[0], 0.0) << "the box starts where the marker is placed, so in the picture it starts at the origin";
  EXPECT_EQ(g.map.t[1], 0.0);
  Lowered turned;  // the picture is turned a quarter, and the gradient with it
  LowerSvg(OnlyMarkers(std::string(kRamp) + Marker("orient=\"90\" overflow=\"visible\"", content), host), turned);
  GSHSCENE_Gradient t;
  ASSERT_TRUE(InstanceGradient(turned, t));
  EXPECT_NEAR(t.map.m[0][1], 20.0, 1e-9);
  EXPECT_NEAR(t.map.m[1][0], -20.0, 1e-9);
  EXPECT_NEAR(t.map.m[0][0], 0.0, 1e-9);
  Lowered inner;  // a shape in the marker with a transform of its own: the gradient is in the host's space, not the shape's
  LowerSvg(OnlyMarkers(std::string(kRamp) + Marker("orient=\"0\" overflow=\"visible\"", "<path d=\"M0 0H4V4H0Z\" transform=\"scale(2)\" fill=\"context-fill\"/>"), host), inner);
  GSHSCENE_Gradient in;
  ASSERT_TRUE(InstanceGradient(inner, in));
  EXPECT_EQ(in.map.m[0][0], 10.0) << "undoes the shape's own scale of 2";
  EXPECT_EQ(in.map.t[0], 0.0);
}

TEST(LowerMarker, AGradientHandedOnThroughAMarkerOrAUseStaysInTheBoxItWasGivenIn) {
  const std::string host = "<path d=\"M10 10L30 10L30 30\" fill=\"url(#g)\" stroke=\"none\" marker-start=\"url(#m)\"/>";
  const std::string inner = "<path d=\"M0 0H4V4H0Z\" fill=\"context-fill\"/>";
  const std::string bodies[] = {"<path d=\"M2 3H3\" fill=\"context-fill\" stroke=\"none\" marker-start=\"url(#n)\"/>",
      "<use href=\"#u\" x=\"2\" y=\"3\" fill=\"context-fill\"/>"};
  for (const std::string & body : bodies) {
    Lowered l;
    LowerSvg(OnlyMarkers(std::string(kRamp) + "<path id=\"u\" d=\"M0 0H4V4H0Z\" fill=\"context-fill\"/>" + Marker("orient=\"0\" overflow=\"visible\"", inner, "n") +
                             Marker("orient=\"0\" overflow=\"visible\"", body), host), l);
    EXPECT_EQ(l.Refusals(), (size_t) 0) << body;
    std::vector<GSHSCENE_Item> in = Instances(l);
    ASSERT_EQ(in.size(), (size_t) 1) << body;
    size_t found = 0;
    for (const GSHSCENE_Item & item : Picture(in[0])) {
      if (item.kind != in[0].kind) {
        continue;
      }
      std::vector<GSHSCENE_Item> content = Picture(item);
      GSHSCENE_Gradient g;
      ASSERT_EQ(content.size(), (size_t) 1) << body;
      ASSERT_EQ(content[0].paint.kind, GSHSCENE_PAINT_GRADIENT) << body;
      ASSERT_EQ(gshscene_resource_gradient(content[0].paint.resource, &g), GSHSCENE_OK);
      EXPECT_EQ(g.map.m[0][0], 20.0) << body;
      EXPECT_EQ(g.map.t[0], -2.0) << "the box of the outer host starts at the outer marker, 2 before the inner one: " << body;
      EXPECT_EQ(g.map.t[1], -3.0) << body;
      found++;
    }
    EXPECT_EQ(found, (size_t) 1) << body;
  }
}

TEST(LowerMarker, AGradientContextPaintInAUseIsPlacedInTheBoxOfWhatTheUseDraws) {
  Lowered one;
  LowerSvg(Svg("width=\"80\" height=\"80\"", std::string("<defs>") + kRamp + "<rect id=\"r\" width=\"10\" height=\"10\" fill=\"context-fill\"/></defs>"
                                                     "<use href=\"#r\" x=\"30\" fill=\"url(#g)\"/>"),
      one);
  EXPECT_EQ(one.Refusals(), (size_t) 0);
  GSHSCENE_Gradient g;
  ASSERT_TRUE(InstanceGradient(one, g));
  EXPECT_EQ(g.map.m[0][0], 10.0);
  EXPECT_EQ(g.map.t[0], 0.0) << "the box is at x 30 in the use's space, and so is the picture";
  Lowered group;  // a group is boxed as the union of what is in it
  LowerSvg(Svg("width=\"80\" height=\"80\"", std::string("<defs>") + kRamp +
                                                     "<g id=\"c\"><rect width=\"10\" height=\"10\" fill=\"context-fill\"/>"
                                                     "<rect x=\"20\" y=\"5\" width=\"10\" height=\"30\"/></g></defs><use href=\"#c\" fill=\"url(#g)\"/>"),
      group);
  ASSERT_TRUE(InstanceGradient(group, g));
  EXPECT_EQ(g.map.m[0][0], 30.0) << "from x 0 to 30";
  EXPECT_EQ(g.map.m[1][1], 35.0) << "from y 0 to 35";
}

TEST(LowerMarker, APatternContextPaintIsThePatternOfTheContextElementInItsBox) {
  Lowered l;
  LowerSvg(OnlyMarkers("<pattern id=\"p\" width=\"0.5\" height=\"0.5\"><rect width=\"5\" height=\"5\"/></pattern>" +
                           Marker("orient=\"0\"", "<path d=\"M0 0H4V4H0Z\" fill=\"context-fill\"/>"),
               "<path d=\"M10 10L30 10L30 30\" fill=\"url(#p)\" marker-start=\"url(#m)\"/>"),
      l);
  EXPECT_EQ(l.Refusals(), (size_t) 0);
  EXPECT_GE(l.Count(GSHSCENE_ITEM_INSTANCE), (size_t) 1);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
