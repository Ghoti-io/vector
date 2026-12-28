/**
 * @file
 *
 * The content of a foreignObject (design F1 to F5): the caller's callback draws it and the lowering places its picture at the element's
 * rectangle, clipped to it, under the element's composed map, in the list and in the edit alike.
 */

#include "../lower_helpers.h"

#include <cmath>
#include <set>
#include <string>

#include <ghoti.io/markup/xml.h>

using namespace gvec_test;

namespace {

/** A callback that records what it is asked and answers with a picture of one filled rectangle the size it drew. */
struct Callback {
  int calls = 0;
  GVEC_Foreign_Request last{};
  std::string name;                  ///< The local name of the markup node, or empty.
  double clamp_width = -1;           ///< >= 0: draw at this width instead.
  double clamp_x = NAN;              ///< Not NaN: draw at this x instead.
  bool no_picture = false;
  bool rich = false;                 ///< A picture of a group with an opacity, a clip, a fill and an instance of another picture.
  std::vector<double> map_x;         ///< The x translation of the map of each call.
  bool not_a_picture = false;        ///< Answer with a path, which is no picture.
  GVEC_Result fail = GVEC_OK;

  static GVEC_Result Run(void * user, const GVEC_Foreign_Request * q, GVEC_Foreign_Result * r) {
    Callback * self = static_cast<Callback *>(user);
    self->calls++;
    self->last = *q;
    self->map_x.push_back(q->map.t[0]);
    self->name = q->markup ? gmark_tree_element_local_name(q->markup) : "";
    if (self->fail != GVEC_OK) {
      return self->fail;
    }
    if (self->clamp_width >= 0) {
      r->width = self->clamp_width;
    }
    if (!std::isnan(self->clamp_x)) {
      r->x = self->clamp_x;
    }
    if (self->no_picture) {
      return GVEC_OK;
    }
    GSHGEOM_Path * path = nullptr;
    EXPECT_EQ(gshgeom_path_create(nullptr, nullptr, 2, &path), GSHGEOM_OK);
    gshgeom_path_move_to(path, GSHGEOM_Point{0, 0, 0});
    gshgeom_path_line_to(path, GSHGEOM_Point{r->width, 0, 0});
    gshgeom_path_line_to(path, GSHGEOM_Point{r->width, r->height, 0});
    gshgeom_path_line_to(path, GSHGEOM_Point{0, r->height, 0});
    gshgeom_path_close(path);
    const GSHSCENE_Resource * shape = nullptr;
    EXPECT_EQ(gshscene_store_intern_path(q->store, path, &shape), GSHSCENE_OK);
    gshgeom_path_destroy(path);
    if (self->not_a_picture) {
      r->picture = shape;
      return GVEC_OK;
    }
    GSHSCENE_List * list = nullptr;
    EXPECT_EQ(gshscene_list_create(nullptr, nullptr, q->store, &list), GSHSCENE_OK);
    GSHGEOM_Map identity;
    gshgeom_map_identity(2, &identity);
    GSHSCENE_Paint paint;
    std::memset(&paint, 0, sizeof paint);
    paint.kind = GSHSCENE_PAINT_SOLID;
    paint.rgba[0] = 1;
    paint.rgba[3] = 1;
    if (self->rich) {
      GSHSCENE_List * inner = nullptr;
      EXPECT_EQ(gshscene_list_create(nullptr, nullptr, q->store, &inner), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_fill(inner, shape, &identity, GSHGEOM_FILL_EVEN_ODD, &paint, 0, 0.0), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_close(inner), GSHSCENE_OK);
      const GSHSCENE_Resource * sub = nullptr;
      EXPECT_EQ(gshscene_store_intern_picture(q->store, inner, &sub), GSHSCENE_OK);
      gshscene_list_destroy(inner);
      GSHSCENE_Group group;
      std::memset(&group, 0, sizeof group);
      group.opacity = 0.25;
      EXPECT_EQ(gshscene_list_group_push(list, &group, 0, 0.0), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_clip_push(list, shape, &identity, GSHGEOM_FILL_NONZERO, 0, 0.0), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_fill(list, shape, &identity, GSHGEOM_FILL_NONZERO, &paint, 0, 0.0), GSHSCENE_OK);
      GSHGEOM_Map moved;
      gshgeom_map_translate(2, 3, 4, 0, &moved);
      EXPECT_EQ(gshscene_list_instance(list, sub, &moved, 0, 0.0), GSHSCENE_OK);
      gshscene_resource_release(sub);
      EXPECT_EQ(gshscene_list_clip_pop(list), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_group_pop(list), GSHSCENE_OK);
    }
    else {
      EXPECT_EQ(gshscene_list_fill(list, shape, &identity, GSHGEOM_FILL_NONZERO, &paint, 0, 0.0), GSHSCENE_OK);
    }
    gshscene_resource_release(shape);
    EXPECT_EQ(gshscene_list_close(list), GSHSCENE_OK);
    EXPECT_EQ(gshscene_store_intern_picture(q->store, list, &r->picture), GSHSCENE_OK);
    gshscene_list_destroy(list);
    return GVEC_OK;
  }
};

void LowerWith(Callback * cb, const std::string & svg, Lowered & l) {
  GVEC_Lower_Options options;
  std::memset(&options, 0, sizeof options);
  if (cb) {
    options.foreign = Callback::Run;
    options.foreign_user = cb;
  }
  LowerSvg(svg, l, 0, 0, &options);
}

std::string Fo(const std::string & attributes, const std::string & wrapper_open = "", const std::string & wrapper_close = "") {
  return Svg("width=\"200\" height=\"200\"",
      wrapper_open + "<foreignObject " + attributes + "><div xmlns=\"http://www.w3.org/1999/xhtml\">text</div></foreignObject>" + wrapper_close);
}

}  // namespace

