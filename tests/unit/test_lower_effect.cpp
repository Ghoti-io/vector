

/**
 * @file
 *
 * The effects of a box of CSS layout (gvec_effects_lower): the filter, clip path or mask a `filter`, `clip-path` or `mask-image` of an HTML box
 * names. The oracle is the lowering of an SVG element: a rect at the box with the same property lowers to the same resource, so what the session
 * answers for that box is the resource (the same one, interned in the one store) the element's own lowering gives.
 */

#include "../lower_helpers.h"

#include <cmath>

using namespace gvec_test;

namespace {

const char * const kDefs =
    "<defs>"
    "<filter id=\"f\"><feOffset dx=\"4\" dy=\"3\"/></filter>"
    "<filter id=\"fb\" primitiveUnits=\"objectBoundingBox\"><feOffset dx=\"0.1\" dy=\"0.2\"/></filter>"
    "<clipPath id=\"c\" clipPathUnits=\"objectBoundingBox\"><circle cx=\"0.5\" cy=\"0.5\" r=\"0.4\"/></clipPath>"
    "<clipPath id=\"cu\"><rect x=\"1\" y=\"2\" width=\"3\" height=\"4\"/></clipPath>"
    "<clipPath id=\"ct\"><text>x</text></clipPath>"
    "<mask id=\"m\" maskContentUnits=\"objectBoundingBox\"><rect width=\"0.5\" height=\"1\" fill=\"white\"/></mask>"
    "</defs>";

/** The document the box's effects are in, and the session over it. */
struct EffectFixture {
  Lowered l;
  GVEC_Effects * effects = nullptr;
  GVEC_Diagnostics diagnostics{};

  EffectFixture() { gvec_diagnostics_init(&diagnostics, nullptr); }
  ~EffectFixture() {
    gvec_effects_free(effects);
    gvec_diagnostics_destroy(&diagnostics);
  }
  GSHSCENE_Store * Store() { return gshscene_scene_store(l.scene); }

  /** Lower `element` (a rect with `attributes`) as SVG; make the session over the same document and store. */
  void Make(const std::string & element) {
    LowerSvg(Svg("width=\"200\" height=\"200\"", std::string(kDefs) + element), l);
    GVEC_Lower_Options options;
    std::memset(&options, 0, sizeof options);
    options.store = Store();
    ASSERT_EQ(gvec_effects_create(l.loaded.doc, &options, &diagnostics, &effects), GVEC_OK);
  }

  GVEC_Result Ask(GVEC_Effect_Kind kind, const char * id, double x, double y, double w, double h, const GSHGEOM_Map & map, GVEC_Effect * out,
      uint32_t mode = 0) {
    GVEC_Effect_Request q;
    std::memset(&q, 0, sizeof q);
    q.kind = kind;
    q.id = id;
    q.x = x;
    q.y = y;
    q.width = w;
    q.height = h;
    q.map = map;
    q.mask_mode = mode;
    return gvec_effects_lower(effects, &q, out);
  }
};

GSHGEOM_Map Identity() {
  GSHGEOM_Map m;
  EXPECT_EQ(gshgeom_map_identity(2, &m), GSHGEOM_OK);
  return m;
}

GSHGEOM_Map Translate(double x, double y) {
  GSHGEOM_Map m;
  EXPECT_EQ(gshgeom_map_translate(2, x, y, 0, &m), GSHGEOM_OK);
  return m;
}

bool SameMap(const GSHGEOM_Map & a, const GSHGEOM_Map & b) {
  for (int i = 0; i < 3; i++) {
    if (a.t[i] != b.t[i]) {
      return false;
    }
    for (int j = 0; j < 3; j++) {
      if (a.m[i][j] != b.m[i][j]) {
        return false;
      }
    }
  }
  return true;
}

}  // namespace

TEST(LowerEffect, AFilterOfABoxIsTheResourceOfTheSameFilterOnAnElementThatHasTheBox) {
  EffectFixture f;
  f.Make("<rect x=\"10\" y=\"20\" width=\"60\" height=\"40\" filter=\"url(#f)\"/>");
  ASSERT_EQ(f.l.list_result, GVEC_OK);
  ASSERT_EQ(f.l.Item(0).kind, GSHSCENE_ITEM_GROUP_PUSH);
  ASSERT_NE(f.l.Item(0).group.filter, nullptr);
  GVEC_Effect e{};
  ASSERT_EQ(f.Ask(GVEC_EFFECT_FILTER, "f", 10, 20, 60, 40, Identity(), &e), GVEC_OK);
  EXPECT_EQ(e.state, GVEC_EFFECT_APPLY);
  EXPECT_EQ(e.filter, f.l.Item(0).group.filter);
  EXPECT_FALSE(e.own_space);
  gvec_effect_release(&e);
  EXPECT_EQ(e.state, GVEC_EFFECT_NONE);
  EXPECT_EQ(e.filter, nullptr);
}

