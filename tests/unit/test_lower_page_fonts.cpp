/**
 * @file
 *
 * The fonts of the page an inline document stands in (GVEC_Page_Font_Fn): which text and which units ask them, before and after what else gives a face,
 * and that what a rule says of its face (its axes, its features, its size) reaches the glyphs. The faces are those of test_lower_text.cpp: a
 * glyph is 600 units wide, 700 in the bold face.
 */

#include <ghoti.io/font/cmap.h>
#include <ghoti.io/font/face.h>
#include <ghoti.io/font/variation.h>
#include <ghoti.io/shape-scene/glyph.h>
#include <ghoti.io/shape-scene/glyph_provider.h>

#include <map>
#include <string>
#include <vector>
#include "../lower_helpers.h"

using namespace gvec_test;

namespace {

/** A face loaded from a file, with what a rule says of it. */
struct Face {
  GFNT_Blob * blob = nullptr;
  GFNT_Face * face = nullptr;
  explicit Face(const std::string & path, double size_adjust = 1, uint32_t first = 0, uint32_t last = 0) {
    GFNT_FaceDescriptors d;
    memset(&d, 0, sizeof d);
    const GFNT_CodeRange range = {first, last};
    if (last) {
      d.ranges = &range;
      d.range_count = 1;
    }
    d.has_size_adjust = size_adjust != 1;
    d.size_adjust = (GFNT_F16Dot16) (size_adjust * 65536);
    EXPECT_EQ(gfnt_blob_create_file(path.c_str(), nullptr, nullptr, &blob, nullptr), GFNT_OK) << path;
    EXPECT_EQ(gfnt_face_load_described(blob, 0, &d, nullptr, nullptr, &face, nullptr), GFNT_OK) << path;
  }
  ~Face() {
    gfnt_face_free(face);
    gfnt_blob_destroy(blob);
  }
  Face(const Face &) = delete;
  Face & operator=(const Face &) = delete;
};

/** The page: families by name, each a list of answers, and one for any character that no family named has. */
struct Page {
  std::map<std::string, std::vector<GVEC_Page_Font>> families;
  const GFNT_Face * fallback = nullptr;
  GVEC_Result result = GVEC_OK;
  std::vector<std::string> asked;  ///< The queries: the names, a generic one in angle brackets.
  int32_t weight = 0;