TEST(LowerForeign, ThePictureIsAtTheRectangleAndClippedToIt) {
  Callback cb;
  Lowered l;
  LowerWith(&cb, Fo("x=\"10\" y=\"20\" width=\"60\" height=\"40\""), l);
  ASSERT_EQ(l.list_result, GVEC_OK);
  ASSERT_EQ(l.edit_result, GVEC_OK);
  EXPECT_EQ(cb.calls, 2) << "once for the list and once for the edit";
  ASSERT_EQ(l.Items(), (size_t) 3);
  EXPECT_EQ(l.Item(0).kind, GSHSCENE_ITEM_CLIP_PUSH);
  EXPECT_EQ(l.Item(1).kind, GSHSCENE_ITEM_INSTANCE);
  EXPECT_EQ(l.Item(2).kind, GSHSCENE_ITEM_CLIP_POP);
  GSHGEOM_Bounds b;
  ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(l.Item(0).resource), &b), GSHGEOM_OK);
  EXPECT_EQ(b.min.x, 10.0);
  EXPECT_EQ(b.min.y, 20.0);
  EXPECT_EQ(b.max.x, 70.0);
  EXPECT_EQ(b.max.y, 60.0);
  EXPECT_EQ(l.Item(1).map.t[0], 10.0);
  EXPECT_EQ(l.Item(1).map.t[1], 20.0);
  EXPECT_EQ(l.Refusals(), (size_t) 0);
}

TEST(LowerForeign, TheCallbackIsToldTheElementItsStyleItsMarkupItsGeometryAndItsMap) {
  Callback cb;
  Lowered l;
  LowerWith(&cb, Fo("x=\"10\" y=\"20\" width=\"60\" height=\"40\" transform=\"translate(5 7)\""), l);
  ASSERT_EQ(l.list_result, GVEC_OK);
  EXPECT_EQ(gvec_svg_element_kind(cb.last.element), GVEC_SVG_KIND_FOREIGN_OBJECT);
  EXPECT_NE(cb.last.style, nullptr);
  EXPECT_EQ(cb.last.x, 10.0);
  EXPECT_EQ(cb.last.y, 20.0);
  EXPECT_EQ(cb.last.width, 60.0);
  EXPECT_EQ(cb.last.height, 40.0);
  EXPECT_EQ(cb.last.map.t[0], 5.0) << "the element's own transform is in the map";
  EXPECT_EQ(cb.last.map.t[1], 7.0);
  EXPECT_EQ(cb.name, "foreignObject") << "a document with a foreignObject keeps its tree, and the node is the element's";
  EXPECT_NE(cb.last.store, nullptr);
}

TEST(LowerForeign, OverflowVisibleOrAutoDrawsWithNoClip) {
  for (const char * overflow : {"visible", "auto"}) {
    Callback cb;
    Lowered l;
    LowerWith(&cb, Fo(std::string("x=\"10\" y=\"20\" width=\"60\" height=\"40\" style=\"overflow:") + overflow + "\""), l);
    ASSERT_EQ(l.list_result, GVEC_OK) << overflow;
    ASSERT_EQ(l.Items(), (size_t) 1) << overflow;
    EXPECT_EQ(l.Item(0).kind, GSHSCENE_ITEM_INSTANCE);
  }
}

TEST(LowerForeign, AClampedRectangleIsDrawnAndMeasuredAsAnsweredAndReportedAsAWarning) {
  Callback cb;
  cb.clamp_width = 30;
  cb.clamp_x = 12;
  Lowered l;
  LowerWith(&cb, Fo("x=\"10\" y=\"20\" width=\"60\" height=\"40\""), l);
  ASSERT_EQ(l.list_result, GVEC_OK);
  GSHGEOM_Bounds b;
  ASSERT_EQ(gshgeom_path_bounds(gshscene_resource_path(l.Item(0).resource), &b), GSHGEOM_OK);
  EXPECT_EQ(b.min.x, 12.0);
  EXPECT_EQ(b.max.x, 42.0);
  EXPECT_EQ(l.Item(1).map.t[0], 12.0);
  const GVEC_Diagnostic * d = nullptr;
  for (size_t i = 0; i < l.by_list.count; i++) {
    if (l.by_list.items[i].code == GVEC_DIAG_FOREIGN_OBJECT_CLAMPED) {
      d = &l.by_list.items[i];
    }
  }
  ASSERT_NE(d, nullptr);
  EXPECT_EQ(d->severity, GVEC_DIAG_WARNING);
  EXPECT_EQ(d->detail, (uint32_t) (GVEC_FOREIGN_CLAMP_X | GVEC_FOREIGN_CLAMP_WIDTH));
  EXPECT_EQ(l.Refusals(), (size_t) 0) << "a clamp is a warning, not a refusal";
}