TEST(LowerEffect, TheUnitsOfTheBoundingBoxAreTheBoxesAndItsMapPlacesTheFilter) {
  EffectFixture f;
  f.Make("<rect transform=\"translate(5 7)\" x=\"10\" y=\"20\" width=\"60\" height=\"40\" filter=\"url(#fb)\"/>");
  ASSERT_EQ(f.l.list_result, GVEC_OK);
  GVEC_Effect e{};
  ASSERT_EQ(f.Ask(GVEC_EFFECT_FILTER, "fb", 10, 20, 60, 40, Translate(5, 7), &e), GVEC_OK);
  ASSERT_EQ(e.state, GVEC_EFFECT_APPLY);
  EXPECT_EQ(e.filter, f.l.Item(0).group.filter);
  gvec_effect_release(&e);
  /* Another box is another filter: the offsets are fractions of its size. */
  ASSERT_EQ(f.Ask(GVEC_EFFECT_FILTER, "fb", 10, 20, 30, 40, Translate(5, 7), &e), GVEC_OK);
  ASSERT_EQ(e.state, GVEC_EFFECT_APPLY);
  EXPECT_NE(e.filter, f.l.Item(0).group.filter);
  gvec_effect_release(&e);
}

// The viewport of a box's userSpaceOnUse percentages is its border box, not the `svg` the filter happens to sit in.
TEST(LowerEffect, ThePercentagesOfUserSpaceAreTheBoxes) {
  EffectFixture f;
  f.Make("<filter id=\"fu\" filterUnits=\"userSpaceOnUse\" x=\"0\" y=\"0\" width=\"100%\" height=\"100%\"><feFlood flood-color=\"green\"/></filter>");
  GVEC_Effect a{}, b{};
  ASSERT_EQ(f.Ask(GVEC_EFFECT_FILTER, "fu", 0, 0, 60, 40, Identity(), &a), GVEC_OK);
  ASSERT_EQ(f.Ask(GVEC_EFFECT_FILTER, "fu", 0, 0, 30, 40, Identity(), &b), GVEC_OK);
  ASSERT_EQ(a.state, GVEC_EFFECT_APPLY);
  ASSERT_EQ(b.state, GVEC_EFFECT_APPLY);
  EXPECT_NE(a.filter, b.filter);
  gvec_effect_release(&a);
  gvec_effect_release(&b);
}

// The oracle for the same: an SVG element of the box's size in an `svg` viewport of that size. The filter's holder is zero by zero, as a
// page's `<svg width="0" height="0">` of definitions is.
TEST(LowerEffect, ThePercentagesOfUserSpaceAreThoseOfAnElementInAViewportOfTheBoxsSize) {
  EffectFixture f;
  f.Make("<svg width=\"0\" height=\"0\"><filter id=\"fz\" filterUnits=\"userSpaceOnUse\" x=\"0\" y=\"0\" width=\"100%\" height=\"100%\">"
         "<feFlood flood-color=\"green\"/></filter></svg>"
         "<svg width=\"60\" height=\"40\"><rect width=\"60\" height=\"40\" filter=\"url(#fz)\"/></svg>");
  ASSERT_EQ(f.l.list_result, GVEC_OK);
  const GSHSCENE_Resource * element = nullptr;
  for (size_t i = 0; i < f.l.Items(); i++) {
    if (f.l.Item(i).kind == GSHSCENE_ITEM_GROUP_PUSH && f.l.Item(i).group.filter) {
      element = f.l.Item(i).group.filter;
    }
  }
  ASSERT_NE(element, nullptr);
  GVEC_Effect e{};
  ASSERT_EQ(f.Ask(GVEC_EFFECT_FILTER, "fz", 0, 0, 60, 40, Identity(), &e), GVEC_OK);
  ASSERT_EQ(e.state, GVEC_EFFECT_APPLY);
  EXPECT_EQ(e.filter, element);
  gvec_effect_release(&e);
}