  static GVEC_Result Call(void * user, const GFNT_FontQuery * query, uint32_t codepoint, GFNT_Tag, GVEC_Page_Font * out) {
    Page * p = static_cast<Page *>(user);
    std::string names;
    size_t order = 0;
    p->weight = query->weight;
    for (size_t i = 0; i < query->family_count; i++) {
      names += (i ? "," : "") + (query->family_named[i] ? std::string(query->families[i]) : "<" + std::string(query->families[i]) + ">");
    }
    if (p->asked.empty() || p->asked.back() != names) {
      p->asked.push_back(names);
    }
    if (p->result != GVEC_OK) {
      return p->result;
    }
    for (size_t i = 0; i < query->family_count; i++) {
      auto it = p->families.find(query->families[i]);
      for (size_t k = 0; query->family_named[i] && it != p->families.end() && k < it->second.size(); k++, order++) {
        uint32_t glyph = 0;
        if (gfnt_face_glyph_for_codepoint(it->second[k].face, codepoint, &glyph, nullptr) == GFNT_OK && glyph) {
          *out = it->second[k];
          out->order = order;
          return GVEC_OK;
        }
      }
    }
    out->face = p->fallback;
    out->fallback = 1;
    out->order = order;
    return GVEC_OK;
  }
};

GVEC_Page_Font Plain(const Face & f) {
  GVEC_Page_Font out;
  memset(&out, 0, sizeof out);
  out.face = f.face;
  return out;
}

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

const char kRegular[] = "tests/data/fonts/vector-test.ttf";
const char kBold[] = "tests/data/fonts/vector-test-bold.ttf";
const char kVariable[] = "tests/data/fonts/vector-test-variable.ttf";

void Lower(Fonts & f, Page & page, const std::string & content, Lowered & l, double width = 0, double height = 0) {
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  options.page_font = &Page::Call;
  options.page_font_user = &page;
  LowerSvg(Svg("width=\"400\" height=\"200\" font-size=\"100\" font-family=\"sans-serif\"", content), l, width, height, &options);
}

std::string Text(const std::string & attributes, const std::string & content) {
  return "<text " + attributes + ">" + content + "</text>";
}

/** The pen moves from each glyph of the drawing to the next, over its runs in the order they are drawn. */
std::vector<double> Advances(const Lowered & l) {
  std::vector<double> x, out;
  for (size_t i = 0; i < l.Items(); i++) {
    GSHSCENE_Glyph_Run run;
    if (l.Item(i).kind == GSHSCENE_ITEM_FILL && gshscene_resource_glyph_run(l.Item(i).resource, &run) == GSHSCENE_OK) {
      for (size_t g = 0; g < run.glyph_count; g++) {
        x.push_back(run.glyphs[g].x);
      }
    }
  }
  for (size_t i = 1; i < x.size(); i++) {
    out.push_back(x[i] - x[i - 1]);
  }
  return out;
}

std::vector<double> AdvancesOf(Fonts & f, Page & page, const std::string & attributes, const std::string & content, const std::string & head = "") {
  Lowered l;
  Lower(f, page, head + Text(attributes, content), l);
  return Advances(l);
}

double PathWidth(const GSHSCENE_Resource * resource) {
  const GSHGEOM_Path * path = gshscene_resource_path(resource);
  GSHGEOM_Bounds box;
  return path && gshgeom_path_bounds(path, &box) == GSHGEOM_OK ? box.max.x - box.min.x : -1;
}

/** The width of a rectangle of `width`, a length. */
double Width(Fonts & f, Page & page, const std::string & attributes, const std::string & width, const std::string & head = "") {
  Lowered l;
  Lower(f, page, head + "<rect " + attributes + " height=\"1\" style=\"width: " + width + "\"/>", l);
  return l.Items() == 1 ? PathWidth(l.Item(0).resource) : -1;
}

std::string Base64(const std::string & path) {
  static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string bytes, out;
  FILE * file = std::fopen(path.c_str(), "rb");
  for (int c; file && (c = std::fgetc(file)) != EOF;) {
    bytes += (char) c;
  }
  if (file) {
    std::fclose(file);
  }
  for (size_t i = 0; i < bytes.size(); i += 3) {
    const unsigned v = (unsigned) (unsigned char) bytes[i] << 16 | (i + 1 < bytes.size() ? (unsigned) (unsigned char) bytes[i + 1] << 8 : 0) |
        (i + 2 < bytes.size() ? (unsigned char) bytes[i + 2] : 0u);
    out += table[v >> 18 & 63];
    out += table[v >> 12 & 63];
    out += i + 1 < bytes.size() ? table[v >> 6 & 63] : '=';
    out += i + 2 < bytes.size() ? table[v & 63] : '=';
  }
  return out;
}

using V = std::vector<double>;

}  // namespace

TEST(LowerPageFonts, TheTextIsInTheFamilyThePageHasAndInTheCallersWhereItHasNone) {
  Fonts f;
  Face bold(kBold);
  Page page;
  page.families["Report"] = {Plain(bold)};
  EXPECT_EQ(AdvancesOf(f, page, "font-family=\"Report, serif\" font-weight=\"600\"", "AAA"), (V{70, 70}));
  EXPECT_EQ(page.asked.front(), "Report,<serif>") << "a generic family is told from a name";
  EXPECT_EQ(page.weight, 600 * 65536);
  page.asked.clear();
  EXPECT_EQ(AdvancesOf(f, page, "font-family=\"'serif'\"", "AAA"), (V{60, 60})) << "the page has nothing: the caller's";
  EXPECT_EQ(page.asked.front(), "serif") << "in quotes it is a name";
}

TEST(LowerPageFonts, EachCharacterIsInTheFirstFaceOfThePageThatHasIt) {
  Fonts f;
  Face letters(kBold, 1, 'B', 'Z'), all(kRegular);
  Page page;
  page.families["Report"] = {Plain(letters), Plain(all)};
  // The A is first in the text and its face the second of the page's: the B is still the first face's.
  EXPECT_EQ(AdvancesOf(f, page, "font-family=\"Report\"", "ABBA"), (V{60, 70, 70}));
  // A character the page has in no face is the caller's, and the others are not taken from there with it.
  page.families["Report"] = {Plain(letters)};
  EXPECT_EQ(AdvancesOf(f, page, "font-family=\"Report, 'Vector Test'\"", "ABBA"), (V{60, 70, 70}));
}