TEST(LowerForeign, AClipOnTheElementItselfInTheUnitsOfItsBoxMeasuresItsRectangle) {
  Callback cb;
  Lowered l;
  LowerWith(&cb,
      Svg("width=\"200\" height=\"200\"",
          "<clipPath id=\"c\" clipPathUnits=\"objectBoundingBox\"><rect width=\"0.5\" height=\"1\"/></clipPath>"
          "<foreignObject x=\"10\" y=\"20\" width=\"60\" height=\"40\" clip-path=\"url(#c)\"><div xmlns=\"http://www.w3.org/1999/xhtml\"/></foreignObject>"),
      l);
  ASSERT_EQ(l.list_result, GVEC_OK);
  ASSERT_EQ(l.Refusals(), (size_t) 0) << "the box of a foreignObject is its rectangle";
  EXPECT_EQ(l.Item(0).kind, GSHSCENE_ITEM_CLIP_PUSH);
  EXPECT_EQ(l.Item(0).map.m[0][0], 60.0);
  EXPECT_EQ(l.Item(0).map.m[1][1], 40.0);
}

TEST(LowerForeign, AClipInTheUnitsOfTheBoxMeasuresTheRectangleTheLayoutUsed) {
  Callback cb;
  cb.clamp_width = 30;
  Lowered l;
  LowerWith(&cb,
      Svg("width=\"200\" height=\"200\"",
          "<clipPath id=\"c\" clipPathUnits=\"objectBoundingBox\"><rect width=\"0.5\" height=\"1\"/></clipPath>"
          "<g clip-path=\"url(#c)\"><foreignObject x=\"10\" y=\"20\" width=\"60\" height=\"40\"><div xmlns=\"http://www.w3.org/1999/xhtml\"/></foreignObject></g>"),
      l);
  ASSERT_EQ(l.list_result, GVEC_OK);
  ASSERT_EQ(l.Refusals(), (size_t) 0) << "the box of a group that holds a foreignObject is known";
  EXPECT_EQ(l.Item(0).kind, GSHSCENE_ITEM_CLIP_PUSH);
  /* The clip is the left half of the box [10,20,30,40]: its map carries the box's origin and size. */
  EXPECT_EQ(l.Item(0).map.t[0], 10.0);
  EXPECT_EQ(l.Item(0).map.m[0][0], 30.0);
  EXPECT_EQ(l.Item(0).map.m[1][1], 40.0);
  EXPECT_EQ(cb.calls, 2) << "asked once for each lowering, the box and the drawing sharing the answer";
}

TEST(LowerForeign, ASizeOfZeroOrANegativeOneDrawsNothingAndIsNotAsked) {
  for (const char * size : {"width=\"0\" height=\"40\"", "width=\"60\" height=\"0\"", "width=\"-5\" height=\"40\"", "height=\"40\""}) {
    Callback cb;
    Lowered l;
    LowerWith(&cb, Fo(std::string("x=\"10\" ") + size), l);
    ASSERT_EQ(l.list_result, GVEC_OK) << size;
    EXPECT_EQ(cb.calls, 0) << size;
    EXPECT_EQ(l.Items(), (size_t) 0) << size;
    EXPECT_EQ(l.Refusals(), (size_t) 0) << size;
  }
}

// Filter Effects 1: a filter whose primitives need no source draws for an element that is rendered and paints nothing, as a hidden one is.
TEST(LowerForeign, AHiddenOneWithNothingToDrawStillHasTheResultOfItsFilter) {
  for (const char * size : {"width=\"0\" height=\"0\"", "width=\"60\" height=\"40\""}) {
    Callback cb;
    cb.no_picture = true;
    Lowered l;
    LowerWith(&cb, Fo(std::string("style=\"visibility: hidden\" filter=\"url(#f)\" ") + size,
        "<filter id=\"f\" x=\"0\" y=\"0\" width=\"100\" height=\"100\" filterUnits=\"userSpaceOnUse\"><feFlood flood-color=\"green\"/></filter>"), l);
    ASSERT_EQ(l.list_result, GVEC_OK) << size;
    EXPECT_EQ(l.Count(GSHSCENE_ITEM_GROUP_PUSH), (size_t) 1) << size;
    EXPECT_EQ(l.Refusals(), (size_t) 0) << size;
  }
}

TEST(LowerForeign, WithNoCallbackTheElementIsRefusedAsItWas) {
  Lowered l;
  LowerWith(nullptr, Fo("x=\"10\" y=\"20\" width=\"60\" height=\"40\""), l);
  ASSERT_EQ(l.list_result, GVEC_OK);
  EXPECT_NE(l.Refusal(GVEC_LOWER_FOREIGN_OBJECT), nullptr);
  EXPECT_EQ(l.Items(), (size_t) 0);
}

TEST(LowerForeign, AnEmptyContentDrawsNothingAndIsNotARefusal) {
  Callback cb;
  cb.no_picture = true;
  Lowered l;
  LowerWith(&cb, Fo("x=\"10\" y=\"20\" width=\"60\" height=\"40\""), l);
  ASSERT_EQ(l.list_result, GVEC_OK);
  EXPECT_EQ(l.Items(), (size_t) 0);
  EXPECT_EQ(l.Refusals(), (size_t) 0);
}