TEST(LowerEffect, AMapThatRotatesAsksForAPictureOfTheBoxAndTheFilterIsInTheBoxsSpace) {
  EffectFixture f;
  f.Make("<rect x=\"10\" y=\"20\" width=\"60\" height=\"40\" filter=\"url(#f)\"/>");
  GSHGEOM_Map rotate;
  ASSERT_EQ(gshgeom_map_rotate(GSHGEOM_ANGLE_DEGREES, 30, &rotate), GSHGEOM_OK);
  GVEC_Effect e{};
  ASSERT_EQ(f.Ask(GVEC_EFFECT_FILTER, "f", 10, 20, 60, 40, rotate, &e), GVEC_OK);
  ASSERT_EQ(e.state, GVEC_EFFECT_APPLY);
  EXPECT_TRUE(e.own_space);
  gvec_effect_release(&e);
}

TEST(LowerEffect, AClipOfABoxIsTheClipsOfTheSameClipPathOnAnElementThatHasTheBox) {
  EffectFixture f;
  f.Make("<rect x=\"10\" y=\"20\" width=\"60\" height=\"40\" clip-path=\"url(#c)\"/>");
  ASSERT_EQ(f.l.list_result, GVEC_OK);
  ASSERT_EQ(f.l.Item(0).kind, GSHSCENE_ITEM_CLIP_PUSH);
  GVEC_Effect e{};
  ASSERT_EQ(f.Ask(GVEC_EFFECT_CLIP, "c", 10, 20, 60, 40, Identity(), &e), GVEC_OK);
  ASSERT_EQ(e.state, GVEC_EFFECT_APPLY);
  ASSERT_EQ(e.clip_count, (size_t) 1);
  EXPECT_EQ(e.clips[0].resource, f.l.Item(0).resource);
  EXPECT_TRUE(SameMap(e.clips[0].map, f.l.Item(0).map));
  EXPECT_EQ(e.clips[0].rule, f.l.Item(0).fill_rule);
  gvec_effect_release(&e);
}

// Both pinned browsers take a box's userSpaceOnUse percentages from the viewport of the `svg` that holds the `clipPath`, whatever the box is.
TEST(LowerEffect, ThePercentagesOfAClipInUserSpaceAreThoseOfItsSvgViewport) {
  EffectFixture f;
  f.Make("<svg width=\"80\" height=\"60\"><clipPath id=\"cp\"><rect x=\"50%\" width=\"50%\" height=\"100%\"/></clipPath></svg>"
         "<clipPath id=\"cn\"><rect x=\"40\" width=\"40\" height=\"60\"/></clipPath>");
  GVEC_Effect a{}, b{};
  ASSERT_EQ(f.Ask(GVEC_EFFECT_CLIP, "cp", 0, 0, 60, 40, Identity(), &a), GVEC_OK);
  ASSERT_EQ(f.Ask(GVEC_EFFECT_CLIP, "cn", 0, 0, 60, 40, Identity(), &b), GVEC_OK);
  ASSERT_EQ(a.state, GVEC_EFFECT_APPLY);
  ASSERT_EQ(b.state, GVEC_EFFECT_APPLY);
  EXPECT_EQ(a.clips[0].resource, b.clips[0].resource);
  gvec_effect_release(&a);
  gvec_effect_release(&b);
}

TEST(LowerEffect, AClipInUserUnitsDoesNotReadTheBox) {
  EffectFixture f;
  f.Make("<rect x=\"10\" y=\"20\" width=\"60\" height=\"40\" clip-path=\"url(#cu)\"/>");
  GVEC_Effect a{}, b{};
  ASSERT_EQ(f.Ask(GVEC_EFFECT_CLIP, "cu", 10, 20, 60, 40, Identity(), &a), GVEC_OK);
  ASSERT_EQ(f.Ask(GVEC_EFFECT_CLIP, "cu", 0, 0, 0, 0, Identity(), &b), GVEC_OK);
  ASSERT_EQ(a.state, GVEC_EFFECT_APPLY);
  ASSERT_EQ(b.state, GVEC_EFFECT_APPLY) << "a box with no area is no reason to hide a clip that does not use it";
  EXPECT_EQ(a.clips[0].resource, b.clips[0].resource);
  EXPECT_EQ(a.clips[0].resource, f.l.Item(0).resource);
  gvec_effect_release(&a);
  gvec_effect_release(&b);
}