TEST(LowerPageFonts, ARuleOfTheDocumentsOwnStandsInItsPlaceInTheList) {
  Fonts f;
  Face regular(kRegular);
  Page page;
  page.families["Report"] = {Plain(regular)};
  page.fallback = regular.face;
  const std::string own = "<style>@font-face { font-family: Own; src: url(data:font/ttf;base64," + Base64(kBold) + "); }</style>";
  EXPECT_EQ(AdvancesOf(f, page, "font-family=\"Own, Report\"", "AAA", own), (V{70, 70}));
  EXPECT_EQ(AdvancesOf(f, page, "font-family=\"Report, Own\"", "AAA", own), (V{60, 60})) << "the page's family is named first";
  EXPECT_EQ(AdvancesOf(f, page, "font-family=\"Missing, Own\"", "AAA", own), (V{70, 70})) << "what the page falls back on is not the family named";
  page.families["Own"] = {Plain(regular)};
  EXPECT_EQ(AdvancesOf(f, page, "font-family=\"Missing, Own\"", "AAA", own), (V{70, 70})) << "a family both describe is the document's";
  page.families.erase("Own");
  EXPECT_EQ(Width(f, page, "font-family=\"Report\"", "1ch"), 60);
  EXPECT_EQ(Width(f, page, "font-family=\"Own\"", "1ch", own), 70) << "the units are of the document's own face as well";
}

TEST(LowerPageFonts, TheUnitsOfAFontAreThePagesFacesAndItsSizeAdjusts) {
  Fonts f;
  Face half(kBold, 0.5);
  Page page;
  page.families["Half"] = {Plain(half)};
  EXPECT_EQ(Width(f, page, "font-family=\"Half\"", "1ch"), 35);
  EXPECT_EQ(Width(f, page, "font-family=\"Half\"", "1ex"), 25);
  EXPECT_EQ(Width(f, page, "font-family=\"Half\"", "1em"), 100);
  EXPECT_EQ(AdvancesOf(f, page, "font-family=\"Half\"", "AAA"), (V{35, 35}));
}

TEST(LowerPageFonts, AFaceIsWhereItsRulePutsItOnItsAxesAndTheStylesSettingsAreOverThat) {
  Fonts f;
  Face variable(kVariable);
  size_t axes = 0;
  ASSERT_EQ(gfnt_face_axis_count(variable.face, &axes, nullptr), GFNT_OK);
  std::vector<GFNT_F16Dot16> user(axes);
  for (size_t i = 0; i < axes; i++) {
    GFNT_Axis axis;
    ASSERT_EQ(gfnt_face_axis_at(variable.face, i, &axis, nullptr), GFNT_OK);
    user[i] = axis.tag == GFNT_TAG('w', 'g', 'h', 't') ? 900 * 65536 : axis.def;
  }
  std::vector<GFNT_F2Dot14> coords(axes);
  ASSERT_EQ(gfnt_face_normalize(variable.face, user.data(), axes, coords.data(), axes, nullptr), GFNT_OK);
  const GFNT_Variation at = {coords.data(), axes, GFNT_DeltaRounding()};
  GVEC_Page_Font placed = Plain(variable), normalized = Plain(variable);
  placed.axes = user.data();
  placed.variation = normalized.variation = &at;
  Page page;
  page.families["Placed"] = {placed};
  page.families["Normalized"] = {normalized};
  page.families["Matched"] = {Plain(variable)};
  auto first = [&](const std::string & attributes) {
    const V a = AdvancesOf(f, page, attributes, "AA");
    return a.empty() ? -1 : a[0];
  };
  EXPECT_NEAR(first("font-family=\"Placed\" font-weight=\"100\""), 80, 0.01) << "the rule's 900 and not the style's 100";
  EXPECT_NEAR(first("font-family=\"Normalized\" font-weight=\"100\""), 80, 0.01);
  EXPECT_NEAR(first("font-family=\"Matched\" font-weight=\"100\""), 50, 0.01) << "the page says nothing: matching's";
  EXPECT_NEAR(first("font-family=\"Placed\" style=\"font-variation-settings: 'wght' 100\""), 50, 0.01) << "the style's settings are over the rule's";
}

TEST(LowerPageFonts, TheRulesFeaturesComeBeforeTheStyles) {
  Fonts f;
  std::vector<GFNT_ShapeFeature> off = {{GFNT_TAG('l', 'i', 'g', 'a'), 0, 0, GFNT_SHAPE_END}};
  Face gsub("tests/data/fonts-features/layout-gsub.ttf");
  GVEC_Page_Font ruled = Plain(gsub);
  ruled.features = off.data();
  ruled.feature_count = off.size();
  Page page;
  page.families["Plain"] = {Plain(gsub)};
  page.families["Ruled"] = {ruled};
  EXPECT_EQ(AdvancesOf(f, page, "font-family=\"Plain\"", "fi").size(), (size_t) 0) << "one glyph: the face's ligature";
  EXPECT_EQ(AdvancesOf(f, page, "font-family=\"Ruled\"", "fi").size(), (size_t) 1) << "the rule turns it off";
  EXPECT_EQ(AdvancesOf(f, page, "font-family=\"Ruled\" style=\"font-feature-settings: 'liga' 1\"", "fi").size(), (size_t) 0) << "the style turns it on again";
}

