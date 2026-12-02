/**
 * @file
 *
 * Allocation failure where a lowering grows a list it has already started (the points of a `polygon()`, the pieces and the terms of a clip, the lines of a
 * text decoration): a failure of the growth, which a small document never makes (the lowering's arena takes memory in blocks, and a list that is still
 * inside its block grows without asking the allocator), is out of memory and leaks nothing. Each document here is large enough that its list outgrows
 * its first capacity, and every allocation of its lowering is failed in turn.
 */

#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-scene/glyph.h>

#include "../lower_helpers.h"

using namespace gvec_test;

namespace {

/** The font set of tests/data/fonts, as the text tests use it. */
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

/** An allocator that fails the Nth large request (an arena takes memory a block at a time, and it is the block that a list growing past its first
 * capacity asks for) of the lowering, once `armed`; every other request is served. Blocks outstanding are counted. */
struct BlockFail {
  GVEC_Allocator a{};
  static constexpr size_t kLarge = 8192;
  bool armed = false;
  long large_seen = 0;
  long attempts = 0;
  long fail_large_at = -1;
  long outstanding = 0;

  BlockFail() {
    a.ctx = this;
    a.malloc_fn = [](void * ctx, size_t size) -> void * {
      BlockFail * f = (BlockFail *) ctx;
      if (f->Fail(size)) {
        return nullptr;
      }
      void * p = std::malloc(size ? size : 1u);
      f->outstanding += p ? 1 : 0;
      return p;
    };
    a.calloc_fn = [](void * ctx, size_t n, size_t size) -> void * {
      BlockFail * f = (BlockFail *) ctx;
      if (f->Fail(n * size)) {
        return nullptr;
      }
      void * p = std::calloc(n ? n : 1u, size ? size : 1u);
      f->outstanding += p ? 1 : 0;
      return p;
    };
    a.realloc_fn = [](void * ctx, void * ptr, size_t size) -> void * {
      BlockFail * f = (BlockFail *) ctx;
      if (f->Fail(size)) {
        return nullptr;
      }
      void * p = std::realloc(ptr, size ? size : 1u);
      f->outstanding += p && !ptr ? 1 : 0;
      return p;
    };
    a.free_fn = [](void * ctx, void * ptr) {
      BlockFail * f = (BlockFail *) ctx;
      if (ptr) {
        f->outstanding--;
      }
      std::free(ptr);
    };
  }

  bool Fail(size_t size) {
    attempts++;
    if (!armed || size < kLarge) {
      return false;
    }
    large_seen++;
    return large_seen == fail_large_at;
  }
};

/** Load `text` (every request served), then lower it with `alloc` armed; the result of the lowering and the number of items, or -1. */
inline void Arm(BlockFail & a, bool on) {
  a.armed = on;
}
inline void Arm(Failing &, bool) {}

template <typename Alloc>
long LowerWith(Alloc & alloc, const std::string & text, const GVEC_Fonts * fonts, GVEC_Result * result, long * after_load = nullptr) {
  GVEC_Stream * stream = nullptr;
  EXPECT_EQ(gvec_stream_create_memory(text.data(), text.size(), &stream), GVEC_OK);
  GVEC_Load_Options load;
  std::memset(&load, 0, sizeof load);
  load.allocator = &alloc.a;
  GVEC_Diagnostics diagnostics;
  gvec_diagnostics_init(&diagnostics, &alloc.a);
  GVEC_Doc * doc = nullptr;
  GVEC_Result r = gvec_doc_load(stream, &load, &diagnostics, &doc);
  gvec_stream_destroy(stream);
  if (after_load) {
    *after_load = alloc.attempts;
  }
  long items = -1;
  GSHSCENE_Scene * scene = nullptr;
  GSHSCENE_List * list = nullptr;
  if (r == GVEC_OK) {
    EXPECT_EQ(gshscene_scene_create(nullptr, nullptr, nullptr, &scene), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_create(nullptr, nullptr, gshscene_scene_store(scene), &list), GSHSCENE_OK);
    GVEC_Lower_Options options;
    std::memset(&options, 0, sizeof options);
    options.store = gshscene_scene_store(scene);
    options.fonts = fonts;
    Arm(alloc, true);
    r = gvec_doc_lower_list(doc, &options, list, &diagnostics);
    Arm(alloc, false);
    if (r == GVEC_OK) {
      items = (long) gshscene_list_count(list);
    }
  }
  *result = r;
  gshscene_list_destroy(list);
  gshscene_scene_destroy(scene);
  gvec_doc_free(doc);
  gvec_diagnostics_destroy(&diagnostics);
  return items;
}

/** Fail each large request of the lowering of `text` in turn: each is out of memory or the lowering as it was, and nothing leaks. The number of large
 * requests is returned, to say that the document grew something. */
long SweepLowering(const std::string & text, const GVEC_Fonts * fonts = nullptr) {
  BlockFail base;
  GVEC_Result r;
  long items = LowerWith(base, text, fonts, &r);
  EXPECT_EQ(r, GVEC_OK);
  EXPECT_GT(items, 0) << "the document draws nothing: it does not grow what it is for";
  EXPECT_EQ(base.outstanding, 0);
  const long total = base.large_seen;
  for (long fail_at = 1; fail_at <= total; fail_at++) {
    BlockFail alloc;
    alloc.fail_large_at = fail_at;
    GVEC_Result result;
    LowerWith(alloc, text, fonts, &result);
    EXPECT_TRUE(result == GVEC_OK || result == GVEC_ERR_OOM || result == GVEC_ERR_LIMIT) << "failing block " << fail_at << ": " << gvec_result_string(result);
    EXPECT_EQ(alloc.outstanding, 0) << "leak after failing block " << fail_at;
  }
  return total;
}

std::string Root(const std::string & body) {
  return Svg("width=\"400\" height=\"200\" font-size=\"20\" font-family=\"sans-serif\"", body);
}

}  // namespace