TEST(LowerForeign, AnAnswerThatIsNotAPictureIsRefusedAndTheCallbacksErrorEndsTheLowering) {
  Callback bad;
  bad.not_a_picture = true;
  Lowered l;
  LowerWith(&bad, Fo("x=\"10\" y=\"20\" width=\"60\" height=\"40\""), l);
  ASSERT_EQ(l.list_result, GVEC_OK);
  EXPECT_NE(l.Refusal(GVEC_LOWER_FOREIGN_OBJECT), nullptr);
  Callback failing;
  failing.fail = GVEC_ERR_LIMIT;
  Loaded loaded;
  LoadSvg(Fo("x=\"10\" y=\"20\" width=\"60\" height=\"40\""), loaded);
  ASSERT_EQ(loaded.result, GVEC_OK);
  GSHSCENE_Scene * scene = nullptr;
  ASSERT_EQ(gshscene_scene_create(nullptr, nullptr, nullptr, &scene), GSHSCENE_OK);
  GSHSCENE_List * list = nullptr;
  ASSERT_EQ(gshscene_list_create(nullptr, nullptr, gshscene_scene_store(scene), &list), GSHSCENE_OK);
  GVEC_Lower_Options options;
  std::memset(&options, 0, sizeof options);
  options.store = gshscene_scene_store(scene);
  options.foreign = Callback::Run;
  options.foreign_user = &failing;
  EXPECT_EQ(gvec_doc_lower_list(loaded.doc, &options, list, nullptr), GVEC_ERR_LIMIT);
  gshscene_list_destroy(list);
  gshscene_scene_destroy(scene);
}

TEST(LowerForeign, ABackdropFilterFiltersWhatIsBehindTheBoxAndTheContentGoesOverIt) {
  for (bool empty : {false, true}) {
    Callback cb;
    cb.no_picture = empty;
    Lowered l;
    LowerWith(&cb, Fo("x=\"10\" y=\"20\" width=\"60\" height=\"40\" style=\"backdrop-filter: invert(1)\""), l);
    ASSERT_EQ(l.list_result, GVEC_OK);
    ASSERT_EQ(l.edit_result, GVEC_OK);
    ASSERT_EQ(l.Items(), (size_t) (empty ? 4 : 5)) << empty;
    EXPECT_EQ(l.Item(0).kind, GSHSCENE_ITEM_CLIP_PUSH);
    ASSERT_EQ(l.Item(1).kind, GSHSCENE_ITEM_GROUP_PUSH);
    EXPECT_EQ(l.Item(1).group.filter_mode, (uint32_t) GSHSCENE_FILTER_MODE_BACKDROP);
    EXPECT_NE(l.Item(1).group.filter, nullptr);
    EXPECT_EQ(l.Refusals(), (size_t) 0);
  }
}

TEST(LowerForeign, ABackdropBlurOnAForeignObjectIsRefusedByNameAndTheContentIsDrawn) {
  Callback cb;
  Lowered l;
  LowerWith(&cb, Fo("x=\"10\" y=\"20\" width=\"60\" height=\"40\" style=\"backdrop-filter: blur(2px)\""), l);
  ASSERT_EQ(l.list_result, GVEC_OK);
  EXPECT_EQ(l.Items(), (size_t) 3);
  EXPECT_NE(l.Refusal(GVEC_LOWER_FILTER), nullptr);
}

TEST(LowerForeign, AnOpacityOnTheElementIsAGroupAroundIt) {
  Callback cb;
  Lowered l;
  LowerWith(&cb, Fo("x=\"10\" y=\"20\" width=\"60\" height=\"40\" opacity=\"0.5\""), l);
  ASSERT_EQ(l.list_result, GVEC_OK);
  ASSERT_EQ(l.Items(), (size_t) 5);
  EXPECT_EQ(l.Item(0).kind, GSHSCENE_ITEM_GROUP_PUSH);
  EXPECT_EQ(l.Item(0).group.opacity, 0.5);
  EXPECT_EQ(l.Item(1).kind, GSHSCENE_ITEM_CLIP_PUSH);
}

TEST(LowerForeign, ARichPictureIsTheSameInTheEditAsInTheList) {
  /* LowerBoth holds the list the edit emits equal to the list recorded directly: the picture's group, clip, fill and nested instance are nodes. */
  Callback cb;
  cb.rich = true;
  Lowered l;
  LowerWith(&cb, Fo("x=\"10\" y=\"20\" width=\"60\" height=\"40\""), l);
  ASSERT_EQ(l.list_result, GVEC_OK);
  ASSERT_EQ(l.edit_result, GVEC_OK);
  EXPECT_EQ(l.Refusals(), (size_t) 0);
  const GSHSCENE_List * picture = gshscene_resource_picture(l.Item(1).resource);
  ASSERT_NE(picture, nullptr);
  EXPECT_EQ(gshscene_list_count(picture), (size_t) 6) << "group push, clip push, fill, instance and the two pops";
}

namespace {

/** Lower `svg` into `scene` as an edit on its current version, with the callback, and publish. */
const GSHSCENE_Version * LowerInto(GSHSCENE_Scene * scene, const std::string & svg, Callback * cb) {
  Loaded loaded;
  LoadSvg(svg, loaded);
  EXPECT_EQ(loaded.result, GVEC_OK);
  GSHSCENE_Edit * edit = nullptr;
  EXPECT_EQ(gshscene_scene_open_edit(scene, nullptr, &edit), GSHSCENE_OK);
  GVEC_Lower_Options options;
  std::memset(&options, 0, sizeof options);
  options.foreign = Callback::Run;
  options.foreign_user = cb;
  EXPECT_EQ(gvec_doc_lower_edit(loaded.doc, &options, edit, nullptr), GVEC_OK);
  const GSHSCENE_Version * version = nullptr;
  EXPECT_EQ(gshscene_scene_publish(scene, edit, nullptr, &version), GSHSCENE_OK);
  gshscene_edit_destroy(edit);
  return version;
}

}  // namespace