TEST(LowerPageFonts, AnImageDoesNotSeeThePagesFonts) {
  Fonts f;
  Face bold(kBold);
  Page page;
  page.families["Vector Test"] = {Plain(bold)};
  const std::string image = "<image width=\"400\" height=\"200\" href=\"data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='400' height='200' "
      "font-size='100' font-family='Vector Test'%3E%3Crect height='1' style='width: 1ch'/%3E%3C/svg%3E\"/>";
  Lowered l;
  Lower(f, page, "<rect font-family=\"Vector Test\" height=\"1\" style=\"width: 1ch\"/>" + image, l, 400, 200); // (of one viewport, so that nothing else keeps their styles apart)
  V widths;
  for (size_t i = 0; i < l.Items(); i++) {
    if (l.Item(i).kind == GSHSCENE_ITEM_FILL) {
      widths.push_back(PathWidth(l.Item(i).resource));
    }
    const GSHSCENE_List * picture = l.Item(i).kind == GSHSCENE_ITEM_INSTANCE ? gshscene_resource_picture(l.Item(i).resource) : nullptr;
    for (size_t k = 0; picture && k < gshscene_list_count(picture); k++) {
      const GSHSCENE_Item * in = nullptr;
      if (gshscene_list_item(picture, k, &in) == GSHSCENE_OK && in->kind == GSHSCENE_ITEM_FILL) {
        widths.push_back(PathWidth(in->resource));
      }
    }
  }
  EXPECT_EQ(widths, (V{70, 60}));
  EXPECT_EQ(page.asked, (std::vector<std::string>{"Vector Test"}));
}