TEST(LowerGrowth, APolygonOfManyPointsOutgrowsItsFirstCapacity) {
  std::string points;
  for (int i = 0; i < 700; i++) {
    points += std::string(i ? ", " : "") + std::to_string(i % 97) + "px " + std::to_string((i * 7) % 89) + "px";
  }
  EXPECT_GT(SweepLowering(Root("<rect width=\"100\" height=\"100\" style=\"clip-path: polygon(" + points + ")\"/>")), 1);
}

TEST(LowerGrowth, AClipOfUnionsMakesMoreTermsThanItsFirstCapacity) {
  // three shapes each cut by a union of three: nine terms
  const std::string rects = "<rect width=\"50\" height=\"50\"/><rect x=\"10\" width=\"50\" height=\"50\"/><rect x=\"20\" width=\"50\" height=\"50\"/>";
  EXPECT_GT(SweepLowering(Root("<clipPath id=\"u\">" + rects + "</clipPath>"
                               "<clipPath id=\"c\"><rect width=\"90\" height=\"90\" clip-path=\"url(#u)\"/><rect x=\"5\" width=\"90\" height=\"90\" clip-path=\"url(#u)\"/>"
                               "<rect x=\"9\" width=\"90\" height=\"90\" clip-path=\"url(#u)\"/></clipPath>"
                               "<rect width=\"100\" height=\"100\" clip-path=\"url(#c)\"/>")),
      1);
}

TEST(LowerGrowth, AClipOfTextMakesMorePiecesThanItHasChildren) {
  Fonts f;
  EXPECT_GT(SweepLowering(Root("<clipPath id=\"c\"><text x=\"10\" y=\"60\" font-size=\"40\">ABCDEFGHIJ<tspan> KLM</tspan></text></clipPath>"
                               "<rect width=\"400\" height=\"100\" clip-path=\"url(#c)\"/>"),
                f.fonts),
      1);
}

TEST(LowerGrowth, ATextOnAPathWithManyDecoratedGlyphsOutgrowsItsFirstLines) {
  Fonts f;
  EXPECT_GT(SweepLowering(Root("<path id=\"p\" d=\"M10 100 C100 20 200 180 390 100\" fill=\"none\"/>"
                               "<text style=\"text-decoration: underline line-through overline\"><textPath href=\"#p\">ABCDEFGHIJKLMNOP</textPath></text>"),
                f.fonts),
      1);
}