TEST(LowerForeign, AShorterPictureInTheSameSceneLeavesNoneOfTheNodesOfTheLongerOne) {
  const std::string svg = Fo("x=\"10\" y=\"20\" width=\"60\" height=\"40\"");
  GSHSCENE_Scene * scene = nullptr;
  ASSERT_EQ(gshscene_scene_create(nullptr, nullptr, nullptr, &scene), GSHSCENE_OK);
  Callback rich;
  rich.rich = true;
  const GSHSCENE_Version * first = LowerInto(scene, svg, &rich);
  Callback plain;
  const GSHSCENE_Version * second = LowerInto(scene, svg, &plain);
  GSHSCENE_Scene * fresh_scene = nullptr;
  ASSERT_EQ(gshscene_scene_create(nullptr, nullptr, nullptr, &fresh_scene), GSHSCENE_OK);
  const GSHSCENE_Version * fresh = LowerInto(fresh_scene, svg, &plain);
  EXPECT_GT(gshscene_version_node_count(first), gshscene_version_node_count(fresh)) << gshscene_version_node_count(first);
  EXPECT_EQ(gshscene_version_node_count(second), gshscene_version_node_count(fresh)) << "the nodes the longer picture made are removed";
  gshscene_version_release(first);
  gshscene_version_release(second);
  gshscene_version_release(fresh);
  gshscene_scene_destroy(scene);
  gshscene_scene_destroy(fresh_scene);
}

TEST(LowerForeign, AForeignObjectUnderATransformIsAskedUnderTheMapItIsDrawnWithEvenByTheMeasureOfItsAncestor) {
  Callback cb;
  Lowered l;
  LowerWith(&cb,
      Svg("width=\"200\" height=\"200\"",
          "<clipPath id=\"c\" clipPathUnits=\"objectBoundingBox\"><rect width=\"1\" height=\"1\"/></clipPath>"
          "<g transform=\"translate(100 0)\" clip-path=\"url(#c)\"><foreignObject x=\"10\" y=\"20\" width=\"60\" height=\"40\"><div xmlns=\"http://www.w3.org/1999/xhtml\"/></foreignObject></g>"),
      l);
  ASSERT_EQ(l.list_result, GVEC_OK);
  ASSERT_FALSE(cb.map_x.empty());
  for (double x : cb.map_x) {
    EXPECT_EQ(x, 100.0);
  }
  EXPECT_EQ(cb.calls, 2);
}

TEST(LowerForeign, ADocumentLoadedFromACallersTreeHandsOverTheCallersNode) {
  const char * page = "<page xmlns=\"http://www.w3.org/1999/xhtml\"><svg xmlns=\"http://www.w3.org/2000/svg\" width=\"100\" height=\"100\">"
                      "<foreignObject x=\"1\" y=\"2\" width=\"30\" height=\"20\"><p>hi</p></foreignObject></svg></page>";
  GMARK_XML_Parse_Options po = gmark_xml_parse_options_default();
  GMARK_XML_Error error;
  std::memset(&error, 0, sizeof error);
  GMARK_Tree_Document * tree = nullptr;
  ASSERT_EQ(gmark_xml_parse(page, std::strlen(page), &po, &tree, &error), GMARK_XML_OK);
  GMARK_Tree_Node * root = gmark_tree_document_element(tree);
  GMARK_Tree_Node * svg = gmark_tree_node_first_child(root);
  while (svg && gmark_tree_node_kind(svg) != GMARK_TREE_KIND_ELEMENT) {
    svg = gmark_tree_node_next_sibling(svg);
  }
  ASSERT_NE(svg, nullptr);
  GMARK_Tree_Node * fo = gmark_tree_node_first_child(svg);
  while (fo && gmark_tree_node_kind(fo) != GMARK_TREE_KIND_ELEMENT) {
    fo = gmark_tree_node_next_sibling(fo);
  }
  ASSERT_NE(fo, nullptr);

  Loaded loaded;
  loaded.result = gvec_doc_load_tree(svg, nullptr, &loaded.diagnostics, &loaded.doc);
  ASSERT_EQ(loaded.result, GVEC_OK);
  Callback cb;
  Lowered l;
  std::swap(l.loaded.doc, loaded.doc);  // The lowering helper owns the document it lowers.
  l.loaded.result = GVEC_OK;
  GVEC_Lower_Options options;
  std::memset(&options, 0, sizeof options);
  options.foreign = Callback::Run;
  options.foreign_user = &cb;
  LowerBoth(l.loaded, l, &options);
  ASSERT_EQ(l.list_result, GVEC_OK);
  EXPECT_EQ(cb.last.markup, fo) << "the node is the caller's own, not a copy";
  EXPECT_EQ(cb.last.width, 30.0);
  gvec_doc_free(l.loaded.doc);
  l.loaded.doc = nullptr;
  gmark_tree_document_free(tree);
}