TEST(LowerPageFonts, AFailureOfThePageEndsTheLowering) {
  Fonts f;
  Page page;
  page.result = GVEC_ERR_LIMIT;
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.fonts = f.fonts;
  options.page_font = &Page::Call;
  options.page_font_user = &page;
  Loaded loaded;
  LoadSvg(Svg("width=\"400\" height=\"200\"", Text("font-family=\"Report\"", "A")), loaded);
  GSHSCENE_Store * store = nullptr;
  GSHSCENE_List * list = nullptr;
  ASSERT_EQ(gshscene_store_create(nullptr, nullptr, &store), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_create(nullptr, nullptr, store, &list), GSHSCENE_OK);
  options.store = store;
  EXPECT_EQ(gvec_doc_lower_list(loaded.doc, &options, list, nullptr), GVEC_ERR_LIMIT);
  gshscene_list_destroy(list);
  gshscene_store_destroy(store);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

/** Each run of glyphs of `list`, pictures included: its text, its clusters and `;`, `-` for a text of no characters, `?` for none. */
static std::string RunTexts(const GSHSCENE_List * list) {
  std::string out;
  for (size_t i = 0; i < gshscene_list_count(list); i++) {
    const GSHSCENE_Item * item = nullptr;
    GSHSCENE_Run_Text t;
    if (gshscene_list_item(list, i, &item) != GSHSCENE_OK || !item->resource) {
      continue;
    }
    if (gshscene_resource_kind(item->resource) == GSHSCENE_RESOURCE_PICTURE) {
      out += RunTexts(gshscene_resource_picture(item->resource));
    }
    if (gshscene_resource_kind(item->resource) != GSHSCENE_RESOURCE_GLYPH_RUN) {
      continue;
    }
    if (!item->text || gshscene_resource_run_text(item->text, &t) != GSHSCENE_OK) {
      out += "?;";
    }
    else if (!t.length) {
      out += "-;";
    }
    else {
      out += std::string(t.text, t.length) + "[";
      for (size_t k = 0; k < t.cluster_count; k++) {
        out += (k ? "," : "") + std::to_string(t.clusters[k]);
      }
      out += "];";
    }
  }
  return out;
}

TEST(LowerRunText, ALigatureCombiningMarksAndRightToLeftTextKeepTheirCharacters) {
  Fonts f;
  Face gsub("tests/data/fonts-features/layout-gsub.ttf"), joined("tests/data/text-diff/fonts/arabic-join.ttf");
  Page page;
  page.families["Liga"] = {Plain(gsub)};
  page.families["Arabic"] = {Plain(joined)};
  auto texts = [&](const std::string & attributes, const std::string & content) {
    Lowered l;
    Lower(f, page, Text("x=\"10\" y=\"100\" " + attributes, content), l);
    EXPECT_EQ(RunTexts(l.emitted), RunTexts(l.list)) << "the retained scene carries them too";
    return RunTexts(l.list);
  };
  EXPECT_EQ(texts("font-family=\"Liga\"", "fi"), "fi[0];") << "one glyph of two characters";
  EXPECT_EQ(texts("", "A\xCC\x81\x42"), "A\xCC\x81\x42[0,0,3];") << "a mark is of its base's cluster";
  EXPECT_EQ(texts("font-family=\"Arabic\" direction=\"rtl\"", "\xD8\xA8\xD8\xA8\xD8\xA8"), "\xD8\xA8\xD8\xA8\xD8\xA8[4,2,0];")
      << "the characters in logical order, the glyphs as they are drawn";
}

TEST(LowerRunText, TheCharactersAreGivenOnceWhereARunIsDrawnMoreThanOnce) {
  Fonts f;
  Page page;
  auto texts = [&](const std::string & attributes, const std::string & content) {
    Lowered l;
    Lower(f, page, Text("x=\"10\" y=\"100\" " + attributes, content), l);
    EXPECT_EQ(RunTexts(l.emitted), RunTexts(l.list)) << "the retained scene carries them too";
    return RunTexts(l.list);
  };
  page.fallback = nullptr;
  EXPECT_EQ(texts("fill=\"black\" stroke=\"red\"", "AB"), "AB[0,1];-;");
  EXPECT_EQ(texts("fill=\"black\" stroke=\"red\" paint-order=\"stroke\"", "AB"), "-;AB[0,1];");
  EXPECT_EQ(texts("fill=\"none\" stroke=\"red\"", "AB"), "AB[0,1];");
}

TEST(LowerRunText, TheHyphenOfABrokenLineIsTheSoftHyphenAndAWrittenOneIsItself) {
  Fonts f;
  Page page;
  auto texts = [&](const std::string & content) {
    Lowered l;
    Lower(f, page, Text("x=\"10\" y=\"100\" style=\"inline-size: 200px\"", content), l);
    return RunTexts(l.list);
  };
  EXPECT_EQ(texts("AB&#xAD;AB"), "AB\xC2\xAD" "AB[0,1,2,4,5];") << "one soft hyphen, under the drawn hyphen";
  EXPECT_EQ(texts("AB-AB"), "AB-AB[0,1,2,3,4];");
}

/* CSS Text 3, 2: text-transform changes what is drawn and no character of the content, so the runs carry the content's. */
TEST(LowerRunText, TransformedTextKeepsTheCharactersOfTheContent) {
  Fonts f;
  Page page;
  auto texts = [&](const std::string & attributes, const std::string & content) {
    Lowered l;
    Lower(f, page, Text("x=\"10\" y=\"100\" " + attributes, content), l);
    EXPECT_EQ(RunTexts(l.emitted), RunTexts(l.list)) << "the retained scene carries them too";
    return RunTexts(l.list);
  };
  EXPECT_EQ(texts("style=\"text-transform: uppercase\"", "ab"), "ab[0,1];");
  EXPECT_EQ(texts("style=\"text-transform: lowercase\"", "AB"), "AB[0,1];");
  EXPECT_EQ(texts("style=\"text-transform: capitalize\"", "ab cd"), "ab cd[0,1,2,3,4];");
  EXPECT_EQ(texts("style=\"text-transform: full-width\"", "ab"), "ab[0,1];");
  EXPECT_EQ(texts("style=\"text-transform: uppercase\"", "a\xC3\x9Fz"), "a\xC3\x9Fz[0,1,1,3];") << "the two letters one character makes are one cluster";
  EXPECT_EQ(texts("style=\"text-transform: uppercase\"", "a\xC3\x9F"), "a\xC3\x9F[0,1,1];") << "and at the end of the run";
  EXPECT_EQ(texts("lang=\"tr\" style=\"text-transform: uppercase\"", "i\xC4\xB1"), "i\xC4\xB1[0,1];");
  EXPECT_EQ(texts("", "<tspan style=\"text-transform: uppercase\">a</tspan>  b"), "a[0]; b[0,1];") << "white space collapses as without it";
  EXPECT_EQ(texts("style=\"inline-size: 200px; text-transform: uppercase\"", "ab&#xAD;ab"), "ab\xC2\xAD" "ab[0,1,2,4,5];");
}