TEST(LowerEffect, AMaskOfABoxIsTheSoftMaskOfTheSameMaskOnAnElementThatHasTheBox) {
  EffectFixture f;
  f.Make("<rect x=\"10\" y=\"20\" width=\"60\" height=\"40\" mask=\"url(#m)\"/>");
  ASSERT_EQ(f.l.list_result, GVEC_OK);
  ASSERT_EQ(f.l.Item(0).kind, GSHSCENE_ITEM_GROUP_PUSH);
  ASSERT_NE(f.l.Item(0).group.soft_mask, nullptr);
  GVEC_Effect e{};
  ASSERT_EQ(f.Ask(GVEC_EFFECT_MASK, "m", 10, 20, 60, 40, Identity(), &e), GVEC_OK);
  ASSERT_EQ(e.state, GVEC_EFFECT_APPLY);
  GSHSCENE_Mask a, b;
  ASSERT_EQ(gshscene_resource_mask(e.mask, &a), GSHSCENE_OK);
  ASSERT_EQ(gshscene_resource_mask(f.l.Item(0).group.soft_mask, &b), GSHSCENE_OK);
  const GSHSCENE_List * pa = gshscene_resource_picture(a.picture);
  const GSHSCENE_List * pb = gshscene_resource_picture(b.picture);
  ASSERT_EQ(gshscene_list_count(pa), gshscene_list_count(pb));
  for (size_t i = 0; i < gshscene_list_count(pa); i++) {
    const GSHSCENE_Item *x, *y;
    ASSERT_EQ(gshscene_list_item(pa, i, &x), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_item(pb, i, &y), GSHSCENE_OK);
    EXPECT_EQ(x->kind, y->kind) << i;
    EXPECT_EQ(x->resource, y->resource) << i;
    EXPECT_TRUE(SameMap(x->map, y->map)) << i;
  }
  EXPECT_EQ(a.mode, b.mode);
  EXPECT_EQ(a.acts_on, b.acts_on);
  EXPECT_NE(gshscene_list_count(pa), (size_t) 0);
  gvec_effect_release(&e);
  /* A mode of the layer is the mode, whatever the element's mask-type says. */
  ASSERT_EQ(f.Ask(GVEC_EFFECT_MASK, "m", 10, 20, 60, 40, Identity(), &e, GSHSCENE_MASK_ALPHA), GVEC_OK);
  ASSERT_EQ(e.state, GVEC_EFFECT_APPLY);
  GSHSCENE_Mask m;
  ASSERT_EQ(gshscene_resource_mask(e.mask, &m), GSHSCENE_OK);
  EXPECT_EQ(m.mode, (uint32_t) GSHSCENE_MASK_ALPHA);
  gvec_effect_release(&e);
}

TEST(LowerEffect, ABoxWithNoAreaHidesWhereTheUnitsAreTheBoxes) {
  EffectFixture f;
  f.Make("<rect width=\"1\" height=\"1\"/>");
  const struct {
    GVEC_Effect_Kind kind;
    const char * id;
  } cases[] = {{GVEC_EFFECT_FILTER, "fb"}, {GVEC_EFFECT_CLIP, "c"}, {GVEC_EFFECT_MASK, "m"}};
  for (const auto & c : cases) {
    GVEC_Effect e{};
    ASSERT_EQ(f.Ask(c.kind, c.id, 10, 20, 0, 40, Identity(), &e), GVEC_OK) << c.id;
    EXPECT_EQ(e.state, GVEC_EFFECT_HIDES) << c.id;
    EXPECT_EQ(e.filter, nullptr);
    EXPECT_EQ(e.mask, nullptr);
    EXPECT_EQ(e.clip_count, (size_t) 0);
  }
  EXPECT_EQ(f.diagnostics.count, (size_t) 0) << "an effect that hides is not a refusal";
}

TEST(LowerEffect, AReferenceToNothingOrToTheWrongKindIsNoEffect) {
  EffectFixture f;
  f.Make("<rect width=\"1\" height=\"1\"/>");
  GVEC_Effect e{};
  ASSERT_EQ(f.Ask(GVEC_EFFECT_FILTER, "absent", 0, 0, 10, 10, Identity(), &e), GVEC_OK);
  EXPECT_EQ(e.state, GVEC_EFFECT_NONE);
  ASSERT_EQ(f.Ask(GVEC_EFFECT_FILTER, "c", 0, 0, 10, 10, Identity(), &e), GVEC_OK);
  EXPECT_EQ(e.state, GVEC_EFFECT_NONE) << "a clipPath is not a filter";
  ASSERT_EQ(f.Ask(GVEC_EFFECT_MASK, "f", 0, 0, 10, 10, Identity(), &e), GVEC_OK);
  EXPECT_EQ(e.state, GVEC_EFFECT_NONE);
  ASSERT_EQ(f.Ask(GVEC_EFFECT_CLIP, "m", 0, 0, 10, 10, Identity(), &e), GVEC_OK);
  EXPECT_EQ(e.state, GVEC_EFFECT_NONE);
  EXPECT_EQ(f.diagnostics.count, (size_t) 0);
}