namespace {

std::string Base64Of(const char * path) {
  static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  FILE * f = std::fopen(path, "rb");
  EXPECT_NE(f, nullptr);
  std::vector<unsigned char> bytes;
  unsigned char buffer[4096];
  size_t n;
  while (f && (n = std::fread(buffer, 1, sizeof buffer, f)) > 0) {
    bytes.insert(bytes.end(), buffer, buffer + n);
  }
  if (f) {
    std::fclose(f);
  }
  for (size_t i = 0; i < bytes.size(); i += 3) {
    unsigned v = (unsigned) bytes[i] << 16 | (i + 1 < bytes.size() ? (unsigned) bytes[i + 1] << 8 : 0) | (i + 2 < bytes.size() ? bytes[i + 2] : 0u);
    out += table[v >> 18 & 63];
    out += table[v >> 12 & 63];
    out += i + 1 < bytes.size() ? table[v >> 6 & 63] : '=';
    out += i + 2 < bytes.size() ? table[v & 63] : '=';
  }
  return out;
}

/** Every allocation of the lowering of `text` failed in turn (every `stride`th of them): out of memory or the lowering as it was, and nothing leaks. */
void SweepEveryAllocation(const std::string & text, const GVEC_Fonts * fonts, long stride) {
  Failing base;
  GVEC_Result r;
  long loaded = 0;
  long items = LowerWith(base, text, fonts, &r, &loaded);
  ASSERT_EQ(r, GVEC_OK);
  ASSERT_GT(items, 0);
  ASSERT_EQ(base.outstanding, 0);
  for (long fail_at = loaded + 1; fail_at <= base.attempts; fail_at += stride) {
    Failing alloc;
    alloc.fail_at = fail_at;
    GVEC_Result result;
    long after_load = 0;
    const long made = LowerWith(alloc, text, fonts, &result, &after_load);
    EXPECT_TRUE(result == GVEC_OK || result == GVEC_ERR_OOM) << "failing allocation " << fail_at << ": " << gvec_result_string(result);
    if (result == GVEC_OK) {
      EXPECT_EQ(made, items) << "failing allocation " << fail_at << " was not out of memory, and the lowering is not as it was (a refusal of the text in its place?)";
    }
    EXPECT_EQ(alloc.outstanding, 0) << "leak after failing allocation " << fail_at;
  }
}

}  // namespace

TEST(LowerGrowth, AFontFaceOfTheDocumentIsLoadedThroughTheAllocatorAndEveryFailureIsOutOfMemory) {
  Fonts f;
  SweepEveryAllocation(Root("<style>@font-face { font-family: E; src: url(data:font/ttf;base64," + Base64Of("tests/data/fonts/vector-test-bold.ttf") +
                            "); }</style><text y=\"50\" font-family=\"E\">AB</text>"),
      f.fonts, 23);
}

TEST(LowerGrowth, ATextToTransformThatNeedsABlockOfItsOwnFallsBackToTheTextAsWritten) {
  Fonts f;
  std::string text(3000, 'a');
  // the transformed copy of the text is three buffers of more than a block: when one cannot be had the text is drawn as written, which is not an error
  EXPECT_GT(SweepLowering(Root("<text y=\"50\" style=\"text-transform: uppercase\">" + text + "</text>"), f.fonts), 0);
}

TEST(LowerGrowth, TheMemoOfTheFaceRulesIsTakenFromTheAllocatorAndEveryFailureIsOutOfMemory) {
  Fonts f;
  // every allocation in turn, the memo's first block of eight entries among them
  SweepEveryAllocation(Root("<style>@font-face { font-family: E; src: url(data:font/ttf;base64," + Base64Of("tests/data/fonts/vector-test-bold.ttf") +
                            "); }</style><text y=\"50\" font-family=\"E\">A</text>"),
      f.fonts, 7);
}

TEST(LowerGrowth, AWrappedTextIsLaidOutOrOutOfMemoryAtEveryAllocation) {
  Fonts f;
  SweepEveryAllocation(Root("<style>text { inline-size: 120px }</style><text y=\"50\" style=\"white-space: pre-line; overflow-wrap: break-word\">AA BB CC\nDD EEEEEEEEEEEE</text>"), f.fonts, 3);
}

TEST(LowerGrowth, ATextInAShapeIsLaidOutOrOutOfMemoryAtEveryAllocation) {
  Fonts f;
  SweepEveryAllocation(Root("<defs><circle id=\"c\" cx=\"200\" cy=\"100\" r=\"95\"/><rect id=\"s\" x=\"190\" width=\"20\" height=\"200\"/></defs>"
                            "<text style=\"font-size: 20px; shape-inside: url(#c); shape-subtract: url(#s); shape-padding: 3px; shape-margin: 2px\">A B C D E F G H I J K L M N O P</text>"),
      f.fonts, 3);
}


int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