TEST(LowerForeign, ATreeThatIsNotSvgIsRefused) {
  const char * page = "<page xmlns=\"http://www.w3.org/1999/xhtml\"><p/></page>";
  GMARK_XML_Parse_Options po = gmark_xml_parse_options_default();
  GMARK_XML_Error error;
  std::memset(&error, 0, sizeof error);
  GMARK_Tree_Document * tree = nullptr;
  ASSERT_EQ(gmark_xml_parse(page, std::strlen(page), &po, &tree, &error), GMARK_XML_OK);
  GVEC_Doc * doc = nullptr;
  GVEC_Diagnostics d;
  gvec_diagnostics_init(&d, nullptr);
  EXPECT_EQ(gvec_doc_load_tree(gmark_tree_document_element(tree), nullptr, &d, &doc), GVEC_ERR_FORMAT);
  EXPECT_EQ(doc, nullptr);
  EXPECT_EQ(gvec_doc_load_tree(nullptr, nullptr, &d, &doc), GVEC_ERR_INVALID);
  gvec_diagnostics_destroy(&d);
  gmark_tree_document_free(tree);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

namespace {

struct HostStyle {
  const GMARK_Tree_Node * fo;
  int calls;
  static const char * Run(void * user, const GMARK_Tree_Node * element, GVEC_Pseudo /* pseudo */, const GMARK_Tree_Node * const *, size_t, size_t * length) {
    HostStyle * h = static_cast<HostStyle *>(user);
    h->calls++;
    if (element != h->fo) {
      return nullptr;
    }
    static const char text[] = "display: none !important";
    *length = sizeof text - 1;
    return text;
  }
};

} // namespace

TEST(LowerForeign, AnAnimationIsAboveTheHostsDeclarationsButTheImportantOnes) {
  // CSS Cascade 5, 6.1: animations are above the normal author declarations and below the important ones.
  const char * page = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"100\" height=\"100\">"
                      "<rect width=\"9\" height=\"9\" style=\"fill: var(--of-the-page)\"><set attributeName=\"fill\" to=\"#00f\"/></rect></svg>";
  GMARK_XML_Parse_Options po = gmark_xml_parse_options_default();
  GMARK_Tree_Document * tree = nullptr;
  GMARK_XML_Error error;
  ASSERT_EQ(gmark_xml_parse(page, std::strlen(page), &po, &tree, &error), GMARK_XML_OK);
  GMARK_Tree_Node * svg = gmark_tree_document_element(tree);
  for (int at = 0; at < 3; at++) {
    static const char * const declared[] = {"fill: #0f0", "fill: #0f0 !important", "fill: #0f0"};
    struct Host {
      static const char * Run(void * user, const GMARK_Tree_Node * element, GVEC_Pseudo /* pseudo */, const GMARK_Tree_Node * const *, size_t, size_t * length) {
        const char * text = static_cast<const char *>(user);
        *length = std::strlen(text);
        return std::strcmp(gmark_tree_element_local_name(element), "rect") == 0 ? text : nullptr;
      }
    };
    GVEC_Load_Options load;
    std::memset(&load, 0, sizeof load);
    load.host_style = Host::Run;
    load.host_user = const_cast<char *>(declared[at]);
    Lowered l;
    l.loaded.result = gvec_doc_load_tree(svg, &load, &l.loaded.diagnostics, &l.loaded.doc);
    ASSERT_EQ(l.loaded.result, GVEC_OK);
    GVEC_Lower_Options options;
    std::memset(&options, 0, sizeof options);
    options.flags = at < 2 ? GVEC_LOWER_ANIMATED : 0;
    LowerBoth(l.loaded, l, &options);
    ASSERT_EQ(l.Items(), (size_t) 1);
    const auto * c = l.Item(0).paint.rgba;
    EXPECT_EQ(c[2] > 0.5, at == 0) << at;
    EXPECT_EQ(c[1] > 0.5, at != 0) << at << ": the host's declaration, over the style attribute too";
  }
  gmark_tree_document_free(tree);
}

TEST(LowerForeign, TheHostDocumentsDeclarationsAreAboveTheSubtreesOwnSheets) {
  const char * page = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"100\" height=\"100\"><style>foreignObject { display: inline !important }</style>"
                      "<foreignObject x=\"1\" y=\"2\" width=\"30\" height=\"20\"/></svg>";
  GMARK_XML_Parse_Options po = gmark_xml_parse_options_default();
  GMARK_XML_Error error;
  std::memset(&error, 0, sizeof error);
  GMARK_Tree_Document * tree = nullptr;
  ASSERT_EQ(gmark_xml_parse(page, std::strlen(page), &po, &tree, &error), GMARK_XML_OK);
  GMARK_Tree_Node * svg = gmark_tree_document_element(tree);
  HostStyle host = {nullptr, 0};
  for (GMARK_Tree_Node * n = gmark_tree_node_first_child(svg); n; n = gmark_tree_node_next_sibling(n)) {
    if (gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT && std::strcmp(gmark_tree_element_local_name(n), "foreignObject") == 0) {
      host.fo = n;
    }
  }
  ASSERT_NE(host.fo, nullptr);
  for (int styled = 0; styled < 2; styled++) {
    GVEC_Load_Options load;
    std::memset(&load, 0, sizeof load);
    if (styled) {
      load.host_style = HostStyle::Run;
      load.host_user = &host;
    }
    Loaded loaded;
    loaded.result = gvec_doc_load_tree(svg, &load, &loaded.diagnostics, &loaded.doc);
    ASSERT_EQ(loaded.result, GVEC_OK);
    Callback cb;
    Lowered l;
    std::swap(l.loaded.doc, loaded.doc);
    l.loaded.result = GVEC_OK;
    GVEC_Lower_Options options;
    std::memset(&options, 0, sizeof options);
    options.foreign = Callback::Run;
    options.foreign_user = &cb;
    LowerBoth(l.loaded, l, &options);
    ASSERT_EQ(l.list_result, GVEC_OK);
    EXPECT_EQ(cb.calls == 0, styled == 1) << "the host's display: none removes the element";
    gvec_doc_free(l.loaded.doc);
    l.loaded.doc = nullptr;
  }
  EXPECT_GT(host.calls, 0);
  gmark_tree_document_free(tree);
}

// An element in the clone a `use` makes inherits from the `use`, so the host is told what it inherits from there.
TEST(LowerForeign, TheHostIsToldWhatAClonedElementInheritsFrom) {
  const char * page = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"100\" height=\"100\"><defs>"
                      "<g id=\"t\"><rect id=\"r\" width=\"9\" height=\"9\"/></g><use id=\"inner\" href=\"#t\"/></defs>"
                      "<use id=\"outer\" href=\"#inner\"/></svg>";
  GMARK_XML_Parse_Options po = gmark_xml_parse_options_default();
  GMARK_XML_Error error;
  std::memset(&error, 0, sizeof error);
  GMARK_Tree_Document * tree = nullptr;
  ASSERT_EQ(gmark_xml_parse(page, std::strlen(page), &po, &tree, &error), GMARK_XML_OK);
  struct Host {
    static const char * Run(void * user, const GMARK_Tree_Node * element, GVEC_Pseudo /* pseudo */, const GMARK_Tree_Node * const * clone_parents,
        size_t clone_parent_count, size_t * /* length */) {
      auto name = [](const GMARK_Tree_Node * n) {
        GMARK_Tree_Attribute id;
        return gmark_tree_element_get_attribute(n, nullptr, "id", &id) ? std::string(id.value, id.value_length)
                                                                       : std::string(gmark_tree_element_local_name(n));
      };
      std::string said = name(element);
      for (size_t i = 0; i < clone_parent_count; i++) {
        said += " " + name(clone_parents[i]);
      }
      static_cast<std::set<std::string> *>(user)->insert(said);
      return nullptr;
    }
  };
  std::set<std::string> asked;
  GVEC_Load_Options load;
  std::memset(&load, 0, sizeof load);
  load.host_style = Host::Run;
  load.host_user = &asked;
  Lowered l;
  l.loaded.result = gvec_doc_load_tree(gmark_tree_document_element(tree), &load, &l.loaded.diagnostics, &l.loaded.doc);
  ASSERT_EQ(l.loaded.result, GVEC_OK);
  LowerBoth(l.loaded, l);
  ASSERT_EQ(l.Items(), (size_t) 1);
  EXPECT_TRUE(asked.count("outer"));
  EXPECT_TRUE(asked.count("inner outer"));
  EXPECT_TRUE(asked.count("t inner outer"));
  EXPECT_TRUE(asked.count("r t inner outer"));
  gmark_tree_document_free(tree);
}

// In an `svg` inline in a page the root-relative units are of the page's root element (CSS Values 4), in properties and in attributes alike.
TEST(LowerForeign, TheRootRelativeUnitsAreOfTheHostsRootElement) {
  const char * units = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"200\" height=\"100\" font-size=\"20\">"
                       "<line x1=\"0\" y1=\"0\" x2=\"5rem\" y2=\"1rlh\" stroke=\"black\"/>"
                       "<rect x=\"0\" y=\"0\" style=\"width: 3rem; height: 2rlh\"/></svg>";
  const char * pixels = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"200\" height=\"100\" font-size=\"20\">"
                        "<line x1=\"0\" y1=\"0\" x2=\"50\" y2=\"30\" stroke=\"black\"/>"
                        "<rect x=\"0\" y=\"0\" style=\"width: 30px; height: 60px\"/></svg>";
  uint64_t hashes[2] = {0, 0};
  for (int at = 0; at < 2; at++) {
    const char * page = at ? pixels : units;
    GMARK_XML_Parse_Options po = gmark_xml_parse_options_default();
    GMARK_Tree_Document * tree = nullptr;
    GMARK_XML_Error error;
    ASSERT_EQ(gmark_xml_parse(page, std::strlen(page), &po, &tree, &error), GMARK_XML_OK);
    GVEC_Load_Options load;
    std::memset(&load, 0, sizeof load);
    load.host_root_style = at ? nullptr : "font-size: 10px; line-height: 3";
    Lowered l;
    l.loaded.result = gvec_doc_load_tree(gmark_tree_document_element(tree), &load, &l.loaded.diagnostics, &l.loaded.doc);
    ASSERT_EQ(l.loaded.result, GVEC_OK);
    LowerBoth(l.loaded, l);
    EXPECT_EQ(l.Refusals(), (size_t) 0);
    ASSERT_NE(l.list, nullptr);
    ASSERT_EQ(l.Items(), (size_t) 2);
    hashes[at] = gshscene_list_hash(l.list);
    gmark_tree_document_free(tree);
  }
  EXPECT_EQ(hashes[0], hashes[1]);
}

// An element with an `offset-path` is put on it (Motion Path 1): the anchor at the offset position, turned about it, between `scale` and
// `transform`. Each drawing is the one a `transform` draws.
TEST(LowerForeign, AnElementOnAnOffsetPathIsDrawnThere) {
  static const char * const cases[][2] = {
      {"offset-path: path('M100,100h100'); offset-distance: 30px", "transform: translate(130px, 100px)"},
      {"offset-path: path('M100,100v100'); offset-distance: 30px", "transform: translate(100px, 130px) rotate(90deg)"},
      {"offset-path: path('M100,100v100'); offset-rotate: 0deg; offset-anchor: 50px 60px", "transform: translate(50px, 40px)"},
      {"offset-path: path('M10,10h20v20h-20z'); offset-distance: 90px; offset-rotate: 0deg", "transform: translate(20px, 10px)"},
      {"offset-path: ray(90deg); offset-distance: 40px; offset-rotate: 0deg", "transform: translate(240px, 150px)"},
      {"offset-path: ray(180deg closest-side at 100px 100px); offset-distance: 100%", "transform: translate(100px, 200px) rotate(90deg)"},
      {"offset-path: ray(90deg); offset-position: 20px 30px; offset-distance: 40px; offset-rotate: 0deg", "transform: translate(60px, 30px)"},
      {"offset-path: circle(50px at 100px 100px); offset-rotate: 0deg", "transform: translate(150px, 100px)"},
      {"offset-path: circle(50px) content-box; offset-position: 100px 100px; offset-rotate: 0deg", "transform: translate(150px, 100px)"},
      {"offset-path: inset(10px 20px); offset-rotate: 0deg", "transform: translate(20px, 10px)"},
      {"offset-path: url(#r); offset-distance: 100px; offset-rotate: 0deg", "transform: translate(110px, 50px)"},
      {"offset-path: url(#none); offset-rotate: 0deg", "transform: none"},
      {"offset-path: path('M100,100h100'); offset-rotate: 0deg; translate: 5px; scale: 2; transform: translate(3px, 4px)",
          "transform: translate(5px) scale(2) translate(100px, 100px) translate(3px, 4px)"},
  };
  for (const auto & one : cases) {
    uint64_t hashes[2] = {0, 0};
    for (int at = 0; at < 2; at++) {
      const std::string page = std::string("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"400\" height=\"300\">"
                                           "<defs><rect id=\"r\" x=\"30\" y=\"30\" width=\"80\" height=\"80\"/></defs>"
                                           "<rect x=\"50\" y=\"60\" width=\"20\" height=\"10\" style=\"") +
          one[at] + "\"/></svg>";
      GMARK_XML_Parse_Options po = gmark_xml_parse_options_default();
      GMARK_Tree_Document * tree = nullptr;
      GMARK_XML_Error error;
      ASSERT_EQ(gmark_xml_parse(page.data(), page.size(), &po, &tree, &error), GMARK_XML_OK);
      GVEC_Load_Options load;
      std::memset(&load, 0, sizeof load);
      Lowered l;
      l.loaded.result = gvec_doc_load_tree(gmark_tree_document_element(tree), &load, &l.loaded.diagnostics, &l.loaded.doc);
      ASSERT_EQ(l.loaded.result, GVEC_OK);
      LowerBoth(l.loaded, l);
      EXPECT_EQ(l.Refusals(), (size_t) 0) << one[at];
      ASSERT_NE(l.list, nullptr);
      ASSERT_EQ(l.Items(), (size_t) 1) << one[at];
      hashes[at] = gshscene_list_hash(l.list);
      gmark_tree_document_free(tree);
    }
    EXPECT_EQ(hashes[0], hashes[1]) << one[0];
  }
}

// A 3D transform is composed in three dimensions and the plane flattened (CSS Transforms 2): each drawing is the one a `matrix()` draws.
TEST(LowerForeign, AThreeDimensionalTransformDrawsWhatItsPlaneIsMappedTo) {
  static const char * const cases[][3] = {
      // the parent's style, the element's, and the two dimensional equivalent
      {"", "transform: rotateY(60deg)", "transform: matrix(0.5000000000000001, 0, 0, 1, 0, 0)"},
      {"", "transform: matrix3d(1,0,0,0, 0,0.5,0,0, 0,0,1,0, 10,20,30,1)", "transform: matrix(1, 0, 0, 0.5, 10, 20)"},
      {"", "transform: rotateX(90deg) translateY(10px) rotateX(-90deg)", "transform: none"},
      {"", "transform: perspective(200px) translateZ(-200px); transform-origin: 100px 100px", "transform: matrix(0.5, 0, 0, 0.5, 50, 50)"},
      {"perspective: 200px", "transform: translateZ(-200px)", "transform: matrix(0.5, 0, 0, 0.5, 100, 75)"},
      {"perspective: 200px; perspective-origin: 0 0", "transform: translateZ(-200px)", "transform: matrix(0.5, 0, 0, 0.5, 0, 0)"},
      {"", "translate: 4px 6px 9px; scale: 2 2 3", "transform: matrix(2, 0, 0, 2, 4, 6)"},
  };
  for (const auto & one : cases) {
    uint64_t hashes[2] = {0, 0};
    for (int at = 0; at < 2; at++) {
      const std::string page = std::string("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"400\" height=\"300\"><g style=\"") + (at ? "" : one[0]) +
          "\"><rect x=\"50\" y=\"60\" width=\"20\" height=\"10\" style=\"" + one[at + 1] + "\"/></g></svg>";
      Lowered l;
      LowerSvg(page, l);
      EXPECT_EQ(l.Refusals(), (size_t) 0) << one[at + 1];
      ASSERT_NE(l.list, nullptr);
      ASSERT_EQ(l.Items(), (size_t) 1) << one[at + 1];
      hashes[at] = gshscene_list_hash(l.list);
    }
    EXPECT_EQ(hashes[0], hashes[1]) << one[0] << " / " << one[1];
  }
  Lowered turned;
  LowerSvg("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"40\" height=\"40\"><rect width=\"9\" height=\"9\" style=\"transform: perspective(100px) rotateY(60deg)\"/></svg>", turned);
  EXPECT_EQ(turned.Refusals(), (size_t) 1) << "no affine map is that projection";
}
