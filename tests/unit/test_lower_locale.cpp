/**
 * @file
 *
 * The decimal point of a number written into CSS or path data is a point, whatever the caller's locale: a document lowers to the
 * same list where printf() writes `0,5`. Each test needs such a locale, and one is made with localedef when none is installed: with
 * none it fails, as it would show nothing.
 */

#include "../lower_helpers.h"

#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "../../src/codec/svg/svg_grammar.h"
}

using namespace gvec_test;

namespace {

bool CommaHere() {
  char text[16];
  std::snprintf(text, sizeof text, "%.1f", 0.5);
  return std::string(text) == "0,5";
}

/** LC_NUMERIC in a locale with a decimal comma, while this lives. */
class Comma {
public:
  Comma() {
    for (const char * name : {"de_DE.UTF-8", "fr_FR.UTF-8", "de-DE", "German_Germany.1252"}) {
      if (std::setlocale(LC_NUMERIC, name) && CommaHere()) {
        return;
      }
    }
#ifndef _WIN32
    const char * tmp = std::getenv("TMPDIR");
    std::string path = std::string(tmp ? tmp : "/tmp") + "/gvec-locale-XXXXXX";
    std::vector<char> name(path.c_str(), path.c_str() + path.size() + 1);
    if (!mkdtemp(name.data())) {
      return;
    }
    dir_ = name.data();
    /* Under a sanitizer the runtime is preloaded, and localedef would fail on leaks of its own. */
    if (std::system(("env -u LD_PRELOAD -u LD_LIBRARY_PATH localedef -i de_DE -f UTF-8 '" + dir_ + "/de_DE.UTF-8' >/dev/null 2>&1").c_str()) == 0) {
      setenv("LOCPATH", dir_.c_str(), 1);
      std::setlocale(LC_NUMERIC, "de_DE.UTF-8");
    }
#endif
  }
  ~Comma() {
    std::setlocale(LC_NUMERIC, "C");
#ifndef _WIN32
    if (!dir_.empty()) {
      unsetenv("LOCPATH");
      EXPECT_EQ(std::system(("rm -rf '" + dir_ + "'").c_str()), 0);
    }
#endif
  }

private:
  std::string dir_;
};

} // namespace

TEST(LowerLocale, ANumberIsWrittenWithNoDecimalPoint) {
  const struct {
    double v;
    unsigned digits;
    const char * text;
  } rows[] = {
      {0.0, 9, "0"}, {-0.0, 9, "0"}, {1.0, 9, "1"}, {12.5, 9, "125e-1"}, {-0.25, 9, "-25e-2"}, {1.0 / 3.0, 9, "333333333e-9"}, {2.0 / 3.0, 10, "6666666667e-10"}, {1500.0, 9, "15e2"},
      {1e300, 9, "1e300"}, {5e-324, 17, "49406564584124654e-340"}, {-1.7976931348623157e308, 17, "-17976931348623157e292"}, {HUGE_VAL, 9, "nan"}, {-HUGE_VAL, 9, "nan"},
  };
  for (const auto & r : rows) {
    char out[GVEC_SVG_NUMBER_TEXT];
    std::memset(out, 'x', sizeof out);
    const size_t n = gvec_svg_format_number(out, r.v, r.digits);
    EXPECT_STREQ(out, r.text);
    EXPECT_EQ(n, std::strlen(r.text));
  }
}

TEST(LowerLocale, ADocumentLowersToTheSameListWhereTheDecimalPointIsAComma) {
  const struct {
    const char *name, *body, *without; /* `without`: the effect whose numbers are written, taken away */
  } cases[] = {
      {"a shape() of the clip path", "<rect width=\"100\" height=\"100\" style=\"clip-path: shape(from 0.5px 1.25px, hline to 80.5px, curve to 20px 90.5px with 33.3px 70px, line to 3px 7.5px)\"/>",
          "<rect width=\"100\" height=\"100\"/>"},
      {"a text shadow", "<text x=\"10\" y=\"50\" font-size=\"40\" font-family=\"sans-serif\" style=\"text-shadow: 1.5px 2.5px 1px red\">AB</text>",
          "<text x=\"10\" y=\"50\" font-size=\"40\" font-family=\"sans-serif\">AB</text>"},
      {"the colors of a gradient mask", "<rect width=\"100\" height=\"100\" style=\"mask-image: linear-gradient(in oklch, red, 30%, rgb(0 0 255 / 0.25))\"/>",
          "<rect width=\"100\" height=\"100\"/>"},
  };
  const char * dirs[] = {"tests/data/fonts"};
  static const GFNT_FontAlias aliases[] = {{"sans-serif", "Vector Test"}};
  GFNT_FontSet * set = nullptr;
  GVEC_Fonts * fonts = nullptr;
  GVEC_Lower_Options options;
  std::memset(&options, 0, sizeof options);
  ASSERT_EQ(gfnt_fontset_scan(dirs, 1, aliases, 1, nullptr, &set, nullptr), GFNT_OK);
  ASSERT_EQ(gvec_fonts_new(set, nullptr, &fonts), GVEC_OK);
  options.fonts = fonts;
  for (const auto & c : cases) {
    SCOPED_TRACE(c.name);
    const std::string svg = Svg("viewBox=\"0 0 100 100\" width=\"100\" height=\"100\"", c.body);
    Lowered point, comma, without;
    LowerSvg(svg, point, 0, 0, &options);
    LowerSvg(Svg("viewBox=\"0 0 100 100\" width=\"100\" height=\"100\"", c.without), without, 0, 0, &options);
    EXPECT_NE(gshscene_list_hash(point.list), gshscene_list_hash(without.list)) << "the effect is drawn with a point: two lists without it are equal as well";
    {
      Comma locale;
      EXPECT_TRUE(CommaHere()) << "no locale with a decimal comma, and localedef made none";
      LowerSvg(svg, comma, 0, 0, &options);
    }
    EXPECT_EQ(point.Refusals(), 0u);
    EXPECT_GT(point.Items(), 0u);
    EXPECT_EQ(comma.Refusals(), 0u);
    EXPECT_EQ(gshscene_list_hash(point.list), gshscene_list_hash(comma.list));
  }
  gvec_fonts_free(fonts);
  gfnt_fontset_free(set);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