TEST(LowerEffect, AnEffectThatIsNotLoweredIsRefusedAtTheElementAndEveryRequestReportsIt) {
  EffectFixture f;
  f.Make("<rect width=\"1\" height=\"1\"/>");
  for (int i = 1; i <= 2; i++) {
    GVEC_Effect e{};
    ASSERT_EQ(f.Ask(GVEC_EFFECT_CLIP, "ct", 0, 0, 10, 10, Identity(), &e), GVEC_OK);
    EXPECT_EQ(e.state, GVEC_EFFECT_REFUSED);
    EXPECT_EQ(e.clip_count, (size_t) 0);
    EXPECT_EQ(gvec_diagnostics_count_code(&f.diagnostics, GVEC_DIAG_LOWER_REFUSED), (size_t) i) << "a second box is told too";
  }
}

TEST(LowerEffect, ABadRequestIsAnError) {
  EffectFixture f;
  f.Make("<rect width=\"1\" height=\"1\"/>");
  GVEC_Effect e{};
  EXPECT_EQ(f.Ask((GVEC_Effect_Kind) 0, "f", 0, 0, 1, 1, Identity(), &e), GVEC_ERR_INVALID);
  EXPECT_EQ(f.Ask(GVEC_EFFECT_FILTER, nullptr, 0, 0, 1, 1, Identity(), &e), GVEC_ERR_INVALID);
  EXPECT_EQ(f.Ask(GVEC_EFFECT_FILTER, "f", 0, 0, -1, 1, Identity(), &e), GVEC_ERR_INVALID);
  EXPECT_EQ(f.Ask(GVEC_EFFECT_FILTER, "f", NAN, 0, 1, 1, Identity(), &e), GVEC_ERR_INVALID);
  EXPECT_EQ(f.Ask(GVEC_EFFECT_FILTER, "f", 0, 0, INFINITY, 1, Identity(), &e), GVEC_ERR_INVALID);
  GSHGEOM_Map zero;
  std::memset(&zero, 0, sizeof zero);
  EXPECT_EQ(f.Ask(GVEC_EFFECT_FILTER, "f", 0, 0, 1, 1, zero, &e), GVEC_ERR_INVALID);
  EXPECT_EQ(f.Ask(GVEC_EFFECT_MASK, "m", 0, 0, 1, 1, Identity(), &e, 99), GVEC_ERR_INVALID);
  EXPECT_EQ(e.state, GVEC_EFFECT_NONE);
  GVEC_Effect_Request q;
  std::memset(&q, 0, sizeof q);
  q.kind = GVEC_EFFECT_FILTER;
  q.id = "f";
  q.map = Identity();
  q._reserved[3] = 1;
  EXPECT_EQ(gvec_effects_lower(f.effects, &q, &e), GVEC_ERR_INVALID);
  EXPECT_EQ(gvec_effects_lower(nullptr, &q, &e), GVEC_ERR_INVALID);
}

TEST(LowerEffect, ASessionNeedsAStoreAndAnSvgDocument) {
  EffectFixture f;
  f.Make("<rect width=\"1\" height=\"1\"/>");
  GVEC_Effects * none = nullptr;
  GVEC_Lower_Options options;
  std::memset(&options, 0, sizeof options);
  EXPECT_EQ(gvec_effects_create(f.l.loaded.doc, &options, nullptr, &none), GVEC_ERR_INVALID) << "no store";
  EXPECT_EQ(none, nullptr);
  options.store = f.Store();
  EXPECT_EQ(gvec_effects_create(nullptr, &options, nullptr, &none), GVEC_ERR_INVALID);
  EXPECT_EQ(gvec_effects_create(f.l.loaded.doc, nullptr, nullptr, &none), GVEC_ERR_INVALID);
  options._reserved[0] = 1;
  EXPECT_EQ(gvec_effects_create(f.l.loaded.doc, &options, nullptr, &none), GVEC_ERR_INVALID);
  gvec_effects_free(nullptr);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
