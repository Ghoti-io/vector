/**
 * @file
 *
 * The tags of elements (GVEC_Lower_Options::tag): every item drawn for an element carries its number, in a list and in an edit
 * alike, the items inside a `use`'s picture and a `foreignObject`'s too.
 */

#include "../lower_helpers.h"

#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include <ghoti.io/shape-scene/sink.h>

using namespace gvec_test;

namespace {

/** The number in an element's id (`n7`); 0 without one. */
uint32_t ByIdNumber(void *, const GVEC_Svg_Element * element) {
  const char * id = gvec_svg_element_id(element);
  return id && id[0] == 'n' ? (uint32_t) std::strtoul(id + 1, nullptr, 10) : 0;
}

/** What a sink's walk reads: the kind and tag of every unit but the pops, a picture's items after its instance. */
std::vector<std::pair<int, uint32_t>> Walked(const GSHSCENE_List * list) {
  std::vector<std::pair<int, uint32_t>> out;
  std::vector<void *> memory(gshscene_expansion_bytes(list) / sizeof(void *) + 1);
  GSHSCENE_Expansion walk;
  EXPECT_EQ(gshscene_expansion_init(&walk, list, memory.data(), memory.size() * sizeof(void *)), GSHSCENE_OK);
  const GSHSCENE_Item * item = nullptr;
  const size_t * chain = nullptr;
  size_t count = 0;
  while (gshscene_expansion_next(&walk, &item, &chain, &count)) {
    if (item->kind != GSHSCENE_ITEM_CLIP_POP && item->kind != GSHSCENE_ITEM_GROUP_POP) {
      out.push_back({(int) item->kind, item->tag});
    }
  }
  return out;
}

const char * const kDrawing =
    "<clipPath id=\"c\"><path d=\"M0 0H30V30H0Z\"/></clipPath>"
    "<g id=\"n1\" opacity=\".5\"><path id=\"n2\" d=\"M0 0H4V4H0Z\" fill=\"red\" stroke=\"blue\"/></g>"
    "<path id=\"n3\" d=\"M0 8H4V12H0Z\" clip-path=\"url(#c)\"/>"
    "<defs><path id=\"n4\" d=\"M0 0H3V3Z\"/></defs><use id=\"n5\" href=\"#n4\" x=\"9\"/>"
    "<path d=\"M20 0H24V4Z\"/>";

}  // namespace

TEST(LowerTag, EveryItemCarriesTheNumberOfItsElement) {
  GVEC_Lower_Options options;
  std::memset(&options, 0, sizeof options);
  options.tag = ByIdNumber;
  Lowered tagged, plain;
  LowerSvg(Svg("width=\"40\" height=\"40\"", kDrawing), tagged, 0, 0, &options);
  LowerSvg(Svg("width=\"40\" height=\"40\"", kDrawing), plain);
  ASSERT_EQ(tagged.list_result, GVEC_OK);
  ASSERT_EQ(tagged.edit_result, GVEC_OK);
  const std::vector<std::pair<int, uint32_t>> expected = {
      {GSHSCENE_ITEM_GROUP_PUSH, 1}, {GSHSCENE_ITEM_FILL, 2}, {GSHSCENE_ITEM_STROKE, 2},
      {GSHSCENE_ITEM_CLIP_PUSH, 3}, {GSHSCENE_ITEM_FILL, 3},
      {GSHSCENE_ITEM_INSTANCE, 5}, {GSHSCENE_ITEM_FILL, 4},
      {GSHSCENE_ITEM_FILL, 0}};
  EXPECT_EQ(Walked(tagged.list), expected);
  EXPECT_EQ(Walked(tagged.emitted), expected);
  for (const auto & unit : Walked(plain.list)) {
    EXPECT_EQ(unit.second, 0u);
  }
}

/* A foreignObject's picture: what the caller tagged in it stays, and the rest goes with the instance, which has the element's number. */
TEST(LowerTag, AForeignObjectsPictureTakesTheElementsNumber) {
  struct Draw {
    static GVEC_Result Run(void *, const GVEC_Foreign_Request * q, GVEC_Foreign_Result * r) {
      GSHGEOM_Path * path = nullptr;
      EXPECT_EQ(gshgeom_path_create(nullptr, nullptr, 2, &path), GSHGEOM_OK);
      gshgeom_path_add_rect(path, 0, 0, 5, 5, 0, 0);
      const GSHSCENE_Resource * shape = nullptr;
      EXPECT_EQ(gshscene_store_intern_path(q->store, path, &shape), GSHSCENE_OK);
      gshgeom_path_destroy(path);
      GSHSCENE_List * list = nullptr;
      EXPECT_EQ(gshscene_list_create(nullptr, nullptr, q->store, &list), GSHSCENE_OK);
      for (int i = 0; i < 2; i++) {
        EXPECT_EQ(gshscene_list_fill(list, shape, nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0), GSHSCENE_OK);
      }
      EXPECT_EQ(gshscene_list_set_tag(list, 0, 77), GSHSCENE_OK);
      gshscene_resource_release(shape);
      EXPECT_EQ(gshscene_list_close(list), GSHSCENE_OK);
      EXPECT_EQ(gshscene_store_intern_picture(q->store, list, &r->picture), GSHSCENE_OK);
      gshscene_list_destroy(list);
      return GVEC_OK;
    }
  };
  GVEC_Lower_Options options;
  std::memset(&options, 0, sizeof options);
  options.tag = ByIdNumber;
  options.foreign = Draw::Run;
  Lowered l;
  LowerSvg(Svg("width=\"40\" height=\"40\"",
               "<foreignObject id=\"n6\" width=\"9\" height=\"9\"><div xmlns=\"http://www.w3.org/1999/xhtml\"/></foreignObject>"),
      l, 0, 0, &options);
  ASSERT_EQ(l.list_result, GVEC_OK);
  ASSERT_EQ(l.edit_result, GVEC_OK);
  const std::vector<std::pair<int, uint32_t>> expected = {
      {GSHSCENE_ITEM_CLIP_PUSH, 6}, {GSHSCENE_ITEM_INSTANCE, 6}, {GSHSCENE_ITEM_FILL, 77}, {GSHSCENE_ITEM_FILL, 0}};
  EXPECT_EQ(Walked(l.list), expected);
  EXPECT_EQ(Walked(l.emitted), expected);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
