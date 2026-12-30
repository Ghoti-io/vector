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
 * @file lower_text.c
 *
 * `text`: the content of an element, spans and all, laid out with the fonts the caller gave, into glyph runs of the waist. This reads the content (the white
 * space of `xml:space`, the characters with the positions the lists give them, the style of each span) and does what is SVG's with the glyphs the paragraph
 * layout makes of each chunk (`lower_text_shape.c`): the chunk's `dx` and `dy`, `text-anchor`, `textLength`, text on a path, the decorations, the emphasis marks, and the paint.
 * A run is one face (a glyph run of the waist has one), so text that falls back to another face is several runs.
 */

#include <ghoti.io/vector/macros.h>

#include <math.h>

#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>
#include <ghoti.io/shape-geometry/along.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <ghoti.io/font/bitmap.h>
#include <ghoti.io/unicode/break.h>
#include <ghoti.io/unicode/case.h>
#include <ghoti.io/unicode/char.h>
#include <ghoti.io/unicode/utf.h>
#include <ghoti.io/font/glyph.h>
#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/font/metrics.h>
#include <ghoti.io/image/image.h>
#include <ghoti.io/shape-scene/image.h>
#include <ghoti.io/shape-geometry/arc.h>
#include <ghoti.io/shape-geometry/map.h>
#include <ghoti.io/font/shape.h>
#include <ghoti.io/font/variation.h>

#include "../svg_grammar.h"
#include "../style/svg_style.h"
#include "lower_internal.h"
#include "lower_text_types.h"

/* The most characters of one text this lowering shapes. */
#define TEXT_CHARACTERS_MAX ((size_t) 1 << 20)

/* The number a text starts with, read without the locale; false when it does not start with one. */
static bool leading_number(const char * text, double * out) {
  size_t pos = 0;
  return gvec_svg_scan_number(text, strlen(text), &pos, out, NULL);
}

static bool is_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* The names of a `font-family` value, as CSS serialises it: separated by commas, a name optionally in quotes. */
static GVEC_Result families_of(gvec_lw_ctx * ctx, const char * value, const char *** out, const bool ** out_named, size_t * count) {
  size_t length = value ? strlen(value) : 0;
  char * copy = gvec_arena_alloc(&ctx->arena, length + 1, 1);
  const char ** names = gvec_arena_array(&ctx->arena, length + 2, sizeof *names, sizeof(void *));
  bool * named = gvec_arena_array(&ctx->arena, length + 2, sizeof *named, sizeof *named);
  if (!copy || !names || !named) {
    return GVEC_ERR_OOM;
  }
  size_t n = 0;
  size_t at = 0;
  while (at < length) {
    while (at < length && (value[at] == ' ' || value[at] == ',' )) {
      at++;
    }
    if (at >= length) {
      break;
    }
    char quote = value[at] == '"' || value[at] == '\'' ? value[at] : 0;
    if (quote) {
      at++;
    }
    char * start = copy + (at);
    size_t from = at;
    while (at < length && (quote ? value[at] != quote : value[at] != ',')) {
      at++;
    }
    size_t to = at;
    if (!quote) {
      while (to > from && value[to - 1] == ' ') {
        to--;
      }
    }
    memcpy(start, value + from, to - from);
    start[to - from] = 0;
    if (to > from) {
      named[n] = quote || !gvec_lw_family_generic(start);
      names[n++] = start;
    }
    if (quote && at < length) {
      at++;
    }
  }
  *out = names;
  *out_named = named;
  *count = n;
  return GVEC_OK;
}

static double weight_of(const GVEC_Svg_Style_Value * v) {
  if (v->kind == GVEC_SVG_STYLE_NUMBER) {
    return v->number;
  }
  if (gvec_lw_keyword_is(v, "bold")) {
    return 700;
  }
  if (v->kind == GVEC_SVG_STYLE_KEYWORD && v->keyword) {
    double w;
    if (leading_number(v->keyword, &w) && w >= 1 && w <= 1000) {
      return w;
    }
  }
  return 400;
}

static double stretch_of(const GVEC_Svg_Style_Value * v) {
  static const struct {
    const char * word;
    double percent;
  } words[] = {{"ultra-condensed", 50}, {"extra-condensed", 62.5}, {"condensed", 75}, {"semi-condensed", 87.5}, {"normal", 100},
      {"semi-expanded", 112.5}, {"expanded", 125}, {"extra-expanded", 150}, {"ultra-expanded", 200},
      /* The relative keywords of CSS 2 take a step from `normal`, which is what the cascade gives a text whose parents say nothing. */
      {"narrower", 87.5}, {"wider", 112.5}};
  if (v->kind == GVEC_SVG_STYLE_NUMBER && v->number > 0) {
    return v->number;
  }
  for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
    if (gvec_lw_keyword_is(v, words[i].word)) {
      return words[i].percent;
    }
  }
  if (v->kind == GVEC_SVG_STYLE_KEYWORD && v->keyword) {
    double p;
    if (leading_number(v->keyword, &p) && p > 0) {
      return p;
    }
  }
  return 100;
}

static GVEC_Result read_style(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, GVEC_Svg_Property prop, GVEC_Svg_Style_Value * v, bool * usable) {
  return gvec_lw_read_property(ctx, inst, prop, GVEC_LOWER_STYLE, v, usable);
}

/* A property of the text group with no longhand in the style layer (`font-variant` and `font-kerning` are shorthands or not registered): the
 * value the nearest element that gives one has, in `out`, read from its attribute (when `attributes`) and from its `style`; an `inherit`
 * looks further up. False when no element gives one. */
static bool chain_value(const GVEC_Svg_Instance * inst, const char * name, bool attributes, bool inherit, char * out, size_t capacity) {
  size_t name_length = strlen(name);
  if (!inherit && gvec_svg_instance_pseudo(inst) == GVEC_PSEUDO_FIRST_LETTER) {
    return false; /* The attributes are its element's. */
  }
  for (bool first = true; inst && (first || inherit); first = false, inst = gvec_svg_instance_parent(inst)) {
    const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
    const char * found = NULL;
    size_t found_length = 0;
    /* The `font` shorthand in an element's style resets the properties it covers that this reads. */
    for (size_t i = 0; i < e->attribute_count; i++) {
      const GVEC_Svg_Attribute * a = &e->attributes[i];
      size_t n;
      const char * t = gvec_svg_attribute_raw(a, &n);
      if (a->ns || !t || strcmp(a->name, "style") != 0 || (strcmp(name, "font-kerning") != 0 && strcmp(name, "font-variant") != 0)) {
        continue;
      }
      for (size_t k = 0; k + 4 < n; k++) {
        if (strncmp(t + k, "font", 4) == 0 && (k == 0 || is_space(t[k - 1]) || t[k - 1] == ';')) {
          size_t v = k + 4;
          while (v < n && is_space(t[v])) {
            v++;
          }
          if (v < n && t[v] == ':') {
            return false;
          }
        }
      }
    }
    for (size_t i = 0; i < e->attribute_count; i++) {
      const GVEC_Svg_Attribute * a = &e->attributes[i];
      size_t n;
      const char * t = gvec_svg_attribute_raw(a, &n);
      if (a->ns || !t) {
        continue;
      }
      if (attributes && strcmp(a->name, name) == 0) {
        found = t, found_length = n;
      }
      else if (strcmp(a->name, "style") == 0) {
        for (size_t k = 0; k + name_length < n; k++) {
          if (strncmp(t + k, name, name_length) == 0 && (k == 0 || !(t[k - 1] == '-' || (t[k - 1] >= 'a' && t[k - 1] <= 'z')))) {
            size_t v = k + name_length;
            while (v < n && is_space(t[v])) {
              v++;
            }
            if (v >= n || t[v] != ':') {
              continue;
            }
            v++;
            size_t end = v;
            while (end < n && t[end] != ';') {
              end++;
            }
            found = t + v, found_length = end - v;
          }
        }
      }
    }
    if (found) {
      while (found_length && is_space(*found)) {
        found++, found_length--;
      }
      while (found_length && is_space(found[found_length - 1])) {
        found_length--;
      }
      if (!(found_length == 7 && strncmp(found, "inherit", 7) == 0)) {
        size_t n = found_length < capacity - 1 ? found_length : capacity - 1;
        memcpy(out, found, n);
        out[n] = 0;
        return true;
      }
    }
  }
  return false;
}

/* The length a `letter-spacing` or `word-spacing` of the cascade says, in user units: it comes as written (`5`, `1mm`, `5%`, `normal`). A
 * percentage is of the font size. False for what this does not read. */
bool gvec_lw_text_spacing_of(const GVEC_Svg_Instance * inst, const GVEC_Svg_Style_Value * v, double font_size, bool percent_of_font, double * out) {
  *out = 0;
  if (v->kind == GVEC_SVG_STYLE_LENGTH || v->kind == GVEC_SVG_STYLE_NUMBER) {
    *out = v->number;
    return true;
  }
  if (v->kind != GVEC_SVG_STYLE_KEYWORD || !v->keyword || gvec_lw_keyword_is(v, "normal")) {
    return v->kind != GVEC_SVG_STYLE_KEYWORD || !v->keyword || gvec_lw_keyword_is(v, "normal");
  }
  size_t length = strlen(v->keyword);
  size_t pos = 0;
  double number;
  if (!gvec_svg_scan_number(v->keyword, length, &pos, &number, NULL)) {
    return false;
  }
  const char * unit = v->keyword + pos;
  GVEC_Svg_Length l;
  l.value = number;
  if (strcmp(unit, "") == 0) {
    l.unit = GVEC_SVG_UNIT_NONE;
  }
  else if (strcmp(unit, "px") == 0) {
    l.unit = GVEC_SVG_UNIT_PX;
  }
  else if (strcmp(unit, "mm") == 0) {
    l.unit = GVEC_SVG_UNIT_MM;
  }
  else if (strcmp(unit, "cm") == 0) {
    l.unit = GVEC_SVG_UNIT_CM;
  }
  else if (strcmp(unit, "in") == 0) {
    l.unit = GVEC_SVG_UNIT_IN;
  }
  else if (strcmp(unit, "pt") == 0) {
    l.unit = GVEC_SVG_UNIT_PT;
  }
  else if (strcmp(unit, "pc") == 0) {
    l.unit = GVEC_SVG_UNIT_PC;
  }
  else if (strcmp(unit, "%") == 0) {
    double vw, vh;
    gvec_svg_instance_viewport(inst, &vw, &vh);
    *out = number * (percent_of_font ? font_size : vw) / 100.0;
    return true;
  }
  else if (strcmp(unit, "em") == 0) {
    *out = number * font_size;
    return true;
  }
  else {
    return false;
  }
  return gvec_lw_absolute_length(&l, out);
}

//-----------------------------------------------------------------------------
// The text's content: characters, each with the span it is in and the positions the lists give it
//-----------------------------------------------------------------------------


/* The baseline a keyword names: 0 alphabetic, then central, middle, hanging, mathematical, ideographic, before-edge, after-edge; -1 for the keywords
 * that name no baseline of their own (`auto`, `baseline`, `use-script`, `no-change`, `reset-size`) and for what is not one. */
static int baseline_kind(const GVEC_Svg_Style_Value * v) {
  static const struct {
    const char * word;
    int kind;
  } words[] = {{"alphabetic", 0}, {"central", 1}, {"middle", 2}, {"hanging", 3}, {"mathematical", 4}, {"ideographic", 5}, {"text-before-edge", 6},
      {"before-edge", 6}, {"text-after-edge", 7}, {"after-edge", 7}};
  for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
    if (gvec_lw_keyword_is(v, words[i].word)) {
      return words[i].kind;
    }
  }
  return -1;
}

/* Set the feature `tag` of the span to `value`; an earlier setting of it is replaced.  False when the span has more features than it keeps. */
static bool set_feature(tstyle * st, const char tag[4], uint32_t value) {
  const GFNT_Tag wanted = GFNT_TAG(tag[0], tag[1], tag[2], tag[3]);
  for (size_t i = 0; i < st->feature_count; i++) {
    if (st->features[i].tag == wanted) {
      st->features[i].value = value;
      return true;
    }
  }
  if (st->feature_count == FEATURE_MAX) {
    return false;
  }
  st->features[st->feature_count++] = (GFNT_ShapeFeature) {wanted, value, 0, GFNT_SHAPE_END};
  return true;
}

/* What each keyword of `font-variant-*` asks the face for (CSS Fonts 4, 6.4 to 6.10): the features it turns on, or off with a `no-`. */
typedef struct variant_keyword {
  const char * word;
  const char * tags[3]; ///< Up to three feature tags, NULL-ended; a `no-` keyword turns them off.
  bool on;
} variant_keyword;

static const variant_keyword kVariants[] = {
  {"common-ligatures", {"liga", "clig", NULL}, true}, {"no-common-ligatures", {"liga", "clig", NULL}, false},
  {"discretionary-ligatures", {"dlig", NULL}, true}, {"no-discretionary-ligatures", {"dlig", NULL}, false},
  {"historical-ligatures", {"hlig", NULL}, true}, {"no-historical-ligatures", {"hlig", NULL}, false},
  {"contextual", {"calt", NULL}, true}, {"no-contextual", {"calt", NULL}, false},
  {"lining-nums", {"lnum", NULL}, true}, {"oldstyle-nums", {"onum", NULL}, true},
  {"proportional-nums", {"pnum", NULL}, true}, {"tabular-nums", {"tnum", NULL}, true},
  {"diagonal-fractions", {"frac", NULL}, true}, {"stacked-fractions", {"afrc", NULL}, true},
  {"ordinal", {"ordn", NULL}, true}, {"slashed-zero", {"zero", NULL}, true},
  {"jis78", {"jp78", NULL}, true}, {"jis83", {"jp83", NULL}, true}, {"jis90", {"jp90", NULL}, true}, {"jis04", {"jp04", NULL}, true},
  {"simplified", {"smpl", NULL}, true}, {"traditional", {"trad", NULL}, true},
  {"full-width", {"fwid", NULL}, true}, {"proportional-width", {"pwid", NULL}, true}, {"ruby", {"ruby", NULL}, true},
};

/* The words of a computed `font-variant-*` value, each applied. `none` of the ligatures turns off every ligature. */
static bool apply_variant_words(tstyle * st, const char * text) {
  const char * p = text;
  while (*p) {
    while (*p == ' ') {
      p++;
    }
    const char * end = p;
    while (*end && *end != ' ') {
      end++;
    }
    const size_t n = (size_t) (end - p);
    if (n == 4 && strncmp(p, "none", 4) == 0) {
      static const char * const ligatures[] = {"liga", "clig", "dlig", "hlig", "calt"};
      for (size_t k = 0; k < sizeof ligatures / sizeof ligatures[0]; k++) {
        if (!set_feature(st, ligatures[k], 0)) {
          return false;
        }
      }
    }
    /* `font-variant-caps` and `font-variant-position` go to the shaper as what they ask for, not as features: whether the face has them, CSS's
     * fallbacks and the synthetic forms are decided there, for every run alike (font's GFNT_ShapeCaps). */
    static const struct {
      const char * word;
      GFNT_ShapeCaps caps;
    } caps_words[] = {{"small-caps", GFNT_CAPS_SMALL}, {"all-small-caps", GFNT_CAPS_ALL_SMALL}, {"petite-caps", GFNT_CAPS_PETITE},
        {"all-petite-caps", GFNT_CAPS_ALL_PETITE}, {"unicase", GFNT_CAPS_UNICASE}, {"titling-caps", GFNT_CAPS_TITLING}};
    for (size_t k = 0; n && k < sizeof caps_words / sizeof caps_words[0]; k++) {
      if (strlen(caps_words[k].word) == n && strncmp(caps_words[k].word, p, n) == 0) {
        st->caps = caps_words[k].caps;
      }
    }
    if (n == 3 && strncmp(p, "sub", 3) == 0) {
      st->position = GFNT_POSITION_SUB;
    }
    else if (n == 5 && strncmp(p, "super", 5) == 0) {
      st->position = GFNT_POSITION_SUPER;
    }
    for (size_t k = 0; n && k < sizeof kVariants / sizeof kVariants[0]; k++) {
      if (strlen(kVariants[k].word) == n && strncmp(kVariants[k].word, p, n) == 0) {
        for (size_t j = 0; kVariants[k].tags[j]; j++) {
          if (!set_feature(st, kVariants[k].tags[j], kVariants[k].on ? 1u : 0u)) {
            return false;
          }
        }
      }
    }
    p = end;
  }
  return true;
}

/* The integers an `@font-feature-values` rule gives `name` of a feature type, for the first family of the span that defines it; NULL when none does
 * (a name no rule defines is ignored, CSS Fonts 4, 6.4). */
static const GMARK_CSS_Feature_Value * feature_value(gvec_lw_ctx * ctx, const tstyle * st, GMARK_CSS_Feature_Type type, const char * name, size_t length) {
  for (size_t f = 0; f < st->family_count; f++) {
    const GMARK_CSS_Feature_Values * values = gvec_svg_style_feature_values(ctx->style, st->families[f], strlen(st->families[f]));
    if (!values) {
      continue;
    }
    for (size_t i = values->value_count[type]; i > 0; i--) {
      const GMARK_CSS_Feature_Value * v = &values->values[type][i - 1];
      if (v->name.length == length && memcmp(v->name.data, name, length) == 0) {
        return v;
      }
    }
  }
  return NULL;
}

/* The words of a computed `font-variant-alternates`: `historical-forms`, and `stylistic()`, `styleset()`, `character-variant()`, `swash()`,
 * `ornaments()` and `annotation()` of the names an `@font-feature-values` rule defines, each turned into the feature it stands for. False when the
 * span keeps no more features. */
static bool apply_alternates(gvec_lw_ctx * ctx, tstyle * st, const char * text) {
  const char * p = text;
  while (*p) {
    while (*p == ' ') {
      p++;
    }
    const char * word = p;
    while (*p && *p != ' ' && *p != '(') {
      p++;
    }
    const size_t word_length = (size_t) (p - word);
    if (word_length == 0) {
      break;
    }
    if (*p != '(') {
      if (word_length == 16 && strncmp(word, "historical-forms", 16) == 0 && !set_feature(st, "hist", 1u)) {
        return false;
      }
      continue;
    }
    const char * args = p + 1;
    const char * close = strchr(args, ')');
    if (!close) {
      break;
    }
    GMARK_CSS_Feature_Type type;
    const char * tag = NULL;
    if (word_length == 9 && strncmp(word, "stylistic", 9) == 0) {
      type = GMARK_CSS_FEATURE_STYLISTIC, tag = "salt";
    }
    else if (word_length == 8 && strncmp(word, "styleset", 8) == 0) {
      type = GMARK_CSS_FEATURE_STYLESET;
    }
    else if (word_length == 17 && strncmp(word, "character-variant", 17) == 0) {
      type = GMARK_CSS_FEATURE_CHARACTER_VARIANT;
    }
    else if (word_length == 5 && strncmp(word, "swash", 5) == 0) {
      type = GMARK_CSS_FEATURE_SWASH, tag = "swsh";
    }
    else if (word_length == 9 && strncmp(word, "ornaments", 9) == 0) {
      type = GMARK_CSS_FEATURE_ORNAMENTS, tag = "ornm";
    }
    else if (word_length == 10 && strncmp(word, "annotation", 10) == 0) {
      type = GMARK_CSS_FEATURE_ANNOTATION, tag = "nalt";
    }
    else {
      p = close + 1;
      continue;
    }
    /* the names, separated by commas (a name may be quoted by the engine's writing; it is compared as the rule wrote it) */
    const char * n = args;
    while (n < close) {
      while (n < close && (*n == ' ' || *n == ',')) {
        n++;
      }
      const char * end = n;
      while (end < close && *end != ' ' && *end != ',') {
        end++;
      }
      if (end > n) {
        const GMARK_CSS_Feature_Value * v = feature_value(ctx, st, type, n, (size_t) (end - n));
        if (v && v->value_count > 0) {
          if (tag) {
            if (!set_feature(st, tag, v->values[0])) {
              return false;
            }
          }
          else if (type == GMARK_CSS_FEATURE_STYLESET) {
            for (size_t k = 0; k < v->value_count; k++) {
              if (v->values[k] >= 1 && v->values[k] <= 20) {
                char name[5];
                snprintf(name, sizeof name, "ss%02u", (unsigned) v->values[k]);
                if (!set_feature(st, name, 1u)) {
                  return false;
                }
              }
            }
          }
          else if (v->values[0] >= 1 && v->values[0] <= 99) {
            char name[5];
            snprintf(name, sizeof name, "cv%02u", (unsigned) v->values[0]);
            if (!set_feature(st, name, v->value_count > 1 ? v->values[1] : 1u)) {
              return false;
            }
          }
        }
      }
      n = end;
    }
    p = close + 1;
  }
  return true;
}

/* The OpenType features a span asks for, from the cascade: `font-kerning`, the `font-variant-*` longhands (which the `font-variant` shorthand
 * sets), then `font-feature-settings`, which has the last word. */
static GVEC_Result read_features(tctx * t, const GVEC_Svg_Instance * inst, tstyle * st) {
  gvec_lw_ctx * ctx = t->lw;
  st->feature_count = 0;
  st->caps = GFNT_CAPS_NORMAL;
  st->position = GFNT_POSITION_NORMAL;
  bool fits = true;
  static const GVEC_Svg_Property longhands[] = {GVEC_SVG_PROP_FONT_VARIANT_LIGATURES, GVEC_SVG_PROP_FONT_VARIANT_CAPS,
      GVEC_SVG_PROP_FONT_VARIANT_NUMERIC, GVEC_SVG_PROP_FONT_VARIANT_EAST_ASIAN, GVEC_SVG_PROP_FONT_VARIANT_POSITION};
  /* the `kerning` attribute of SVG 1.1 comes first: a `font-kerning` of the style beats it */
  char legacy[32];
  if (chain_value(inst, "kerning", true, true, legacy, sizeof legacy) && strcmp(legacy, "0") == 0) {
    fits = fits && set_feature(st, "kern", 0);
  }
  GVEC_Svg_Style_Value v;
  bool ok;
  GVEC_Result r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_KERNING, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  if (v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword) {
    if (strcmp(v.keyword, "none") == 0) {
      fits = fits && set_feature(st, "kern", 0);
    }
    else if (strcmp(v.keyword, "normal") == 0) {
      fits = fits && set_feature(st, "kern", 1);
    }
  }
  for (size_t k = 0; k < sizeof longhands / sizeof longhands[0]; k++) {
    r = read_style(ctx, inst, longhands[k], &v, &ok);
    if (r != GVEC_OK || !ok) {
      t->refused = true;
      return r;
    }
    if (v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword) {
      fits = fits && apply_variant_words(st, v.keyword);
    }
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_VARIANT_ALTERNATES, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  if (v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword && strcmp(v.keyword, "normal") != 0) {
    fits = fits && apply_alternates(ctx, st, v.keyword);
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_FEATURE_SETTINGS, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  if (v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword && strcmp(v.keyword, "normal") != 0) {
    /* `"tag" value, "tag" value`: the value is a number, or absent (on); `on` and `off` are written as 1 and 0 */
    const char * p = v.keyword;
    while (*p) {
      while (*p == ' ' || *p == ',') {
        p++;
      }
      if (*p != '"') {
        break;
      }
      const char * tag = p + 1;
      const char * close = strchr(tag, '"');
      if (!close || close - tag != 4) {
        break;
      }
      p = close + 1;
      while (*p == ' ') {
        p++;
      }
      uint32_t value = 1;
      if (*p >= '0' && *p <= '9') {
        value = 0;
        while (*p >= '0' && *p <= '9') {
          value = value * 10u + (uint32_t) (*p++ - '0');
        }
      }
      else if (strncmp(p, "off", 3) == 0) {
        value = 0;
        p += 3;
      }
      else if (strncmp(p, "on", 2) == 0) {
        p += 2;
      }
      fits = fits && set_feature(st, tag, value);
    }
  }
  if (!fits) {
    t->refused = true;
    return gvec_lw_refuse(ctx, gvec_svg_instance_element(inst), GVEC_LOWER_LIMIT, "the text asks for more font features than the lowering keeps");
  }
  return GVEC_OK;
}

/* Whether the `n` bytes at `word` are the keyword `keyword`. */
static bool word_is(const char * word, size_t n, const char * keyword) {
  return strlen(keyword) == n && strncmp(word, keyword, n) == 0;
}

/* `text-autospace`, `text-autospace-size` and `text-spacing-trim` (CSS Text 4), as the computed values the style layer gives them (it validates their grammars; the computed
 * value of `text-autospace` is its keywords in the order of the grammar, that of `text-spacing-trim` is `auto`, `trim-all` or the three keywords of its positions, and that of
 * `text-autospace-size` is a number). They are kept in the element's style, and each span of the paragraph layout gets its element's (lower_text_shape.c). */
static GVEC_Result read_spacing(tctx * t, const GVEC_Svg_Instance * inst, tstyle * st) {
  GVEC_Svg_Style_Value v;
  bool ok;
  /* `normal | <autospace> | auto`; `normal` is `ideograph-alpha ideograph-numeric`, and `insert` and `replace` alone mean `normal` with them. */
  st->autospace = AUTOSPACE_IDEOGRAPH_ALPHA | AUTOSPACE_IDEOGRAPH_NUMERIC;
  GVEC_Result r = read_style(t->lw, inst, GVEC_SVG_PROP_TEXT_AUTOSPACE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  if (v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword) {
    unsigned bits = 0;
    bool keywords = false;
    for (const char * k = v.keyword; *k;) {
      while (*k == ' ') {
        k++;
      }
      const char * word = k;
      while (*k && *k != ' ') {
        k++;
      }
      const size_t n = (size_t) (k - word);
      if (word_is(word, n, "auto")) {
        bits = AUTOSPACE_AUTO;
        keywords = true;
      }
      else if (word_is(word, n, "no-autospace")) {
        bits = 0;
        keywords = true;
      }
      else if (word_is(word, n, "ideograph-alpha")) {
        bits |= AUTOSPACE_IDEOGRAPH_ALPHA;
        keywords = true;
      }
      else if (word_is(word, n, "ideograph-numeric")) {
        bits |= AUTOSPACE_IDEOGRAPH_NUMERIC;
        keywords = true;
      }
      else if (word_is(word, n, "punctuation")) {
        bits |= AUTOSPACE_PUNCTUATION;
        keywords = true;
      }
      else if (word_is(word, n, "replace")) {
        bits |= AUTOSPACE_REPLACE;
      }
    }
    if (keywords) {
      st->autospace = bits;
    }
    else {
      st->autospace |= bits;
    }
  }
  if (st->autospace & AUTOSPACE_PUNCTUATION) {
    /* The pinned text gives `punctuation` only as "narrow no-break space (U+202F) and no-break space (U+00A0) is inserted where required by French typographic guidelines"
     * and the guidelines are an archived page that is not part of the pin: the rules would be written from memory. Neither pinned browser has the value. It is refused, not
     * drawn as another value of the property. */
    t->refused = true;
    return gvec_lw_refuse(t->lw, gvec_svg_instance_element(inst), GVEC_LOWER_TEXT,
        "text-autospace: punctuation (CSS Text 4 defines it only by the French typographic guidelines, which are outside the specification this follows)");
  }
  /* `<number [0,∞]>`, initial 0.125: the amount of space as a multiple of 1ic. A value of the style layer is always inside the grammar. */
  r = read_style(t->lw, inst, GVEC_SVG_PROP_TEXT_AUTOSPACE_SIZE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->autospace_size = v.kind == GVEC_SVG_STYLE_NUMBER ? v.number : 0.125;
  /* `normal | auto | trim-both | space-all | trim-all | [ trim-start | space-start | space-first ] || [ trim-adjacent | space-adjacent ] || [ trim-end | space-end | allow-end ]`,
   * computed as `auto`, `trim-all` or one keyword for each of the three positions. */
  st->trim_kind = TRIM_KEYWORDS;
  st->trim_start = TRIM_START_SPACE;
  st->trim_adjacent = TRIM_ADJACENT_TRIM;
  st->trim_end = TRIM_END_ALLOW;
  r = read_style(t->lw, inst, GVEC_SVG_PROP_TEXT_SPACING_TRIM, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  if (v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword) {
    if (strcmp(v.keyword, "auto") == 0) {
      st->trim_kind = TRIM_AUTO;
    }
    else if (strcmp(v.keyword, "trim-all") == 0) {
      st->trim_kind = TRIM_ALL;
    }
    else {
      for (const char * k = v.keyword; *k;) {
        while (*k == ' ') {
          k++;
        }
        const char * word = k;
        while (*k && *k != ' ') {
          k++;
        }
        const size_t n = (size_t) (k - word);
        if (word_is(word, n, "trim-start")) {
          st->trim_start = TRIM_START_TRIM;
        }
        else if (word_is(word, n, "space-start")) {
          st->trim_start = TRIM_START_SPACE;
        }
        else if (word_is(word, n, "space-first")) {
          st->trim_start = TRIM_START_SPACE_FIRST;
        }
        else if (word_is(word, n, "trim-adjacent")) {
          st->trim_adjacent = TRIM_ADJACENT_TRIM;
        }
        else if (word_is(word, n, "space-adjacent")) {
          st->trim_adjacent = TRIM_ADJACENT_SPACE;
        }
        else if (word_is(word, n, "trim-end")) {
          st->trim_end = TRIM_END_TRIM;
        }
        else if (word_is(word, n, "space-end")) {
          st->trim_end = TRIM_END_SPACE;
        }
        else if (word_is(word, n, "allow-end")) {
          st->trim_end = TRIM_END_ALLOW;
        }
      }
    }
  }
  return GVEC_OK;
}

/* The axes a span sets by hand: `font-variation-settings` (`"wght" 650, "wdth" 80`, or `normal`), and `font-optical-sizing`. The axes the font
 * matching sets (weight, width, slant, italic, and the optical size from the font's size) are the face's, found when its location is made. */
static GVEC_Result read_variations(tctx * t, const GVEC_Svg_Instance * inst, tstyle * st) {
  gvec_lw_ctx * ctx = t->lw;
  st->var_count = 0;
  st->optical_none = false;
  GVEC_Svg_Style_Value v;
  bool ok;
  GVEC_Result r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_OPTICAL_SIZING, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->optical_none = gvec_lw_keyword_is(&v, "none");
  r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_VARIATION_SETTINGS, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  if (v.kind != GVEC_SVG_STYLE_KEYWORD || !v.keyword || strcmp(v.keyword, "normal") == 0) {
    return GVEC_OK;
  }
  const char * p = v.keyword;
  while (*p) {
    while (*p == ' ' || *p == ',') {
      p++;
    }
    if (*p != '"' && *p != '\'') {
      break;
    }
    const char quote = *p;
    const char * tag = p + 1;
    const char * close = strchr(tag, quote);
    if (!close || close - tag != 4) {
      break;
    }
    p = close + 1;
    while (*p == ' ') {
      p++;
    }
    double value;
    if (!leading_number(p, &value)) {
      break; /* A setting with no number is not one (CSS Fonts 4: the declaration is invalid). */
    }
    while (*p && *p != ',' && *p != ' ') {
      p++;
    }
    const GFNT_Tag wanted = GFNT_TAG(tag[0], tag[1], tag[2], tag[3]);
    size_t k = 0;
    while (k < st->var_count && st->var_tags[k] != wanted) {
      k++; /* A later setting of an axis replaces an earlier one. */
    }
    if (k == st->var_count) {
      if (st->var_count == VARIATION_MAX) {
        t->refused = true;
        return gvec_lw_refuse(ctx, gvec_svg_instance_element(inst), GVEC_LOWER_LIMIT, "the text sets more font variations than the lowering keeps");
      }
      st->var_count++;
    }
    st->var_tags[k] = wanted;
    st->var_values[k] = value;
  }
  return GVEC_OK;
}

/* The content language of a BCP 47 tag, as the paragraph layout's rules take it (they treat the colon and dot marks of CJK text by it under `text-spacing-trim`, and Japanese
 * has its own phrase model): the primary language subtag `ja`, `ko` or `zh`, and for `zh` the script (`Hant` is Traditional Chinese, `Hans` Simplified), else the region (Taiwan,
 * Hong Kong and Macao are Traditional, every other region Simplified), else Simplified, which is also what the layout reads where no language is given. A tag with another
 * primary subtag (`kok`, which begins with the letters of Korean, among them) gives none. The subtags are compared without regard to case, and `_` is read as `-`. */
static GLAYINLINE_ContentLanguage content_language_of(const char * tag, size_t n) {
  size_t k = 0;
  while (k < n && tag[k] != '-' && tag[k] != '_') {
    k++;
  }
  if (k == 2 && strncasecmp(tag, "ja", 2) == 0) {
    return GLAYINLINE_CONTENT_LANGUAGE_JAPANESE;
  }
  if (k == 2 && strncasecmp(tag, "ko", 2) == 0) {
    return GLAYINLINE_CONTENT_LANGUAGE_KOREAN;
  }
  if (k != 2 || strncasecmp(tag, "zh", 2) != 0) {
    return GLAYINLINE_CONTENT_LANGUAGE_UNSPECIFIED;
  }
  bool traditional_region = false;
  for (size_t at = k; at < n;) {
    size_t end = at + 1; /* the subtag after the separator at `at` */
    while (end < n && tag[end] != '-' && tag[end] != '_') {
      end++;
    }
    const char * sub = tag + at + 1;
    const size_t len = end - at - 1;
    if (len == 1) {
      break; /* a singleton begins an extension or a private use: nothing after it is a script or a region */
    }
    if (len == 4 && strncasecmp(sub, "Hant", 4) == 0) {
      return GLAYINLINE_CONTENT_LANGUAGE_CHINESE_TRADITIONAL;
    }
    if (len == 4 && strncasecmp(sub, "Hans", 4) == 0) {
      return GLAYINLINE_CONTENT_LANGUAGE_CHINESE_SIMPLIFIED;
    }
    if (len == 2 && (strncasecmp(sub, "TW", 2) == 0 || strncasecmp(sub, "HK", 2) == 0 || strncasecmp(sub, "MO", 2) == 0)) {
      traditional_region = true; /* a script, if there is one, says more: the loop goes on to find it */
    }
    at = end;
  }
  return traditional_region ? GLAYINLINE_CONTENT_LANGUAGE_CHINESE_TRADITIONAL : GLAYINLINE_CONTENT_LANGUAGE_CHINESE_SIMPLIFIED;
}

/* The language tag of a span: `xml:lang`, or `lang`, of the nearest element that has either; NULL where there is none, which an empty one says. */
static const char * language_tag(const GVEC_Svg_Instance * inst, size_t * n) {
  *n = 0;
  for (; inst; inst = gvec_svg_instance_parent(inst)) {
    const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
    const GVEC_Svg_Attribute * a = gvec_svg_element_find_attribute(e, "xml:lang");
    if (!a) {
      a = gvec_svg_element_find_attribute(e, "lang");
    }
    if (a) {
      const char * tag = gvec_svg_attribute_raw(a, n);
      return *n ? tag : NULL;
    }
  }
  return NULL;
}

/* Whether the primary subtag of a language tag is the two letters of `language`. */
static bool primary_language_is(const char * tag, size_t n, const char * language) {
  return n >= 2 && strncasecmp(tag, language, 2) == 0 && (n == 2 || tag[2] == '-' || tag[2] == '_');
}

/* The language of a span as the OpenType language
 * system the shaper and the face matching take, the content language the layout's rules of CJK text take, and the case tailoring its rules give (Turkish and Azerbaijani,
 * Lithuanian). */
static void read_language(const GVEC_Svg_Instance * inst, tstyle * st) {
  st->language = 0;
  st->content_language = GLAYINLINE_CONTENT_LANGUAGE_UNSPECIFIED;
  st->tailoring = GUNI_LANG_NONE;
  size_t n;
  const char * tag = language_tag(inst, &n);
  if (!tag) {
    return;
  }
  GFNT_Tag script = 0, language = 0;
  bool found = false;
  if (gfnt_language_from_bcp47(tag, n, &script, &language, &found) == GFNT_OK && found) {
    st->language = language;
  }
  st->content_language = content_language_of(tag, n);
  if (primary_language_is(tag, n, "tr") || primary_language_is(tag, n, "az")) {
    st->tailoring = GUNI_LANG_TURKIC;
  }
  else if (primary_language_is(tag, n, "lt")) {
    st->tailoring = GUNI_LANG_LITHUANIAN;
  }
}

/* Whether the content language of an element is Dutch. */
static bool dutch(const GVEC_Svg_Instance * inst) {
  size_t n;
  const char * tag = language_tag(inst, &n);
  return tag && primary_language_is(tag, n, "nl");
}

/*
 * `text-emphasis-style`, `-position` and `-color` (CSS Text Decoration 4, "Additional Controls for Emphasis Marks"), inherited. The cascade gives the
 * style with its shape resolved (`filled` alone is `filled circle` in horizontal text and `filled sesame` in vertical, as the module says), or a quoted
 * string, of which the first grapheme cluster is kept. `currentcolor` is the waist's foreground, as `color`'s is.
 */
static GVEC_Result read_emphasis(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, tstyle * st) {
  GVEC_Svg_Style_Value v;
  bool ok;
  st->emphasis = 0;
  st->emphasis_open = false;
  st->emphasis_length = 0;
  st->emphasis_under = false;
  st->emphasis_left = false;
  memset(&st->emphasis_color, 0, sizeof st->emphasis_color);
  st->emphasis_color.kind = GVEC_SVG_COLOR_FOREGROUND;
  st->emphasis_color.color.rgba[3] = 1;
  GVEC_Result r = read_style(ctx, inst, GVEC_SVG_PROP_TEXT_EMPHASIS_STYLE, &v, &ok);
  if (r != GVEC_OK) {
    return r;
  }
  if (!ok || v.kind != GVEC_SVG_STYLE_KEYWORD || !v.keyword || strcmp(v.keyword, "none") == 0) {
    return GVEC_OK;
  }
  const char * k = v.keyword;
  if (k[0] == '"' || k[0] == '\'') {
    /* A string, as CSS serializes it: quoted, a quote or a backslash escaped by a backslash. */
    const char quote = k[0];
    const size_t n = strlen(k);
    uint32_t cps[sizeof st->emphasis_text / sizeof st->emphasis_text[0]];
    size_t count = 0;
    for (size_t i = 1; i < n && k[i] != quote && count < sizeof cps / sizeof cps[0];) {
      if (k[i] == '\\' && i + 1 < n) {
        i++;
      }
      uint32_t cp = 0;
      size_t used = guni_utf8_decode(k + i, n - i, &cp, NULL);
      if (used == 0) {
        break;
      }
      cps[count++] = cp;
      i += used;
    }
    if (count == 0) {
      return GVEC_OK;
    }
    /* The first grapheme cluster (UAX #29). */
    GUNI_BreakIter it;
    guni_break_iter_init_codepoints(&it, NULL, cps, count);
    size_t at = 0;
    while (guni_break_iter_next(&it, &at) && at == 0) {
    }
    count = at > 0 && at < count ? at : count;
    memcpy(st->emphasis_text, cps, count * sizeof cps[0]);
    st->emphasis_length = count;
    st->emphasis = EMPH_STRING;
  }
  else {
    static const struct {
      const char * word;
      int shape;
    } shapes[] = {{"dot", EMPH_DOT}, {"circle", EMPH_CIRCLE}, {"double-circle", EMPH_DOUBLE_CIRCLE}, {"triangle", EMPH_TRIANGLE}, {"sesame", EMPH_SESAME}};
    const char * p = k;
    while (*p) {
      while (*p == ' ') {
        p++;
      }
      const char * end = p;
      while (*end && *end != ' ') {
        end++;
      }
      const size_t n = (size_t) (end - p);
      if (n == 4 && strncmp(p, "open", 4) == 0) {
        st->emphasis_open = true;
      }
      for (size_t i = 0; i < sizeof shapes / sizeof shapes[0]; i++) {
        if (strlen(shapes[i].word) == n && strncmp(shapes[i].word, p, n) == 0) {
          st->emphasis = shapes[i].shape;
        }
      }
      p = end;
    }
    if (!st->emphasis) {
      st->emphasis = EMPH_CIRCLE; /* `filled` or `open` alone, where the cascade left the shape to the writing mode */
    }
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_TEXT_EMPHASIS_POSITION, &v, &ok);
  if (r != GVEC_OK) {
    return r;
  }
  if (ok && v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword) {
    st->emphasis_under = strstr(v.keyword, "under") != NULL;
    st->emphasis_left = strstr(v.keyword, "left") != NULL;
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_TEXT_EMPHASIS_COLOR, &v, &ok);
  if (r != GVEC_OK) {
    return r;
  }
  if (ok && v.kind == GVEC_SVG_STYLE_COLOR) {
    st->emphasis_color = v.color;
  }
  return GVEC_OK;
}

static GVEC_Result span_style(tctx * t, const GVEC_Svg_Instance * inst, const tstyle * parent, uint32_t * index) {
  gvec_lw_ctx * ctx = t->lw;
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  if (t->style_count == t->style_capacity) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the text has more spans than the lowering keeps");
  }
  tstyle * st = &t->styles[t->style_count];
  memset(st, 0, sizeof *st);
  st->inst = inst;
  st->parent = parent ? (uint32_t) (parent - t->styles) : TSTYLE_ROOT;
  st->depth = parent ? parent->depth + 1 : 0;
  GVEC_Svg_Style_Value v;
  bool ok;
  GVEC_Result r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_FAMILY, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  r = families_of(ctx, v.kind == GVEC_SVG_STYLE_KEYWORD ? v.keyword : NULL, &st->families, &st->family_named, &st->family_count);
  if (r != GVEC_OK) {
    return r;
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_SIZE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->size = v.kind == GVEC_SVG_STYLE_LENGTH || v.kind == GVEC_SVG_STYLE_NUMBER ? v.number : 12;
  r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_WEIGHT, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->weight = weight_of(&v);
  r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_STYLE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->italic = gvec_lw_keyword_is(&v, "italic") ? 1 : (v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword && strncmp(v.keyword, "oblique", 7) == 0) ? 2 : 0;
  st->oblique = 14;
  if (st->italic == 2 && v.keyword[7] == ' ') {
    double angle;
    if (leading_number(v.keyword + 8, &angle)) {
      st->oblique = angle < -90 ? -90 : angle > 90 ? 90 : angle;
    }
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_SYNTHESIS_STYLE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->italic_not_oblique = gvec_lw_keyword_is(&v, "oblique-only");
  st->synthesis_style = !gvec_lw_keyword_is(&v, "none") && !(gvec_lw_keyword_is(&v, "oblique-only") && st->italic != 2);
  r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_SYNTHESIS_WEIGHT, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->synthesis_weight = !gvec_lw_keyword_is(&v, "none");
  /* `font-synthesis-small-caps` and `font-synthesis-position` (CSS Fonts 4): `none` forbids the shaper's synthetic forms. */
  st->forbid_synthesis = 0;
  r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_SYNTHESIS_SMALL_CAPS, &v, &ok);
  if (r != GVEC_OK) {
    return r;
  }
  if (ok && gvec_lw_keyword_is(&v, "none")) {
    st->forbid_synthesis |= GFNT_SYNTHESIS_NO_SMALL_CAPS;
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_SYNTHESIS_POSITION, &v, &ok);
  if (r != GVEC_OK) {
    return r;
  }
  if (ok && gvec_lw_keyword_is(&v, "none")) {
    st->forbid_synthesis |= GFNT_SYNTHESIS_NO_POSITION;
  }
  r = read_emphasis(ctx, inst, st);
  if (r != GVEC_OK) {
    return r;
  }
  /* `text-combine-upright` (CSS Writing Modes 4): `none`, `all`, or `digits` and an integer of 2 to 4 (2 when it is left out). */
  st->combine = 0;
  r = read_style(ctx, inst, GVEC_SVG_PROP_TEXT_COMBINE_UPRIGHT, &v, &ok);
  if (r != GVEC_OK) {
    return r;
  }
  if (ok && v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword) {
    if (strcmp(v.keyword, "all") == 0) {
      st->combine = 1;
    }
    else if (strncmp(v.keyword, "digits", 6) == 0) {
      const int n = v.keyword[6] == ' ' && v.keyword[7] >= '0' && v.keyword[7] <= '9' && v.keyword[8] == 0 ? v.keyword[7] - '0' : 2;
      st->combine = n >= 2 && n <= 4 ? n : 2;
    }
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_TEXT_ORIENTATION, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->orientation = gvec_lw_keyword_is(&v, "upright") ? 1 : gvec_lw_keyword_is(&v, "sideways") || gvec_lw_keyword_is(&v, "sideways-right") ? 2 : 0;
  r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_STRETCH, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->width = stretch_of(&v);
  r = read_style(ctx, inst, GVEC_SVG_PROP_TEXT_ANCHOR, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->anchor = gvec_lw_keyword_is(&v, "middle") ? 0.5 : gvec_lw_keyword_is(&v, "end") ? 1.0 : 0.0;
  r = read_style(ctx, inst, GVEC_SVG_PROP_VISIBILITY, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->visible = !(gvec_lw_keyword_is(&v, "hidden") || gvec_lw_keyword_is(&v, "collapse"));
  r = read_style(ctx, inst, GVEC_SVG_PROP_LETTER_SPACING, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  bool good = gvec_lw_text_spacing_of(inst, &v, st->size, false, &st->letter_spacing);
  if (good) {
    r = read_style(ctx, inst, GVEC_SVG_PROP_WORD_SPACING, &v, &ok);
    if (r != GVEC_OK || !ok) {
      t->refused = true;
      return r;
    }
    good = gvec_lw_text_spacing_of(inst, &v, st->size, false, &st->word_spacing);
  }
  if (!good) {
    t->refused = true;
    return gvec_lw_refuse(ctx, gvec_svg_instance_element(inst), GVEC_LOWER_TEXT, "a letter-spacing or word-spacing in a unit this does not read");
  }
  /* `line-height`: a number is a factor of the font size, a length or a percentage the height itself; `normal` (and what this does not read) is the face's. */
  r = read_style(ctx, inst, GVEC_SVG_PROP_LINE_HEIGHT, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->line_normal = true;
  if (v.kind == GVEC_SVG_STYLE_NUMBER && v.number >= 0) {
    st->line_normal = false;
    st->line_height = v.number * st->size;
  }
  else if (v.kind == GVEC_SVG_STYLE_LENGTH && v.number >= 0) {
    st->line_normal = false;
    st->line_height = v.number;
  }
  else if (v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword && !gvec_lw_keyword_is(&v, "normal")) {
    size_t at = 0;
    double number;
    if (gvec_svg_scan_number(v.keyword, strlen(v.keyword), &at, &number, NULL) && number >= 0) {
      if (v.keyword[at] == 0) {
        st->line_normal = false;
        st->line_height = number * st->size;
      }
      else if (gvec_lw_text_spacing_of(inst, &v, st->size, true, &st->line_height)) {
        st->line_normal = false;
      }
    }
  }
  /* `tab-size`: a number is of the text element's spaces, a length is itself; what this does not read is the initial value. */
  r = read_style(ctx, inst, GVEC_SVG_PROP_TAB_SIZE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->tab_size = 8;
  st->tab_length = false;
  if (v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword) {
    size_t at = 0;
    double number;
    if (gvec_svg_scan_number(v.keyword, strlen(v.keyword), &at, &number, NULL) && number >= 0) {
      if (v.keyword[at] == 0) {
        st->tab_size = number;
      }
      else if (gvec_lw_text_spacing_of(inst, &v, st->size, true, &number)) {
        st->tab_size = number;
        st->tab_length = true;
      }
    }
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_DIRECTION, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->rtl = gvec_lw_keyword_is(&v, "rtl");
  r = read_style(ctx, inst, GVEC_SVG_PROP_UNICODE_BIDI, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  /* The property is not inherited, and an override holds what is inside the element: a span that opens no level of its own is in its parent's. */
  st->bidi_override = gvec_lw_keyword_is(&v, "normal") ? parent && parent->bidi_override : v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword && strstr(v.keyword, "override") != NULL;
  st->transform = 0;
  st->full_width = false;
  r = read_style(ctx, inst, GVEC_SVG_PROP_TEXT_TRANSFORM, &v, &ok);
  if (r != GVEC_OK) {
    return r;
  }
  if (ok && v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword) {
    for (const char * k = v.keyword; *k;) {
      while (*k == ' ') {
        k++;
      }
      const char * word = k;
      while (*k && *k != ' ') {
        k++;
      }
      size_t n = (size_t) (k - word);
      st->transform = n == 9 && !strncmp(word, "uppercase", 9) ? 1 : n == 9 && !strncmp(word, "lowercase", 9) ? 2 : n == 10 && !strncmp(word, "capitalize", 10) ? 3 : st->transform;
      st->full_width = st->full_width || (n == 10 && !strncmp(word, "full-width", 10));
    }
  }
  st->size_adjust = 0;
  r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_SIZE_ADJUST, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  if (v.kind == GVEC_SVG_STYLE_NUMBER || v.kind == GVEC_SVG_STYLE_LENGTH) {
    st->size_adjust = v.number > 0 && v.number - v.number == 0 ? v.number : 0;
  }
  else if (v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword) {
    /* `ex-height 0.5` is the x-height ratio of the default metric; `from-font` keeps each face's own, which changes nothing. */
    const char * k = v.keyword;
    double ratio;
    if (strncmp(k, "ex-height ", 10) == 0 && leading_number(k + 10, &ratio) && ratio > 0 && ratio - ratio == 0) {
      st->size_adjust = ratio;
    }
  }
  /* The features: `font-kerning` (a presentation attribute of it is ignored, as the references do, and `kerning` of 0 is the same), the
   * `font-variant-*` longhands and `font-feature-settings`, through the cascade. */
  r = read_features(t, inst, st);
  if (r != GVEC_OK || t->refused) {
    return r;
  }
  read_language(inst, st);
  r = read_variations(t, inst, st);
  if (r != GVEC_OK || t->refused) {
    return r;
  }
  r = read_spacing(t, inst, st);
  if (r != GVEC_OK || t->refused) {
    return r;
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_DOMINANT_BASELINE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->dominant = baseline_kind(&v);
  {
    /* The SVG 1.1 values (`text-before-edge`, `text-after-edge`) are not values of the property the cascade knows, which drops them: they are
     * read as written, the nearest element that gives one deciding (`dominant-baseline` is inherited, `alignment-baseline` is not). */
    char word[32];
    GVEC_Svg_Style_Value raw;
    memset(&raw, 0, sizeof raw);
    raw.kind = GVEC_SVG_STYLE_KEYWORD;
    raw.keyword = word;
    if (chain_value(inst, "dominant-baseline", true, true, word, sizeof word) && baseline_kind(&raw) >= 0) {
      st->dominant = baseline_kind(&raw);
    }
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_ALIGNMENT_BASELINE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  st->alignment = baseline_kind(&v);
  {
    char word[32];
    GVEC_Svg_Style_Value raw;
    memset(&raw, 0, sizeof raw);
    raw.kind = GVEC_SVG_STYLE_KEYWORD;
    raw.keyword = word;
    if (chain_value(inst, "alignment-baseline", true, false, word, sizeof word) && baseline_kind(&raw) >= 0) {
      st->alignment = baseline_kind(&raw);
    }
  }
  /* `baseline-shift`: not inherited, but a span's shift is on top of its parent's. */
  st->shift_length = parent ? parent->shift_length : 0;
  st->shift_sub = parent ? parent->shift_sub : 0;
  st->shift_super = parent ? parent->shift_super : 0;
  st->shift_normal = parent ? parent->shift_normal : 0;
  st->line_relative = parent ? parent->line_relative : 0;
  st->line_root = parent ? parent->line_root : 0;
  r = read_style(ctx, inst, GVEC_SVG_PROP_BASELINE_SHIFT, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  if (!parent) {
    /* The shift of the text element itself does nothing: it is a shift of a span from its parent's baseline. */
  }
  else if (gvec_lw_keyword_is(&v, "sub")) {
    st->shift_sub++;
  }
  else if (gvec_lw_keyword_is(&v, "super")) {
    st->shift_super++;
  }
  else if (gvec_lw_keyword_is(&v, "top") || gvec_lw_keyword_is(&v, "center") || gvec_lw_keyword_is(&v, "bottom")) {
    st->line_relative = gvec_lw_keyword_is(&v, "top") ? 1 : gvec_lw_keyword_is(&v, "center") ? 2 : 3;
    st->line_root = (uint32_t) t->style_count; /* this span's own style */
  }
  else if (!gvec_lw_keyword_is(&v, "baseline")) {
    double shift;
    /* A percentage is of the `line-height` (CSS Inline 3, `baseline-shift`); of `normal` it waits for the face. */
    const bool percent = v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword && v.keyword[0] && v.keyword[strlen(v.keyword) - 1] == '%';
    if (gvec_lw_text_spacing_of(inst, &v, percent && !st->line_normal ? st->line_height : st->size, true, &shift)) {
      *(percent && st->line_normal ? &st->shift_normal : &st->shift_length) += shift;
    }
  }
  *index = (uint32_t) t->style_count++;
  return GVEC_OK;
}

/* Whether the spaces of an element are kept: its `white-space-collapse` (inherited) is not `collapse`. `xml:space="preserve"` is the author spelling of
 * `preserve-spaces` and `default` of `collapse`, which the user-agent sheet gives; `white-space` is the shorthand of the property and of `text-wrap-mode`. */
static GVEC_Result preserves_mode(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, int * mode) {
  GVEC_Svg_Style_Value v;
  bool usable = false;
  *mode = 0;
  GVEC_Result r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_WHITE_SPACE_COLLAPSE, GVEC_LOWER_STYLE, &v, &usable);
  if (r != GVEC_OK || !usable || !v.keyword) {
    return r;
  }
  /* 0 collapse; 1 the spaces are kept and a line feed is a space (`preserve-spaces`, `xml:space`); 2 the spaces are kept and a line feed is a line break
   * (`preserve`, `break-spaces`); 3 the spaces collapse and a line feed is a line break (`preserve-breaks`). */
  *mode = strcmp(v.keyword, "collapse") == 0 ? 0 : strcmp(v.keyword, "preserve-breaks") == 0 ? 3 : strcmp(v.keyword, "preserve") == 0 || strcmp(v.keyword, "break-spaces") == 0 ? 2 : 1;
  return GVEC_OK;
}

static GVEC_Result preserves(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, bool * keep) {
  int mode;
  GVEC_Result r = preserves_mode(ctx, inst, &mode);
  *keep = mode != 0;
  return r;
}

static void add_characters_as_written(tctx * t, const char * text, size_t n, int preserve, uint32_t style, const uint32_t * sources, const uint32_t * written);

/* Whether the character before is of a word (a letter, a number or a mark): the next letter then does not begin one. */
static bool word_character(uint32_t cp) {
  return (guni_general_category_mask(cp) & (GUNI_GC_MASK_L | GUNI_GC_MASK_N | GUNI_GC_MASK_M)) != 0;
}

/* The characters `from` to `to` (in bytes) of `text`, a text node, as `text-transform` of the span's style makes them (CSS Text 3, 2.1): the full case mappings, which can make more characters of one
 * (`ß` is `SS`) and see the characters about each, a letter that begins a word titlecased for `capitalize`, and the ASCII characters of `full-width` as their full-width forms. The transformed
 * text is in the arena; a text it cannot make (too many characters) is left as written. */
static void add_characters(tctx * t, const char * text, size_t n, size_t from, size_t to, int preserve, uint32_t style) {
  const tstyle * st = &t->styles[style];
  if ((st->transform == 0 && !st->full_width) || from >= to) {
    add_characters_as_written(t, text + from, to - from, preserve, style, NULL, NULL);
    return;
  }
  uint32_t * cps = gvec_arena_array(&t->lw->arena, n * GUNI_CASE_MAX_EXPANSION + 1, sizeof *cps, sizeof *cps);
  uint32_t * source = gvec_arena_array(&t->lw->arena, n + 1, sizeof *source, sizeof *source);
  uint32_t * made_from = gvec_arena_array(&t->lw->arena, n * GUNI_CASE_MAX_EXPANSION + 1, sizeof *made_from, sizeof *made_from);
  uint32_t * written = gvec_arena_array(&t->lw->arena, n * GUNI_CASE_MAX_EXPANSION + 1, sizeof *written, sizeof *written);
  char * bytes = gvec_arena_array(&t->lw->arena, n * GUNI_CASE_MAX_EXPANSION * 4 + 1, 1, 1);
  if (!cps || !source || !made_from || !written || !bytes) {
    add_characters_as_written(t, text + from, to - from, preserve, style, NULL, NULL);
    return;
  }
  size_t count = 0, first = 0, last = 0;
  for (size_t i = 0; i < n;) {
    first += i < from;
    last += i < to;
    size_t used = guni_utf8_decode(text + i, n - i, &source[count], NULL);
    i += used ? used : 1;
    count++;
  }
  size_t out = 0;
  uint32_t previous = t->count ? t->chars[t->count - 1].cp : ' ';
  for (size_t i = first; i < last; i++) {
    uint32_t mapped[GUNI_CASE_MAX_EXPANSION];
    size_t mapped_length = 1;
    mapped[0] = source[i];
    if (st->transform == 1) {
      (void) guni_to_upper_at(source, count, i, (GUNI_CaseTailoring) st->tailoring, mapped, GUNI_CASE_MAX_EXPANSION, &mapped_length);
    }
    else if (st->transform == 2) {
      (void) guni_to_lower_at(source, count, i, (GUNI_CaseTailoring) st->tailoring, mapped, GUNI_CASE_MAX_EXPANSION, &mapped_length);
    }
    else if (st->transform == 3 && !word_character(i ? source[i - 1] : previous) && word_character(source[i])) {
      (void) guni_to_title_at(source, count, i, (GUNI_CaseTailoring) st->tailoring, mapped, GUNI_CASE_MAX_EXPANSION, &mapped_length);
    }
    if (mapped_length == 0 || mapped_length > GUNI_CASE_MAX_EXPANSION) {
      mapped_length = 1;
      mapped[0] = source[i];
    }
    for (size_t k = 0; k < mapped_length; k++) {
      uint32_t cp = mapped[k];
      if (st->full_width) {
        cp = cp >= 0x21 && cp <= 0x7E ? cp + 0xFEE0 : cp; /* a space stays, for the white space to collapse */
      }
      made_from[out] = t->source + (uint32_t) (i - first);
      written[out] = k ? GVEC_LW_NOT_WRITTEN : cp != source[i] ? source[i] : 0;
      cps[out++] = cp;
    }
  }
  size_t length = 0;
  for (size_t i = 0; i < out; i++) {
    length += guni_utf8_encode(cps[i], bytes + length);
  }
  const uint32_t after = t->source + (uint32_t) (last - first);
  add_characters_as_written(t, bytes, length, preserve, style, made_from, written);
  t->source = after;
}

/* A position past a character that is taken out moves back with what followed it. */
static void shift_position(size_t * position, size_t at) {
  if (*position != SIZE_MAX && *position > at) {
    --*position;
  }
}

/* Take the character at `at` out of the text, and out of every range of characters recorded so far. */
static void drop_character(tctx * t, size_t at) {
  const bool chunk_start = t->chars[at].chunk_start;
  memmove(t->chars + at, t->chars + at + 1, (t->count - at - 1) * sizeof *t->chars);
  t->count--;
  if (chunk_start) {
    if (at < t->count) {
      t->chars[at].chunk_start = true;
    }
    else {
      t->pending_break = true;
    }
  }
  for (size_t i = 0; i < t->list_count; i++) {
    shift_position(&t->lists[i].start, at);
    shift_position(&t->lists[i].end, at);
  }
  for (size_t i = 0; i < t->decor_count; i++) {
    shift_position(&t->decors[i].start, at);
    shift_position(&t->decors[i].end, at);
  }
  for (size_t i = 0; i < t->length_count; i++) {
    shift_position(&t->lengths[i].start, at);
    shift_position(&t->lengths[i].end, at);
  }
  shift_position(&t->punctuation_start, at);
  shift_position(&t->punctuation_end, at);
  shift_position(&t->line_end, at);
}

/* Whether a character is passed over when the segment break rule looks beside a break: a default ignorable one, but U+200B, which the rule asks about. */
static bool passed_over(uint32_t cp) {
  return cp != 0x200B && guni_has_property(cp, GUNI_PROP_DEFAULT_IGNORABLE_CODE_POINT);
}

/* The segment break transformation (CSS Text 3, 4.1.3), which SVG 2 takes through `white-space`: `after` is the first character that follows a collapsible
 * space made of a segment break, and the break is removed, with its space, where layout-inline's rule says so of the characters on its two sides, in the
 * content language of the break. The characters may be of different text nodes and elements. */
static void resolve_break(tctx * t, uint32_t after) {
  if (!t->open_break || passed_over(after)) {
    return;
  }
  const size_t at = t->open_break - 1;
  t->open_break = 0;
  size_t back = at;
  while (back > 0 && passed_over(t->chars[back - 1].cp)) {
    back--;
  }
  if (back > 0 && glayinline_segment_break_removed(t->chars[back - 1].cp, after, t->styles[t->chars[at].style].content_language)) {
    drop_character(t, at);
    t->last_space = false;
  }
}

/* The characters of `text`, white space collapsed. `sources` says which character of the content each was made from; NULL: they are the next ones of the
 * content. `written` is each one's tchar::written; NULL: they are as written. */
static void add_characters_as_written(tctx * t, const char * text, size_t n, int preserve, uint32_t style, const uint32_t * sources, const uint32_t * written) {
  const uint32_t base = t->source;
  size_t read = 0;
  for (size_t i = 0; i < n;) {
    t->source = base + (uint32_t) read + 1;
    const uint32_t source = sources ? sources[read] : base + (uint32_t) read;
    const uint32_t original = written ? written[read] : 0;
    read++;
    unsigned char c = (unsigned char) text[i];
    uint32_t cp;
    size_t len;
    if (c < 0x80) {
      cp = c, len = 1;
    }
    else if (c >= 0xC2 && c < 0xE0 && i + 1 < n && ((unsigned char) text[i + 1] & 0xC0) == 0x80) {
      cp = ((uint32_t) (c & 0x1F) << 6) | ((unsigned char) text[i + 1] & 0x3F), len = 2;
    }
    else if (c >= 0xE0 && c < 0xF0 && i + 2 < n && ((unsigned char) text[i + 1] & 0xC0) == 0x80 && ((unsigned char) text[i + 2] & 0xC0) == 0x80) {
      cp = ((uint32_t) (c & 0x0F) << 12) | ((uint32_t) ((unsigned char) text[i + 1] & 0x3F) << 6) | ((unsigned char) text[i + 2] & 0x3F), len = 3;
    }
    else if (c >= 0xF0 && c < 0xF5 && i + 3 < n && ((unsigned char) text[i + 1] & 0xC0) == 0x80 && ((unsigned char) text[i + 2] & 0xC0) == 0x80 &&
        ((unsigned char) text[i + 3] & 0xC0) == 0x80) {
      cp = ((uint32_t) (c & 0x07) << 18) | ((uint32_t) ((unsigned char) text[i + 1] & 0x3F) << 12) | ((uint32_t) ((unsigned char) text[i + 2] & 0x3F) << 6) |
          ((unsigned char) text[i + 3] & 0x3F), len = 4;
    }
    else {
      cp = 0xFFFD, len = 1;
    }
    i += len;
    if (cp == '\r') {
      continue;
    }
    bool newline = false;
    const bool segment_break = cp == '\n' && preserve == 0;
    const bool tab = cp == '\t' && preserve == 2; /* elsewhere a tab is turned into a space (CSS Text 4, 3) */
    if (cp == '\n' || cp == '\t' || cp == ' ') {
      if (preserve != 0) {
        t->open_break = 0; /* a preserved space or break: nothing is looked for past it */
      }
      newline = cp == '\n' && preserve >= 2; /* a forced line break; elsewhere a line feed is a space, as `xml:space="preserve"` has it (SVG 2, 11.10.3.2) */
      cp = ' ';
      if (preserve == 0 && (t->last_space || t->count == 0)) {
        if (segment_break && t->count && t->chars[t->count - 1].collapsible) {
          t->open_break = t->count; /* the break is in the run of white space that made the space before */
        }
        else if (segment_break && t->open_break == 0) {
          size_t back = t->count;
          while (back > 0 && passed_over(t->chars[back - 1].cp)) {
            back--;
          }
          if (back > 0 && t->chars[back - 1].collapsible) {
            t->open_break = back;
          }
        }
        continue; /* The leading white space of the text, and each run after a space (a preserved one too), are dropped. */
      }
      if (preserve == 3) {
        /* `preserve-breaks`: the spaces collapse, and the ones about a line break go (CSS Text 3, 4.1.2). */
        if (newline) {
          if (t->count > 0 && t->last_space && !t->chars[t->count - 1].newline) {
            t->count--;
          }
        }
        else if (t->last_space || t->count == 0) {
          continue;
        }
      }
      t->last_space = true;
    }
    else {
      resolve_break(t, cp);
      t->last_space = false;
    }
    if (segment_break) {
      t->open_break = t->count + 1;
    }
    t->chars[t->count].collapsible = preserve == 0 && cp == ' ' && !newline && !tab;
    t->chars[t->count].cp = cp;
    t->chars[t->count].source = source;
    t->chars[t->count].written = original;
    t->chars[t->count].newline = newline;
    t->chars[t->count].tab = tab;
    t->chars[t->count].line_start = false;
    t->chars[t->count].css_x = t->chars[t->count].css_y = t->chars[t->count].tab_advance = t->chars[t->count].tab_trail = 0;
    t->chars[t->count].style = style;
    t->chars[t->count].has_x = t->chars[t->count].has_y = t->chars[t->count].has_dy = t->chars[t->count].has_rotate = false;
    t->chars[t->count].x = t->chars[t->count].y = t->chars[t->count].dx = t->chars[t->count].dy = t->chars[t->count].rotate = 0;
    t->chars[t->count].has_anchor = false;
    t->chars[t->count].anchor = 0;
    t->chars[t->count].chunk_start = t->pending_break;
    t->chars[t->count].tpath = t->current_tpath;
    t->pending_break = false;
    t->count++;
  }
}

/* The numbers of an attribute the document did not type (an element of a kind it does not know, a tref): plain numbers, separated by white
 * space or commas. False when the value has anything else in it. */
static bool raw_numbers(gvec_lw_ctx * ctx, const GVEC_Svg_Attribute * a, const double ** out, size_t * count) {
  size_t n = a->raw_length, pos = 0, found = 0;
  double * values = gvec_arena_array(&ctx->arena, n / 2 + 1, sizeof *values, sizeof *values);
  if (!values) {
    return false;
  }
  for (;;) {
    while (pos < n && (gvec_svg_is_wsp((unsigned char) a->raw[pos]) || a->raw[pos] == ',')) {
      pos++;
    }
    if (pos >= n) {
      break;
    }
    if (!gvec_svg_scan_number(a->raw, n, &pos, &values[found], NULL)) {
      return false;
    }
    found++;
  }
  *out = values;
  *count = found;
  return found > 0;
}

static GVEC_Result record_list(tctx * t, const GVEC_Svg_Instance * inst, const char * name, int kind, size_t start) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  const GVEC_Svg_Attribute * a = gvec_svg_element_find_attribute(e, name);
  const GVEC_Svg_Length * items = NULL;
  const double * numbers = NULL;
  size_t count;
  if (a && strcmp(e->name, "tref") == 0) {
    if (!raw_numbers(t->lw, a, &numbers, &count)) {
      return GVEC_OK;
    }
  }
  else if (!a || gvec_svg_attribute_class(a) != GVEC_SVG_ATTR_TYPED || !gvec_svg_attribute_lengths(a, &items, &count) || count == 0) {
    return GVEC_OK;
  }
  if (t->list_count == t->list_capacity) {
    return gvec_lw_refuse(t->lw, e, GVEC_LOWER_LIMIT, "the text has more lists of positions than the lowering keeps");
  }
  tlist * l = &t->lists[t->list_count++];
  l->start = start;
  l->end = SIZE_MAX;
  l->items = items;
  l->numbers = numbers;
  l->count = count;
  l->kind = kind;
  l->inst = inst;
  return GVEC_OK;
}

static GVEC_Result record_rotate(tctx * t, const GVEC_Svg_Instance * inst, size_t start) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  const GVEC_Svg_Attribute * a = gvec_svg_element_find_attribute(e, "rotate");
  const double * numbers;
  size_t count;
  if (a && strcmp(e->name, "tref") == 0) {
    if (!raw_numbers(t->lw, a, &numbers, &count)) {
      return GVEC_OK;
    }
  }
  else if (!a || gvec_svg_attribute_class(a) != GVEC_SVG_ATTR_TYPED || !gvec_svg_attribute_numbers(a, &numbers, &count) || count == 0) {
    return GVEC_OK;
  }
  if (t->list_count == t->list_capacity) {
    return gvec_lw_refuse(t->lw, e, GVEC_LOWER_LIMIT, "the text has more lists of positions than the lowering keeps");
  }
  tlist * l = &t->lists[t->list_count++];
  l->start = start;
  l->end = SIZE_MAX;
  l->items = NULL;
  l->numbers = numbers;
  l->count = count;
  l->kind = 4;
  l->inst = inst;
  return GVEC_OK;
}

static bool length_of(const GVEC_Svg_Instance * inst, const GVEC_Svg_Length * length, bool horizontal, double * out) {
  if (length->unit == GVEC_SVG_UNIT_PERCENT) {
    double vw, vh;
    gvec_svg_instance_viewport(inst, &vw, &vh);
    *out = length->value * (horizontal ? vw : vh) / 100.0;
    return true;
  }
  return gvec_lw_absolute_length(length, out);
}

/* The kinds of line a `text-decoration` of an element asks for: its computed value is a list of `underline`, `overline` and `line-through`,
 * or `none`. */
static GVEC_Result decoration_flags(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, unsigned * flags) {
  GVEC_Svg_Style_Value v;
  bool ok;
  *flags = 0;
  GVEC_Result r = read_style(ctx, inst, GVEC_SVG_PROP_TEXT_DECORATION, &v, &ok);
  if (r != GVEC_OK || !ok || v.kind != GVEC_SVG_STYLE_KEYWORD || !v.keyword) {
    return r;
  }
  const char * k = v.keyword;
  while (*k) {
    while (*k == ' ') {
      k++;
    }
    const char * word = k;
    while (*k && *k != ' ') {
      k++;
    }
    size_t n = (size_t) (k - word);
    if (n == 9 && strncmp(word, "underline", 9) == 0) {
      *flags |= 1;
    }
    else if (n == 8 && strncmp(word, "overline", 8) == 0) {
      *flags |= 2;
    }
    else if (n == 12 && strncmp(word, "line-through", 12) == 0) {
      *flags |= 4;
    }
  }
  return GVEC_OK;
}

/* A computed length the engine writes as a number and a unit (`3px`, `10%`): the number, read by the library's own scanner (never the C library's, which reads the
 * locale), and the unit, which is what follows it. False when there is no number. */
static bool number_with_unit(const char * text, double * value, const char ** unit) {
  size_t length = strlen(text), pos = 0;
  if (!gvec_svg_scan_number(text, length, &pos, value, NULL)) {
    return false;
  }
  *unit = text + pos;
  return true;
}

/* The color, style, thickness and offset a decoration declares, read from the element that declares it (they are not inherited, and the decoration is drawn
 * with them wherever it falls). `currentcolor` is no color of its own: the line takes the paint of the declaring element. */
static GVEC_Result decoration_look(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, tdecor * d) {
  GVEC_Svg_Style_Value v;
  bool ok;
  d->has_color = false;
  d->line_style = 0;
  d->thickness_kind = 0;
  d->has_offset = false;
  d->underline_position = 0;
  d->underline_side = 0;
  GVEC_Result r = read_style(ctx, inst, GVEC_SVG_PROP_TEXT_UNDERLINE_POSITION, &v, &ok);
  if (r != GVEC_OK) {
    return r;
  }
  /* `text-underline-position` (CSS Text Decoration 4, "Text Underline Position"): `auto | [ from-font | under ] || [ left | right ]`, inherited, read from the element that
   * declares the decoration ("It affects all decorations originating from this element"). */
  if (ok && v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword) {
    const char * p = v.keyword;
    while (*p) {
      while (*p == ' ') {
        p++;
      }
      const char * end = p;
      while (*end && *end != ' ') {
        end++;
      }
      const size_t n = (size_t) (end - p);
      if (n == 9 && !strncmp(p, "from-font", 9)) {
        d->underline_position = 1;
      }
      else if (n == 5 && !strncmp(p, "under", 5)) {
        d->underline_position = 2;
      }
      else if (n == 4 && !strncmp(p, "left", 4)) {
        d->underline_side = 1;
      }
      else if (n == 5 && !strncmp(p, "right", 5)) {
        d->underline_side = 2;
      }
      p = end;
    }
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_TEXT_DECORATION_COLOR, &v, &ok);
  if (r != GVEC_OK) {
    return r;
  }
  if (ok && v.kind == GVEC_SVG_STYLE_COLOR && v.color.kind == GVEC_SVG_COLOR_SOLID) {
    d->has_color = true;
    d->color = v.color;
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_TEXT_DECORATION_STYLE, &v, &ok);
  if (r != GVEC_OK) {
    return r;
  }
  if (ok && v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword) {
    d->line_style = !strcmp(v.keyword, "double") ? 1 : !strcmp(v.keyword, "dotted") ? 2 : !strcmp(v.keyword, "dashed") ? 3 : !strcmp(v.keyword, "wavy") ? 4 : 0;
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_TEXT_DECORATION_THICKNESS, &v, &ok);
  if (r != GVEC_OK) {
    return r;
  }
  if (ok && v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword) {
    double value;
    const char * unit = NULL;
    if (number_with_unit(v.keyword, &value, &unit) && value >= 0) {
      if (!strcmp(unit, "px")) {
        d->thickness_kind = 1;
        d->thickness = value;
      }
      else if (!strcmp(unit, "%")) {
        d->thickness_kind = 2;
        d->thickness = value;
      }
    }
  }
  r = read_style(ctx, inst, GVEC_SVG_PROP_TEXT_UNDERLINE_OFFSET, &v, &ok);
  if (r != GVEC_OK) {
    return r;
  }
  if (ok && v.kind == GVEC_SVG_STYLE_KEYWORD && v.keyword) {
    double value;
    const char * unit = NULL;
    if (number_with_unit(v.keyword, &value, &unit) && (!strcmp(unit, "px") || !strcmp(unit, "%"))) {
      d->has_offset = true;
      d->offset_percent = !strcmp(unit, "%");
      d->offset = value;
    }
  }
  return GVEC_OK;
}

typedef struct drect {
  double x0, x1, center, thickness;
  const GVEC_Svg_Instance * inst;
  bool mapped;    ///< `map` takes the line from the frame it was laid out in to the element's space (a vertical frame, a glyph on a path).
  GSHGEOM_Map map;
  bool over_text; ///< A line-through: drawn after the text, where an underline and an overline are before it.
  bool wavy;      ///< A wave of the thickness's amplitude about `center`, not a straight band.
  bool has_color;
  GVEC_Svg_Color color;
} drect;

/* The lines of one decoration piece, as `text-decoration-style` draws them: a band for solid; two, a thickness apart, for double; a row of squares or of
 * dashes for dotted and dashed; one wave for wavy. The list grows in the arena. */
#define DECOR_RECT_MAX 20000

static GVEC_Result push_rect(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, drect ** rects, size_t * count, size_t * capacity, const drect * line, double x0, double x1,
    double center) {
  if (*count == *capacity) {
    if (*count >= DECOR_RECT_MAX) {
      return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "a dotted or dashed text decoration has more pieces than the lowering draws");
    }
    size_t grown_capacity = *capacity ? *capacity * 2 : 8;
    drect * grown = gvec_arena_array(&ctx->arena, grown_capacity, sizeof *grown, sizeof(double));
    if (!grown) {
      return GVEC_ERR_OOM;
    }
    if (*count) {
      memcpy(grown, *rects, *count * sizeof *grown);
    }
    *rects = grown;
    *capacity = grown_capacity;
  }
  drect * dr = &(*rects)[(*count)++];
  *dr = *line;
  dr->x0 = x0;
  dr->x1 = x1;
  dr->center = center;
  return GVEC_OK;
}

static GVEC_Result push_lines(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, drect ** rects, size_t * count, size_t * capacity, drect * line, int line_style) {
  const double t = line->thickness;
  if (!(t > 0)) {
    return GVEC_OK;
  }
  const double x0 = line->x0, x1 = line->x1, c = line->center;
  switch (line_style) {
  case 1: /* double: two lines of the thickness, a thickness apart */
    {
      GVEC_Result r = push_rect(ctx, e, rects, count, capacity, line, x0, x1, c - t);
      return r != GVEC_OK ? r : push_rect(ctx, e, rects, count, capacity, line, x0, x1, c + t);
    }
  case 2: /* dotted: squares of the thickness, a thickness apart */
  case 3: { /* dashed: dashes of three thicknesses, a thickness apart */
    const double dash = line_style == 2 ? t : 3 * t, step = dash + t;
    if (!((x1 - x0) / step < DECOR_RECT_MAX)) {
      return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "a dotted or dashed text decoration has more pieces than the lowering draws");
    }
    for (double x = x0; x < x1; x += step) {
      double end = x + dash > x1 ? x1 : x + dash;
      GVEC_Result r = push_rect(ctx, e, rects, count, capacity, line, x, end, c);
      if (r != GVEC_OK) {
        return r;
      }
    }
    return GVEC_OK;
  }
  case 4: /* wavy: one wave, drawn as a polygon where the others are bands */
    line->wavy = true;
    return push_rect(ctx, e, rects, count, capacity, line, x0, x1, c);
  default:
    return push_rect(ctx, e, rects, count, capacity, line, x0, x1, c);
  }
}

/* The element a `tref` names (by `href`, or `xlink:href`), or NULL. */
static const GVEC_Svg_Element * tref_target(const gvec_lw_ctx * ctx, const GVEC_Svg_Element * tref) {
  const GVEC_Svg_Attribute * a = gvec_svg_element_find_attribute(tref, "href");
  if (!a) {
    a = gvec_svg_element_find_attribute(tref, "xlink:href");
  }
  if (!a || !a->raw || a->raw[0] != '#') {
    return NULL;
  }
  return gvec_svg_find_by_fragment(ctx->document, a->raw + 1);
}

/* The character data of a text element and of the spans in it, and, for a tref in it, of the text that names: appended to `buffer` (`*length`
 * of `capacity` used). False when it does not fit. */
static bool collect_text(const gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, size_t depth, char * buffer, size_t * length, size_t capacity) {
  if (depth > 16) {
    return true;
  }
  for (const GVEC_Svg_Node * node = gvec_svg_element_first_node(e); node; node = gvec_svg_node_next(node)) {
    size_t n;
    const char * text = gvec_svg_node_text(node, &n);
    if (text) {
      if (*length + n > capacity) {
        return false;
      }
      memcpy(buffer + *length, text, n);
      *length += n;
      continue;
    }
    const GVEC_Svg_Element * child = gvec_svg_node_element(node);
    if (!child || gvec_svg_element_conditional_false(child)) {
      continue;
    }
    GVEC_Svg_Kind kind = gvec_svg_element_kind(child);
    if (kind == GVEC_SVG_KIND_TSPAN || kind == GVEC_SVG_KIND_A) {
      if (!collect_text(ctx, child, depth + 1, buffer, length, capacity)) {
        return false;
      }
    }
  }
  return true;
}

/* A result of making an instance, with the limit on them said of the text. */
static GVEC_Result instance_made(tctx * t, const GVEC_Svg_Element * e, GVEC_Result r) {
  if (r == GVEC_ERR_LIMIT) {
    t->refused = true;
    return gvec_lw_refuse(t->lw, e, GVEC_LOWER_LIMIT, "more elements are drawn than the limits allow");
  }
  return r;
}

/* Record the decoration `inst` declares, if it does, over the characters `start` to `end`. */
static GVEC_Result record_decoration(tctx * t, const GVEC_Svg_Instance * inst, uint32_t style, size_t start, size_t end) {
  unsigned flags;
  GVEC_Result r = decoration_flags(t->lw, inst, &flags);
  if (r == GVEC_OK && flags && end > start && t->decor_count < t->decor_capacity) {
    tdecor * d = &t->decors[t->decor_count++];
    d->inst = inst;
    d->style = style;
    d->start = start;
    d->end = end;
    d->flags = flags;
    r = decoration_look(t->lw, inst, d);
  }
  if (r != GVEC_OK) {
    t->refused = true;
  }
  return r;
}

/* The instance and the style of the text's `::first-letter` where its text is in `span`. */
static GVEC_Result letter_style(tctx * t, const tspan * span, const GVEC_Svg_Instance ** inst, uint32_t * style) {
  const bool on_line = t->on_line && span->line;
  GVEC_Result r = instance_made(t, gvec_svg_instance_element(span->inst), gvec_svg_instance_first_letter(t->lw->style, t->text, on_line ? span->line : span->inst, inst));
  return r != GVEC_OK || t->refused ? r : span_style(t, *inst, &t->styles[on_line ? span->line_style : span->style], style);
}

/* The bytes `from` to `to` of a text node, in the style of the element it is in: on the first line, up to and with a line feed that is kept, in the one it has there. */
static void add_text(tctx * t, const tspan * span, const char * text, size_t n, size_t from, size_t to, int preserve) {
  while (t->on_line && from < to) {
    const char * feed = preserve >= 2 ? memchr(text + from, '\n', to - from) : NULL;
    const size_t end = feed ? (size_t) (feed - text) + 1 : to;
    add_characters(t, text, n, from, end, preserve, span->line ? span->line_style : span->style);
    from = end;
    if (feed) {
      t->on_line = t->letter = false;
      t->line_end = t->count;
    }
  }
  if (from < to) {
    add_characters(t, text, n, from, to, preserve, span->style);
  }
}

/* Punctuation at the end of a node had its letter in a later one: "the user agent may create the ::first-letter pseudo-element ... from one of the elements"
 * (CSS Pseudo-Elements 4), and it is made here from the text node that begins it, as Firefox makes it. Its characters have been added in the style of their element. */
static GVEC_Result letter_of_punctuation(tctx * t) {
  const GVEC_Svg_Instance * inst;
  uint32_t style;
  GVEC_Result r = letter_style(t, &t->punctuation_span, &inst, &style);
  if (r != GVEC_OK || t->refused) {
    return r;
  }
  const size_t end = t->punctuation_end < t->count ? t->punctuation_end : t->count;
  /* No case mapping changes punctuation, but `full-width` does: the characters are read again from the content, whose white space alone may have collapsed. */
  const char * text = t->punctuation;
  size_t at = 0;
  for (size_t i = t->punctuation_start; i < end; i++) {
    tchar * c = &t->chars[i];
    c->style = style;
    while (c->cp != ' ' && at < t->punctuation_length) {
      uint32_t cp;
      const size_t used = guni_utf8_decode(text + at, t->punctuation_length - at, &cp, NULL);
      at += used ? used : 1;
      if (cp != ' ' && cp != '\t' && cp != '\n' && cp != '\r') {
        c->cp = t->styles[style].full_width && cp >= 0x21 && cp <= 0x7E ? cp + 0xFEE0 : cp;
        break;
      }
    }
  }
  return record_decoration(t, inst, style, t->punctuation_start, end);
}

/* The characters of a text node in `span`, and the first letter where it is in them. */
static GVEC_Result add_node(tctx * t, const tspan * span, const char * text, size_t n, int preserve) {
  size_t from = 0;
  if (t->letter && n) {
    size_t start, end;
    static const GLAYINLINE_WhiteSpaceCollapse kept[] = {GLAYINLINE_WHITE_SPACE_COLLAPSE_COLLAPSE, GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_SPACES,
        GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE, GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_BREAKS}; /* by preserves_mode() */
    const GLAYINLINE_FirstLetter first = glayinline_first_letter(text, n, kept[preserve], t->punctuation != NULL, t->dutch, &start, &end);
    if (first == GLAYINLINE_FIRST_LETTER_PUNCTUATION && !t->punctuation) {
      add_text(t, span, text, n, 0, start, preserve);
      t->punctuation = text + start;
      t->punctuation_length = n - start;
      t->punctuation_span = *span;
      t->punctuation_start = t->count;
      add_text(t, span, text, n, start, n, preserve);
      t->punctuation_end = t->count;
      return GVEC_OK;
    }
    if (first == GLAYINLINE_FIRST_LETTER_TEXT || first == GLAYINLINE_FIRST_LETTER_NONE) {
      t->letter = false;
    }
    if (first == GLAYINLINE_FIRST_LETTER_TEXT && t->punctuation) {
      GVEC_Result r = letter_of_punctuation(t);
      if (r != GVEC_OK || t->refused) {
        return r;
      }
    }
    else if (first == GLAYINLINE_FIRST_LETTER_TEXT) {
      const GVEC_Svg_Instance * inst;
      uint32_t style;
      GVEC_Result r = letter_style(t, span, &inst, &style);
      if (r != GVEC_OK || t->refused) {
        return r;
      }
      add_text(t, span, text, n, 0, start, preserve);
      const size_t begin = t->count;
      add_characters(t, text, n, start, end, preserve, style);
      r = record_decoration(t, inst, style, begin, t->count);
      if (r != GVEC_OK) {
        return r;
      }
      from = end;
    }
  }
  add_text(t, span, text, n, from, n, preserve);
  return GVEC_OK;
}

/* A span with `display: contents` has no box: what is not inherited is as its parent has it (CSS Display 3, "Unboxing"). */
static void unbox_style(tctx * t, uint32_t index, uint32_t parent) {
  tstyle * st = &t->styles[index];
  const tstyle * up = &t->styles[parent];
  st->bidi_override = up->bidi_override;
  st->alignment = up->alignment;
  st->shift_length = up->shift_length;
  st->shift_sub = up->shift_sub;
  st->shift_super = up->shift_super;
  st->shift_normal = up->shift_normal;
  st->line_relative = up->line_relative;
  st->line_root = up->line_root;
}

/* The element of `span` (its instances are given; its styles are made here) and what is in it. `up` is the span around it, NULL for the text element. */
static GVEC_Result walk(tctx * t, tspan * span, const tspan * up, size_t depth) {
  gvec_lw_ctx * ctx = t->lw;
  const GVEC_Svg_Instance * const inst = span->inst;
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  if (depth > TEXT_DEPTH_MAX) {
    t->refused = true;
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the text's spans nest deeper than the lowering allows");
  }
  GVEC_Result r = span_style(t, inst, up ? &t->styles[up->style] : NULL, &span->style);
  if (r == GVEC_OK && !t->refused && span->line) {
    r = span_style(t, span->line, up ? &t->styles[up->line_style] : NULL, &span->line_style);
  }
  if (r == GVEC_OK && !t->refused && span->boxless) {
    unbox_style(t, span->style, up->style);
    if (span->line) {
      unbox_style(t, span->line_style, up->line_style);
    }
  }
  if (r != GVEC_OK || t->refused) {
    return r;
  }
  int preserve = 0;
  r = preserves_mode(ctx, inst, &preserve);
  if (r != GVEC_OK) {
    return r;
  }
  size_t start = t->count;
  size_t first_list = t->list_count;
  static const char * const names[4] = {"x", "y", "dx", "dy"};
  for (int k = gvec_svg_element_kind(e) == GVEC_SVG_KIND_TEXT_PATH ? 2 : 0; !span->boxless && r == GVEC_OK && k < 4; k++) {
    r = record_list(t, inst, names[k], k, start); /* A textPath has no positions of its own. */
  }
  if (r == GVEC_OK && !span->boxless) {
    r = record_rotate(t, inst, start);
  }
  if (r != GVEC_OK) {
    t->refused = true;
    return r;
  }
  const bool is_tref = strcmp(e->name, "tref") == 0;
  if (is_tref) {
    /* A tref is the character data of the text it names, in the tref's own style; what is inside the tref is not drawn. */
    const GVEC_Svg_Element * target = tref_target(ctx, e);
    if (target && gvec_svg_element_kind(target) != GVEC_SVG_KIND_UNKNOWN) { /* An element of the SVG language: what is not one gives no text. */
      size_t capacity = t->capacity - t->count;
      char * buffer = gvec_arena_alloc(&ctx->arena, capacity + 1, 1);
      size_t length = 0;
      if (!buffer) {
        return GVEC_ERR_OOM;
      }
      if (!collect_text(ctx, target, 0, buffer, &length, capacity)) {
        t->refused = true;
        return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the text a tref names has more characters than the lowering shapes");
      }
      r = add_node(t, span, buffer, length, preserve);
      if (r != GVEC_OK || t->refused) {
        return r;
      }
    }
  }
  for (const GVEC_Svg_Node * node = is_tref ? NULL : gvec_svg_element_first_node(e); node; node = gvec_svg_node_next(node)) {
    size_t n;
    const char * text = gvec_svg_node_text(node, &n);
    if (text) {
      r = add_node(t, span, text, n, preserve);
      if (r != GVEC_OK || t->refused) {
        return r;
      }
      continue;
    }
    const GVEC_Svg_Element * child = gvec_svg_node_element(node);
    if (!child) {
      continue;
    }
    GVEC_Svg_Kind kind = gvec_svg_element_kind(child);
    bool on_path = false;
    if (kind != GVEC_SVG_KIND_TSPAN && kind != GVEC_SVG_KIND_A && kind != GVEC_SVG_KIND_TEXT_PATH && strcmp(child->name, "tref") != 0) {
      continue; /* title, desc, metadata and what SVG does not put in text carry no characters. */
    }
    if (gvec_svg_element_conditional_false(child)) {
      continue;
    }
    const GVEC_Svg_Instance * ci = NULL;
    r = instance_made(t, child, gvec_svg_instance_child(ctx->style, inst, child, &ci));
    if (r != GVEC_OK || t->refused) {
      return r;
    }
    GVEC_Svg_Style_Value dv;
    bool ok;
    r = read_style(ctx, ci, GVEC_SVG_PROP_DISPLAY, &dv, &ok);
    if (r != GVEC_OK || !ok) {
      t->refused = true;
      return r;
    }
    if (gvec_lw_keyword_is(&dv, "none")) {
      continue; /* A span that is not displayed has no characters and takes no room. */
    }
    const bool boxless = gvec_lw_keyword_is(&dv, "contents"); /* its characters are its parent's, in the styles it passes down */
    if (kind == GVEC_SVG_KIND_TEXT_PATH && !boxless) {
      if (depth != 0) {
        continue; /* A textPath is a child of the text only; one inside a span or another textPath has no characters. */
      }
      if (gvec_svg_element_conditional_false(child)) {
        continue;
      }
      const GVEC_Svg_Attribute * own_path = gvec_svg_element_find_attribute(child, "path");
      const GVEC_Svg_Path_Command * own_commands;
      const GVEC_Svg_Path_Segment * own_segments = NULL;
      size_t own_command_count = 0, own_segment_count = 0;
      if (own_path && gvec_svg_attribute_class(own_path) == GVEC_SVG_ATTR_TYPED &&
          gvec_svg_attribute_path(own_path, &own_commands, &own_command_count, &own_segments, &own_segment_count) && own_segment_count > 0) {
        /* A path attribute that parses is the path; one that does not leaves the href to name it. */
      }
      else {
        own_segments = NULL;
      }
      const GVEC_Svg_Element * target = own_segments ? child : gvec_svg_element_href_target(child);
      if (!target || (!own_segments && gvec_svg_element_kind(target) == GVEC_SVG_KIND_TEXT_PATH)) {
        t->last_space = false; /* What is left of the text is set as if the element had been a character that is not a space. */
        continue; /* A path that is not there gives the text nowhere to be. */
      }
      const GVEC_Svg_Attribute * side = gvec_svg_element_find_attribute(child, "side");
      GVEC_Svg_Kind target_kind = own_segments ? GVEC_SVG_KIND_PATH : gvec_svg_element_kind(target);
      if (target_kind != GVEC_SVG_KIND_PATH && target_kind != GVEC_SVG_KIND_RECT && target_kind != GVEC_SVG_KIND_CIRCLE &&
          target_kind != GVEC_SVG_KIND_ELLIPSE && target_kind != GVEC_SVG_KIND_LINE && target_kind != GVEC_SVG_KIND_POLYLINE &&
          target_kind != GVEC_SVG_KIND_POLYGON) {
        t->last_space = false;
        continue; /* What is not a shape is no path to follow. */
      }
      /* The `method` is read as `align` whatever it says: no engine the references come from stretches the glyphs, and align is the
       * initial value. */
      GSHGEOM_Map path_map;
      bool path_mapped = false;
      if (!own_segments) {
        /* The path is under its own transform (the text's is not part of it: the path's space is the text's). */
        const GVEC_Svg_Instance * target_inst = NULL;
        r = gvec_lw_instance_of(ctx, target, &target_inst);
        if (r != GVEC_OK) {
          return r;
        }
        GVEC_Svg_Style_Value tv;
        bool usable;
        r = gvec_lw_read_property(ctx, target_inst, GVEC_SVG_PROP_TRANSFORM, GVEC_LOWER_STYLE, &tv, &usable);
        if (r != GVEC_OK || !usable) {
          t->refused = true;
          return r;
        }
        path_map = tv.transform.map;
        if (tv.transform.depends_on_box) {
          bool known;
          r = gvec_lw_box_transform(ctx, target_inst, &tv.transform, &path_map, &known);
          if (r != GVEC_OK) {
            t->refused = true;
            return r;
          }
          if (!known) {
            t->refused = true;
            return gvec_lw_refuse(ctx, child, GVEC_LOWER_TRANSFORM_BOX, "a textPath on a path whose transform has percentages of a bounding box that the lowering cannot make");
          }
        }
        path_mapped = true;
      }
      if (t->tpath_count == TPATH_MAX) {
        t->refused = true;
        return gvec_lw_refuse(ctx, child, GVEC_LOWER_LIMIT, "the text has more textPath elements than the lowering keeps");
      }
      ttpath * tp = &t->tpaths[t->tpath_count++];
      memset(tp, 0, sizeof *tp);
      tp->path = target;
      tp->segments = own_segments;
      tp->map = path_map;
      tp->mapped = path_mapped;
      tp->right = side && side->raw && strcmp(side->raw, "right") == 0;
      tp->segment_count = own_segment_count;
      const GVEC_Svg_Attribute * so = gvec_svg_element_find_attribute(child, "startOffset");
      GVEC_Svg_Length sl;
      if (so && gvec_svg_attribute_class(so) == GVEC_SVG_ATTR_TYPED && gvec_svg_attribute_length(so, &sl)) {
        if (sl.unit == GVEC_SVG_UNIT_PERCENT) {
          tp->percent = true;
          tp->offset = sl.value / 100.0;
        }
        else {
          bool usable;
          GVEC_Result ur = gvec_lw_unit_length(ctx, child, &sl, &tp->offset, &usable);
          if (ur != GVEC_OK) {
            t->refused = true;
            return ur;
          }
          if (!usable) {
            t->refused = true;
            return gvec_lw_refuse(ctx, child, GVEC_LOWER_STYLE, "a startOffset is in a unit the lowering does not know");
          }
        }
      }
      t->current_tpath = (uint32_t) t->tpath_count;
      t->pending_break = true;
      on_path = true;
    }
    tspan inside = {ci, NULL, 0, 0, boxless};
    if (t->on_line && span->line) {
      r = instance_made(t, child, gvec_svg_instance_on_first_line(ctx->style, ci, span->line, &inside.line));
      if (r != GVEC_OK || t->refused) {
        return r;
      }
    }
    r = walk(t, &inside, span, depth + 1);
    if (on_path) {
      t->current_tpath = 0;
      t->pending_break = true;
    }
    if (r != GVEC_OK || t->refused) {
      return r;
    }
  }
  for (size_t i = first_list; i < t->list_count; i++) {
    if (t->lists[i].inst == inst) {
      t->lists[i].end = t->count; /* The element's content is done: its lists apply to these characters and no others. */
    }
  }
  if (span->boxless) {
    return GVEC_OK; /* No decoration and no `textLength`: they are of a box. */
  }
  /* A decoration is drawn on the first line with the element's style there. The text element's own is of a box around that line's. */
  size_t rest = start;
  if (span->line && start < t->line_end) {
    rest = t->count < t->line_end ? t->count : t->line_end;
    r = record_decoration(t, up ? span->line : inst, up ? span->line_style : span->style, start, rest);
    if (r == GVEC_OK && !up) {
      r = record_decoration(t, span->line, span->line_style, start, rest);
    }
  }
  if (r == GVEC_OK) {
    r = record_decoration(t, inst, span->style, rest, t->count);
  }
  if (r != GVEC_OK) {
    return r;
  }
  const GVEC_Svg_Attribute * tl = gvec_svg_element_find_attribute(e, "textLength");
  GVEC_Svg_Length length;
  if (tl && t->count > start && gvec_svg_attribute_class(tl) == GVEC_SVG_ATTR_TYPED && gvec_svg_attribute_length(tl, &length)) {
    double value;
    if (!length_of(inst, &length, true, &value)) {
      bool usable;
      GVEC_Result ur = gvec_lw_unit_length(ctx, e, &length, &value, &usable);
      if (ur != GVEC_OK) {
        t->refused = true;
        return ur;
      }
      if (!usable) {
        t->refused = true;
        return gvec_lw_refuse(ctx, e, GVEC_LOWER_STYLE, "a textLength is in a unit the lowering does not know");
      }
    }
    if (value > 0 && t->length_count < t->length_capacity) {
      tlength * entry = &t->lengths[t->length_count++];
      entry->start = start;
      entry->end = t->count;
      entry->length = value;
      size_t n;
      const GVEC_Svg_Attribute * adjust = gvec_svg_element_find_attribute(e, "lengthAdjust");
      const char * a = adjust ? gvec_svg_attribute_raw(adjust, &n) : NULL;
      entry->glyphs = a && n == 16 && strncmp(a, "spacingAndGlyphs", 16) == 0;
      entry->inst = inst;
    }
  }
  return GVEC_OK;
}

/* The characters that begin a typographic character (a grapheme cluster), and the code points of the text; NULL when out of memory. */
static const bool * typographic_starts(tctx * t, const uint32_t ** code_points) {
  bool * starts = gvec_arena_array(&t->lw->arena, t->count + 1, sizeof *starts, sizeof(void *));
  uint32_t * cps = gvec_arena_array(&t->lw->arena, t->count, sizeof *cps, sizeof *cps);
  if (!starts || !cps) {
    return NULL;
  }
  for (size_t i = 0; i < t->count; i++) {
    cps[i] = t->chars[i].cp;
  }
  GUNI_BreakIter it;
  guni_break_iter_init_codepoints(&it, NULL, cps, t->count);
  size_t at = 0;
  while (guni_break_iter_next(&it, &at)) {
    starts[at] = true;
  }
  *code_points = cps;
  return starts;
}

/* A character inside a typographic character (a mark on its base) is neither placed nor turned apart from it, though a value of each list is its. */
static GVEC_Result keep_typographic_characters(tctx * t) {
  if (t->list_count == 0 || t->count == 0) {
    return GVEC_OK;
  }
  const uint32_t * cps;
  const bool * starts = typographic_starts(t, &cps);
  if (!starts) {
    return GVEC_ERR_OOM;
  }
  for (size_t i = 1; i < t->count; i++) {
    if (!starts[i]) {
      t->chars[i].has_x = t->chars[i].has_y = false;
      t->chars[i].has_rotate = t->chars[i - 1].has_rotate;
      t->chars[i].rotate = t->chars[i - 1].rotate;
    }
  }
  return GVEC_OK;
}

static GVEC_Result apply_lists(tctx * t) {
  for (size_t i = 0; i < t->list_count; i++) {
    const tlist * l = &t->lists[i];
    if (l->kind == 4) {
      /* Every character of the element's content has an angle: the list's values in order, then its last one.  The list is indexed by the
       * addressable characters, which for the positioning attributes are Unicode code points (SVG 2, Text, "addressable character"): a
       * character beyond the plane 0 is one of them, and an emoji sequence is several. */
      for (size_t j = l->start; j < l->end && j < t->count; j++) {
        tchar * c = &t->chars[j];
        c->has_rotate = true;
        c->rotate = l->numbers[j - l->start < l->count ? j - l->start : l->count - 1];
      }
      continue;
    }
    /* The values are of the addressable characters, Unicode code points (SVG 2, Text): one value to each character, whether or not the
     * character is the first of its cluster; the glyph of a cluster is put by its first character, and the values of the others are of no use
     * to x and y. */
    for (size_t at = l->start; at < l->end && at < t->count && at - l->start < l->count; at++) {
      const size_t j = at - l->start;
      double v;
      bool font_relative = l->items && l->items[j].unit == GVEC_SVG_UNIT_EM;
      if (font_relative) {
        /* An em is the element's font size. */
        GVEC_Svg_Style_Value fv;
        bool ok;
        GVEC_Result fr = read_style(t->lw, l->inst, GVEC_SVG_PROP_FONT_SIZE, &fv, &ok);
        if (fr != GVEC_OK || !ok) {
          t->refused = true;
          return fr;
        }
        v = l->items[j].value * (fv.kind == GVEC_SVG_STYLE_LENGTH ? fv.number : 16.0);
      }
      else if (l->items ? !length_of(l->inst, &l->items[j], l->kind == 0 || l->kind == 2, &v) : (v = l->numbers[j], false)) {
        bool usable;
        GVEC_Result ur = gvec_lw_unit_length(t->lw, gvec_svg_instance_element(l->inst), &l->items[j], &v, &usable);
        if (ur != GVEC_OK) {
          return ur;
        }
        if (!usable) {
          return gvec_lw_refuse(t->lw, gvec_svg_instance_element(l->inst), GVEC_LOWER_STYLE, "a text position is in a unit the lowering does not know");
        }
      }
      tchar * c = &t->chars[at];
      switch (l->kind) {
      case 0: c->has_x = true, c->x = v; break;
      case 1: c->has_y = true, c->y = v; break;
      case 2: c->dx = v; break;
      default: c->has_dy = true, c->dy = v; break;
      }
    }
  }
  return keep_typographic_characters(t);
}

//-----------------------------------------------------------------------------
// Layout: chunks, runs of one span, glyphs
//-----------------------------------------------------------------------------

/*
 * Synthetic slant (CSS Fonts 4, 5.2.1: `font-synthesis-style`): a text asked for in italic or oblique whose face is upright is leaned, by the angle of the
 * oblique (14 degrees for italic and for an oblique with none, as the browsers do), about the baseline. A face that leans already (its `OS/2` or `post` says so),
 * or has a `slnt` or `ital` axis the location moves, is not leaned again. `font-synthesis: none` (and `style` left out of it) says no.
 */
static double synthetic_slant(const GFNT_Face * face, const tstyle * st) {
  if (!face || st->italic == 0 || !st->synthesis_style) {
    return 0;
  }
  size_t axes = 0;
  if (gfnt_face_axis_count(face, &axes, NULL) == GFNT_OK) {
    for (size_t a = 0; a < axes && a < 64; a++) {
      GFNT_Axis axis;
      if (gfnt_face_axis_at(face, a, &axis, NULL) == GFNT_OK && (axis.tag == GFNT_TAG('s', 'l', 'n', 't') || axis.tag == GFNT_TAG('i', 't', 'a', 'l'))) {
        return 0;
      }
    }
  }
  const GFNT_Os2 * os2 = NULL;
  const GFNT_Post * post = NULL;
  if (gfnt_face_os2(face, &os2, NULL) == GFNT_OK && os2 && (os2->fs_selection & 0x0201u) != 0) {
    return 0;
  }
  if (gfnt_face_post(face, &post, NULL) == GFNT_OK && post && post->italic_angle != 0) {
    return 0;
  }
  const double degrees = st->italic == 2 ? st->oblique : 14.0;
  return degrees == 0 ? 0 : (double) gmath_tan(degrees * 3.14159265358979323846 / 180.0);
}

/*
 * Synthetic bold: a face lighter than 600 asked for at a weight of 600 or more (and with no `wght` axis to move) is emboldened, as the browsers do it, by a stroke in
 * the fill's paint whose width is a fraction of the size that falls from 1/24 (at 9 and below) to 1/32 (at 36 and above), the outline growing by half of it each way.
 */
static double synthetic_embolden(const GFNT_Face * face, const tstyle * st, double size) {
  if (!face || !st->synthesis_weight || !(st->weight >= 600)) {
    return 0;
  }
  size_t axes = 0;
  if (gfnt_face_axis_count(face, &axes, NULL) == GFNT_OK) {
    for (size_t a = 0; a < axes && a < 64; a++) {
      GFNT_Axis axis;
      if (gfnt_face_axis_at(face, a, &axis, NULL) == GFNT_OK && axis.tag == GFNT_TAG('w', 'g', 'h', 't')) {
        return 0;
      }
    }
  }
  const GFNT_Os2 * os2 = NULL;
  if (gfnt_face_os2(face, &os2, NULL) == GFNT_OK && os2 && os2->weight_class >= 600) {
    return 0;
  }
  const double fraction = size <= 9 ? 1.0 / 24.0 : size >= 36 ? 1.0 / 32.0 : 1.0 / 24.0 + (1.0 / 32.0 - 1.0 / 24.0) * (size - 9.0) / 27.0;
  return size * fraction;
}

/* A copy of `in` under `map`: every segment mapped (an arc as an arc). NULL in `*out` when it could not be made. */
/*
 * A glyph of a face whose strike at the size is a colour bitmap (`CBDT` of PNG pictures, the emoji of Noto Color Emoji): the picture, interned as an
 * image of the waist, and the map of its pixels into the text's space: the strike's pixels are `size / ppem` user units, the bitmap's top left
 * is its bearings from the glyph's origin on the baseline.  A glyph the strike does not carry has `*found` false and is drawn as the outline
 * answers (or is missing, as any glyph a font lacks).  The decoded bytes count against the document's image budget.
 */
typedef struct tcolor {
  const GSHSCENE_Resource * image;
  double width, height;
  GSHGEOM_Map map;
} tcolor;

static GVEC_Result color_bitmap_glyph(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, const GFNT_Face * face, uint32_t id, double size, double x, double y,
    tcolor * out, bool * found) {
  *found = false;
  size_t strikes = 0;
  if (gfnt_face_strike_count(face, &strikes, NULL) != GFNT_OK || strikes == 0) {
    return GVEC_OK;
  }
  uint32_t ppem = size >= 1 ? (uint32_t) (size + 0.5) : 1;
  GFNT_Strike strike;
  bool from_outlines = false;
  if (gfnt_face_select_strike(face, ppem, GFNT_STRIKE_NEAREST, &strike, &from_outlines, NULL) != GFNT_OK || from_outlines ||
      strike.kind != GFNT_GLYPH_BITMAP_PNG || strike.ppem_x == 0 || strike.ppem_y == 0) {
    return GVEC_OK;
  }
  GFNT_ColorBitmap bitmap;
  memset(&bitmap, 0, sizeof bitmap);
  GFNT_Result fr = gfnt_face_glyph_color_bitmap(face, id, strike.index, &bitmap, NULL);
  if (fr == GFNT_ERR_OOM) {
    return GVEC_ERR_OOM;
  }
  if (fr != GFNT_OK) {
    return GVEC_OK; /* the strike does not carry this glyph, or its bytes are not a picture: the glyph is as a font without one */
  }
  GVEC_Result result = GVEC_OK;
  GIMG_Raster * raster = NULL;
  if (bitmap.bits_per_channel == 16) {
    gfnt_color_bitmap_to_8bit(&bitmap);
  }
  const GVEC_Limits * limits = &ctx->document->limits;
  const uint64_t bytes = (uint64_t) bitmap.width * (uint64_t) bitmap.height * 4u;
  if (bitmap.width == 0 || bitmap.height == 0 || bitmap.bits_per_channel != 8 || (uint64_t) bitmap.width * bitmap.height > (uint64_t) limits->max_image_pixels ||
      ctx->image_decoded + bytes > (uint64_t) limits->max_image_decoded_bytes) {
    result = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the colour glyphs of the text are more than max_image_pixels or max_image_decoded_bytes allows");
    goto done;
  }
  GIMG_Pixel_Format format = GIMG_PIXEL_RGBA8;
  format.alpha_form = bitmap.premultiplied ? GIMG_ALPHA_PREMULTIPLIED : GIMG_ALPHA_STRAIGHT;
  if (gimg_raster_create(bitmap.width, bitmap.height, &format, GIMG_RASTER_OWNED, NULL, 0, &raster) != GIMG_OK) {
    result = GVEC_ERR_OOM;
    goto done;
  }
  unsigned char * pixels = (unsigned char *) gimg_raster_pixels(raster);
  const size_t stride = gimg_raster_stride_bytes(raster);
  for (uint32_t row = 0; row < bitmap.height; row++) {
    memcpy(pixels + (size_t) row * stride, bitmap.rgba + (size_t) row * bitmap.stride, (size_t) bitmap.width * 4u);
  }
  GSHSCENE_Image_Params params;
  memset(&params, 0, sizeof params);
  params.space.primaries = GCOL_PRIMARIES_SRGB; /* a font's bitmaps are sRGB */
  params.space.transfer = GCOL_TRANSFER_SRGB;
  const GSHSCENE_Resource * resource = NULL;
  GSHSCENE_Result sr = gshscene_store_intern_image_take(ctx->store, raster, &params, &resource);
  if (sr == GSHSCENE_OK) {
    raster = NULL; /* the store has it */
  }
  else {
    result = sr == GSHSCENE_ERR_OOM ? GVEC_ERR_OOM : gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "a colour glyph is past what the waist's image resource carries");
    goto done;
  }
  result = gvec_lw_hold(ctx, resource);
  if (result != GVEC_OK) {
    goto done;
  }
  ctx->image_decoded += bytes;
  const double sx = size / (double) strike.ppem_x, sy = size / (double) strike.ppem_y;
  const double m[4] = {sx, 0, 0, sy};
  const double t[2] = {x + (double) bitmap.bearing_x * sx, y - (double) bitmap.bearing_y * sy};
  if (gshgeom_map_from_matrix(2, m, t, &out->map) != GSHGEOM_OK) {
    result = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "a colour glyph is placed past the range the waist can carry");
    goto done;
  }
  out->image = resource;
  out->width = (double) bitmap.width;
  out->height = (double) bitmap.height;
  *found = true;
done:
  gimg_raster_destroy(raster);
  gfnt_color_bitmap_free(&bitmap);
  return result;
}

GSHGEOM_Result gvec_lw_map_path(const GSHGEOM_Path * in, const GSHGEOM_Map * map, GSHGEOM_Path ** out) {
  GSHGEOM_Path * path = NULL;
  GSHGEOM_Result g = gshgeom_path_create(NULL, NULL, 2, &path);
  *out = NULL;
  for (size_t i = 0, n = gshgeom_path_element_count(in); g == GSHGEOM_OK && i < n; i++) {
    GSHGEOM_Verb verb;
    g = gshgeom_path_verb(in, i, &verb);
    if (g != GSHGEOM_OK) {
      break;
    }
    if (verb == GSHGEOM_VERB_ARC) {
      GSHGEOM_Arc arc, moved;
      g = gshgeom_path_arc(in, i, &arc);
      if (g == GSHGEOM_OK) {
        g = gshgeom_arc_map(map, &arc, &moved);
      }
      if (g == GSHGEOM_OK) {
        g = gshgeom_path_append_arc(path, &moved);
      }
      continue;
    }
    GSHGEOM_Element el;
    g = gshgeom_path_element(in, i, &el);
    if (g != GSHGEOM_OK) {
      break;
    }
    GSHGEOM_Curve c;
    if (verb == GSHGEOM_VERB_MOVE) {
      GSHGEOM_Point p;
      g = gshgeom_map_apply_point(map, el.curve.p[0], &p);
      if (g == GSHGEOM_OK) {
        g = gshgeom_path_move_to(path, p);
      }
      continue;
    }
    if (verb == GSHGEOM_VERB_CLOSE) {
      g = gshgeom_path_close(path);
      continue;
    }
    g = gshgeom_map_apply_curve(map, &el.curve, &c);
    if (g != GSHGEOM_OK) {
      break;
    }
    switch (verb) {
    case GSHGEOM_VERB_LINE: g = gshgeom_path_line_to(path, c.p[1]); break;
    case GSHGEOM_VERB_QUADRATIC: g = gshgeom_path_quadratic_to(path, c.p[1], c.p[2]); break;
    case GSHGEOM_VERB_CUBIC: g = gshgeom_path_cubic_to(path, c.p[1], c.p[2], c.p[3]); break;
    case GSHGEOM_VERB_RATIONAL_QUADRATIC: g = gshgeom_path_rational_quadratic_to(path, c.p[1], c.p[2], c.w); break;
    case GSHGEOM_VERB_RATIONAL_CUBIC: g = gshgeom_path_rational_cubic_to(path, c.p[1], c.p[2], c.p[3], c.w); break;
    default: g = GSHGEOM_ERR_UNSUPPORTED; break;
    }
  }
  if (g != GSHGEOM_OK) {
    gshgeom_path_destroy(path);
    return g;
  }
  *out = path;
  return GSHGEOM_OK;
}

/* The union of the cells of the glyphs a..b (a hidden glyph has none).  A glyph's cell holds the spacing after it; the box stops where the
 * glyph does, so a letter-spacing never adds space after the last one. */
/* A contour of `n` points on an ellipse about (cx, cy), radii rx and ry, turned by `turn` radians; clockwise in the element's space (y down) unless
 * `hole`, which winds the other way. */
static void mark_ellipse(double * out, size_t n, double cx, double cy, double rx, double ry, double turn, bool hole) {
  const double ct = gmath_cos(turn), st = gmath_sin(turn);
  for (size_t i = 0; i < n; i++) {
    const double a = 6.283185307179586 * (double) (hole ? n - i : i) / (double) n;
    const double ex = rx * gmath_cos(a), ey = ry * gmath_sin(a);
    out[2 * i] = cx + ex * ct - ey * st;
    out[2 * i + 1] = cy + ex * st + ey * ct;
  }
}

/*
 * A mark no face of the span has, drawn as the shape `text-emphasis-style` names (the module: "the marks may instead be synthesized by the UA"), in
 * the em box of the mark's size `m` whose origin is the mark glyph's (x, y): `m` wide, 0.8 m above the baseline and 0.2 m below, the shape centered
 * in it. A dot is a disc of radius 0.15 m and a circle one of 0.3 m; a double circle is a ring of 0.3 m about a disc of 0.15 m (open: about a ring);
 * a triangle points up, its corners 0.3 m from the center; a sesame is an ellipse 0.1 m by 0.2 m leaned a sixth of a turn. An open shape is its
 * outline 0.06 m thick (a triangle's and a sesame's, the shape less the shape at 0.6 of its size). A string no face has draws nothing here.
 */
static GVEC_Result synthetic_mark(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, const tglyph * mk, const GSHSCENE_Resource ** out) {
  *out = NULL;
  enum { N = 48 };
  double pts[4 * N * 2];
  size_t counts[4];
  size_t contours = 0, used = 0;
  const double m = mk->size, cx = mk->x + m / 2, cy = mk->y - 0.3 * m;
  const double thick = 0.06 * m;
#define RING(r, hole_too) do { mark_ellipse(pts + 2 * used, N, cx, cy, (r), (r), 0, false); counts[contours++] = N; used += N; \
    if (hole_too) { mark_ellipse(pts + 2 * used, N, cx, cy, (r) - thick, (r) - thick, 0, true); counts[contours++] = N; used += N; } } while (0)
  switch (mk->mark_shape) {
  case EMPH_DOT:
    RING(0.15 * m, mk->mark_open);
    break;
  case EMPH_CIRCLE:
    RING(0.3 * m, mk->mark_open);
    break;
  case EMPH_DOUBLE_CIRCLE:
    RING(0.3 * m, true);
    RING(0.15 * m, mk->mark_open);
    break;
  case EMPH_TRIANGLE:
    for (int pass = 0; pass < (mk->mark_open ? 2 : 1); pass++) {
      const double rr = pass == 0 ? 0.3 * m : 0.18 * m;
      for (int k = 0; k < 3; k++) {
        const int kk = pass == 0 ? k : 2 - k;
        const double a = -1.5707963267948966 + 2.0943951023931957 * (double) kk;
        pts[2 * (used + (size_t) k)] = cx + rr * gmath_cos(a);
        pts[2 * (used + (size_t) k) + 1] = cy + rr * gmath_sin(a);
      }
      counts[contours++] = 3;
      used += 3;
    }
    break;
  case EMPH_SESAME:
    mark_ellipse(pts, N, cx, cy, 0.1 * m, 0.2 * m, -0.5235987755982988, false);
    counts[contours++] = N;
    used += N;
    if (mk->mark_open) {
      mark_ellipse(pts + 2 * used, N, cx, cy, 0.06 * m, 0.12 * m, -0.5235987755982988, true);
      counts[contours++] = N;
      used += N;
    }
    break;
  default:
    return GVEC_OK;
  }
#undef RING
  gvec_lw_geometry kind;
  GVEC_Result r = gvec_lw_contours_path(ctx, pts, counts, contours, &kind, out);
  if (r == GVEC_OK && kind == GVEC_LW_GEOMETRY_LIMIT) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "an emphasis mark is past the range the waist can carry");
  }
  if (r == GVEC_OK && kind != GVEC_LW_GEOMETRY_PATH) {
    *out = NULL;
  }
  return r;
}

/* The code point of a shape of `text-emphasis-style` (CSS Text Decoration 4 names each): filled, then open. */
uint32_t gvec_lw_text_emphasis_code_point(int shape, bool open) {
  static const uint32_t cps[][2] = {{0, 0}, {0x2022, 0x25E6}, {0x25CF, 0x25CB}, {0x25C9, 0x25CE}, {0x25B2, 0x25B3}, {0xFE45, 0xFE46}};
  return shape >= EMPH_DOT && shape <= EMPH_SESAME ? cps[shape][open ? 1 : 0] : 0;
}

/*
 * Emphasis marks (CSS Text Decoration 4, "Additional Controls for Emphasis Marks"), added to `glyphs` after the text's own glyphs, once its layout
 * is done and before vertical text is put back: one for each typographic character unit (grapheme cluster) of a span with a `text-emphasis-style`
 * that glayinline_emphasis_marks_unit() says takes one ("not drawn for" separators, most punctuation, controls). The mark is the style's character (or the
 * string's first cluster) in the span's fonts at half its size with the `ruby` feature ("drawn using the element's font settings with the addition of
 * the ruby feature and the size scaled down 50%"), centered on the unit's advance, outside the text's over (or under) edge, "as if each character was
 * assigned the mark as its ruby annotation text". In a vertical typographic mode the marks stay upright ("they do not rotate to match the writing
 * mode"), to the right of the column or, for `left`, to its left. A mark no face has is drawn here as the shape it names (the module lets the UA
 * synthesize them). A cluster of several units (a ligature) shares its advance between them. A mark goes with its unit's turn, path and stretch.
 */
static GVEC_Result emphasis_marks(gvec_lw_ctx * ctx, tctx * t, const GVEC_Svg_Element * e, tglyph * glyphs, size_t * glyph_count, size_t capacity) {
  const size_t base_count = *glyph_count;
  if (t->count == 0) {
    return GVEC_OK;
  }
  /* The characters that begin a grapheme cluster. */
  const uint32_t * cps;
  const bool * unit_start = typographic_starts(t, &cps);
  if (!unit_start) {
    return GVEC_ERR_OOM;
  }
  for (size_t g = 0; g < base_count; g++) {
    const tglyph * gl = &glyphs[g];
    const tstyle * st = &t->styles[gl->style];
    if (!st->emphasis || gl->hidden || (g > 0 && glyphs[g - 1].ch == gl->ch) || (gl->combined && !gl->combine_first)) {
      continue;
    }
    /* The glyphs of this cluster, and the characters it is of: from its character to the next character any glyph begins at. */
    size_t h = g + 1;
    while (h < base_count && glyphs[h].ch == gl->ch) {
      h++;
    }
    size_t ch_end = t->count;
    for (size_t k = 0; k < base_count; k++) {
      if (glyphs[k].ch > gl->ch && glyphs[k].ch < ch_end && !glyphs[k].mark) {
        ch_end = glyphs[k].ch;
      }
    }
    double x0 = gl->cell_x0, x1 = gl->cell_x1, y0 = gl->cell_y0, y1 = gl->cell_y1;
    for (size_t k = g + 1; k < h; k++) {
      x0 = glyphs[k].cell_x0 < x0 ? glyphs[k].cell_x0 : x0;
      x1 = glyphs[k].cell_x1 > x1 ? glyphs[k].cell_x1 : x1;
      y0 = glyphs[k].cell_y0 < y0 ? glyphs[k].cell_y0 : y0;
      y1 = glyphs[k].cell_y1 > y1 ? glyphs[k].cell_y1 : y1;
    }
    x1 -= gl->trail; /* the spacing after the cluster is not the character's */
    if (gl->combined) {
      /* A composition is "treated as a single glyph representing the Object Replacement Character U+FFFC" for emphasis: one unit, which takes a mark,
       * across its em square. */
      x0 = gl->cell_x0;
      x1 = gl->cell_x0 + gl->advance;
      y0 = gl->cell_y0;
      y1 = gl->cell_y1;
      size_t k = g + 1;
      while (k < base_count && glyphs[k].combined && !glyphs[k].combine_first) {
        k++;
      }
      ch_end = k < base_count ? glyphs[k].ch : t->count;
    }
    /* A line feed that ends the line has no glyph and is not of the cluster before it. */
    while (ch_end > gl->ch + 1 && t->chars[ch_end - 1].newline) {
      ch_end--;
    }
    size_t units = 0;
    for (size_t c = gl->ch; c < ch_end; c++) {
      units += unit_start[c] || c == gl->ch;
    }
    if (gl->combined) {
      units = 1;
    }
    const bool upright_marks = t->vertical && st->orientation != 2; /* a vertical typographic mode */
    const double m = st->size / 2;
    if (!(m > 0)) {
      continue;
    }
    size_t index = 0;
    for (size_t c = gl->ch; c < ch_end; index++) {
      size_t c_end = c + 1;
      while (c_end < ch_end && (gl->combined || !unit_start[c_end])) {
        c_end++;
      }
      const size_t u = st->rtl ? units - 1 - index : index;
      static const uint32_t replacement = 0xFFFC;
      const bool marked = gl->combined ? glayinline_emphasis_marks_unit(&replacement, 1) : glayinline_emphasis_marks_unit(cps + c, c_end - c);
      c = c_end;
      if (!marked) {
        continue;
      }
      const double cx = x0 + (x1 - x0) * ((double) u + 0.5) / (double) units;
      /* The mark's text, its face and its glyphs. */
      uint32_t text[8];
      size_t length = 0;
      if (st->emphasis == EMPH_STRING) {
        memcpy(text, st->emphasis_text, st->emphasis_length * sizeof text[0]);
        length = st->emphasis_length;
      }
      else {
        text[0] = gvec_lw_text_emphasis_code_point(st->emphasis, st->emphasis_open);
        length = 1;
      }
      const GFNT_Face * face = NULL;
      bool found = false;
      const gvec_lw_font_ask ask = font_ask_of(st);
      GVEC_Result r = gvec_lw_font_face(ctx, &ask, text[0], &face, &found, NULL, NULL);
      if (r != GVEC_OK) {
        return r;
      }
      GFNT_ShapedRun run;
      memset(&run, 0, sizeof run);
      uint16_t upem = 0;
      bool shaped = false;
      if (face && (found || st->emphasis == EMPH_STRING) && gfnt_face_units_per_em(face, &upem, NULL) == GFNT_OK && upem) {
        GFNT_ShapeFeature ruby = {GFNT_TAG('r', 'u', 'b', 'y'), 1, 0, GFNT_SHAPE_END};
        GFNT_ShapeOptions options;
        memset(&options, 0, sizeof options);
        options.language = st->language;
        options.features = &ruby;
        options.feature_count = 1;
        GFNT_Result fr = gfnt_face_shape(face, text, length, &options, NULL, &run, NULL);
        if (fr == GFNT_ERR_OOM) {
          return GVEC_ERR_OOM;
        }
        shaped = fr == GFNT_OK && run.count > 0 && (found || st->emphasis == EMPH_STRING);
      }
      double advance = m, ascent = 0.8 * m, descent = 0.2 * m;
      if (shaped) {
        const double s = m / (double) upem;
        advance = 0;
        for (size_t k = 0; k < run.count; k++) {
          advance += (double) run.glyphs[k].x_advance * s;
        }
        GFNT_LineMetrics line;
        if (gfnt_face_line_metrics(face, GFNT_LINE_METRICS_FONT, NULL, &line, NULL) == GFNT_OK) {
          ascent = (double) line.ascent * s;
          descent = -(double) line.descent * s;
        }
      }
      /* Where the mark's origin goes, in the frame the text is laid out in. */
      double ox, oy;
      if (upright_marks) {
        /* Put back, the frame's (x, y) is (-y, x) in the element: the mark's box runs from the column's right edge (-y0) outward, or ends at its left
         * edge (-y1), and its em box is centered on the unit along the column. */
        oy = st->emphasis_left ? y1 + advance : y0;
        ox = cx + (ascent - descent) / 2;
      }
      else {
        ox = cx - advance / 2;
        oy = st->emphasis_under ? y1 + ascent : y0 - descent;
      }
      if (gl->on_path) {
        /* On a path the glyph's origin is where the path put it, and its turn is about that: the mark is placed from it. */
        ox = gl->x + (ox - gl->cell_x0);
        oy = gl->y + (oy - gl->base);
      }
      const size_t needed = shaped ? run.count : 1;
      if (*glyph_count + needed > capacity) {
        gfnt_shaped_run_free(&run);
        return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the text has more glyphs than the lowering keeps");
      }
      double pen = 0;
      for (size_t k = 0; k < needed; k++) {
        tglyph * mk = &glyphs[(*glyph_count)++];
        *mk = *gl;
        mk->mark = shaped ? 1 : 2;
        mk->mark_shape = st->emphasis;
        mk->mark_open = st->emphasis_open;
        mk->mark_color = st->emphasis_color;
        mk->face = shaped ? face : NULL;
        mk->coords = NULL;
        mk->coord_count = 0;
        mk->id = shaped ? run.glyphs[k].glyph : 0;
        mk->size = m;
        const double s = shaped ? m / (double) upem : 0;
        const double dx = shaped ? (double) run.glyphs[k].x_offset * s : 0, dy = shaped ? (double) run.glyphs[k].y_offset * s : 0;
        if (upright_marks) {
          /* along the mark's own line, which is across the column: frame -y */
          mk->x = ox - dy;
          mk->y = oy - pen - dx;
          mk->sideways = false;
          mk->rotate = gl->rotate - (gl->sideways ? 90.0 : 0.0);
        }
        else {
          mk->x = ox + pen + dx;
          mk->y = oy - dy;
        }
        pen += shaped ? (double) run.glyphs[k].x_advance * s : advance;
        mk->advance = advance;
        mk->trail = 0;
        mk->cell_x0 = mk->cell_x1 = cx;
        mk->cell_y0 = mk->cell_y1 = upright_marks ? oy : oy;
        mk->placed = false;
      }
      gfnt_shaped_run_free(&run);
    }
  }
  return GVEC_OK;
}

static void cells_box(const tglyph * glyphs, size_t a, size_t b, bool vertical, GSHGEOM_Bounds * box) {
  box->empty = 1;
  for (size_t g = a; g < b; g++) {
    if (glyphs[g].hidden || glyphs[g].mark) {
      continue; /* an emphasis mark is not in the text's box, as a decoration is not */
    }
    if (glyphs[g].placed) {
      const double * pb = glyphs[g].placed_box;
      if (box->empty) {
        box->min.x = pb[0], box->min.y = pb[1], box->max.x = pb[2], box->max.y = pb[3];
        box->empty = 0;
        continue;
      }
      if (pb[0] < box->min.x) box->min.x = pb[0];
      if (pb[1] < box->min.y) box->min.y = pb[1];
      if (pb[2] > box->max.x) box->max.x = pb[2];
      if (pb[3] > box->max.y) box->max.y = pb[3];
      continue;
    }
    const bool along_y = vertical && !glyphs[g].on_path;
    const double x1 = glyphs[g].cell_x1 - (along_y ? 0 : glyphs[g].trail);
    const double y1 = glyphs[g].cell_y1 - (along_y ? glyphs[g].trail : 0);
    if (box->empty) {
      box->min.x = glyphs[g].cell_x0, box->max.x = x1;
      box->min.y = glyphs[g].cell_y0, box->max.y = y1;
      box->empty = 0;
      continue;
    }
    if (glyphs[g].cell_x0 < box->min.x) box->min.x = glyphs[g].cell_x0;
    if (x1 > box->max.x) box->max.x = x1;
    if (glyphs[g].cell_y0 < box->min.y) box->min.y = glyphs[g].cell_y0;
    if (y1 > box->max.y) box->max.y = y1;
  }
}

static const gvec_lw_text_probe * g_text_probe;

void gvec_lw_text_probe_set(const gvec_lw_text_probe * probe) {
  g_text_probe = probe;
}

const gvec_lw_text_probe * gvec_lw_text_probe_get(void) {
  return g_text_probe;
}

/* The room one reading of the content takes, its styles apart: they are of both readings where there are two. */
static bool make_room(tctx * t) {
  gvec_arena * arena = &t->lw->arena;
  t->lists = gvec_arena_array(arena, t->list_capacity, sizeof *t->lists, sizeof(void *));
  t->lengths = gvec_arena_array(arena, t->length_capacity, sizeof *t->lengths, sizeof(void *));
  t->chars = gvec_arena_array(arena, t->capacity, sizeof *t->chars, sizeof(double));
  t->decors = gvec_arena_array(arena, t->decor_capacity, sizeof *t->decors, sizeof(void *));
  return t->lists && t->chars && t->lengths && t->decors;
}

/* A glyph that carries its character cluster's characters, and where they begin in the text of its run. */
typedef struct text_owner {
  size_t ch;
  size_t glyph; /* among the drawn glyphs of the run */
  uint32_t start;
} text_owner;

static int by_character(const void * a, const void * b) {
  const size_t x = *(const size_t *) a, y = *(const size_t *) b;
  return x < y ? -1 : x > y;
}

static int by_owner(const void * a, const void * b) {
  const text_owner * x = a, * y = b;
  if (x->ch != y->ch) {
    return x->ch < y->ch ? -1 : 1;
  }
  return x->glyph < y->glyph ? -1 : x->glyph > y->glyph;
}

/* Where the cluster that begins at character `ch` ends: the next character any glyph begins at. `starts` is sorted. */
static size_t cluster_end(const size_t * starts, size_t n, size_t ch, size_t last) {
  size_t lo = 0, hi = n;
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    if (starts[mid] > ch) {
      hi = mid;
    }
    else {
      lo = mid + 1;
    }
  }
  return lo < n ? starts[lo] : last;
}

/* Whether a glyph of `g` to `h` is the hyphen of the character `ch`. */
static bool hyphen_at(const tglyph * glyphs, size_t g, size_t h, size_t ch) {
  for (size_t k = g; k < h; k++) {
    if (glyphs[k].hyphen && glyphs[k].ch == ch) {
      return true;
    }
  }
  return false;
}

/*
 * The characters of the `drawn` glyphs that are the run of the glyphs `g` to `h`, and a text of none for the draws after the first. A
 * character cluster's characters come with its first glyph, so that runs that share a cluster say them once; an emphasis mark stands
 * for none.
 */
static GVEC_Result run_texts(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, const tctx * t, const tglyph * glyphs, size_t g, size_t h, size_t drawn,
    const size_t * starts, size_t start_count, const GSHSCENE_Resource ** text, const GSHSCENE_Resource ** none) {
  if (!drawn) {
    return GVEC_OK;
  }
  text_owner * owners = gvec_arena_array(&ctx->arena, drawn, sizeof *owners, sizeof(double));
  size_t * chs = gvec_arena_array(&ctx->arena, drawn, sizeof *chs, sizeof(double));
  uint32_t * clusters = gvec_arena_array(&ctx->arena, drawn, sizeof *clusters, sizeof(double));
  if (!owners || !chs || !clusters) {
    return GVEC_ERR_OOM;
  }
  size_t count = 0, at = 0, characters = 0;
  for (size_t k = g; k < h; k++) {
    if (glyphs[k].id == GFNT_GLYPH_NONE) {
      continue;
    }
    chs[at] = glyphs[k].ch;
    if (!glyphs[k].mark && (k == 0 || glyphs[k - 1].ch != glyphs[k].ch || glyphs[k - 1].id == GFNT_GLYPH_NONE || glyphs[k - 1].mark)) {
      owners[count].ch = glyphs[k].ch;
      owners[count].glyph = at;
      characters += cluster_end(starts, start_count, glyphs[k].ch, t->count) - glyphs[k].ch;
      count++;
    }
    at++;
  }
  char * bytes = gvec_arena_array(&ctx->arena, characters * 4 + 1, 1, sizeof(double));
  if (!bytes) {
    return GVEC_ERR_OOM;
  }
  qsort(owners, count, sizeof *owners, by_owner);
  size_t length = 0, last = 0;
  for (size_t k = 0; k < count; k++) {
    const size_t begin = length;
    size_t end = cluster_end(starts, start_count, owners[k].ch, t->count);
    if (hyphen_at(glyphs, g, h, owners[k].ch)) {
      /* The drawn hyphen of a soft hyphen is that soft hyphen (ISO 32000-1, 14.8.2.2.3), whatever it is drawn as. */
      length += guni_utf8_encode(0xAD, bytes + length);
      end = owners[k].ch;
    }
    for (size_t c = owners[k].ch; c < end; c++) {
      const tchar * ch = &t->chars[c];
      if (!ch->newline && t->styles[ch->style].size != 0 && ch->written != GVEC_LW_NOT_WRITTEN) {
        length += guni_utf8_encode(ch->written ? ch->written : ch->cp, bytes + length);
      }
    }
    /* What `text-transform` made of one character with the one before shares its cluster: the drawn glyphs stand for it together. */
    const bool joined = k && owners[k - 1].ch + 1 == owners[k].ch && t->chars[owners[k].ch].written == GVEC_LW_NOT_WRITTEN;
    owners[k].start = joined ? owners[k - 1].start : (uint32_t) begin;
    if (length > begin) {
      last = begin;
    }
  }
  for (size_t k = 0; k < count; k++) {
    if (length && owners[k].start >= length) {
      owners[k].start = (uint32_t) last;
    }
  }
  memset(clusters, 0, drawn * sizeof *clusters);
  GSHSCENE_Run_Text desc = {bytes, 0, clusters, drawn};
  GSHSCENE_Result s = gshscene_store_intern_run_text(ctx->store, &desc, none);
  if (s == GSHSCENE_OK) {
    GVEC_Result r = gvec_lw_hold(ctx, *none);
    if (r != GVEC_OK) {
      return r;
    }
  }
  if (s == GSHSCENE_OK && length) {
    for (size_t i = 0; i < drawn; i++) {
      size_t lo = 0, hi = count;
      while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (owners[mid].ch < chs[i]) {
          lo = mid + 1;
        }
        else {
          hi = mid;
        }
      }
      /* A glyph whose cluster another run carries joins its neighbor's. */
      clusters[i] = lo < count && owners[lo].ch == chs[i] ? owners[lo].start : i ? clusters[i - 1] : 0;
    }
    desc.length = length;
    s = gshscene_store_intern_run_text(ctx->store, &desc, text);
    if (s == GSHSCENE_OK) {
      GVEC_Result r = gvec_lw_hold(ctx, *text);
      if (r != GVEC_OK) {
        return r;
      }
    }
  }
  else if (s == GSHSCENE_OK) {
    *text = *none;
  }
  if (s == GSHSCENE_ERR_INVALID) { /* characters that are no UTF-8 (a lone surrogate): the run is left without a text */
    *text = NULL;
    *none = NULL;
    return GVEC_OK;
  }
  if (s != GSHSCENE_OK) {
    return s == GSHSCENE_ERR_OOM ? GVEC_ERR_OOM : gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the text is past what the waist can carry");
  }
  return GVEC_OK;
}

/* Read the content of the text element `inst` into the characters of `t`, with the decorations of the elements it is inside and without the white space at its end. */
static GVEC_Result read_content(tctx * t, const GVEC_Svg_Instance * inst) {
  gvec_lw_ctx * ctx = t->lw;
  tspan root = {inst, NULL, 0, 0, false};
  GVEC_Result r = GVEC_OK;
  if (t->on_line && t->first_line) {
    r = instance_made(t, gvec_svg_instance_element(inst), gvec_svg_instance_first_line(ctx->style, inst, &root.line));
  }
  if (r == GVEC_OK && !t->refused) {
    r = walk(t, &root, NULL, 0);
  }
  if (r != GVEC_OK || t->refused) {
    return r;
  }
  t->line_root = root.line_style;
  /* The decorations of the elements the text is inside (a `g` that says `underline`) cover all of it, outermost first. */
  const GVEC_Svg_Instance * chain[TEXT_DEPTH_MAX];
  size_t depth = 0;
  for (const GVEC_Svg_Instance * up = gvec_svg_instance_parent(inst); up && depth < TEXT_DEPTH_MAX; up = gvec_svg_instance_parent(up)) {
    chain[depth++] = up;
  }
  for (size_t k = depth; r == GVEC_OK && k-- > 0;) {
    bool boxless;
    r = gvec_lw_contents(ctx, chain[k], &boxless);
    if (r != GVEC_OK || boxless) {
      continue;
    }
    /* A decoration of an element outside the text is drawn with the fill and stroke of the element that declares it (SVG 2, 11.? "the fill and
     * stroke of the text decoration are given by the fill and stroke of the text at the point where the text decoration is declared"), and the
     * font of the text. The references draw it with the text's own paint; Chromium and Firefox with the declaring element's. */
    r = record_decoration(t, chain[k], root.style, 0, t->count);
  }
  if (r == GVEC_OK && t->count > 0 && t->chars[t->count - 1].cp == ' ') {
    bool keep = false;
    r = preserves(ctx, inst, &keep);
    if (r == GVEC_OK && !keep) {
      t->count--; /* The trailing white space of the text is dropped. */
    }
  }
  return r;
}

static GVEC_Result text_layout(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, gvec_lw_text * out, bool * usable, GSHGEOM_Measured ** held) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  memset(out, 0, sizeof *out);
  *usable = false;
  const GVEC_Fonts * fonts = ctx->options ? ctx->options->fonts : NULL;
  if (!fonts) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_TEXT, "no fonts were given, so text cannot be drawn");
  }
  /* The room the content can take: its bytes bound its characters, its elements bound its spans and lists. */
  size_t bytes = 0, elements = 0, trefs = 0;
  {
    /* The element and the elements inside it to the depth the walk takes (walk() refuses deeper ones before it reads them): one cursor for each level of the tree (the next child to look at), so a level of any
     * number of children is counted whole. (The count was made on a stack of elements the size of the depth limit that took every child of an element, so the
     * children past the 64th were not counted: a text with more spans than that was given arrays too small for its characters.) */
    struct {
      const GVEC_Svg_Element * element;
      const GVEC_Svg_Node * next;
    } level[TEXT_DEPTH_MAX + 2];
    size_t depth = 0;
    level[0].element = e;
    level[0].next = gvec_svg_element_first_node(e);
    depth = 1;
    elements = 1;
    trefs = strcmp(e->name, "tref") == 0;
    while (depth) {
      const GVEC_Svg_Node * node = level[depth - 1].next;
      if (!node) {
        depth--;
        continue;
      }
      level[depth - 1].next = gvec_svg_node_next(node);
      size_t n;
      if (gvec_svg_node_text(node, &n)) {
        bytes += n;
      }
      else if (gvec_svg_node_element(node) && depth <= TEXT_DEPTH_MAX) { /* the walk takes elements to this depth and refuses the ones below it */
        const GVEC_Svg_Element * child = gvec_svg_node_element(node);
        elements++;
        trefs += strcmp(child->name, "tref") == 0;
        level[depth].element = child;
        level[depth].next = gvec_svg_element_first_node(child);
        depth++;
      }
    }
  }
  if (bytes > TEXT_CHARACTERS_MAX) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the text has more characters than the lowering shapes");
  }
  tctx t;
  memset(&t, 0, sizeof t);
  t.lw = ctx;
  t.text = inst;
  t.line_end = SIZE_MAX;
  GVEC_Result r = gvec_svg_pseudo_declared(ctx->style, inst, GVEC_PSEUDO_FIRST_LINE, &t.first_line);
  if (r == GVEC_OK) {
    r = gvec_svg_pseudo_declared(ctx->style, inst, GVEC_PSEUDO_FIRST_LETTER, &t.letter);
  }
  if (r != GVEC_OK) {
    return r;
  }
  t.on_line = t.first_line || t.letter;
  t.dutch = t.letter && dutch(inst);
  /* An element has a style, one more on the first line, and one more where the content is read again for the lines after that one; the first letter has one. */
  t.style_capacity = (elements + 1) * (t.first_line ? 3 : 1) + TEXT_DEPTH_MAX + 1;
  t.list_capacity = 5 * (elements + 1);
  t.capacity = bytes;
  if (trefs) {
    /* A tref brings the characters of the text it names: at most all the document's. */
    size_t extra = ctx->document->text_bytes > TEXT_CHARACTERS_MAX / trefs ? TEXT_CHARACTERS_MAX : ctx->document->text_bytes * trefs;
    t.capacity += extra;
  }
  t.capacity += t.capacity / 2 + 1; /* a case mapping makes three characters of two bytes (U+0390), and no more of any */
  t.styles = gvec_arena_array(&ctx->arena, t.style_capacity, sizeof *t.styles, sizeof(void *));
  t.length_capacity = elements + 1;
  /* A decoration of each element and of each around the text, twice where the first line has a style of its own (and twice again for the lines after it, which
   * gvec_lw_text_flow() puts with the first line's), and the pseudo-elements' own. */
  t.decor_capacity = (elements + TEXT_DEPTH_MAX + 2) * (t.first_line ? 4 : 1) + 2;
  if (!t.styles || !make_room(&t)) {
    return GVEC_ERR_OOM;
  }
  tctx rest = t;
  r = read_content(&t, inst);
  if (r != GVEC_OK || t.refused) {
    return r;
  }
  bool two = false; /* the lines after the first are laid from a reading of their own */
  if (t.first_line) {
    r = gvec_lw_text_wraps(&t, inst, &two);
    if (r != GVEC_OK || t.refused) {
      return r;
    }
  }
  if (two) {
    rest.style_count = t.style_count;
    rest.first_line = rest.letter = rest.on_line = false;
    if (!make_room(&rest)) {
      return GVEC_ERR_OOM;
    }
    r = read_content(&rest, inst);
    if (r != GVEC_OK || rest.refused) {
      return r;
    }
    t.style_count = rest.style_count;
  }
  r = apply_lists(&t);
  if (r != GVEC_OK) {
    return r;
  }
  {
    GVEC_Svg_Style_Value mode;
    bool known;
    r = read_style(ctx, inst, GVEC_SVG_PROP_WRITING_MODE, &mode, &known);
    if (r != GVEC_OK || !known) {
      return r;
    }
    t.vertical_lr = gvec_lw_keyword_is(&mode, "vertical-lr");
    t.vertical = t.vertical_lr || gvec_lw_keyword_is(&mode, "vertical-rl");
    /* SVG 1.1's `tb` and `tb-rl` are not values the cascade knows, which drops them: they are read as written. */
    char word[32];
    if (!t.vertical && gvec_lw_keyword_is(&mode, "horizontal-tb") && chain_value(inst, "writing-mode", true, true, word, sizeof word)) {
      t.vertical = strcmp(word, "tb") == 0 || strcmp(word, "tb-rl") == 0;
    }
  }
  if (t.vertical) {
    /* The text is laid out as if it were horizontal in a frame turned a quarter (down is the line's direction, left is the next one's), and
     * the glyphs are put back afterwards: the lists of positions trade axes with it. */
    for (size_t k = 0; k < t.count; k++) {
      tchar * c = &t.chars[k];
      bool hx = c->has_x, hy = c->has_y;
      double x = c->x, y = c->y, dx = c->dx, dy = c->dy;
      c->has_x = hy;
      c->x = y;
      c->has_y = hx;
      c->y = -x;
      c->dx = dy;
      c->dy = -dx;
      c->has_dy = c->dy != 0;
    }
  }
  if (t.count == 0) {
    *usable = true;
    return GVEC_OK;
  }
  for (size_t k = 0; k < t.tpath_count; k++) {
    gvec_lw_geometry geometry;
    const GSHSCENE_Resource * resource = NULL;
    GVEC_Svg_Kind pk = gvec_svg_element_kind(t.tpaths[k].path);
    if (t.tpaths[k].segments) {
      r = gvec_lw_segments_path(ctx, t.tpaths[k].segments, t.tpaths[k].segment_count, &geometry, &resource);
    }
    else if (pk == GVEC_SVG_KIND_RECT || pk == GVEC_SVG_KIND_CIRCLE || pk == GVEC_SVG_KIND_ELLIPSE) {
      /* A shape of SVG 2 is the path of its outline, from the point its fill starts at. */
      const GVEC_Svg_Instance * shape_inst = NULL;
      bool shape_usable = true;
      r = gvec_lw_instance_of(ctx, t.tpaths[k].path, &shape_inst);
      if (r == GVEC_OK) {
        r = gvec_lw_primitive_of(ctx, shape_inst, &geometry, &resource, &shape_usable);
      }
      if (r == GVEC_OK && !shape_usable) {
        return GVEC_OK; /* The shape was refused (and reported). */
      }
    }
    else {
      r = gvec_lw_path_of(ctx, t.tpaths[k].path, NULL, true, &geometry, &resource);
    }
    if (r != GVEC_OK) {
      return r;
    }
    if (geometry == GVEC_LW_GEOMETRY_LIMIT) {
      return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the path of a textPath is past what the waist can carry");
    }
    if (geometry == GVEC_LW_GEOMETRY_EMPTY || !resource) {
      continue; /* A path with nothing on it: its text is not drawn. */
    }
    const GSHGEOM_Path * measured_path = gshscene_resource_path(resource);
    GSHGEOM_Path * under_map = NULL;
    GSHGEOM_Result mr = GSHGEOM_OK;
    if (t.tpaths[k].mapped) {
      mr = gvec_lw_map_path(measured_path, &t.tpaths[k].map, &under_map);
      if (mr == GSHGEOM_OK) {
        measured_path = under_map;
      }
    }
    if (mr == GSHGEOM_OK) {
      mr = gshgeom_measured_create(NULL, NULL, measured_path, 0, &held[k]);
    }
    gshgeom_path_destroy(under_map);
    if (mr != GSHGEOM_OK) {
      return mr == GSHGEOM_ERR_OOM ? GVEC_ERR_OOM : gvec_lw_refuse(ctx, e, GVEC_LOWER_TEXT, "the path of a textPath could not be measured");
    }
    t.tpaths[k].measured = held[k];
    /* The author's length of the path scales a distance along it (SVG 2, 9.6.1); one of zero, by infinity: off the path, but for a zero. */
    double wanted = 0;
    bool declared = false;
    if (!t.tpaths[k].percent) {
      const GVEC_Svg_Instance * path_inst = NULL;
      r = gvec_lw_instance_of(ctx, t.tpaths[k].path, &path_inst);
      if (r == GVEC_OK && path_inst) {
        r = gvec_lw_author_length(ctx, path_inst, &wanted, &declared);
      }
      if (r != GVEC_OK) {
        return r;
      }
    }
    if (declared) {
      if (wanted > 0) {
        t.tpaths[k].offset *= gshgeom_measured_length(held[k]) / wanted;
      }
      else if (t.tpaths[k].offset != 0) {
        t.tpaths[k].offset = t.tpaths[k].offset > 0 ? 1e15 : -1e15;
      }
    }
  }
  /* Four glyphs for each character of the text, and room for the emphasis marks: up to a cluster of eight glyphs for each. The array is
   * allocated at the capacity the layout and the marks are bounded by, so the two cannot disagree. */
  const size_t character_count = t.count + (two ? rest.count : 0);
  const size_t glyph_capacity = character_count * 4 + 4 + character_count * (sizeof t.styles[0].emphasis_text / sizeof t.styles[0].emphasis_text[0]);
  tglyph * glyphs = gvec_arena_array(&ctx->arena, glyph_capacity, sizeof *glyphs, sizeof(double));
  if (!glyphs) {
    return GVEC_ERR_OOM;
  }
  {
    /* An `inline-size` or a `shape-inside` makes the text wrapped: the paragraph layout breaks it into lines and places them, each line is a chunk of its own, and its
     * glyphs are in `glyphs` already. */
    bool wrapped;
    r = gvec_lw_text_flow(&t, two ? &rest : NULL, inst, glyphs, glyph_capacity, &wrapped);
    if (r != GVEC_OK || t.refused) {
      return r;
    }
    if (t.count == 0) {
      *usable = true;
      return GVEC_OK;
    }
  }
  if (!t.wrapped) {
    r = gvec_lw_text_lines(&t, inst);
    if (r != GVEC_OK || t.refused) {
      return r;
    }
  }
  drect * rects = NULL;
  size_t rect_count = 0, rect_capacity = 0;
  size_t glyph_count = 0;
  double pen_x = 0, pen_y = 0;
  /* Text with forced breaks: how far the positions and offsets so far have moved the characters from where CSS puts them (the `shift` of SVG 2, 11.5), which the
   * lines that follow keep. */
  double moved_x = 0, moved_y = 0;
  double path_moved_x = 0, path_moved_y = 0; /* ...and on a path, whose text begins at its offset wherever CSS has it on the line */
  uint32_t path_open = 0;                    /* the textPath of the chunk before, */
  double path_first_y = 0;                   /* and the baseline CSS has its first character on: the other lines are beside the path */
  size_t chunk_first_glyph = 0, wrapped_line = 0;
  /* A textLength over several text chunks is shared out over all of them, so the whole content's natural width is measured first: the first
   * pass lays the text out without those, the second with them. The characters' own offsets are used up by a layout, so they are kept. */
  tchar * saved_chars = NULL;
  if (t.length_count) {
    saved_chars = gvec_arena_array(&ctx->arena, t.count, sizeof *saved_chars, sizeof(double));
    if (!saved_chars) {
      return GVEC_ERR_OOM;
    }
    memcpy(saved_chars, t.chars, t.count * sizeof *saved_chars);
  }
  for (int pass = 0; pass < 2; pass++) {
  if (pass == 1) {
    bool any = false;
    for (size_t k = 0; k < t.length_count; k++) {
      any = any || t.lengths[k].multi;
    }
    if (!any) {
      break;
    }
    memcpy(t.chars, saved_chars, t.count * sizeof *saved_chars);
    glyph_count = 0;
    rect_count = 0;
    pen_x = pen_y = 0;
    moved_x = moved_y = 0;
    path_open = 0;
    chunk_first_glyph = 0;
  }
  for (size_t i = 0; r == GVEC_OK && i < t.count;) {
    /* A text chunk begins at an absolute x or y, at the start of a line and at the start of the text. */
    size_t j = i + 1;
    const uint32_t tp_index = t.chars[i].tpath;
    while (j < t.count && t.chars[j].tpath == tp_index && !t.chars[j].chunk_start && !t.chars[j].line_start && !t.chars[j].has_x && (tp_index || !t.chars[j].has_y)) {
      j++;
    }
    if (tp_index) {
      /* On a path the text starts at its offset along it, on the path (the positions of the characters are not read). */
      const ttpath * tpp = &t.tpaths[tp_index - 1];
      double length = tpp->measured ? gshgeom_measured_length(tpp->measured) : 0;
      /* An absolute x is a distance along the path from that offset (SVG 2, 11.5: `mid` is x + advance / 2 + offset); a y has no place on it. */
      pen_x = (tpp->percent ? tpp->offset * length : tpp->offset) + (t.chars[i].has_x ? t.chars[i].x : 0);
      pen_y = 0;
      if (t.lined) {
        const tchar * c = &t.chars[i];
        if (path_open != tp_index) {
          path_moved_x = path_moved_y = 0;
          path_first_y = c->css_y;
        }
        if (c->has_x) {
          path_moved_x = c->x - c->css_x;
        }
        else if (c->line_start) {
          pen_x += c->css_x + path_moved_x;
        }
        pen_y = c->css_y - path_first_y + path_moved_y;
      }
    }
    else {
      if (t.chars[i].has_x) {
        pen_x = t.chars[i].x;
      }
      else if (t.chars[i].line_start) {
        pen_x = t.chars[i].css_x + moved_x;
      }
      if (t.chars[i].has_y) {
        pen_y = t.chars[i].y;
      }
      else if (t.chars[i].line_start) {
        pen_y = t.chars[i].css_y + moved_y;
      }
    }
    path_open = tp_index;
    if (t.lined) {
      if (i == 0 || t.chars[i].has_x) {
        moved_x = (t.chars[i].has_x ? t.chars[i].x : 0) - t.chars[i].css_x;
      }
      const bool has_y = t.chars[i].has_y && !tp_index; /* "ignored for horizontal text on a path" (SVG 2, 11.5) */
      if (i == 0 || has_y) {
        moved_y = (has_y ? t.chars[i].y : 0) - t.chars[i].css_y;
      }
      for (size_t k = i; k < j; k++) {
        moved_x += t.chars[k].dx;
        moved_y += t.chars[k].dy;
        path_moved_x += t.chars[k].dx;
        path_moved_y += t.chars[k].dy;
      }
    }
    double start_x = pen_x;
    const double before_x = pen_x, before_y = pen_y;
    chunk_first_glyph = glyph_count;
    if (t.wrapped) {
      /* A line of a wrapped text: the paragraph layout placed its glyphs already, anchored as its alignment says, so the pen is where it began. */
      glyph_count = t.line_glyph_end[wrapped_line++];
    }
    else {
      /* The chunk is one paragraph of the layout: its spans, in the order they are drawn (the bidirectional algorithm orders them all together). */
      if (glyph_count + (j - i) * 4 + 4 > glyph_capacity) {
        return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the text has more glyphs than the lowering keeps");
      }
      r = gvec_lw_text_shape_run(&t, fonts, i, j, &pen_x, &pen_y, glyphs, &glyph_count, glyph_capacity);
      if (r != GVEC_OK || t.refused) {
        return r;
      }
    }
    /* The textLength of an element in this chunk: its glyphs take the length asked for (the spacing between them, or the glyphs too). */
    for (size_t k = 0; r == GVEC_OK && k < t.length_count; k++) {
      tlength * tl = &t.lengths[k];
      if (tl->end <= i || tl->start >= j) {
        continue;
      }
      const bool crosses = tl->start < i || tl->end > j;
      size_t ga = SIZE_MAX, gb = 0;
      for (size_t g = chunk_first_glyph; g < glyph_count; g++) {
        if (glyphs[g].ch >= tl->start && glyphs[g].ch < tl->end) {
          if (ga == SIZE_MAX) {
            ga = g;
          }
          gb = g + 1;
        }
      }
      if (ga == SIZE_MAX) {
        continue;
      }
      double x0 = glyphs[ga].cell_x0;
      /* The extent is the least start and the greatest end of the glyphs' cells (SVG 2: a = min(...), b = max(...)): a descendant's own textLength
       * can put a later glyph before an earlier one's end. */
      double lo = glyphs[ga].cell_x0, hi = glyphs[ga].cell_x1;
      for (size_t g = ga + 1; g < gb; g++) {
        lo = glyphs[g].cell_x0 < lo ? glyphs[g].cell_x0 : lo;
        hi = glyphs[g].cell_x1 > hi ? glyphs[g].cell_x1 : hi;
      }
      double width = hi - lo;
      if (!(width > 0)) {
        continue;
      }
      /* The glyphs of a descendant that has a textLength of its own are one unit of this one's spacing (SVG 2, 11.5 step 5: "treated as if it
       * were a single typographic character"; 11.2.1: the descendant's own textLength controls its characters), so the spacing is shared out
       * over units and the descendant's glyphs move together. */
      size_t * unit = gvec_arena_array(&ctx->arena, gb - ga, sizeof *unit, sizeof(size_t));
      if (!unit) {
        return GVEC_ERR_OOM;
      }
      size_t units = 0;
      {
        const tlength * open = NULL;
        for (size_t g = ga; g < gb; g++) {
          const tlength * inside = NULL;
          for (size_t q = 0; q < t.length_count; q++) {
            const tlength * d = &t.lengths[q];
            if (q == k || d->start < tl->start || d->end > tl->end || (d->start == tl->start && d->end == tl->end) || glyphs[g].ch < d->start ||
                glyphs[g].ch >= d->end) {
              continue;
            }
            if (!inside || d->end - d->start > inside->end - inside->start) {
              inside = d;
            }
          }
          if (inside && inside == open) {
            unit[g - ga] = units - 1;
            continue;
          }
          open = inside;
          unit[g - ga] = units++;
        }
      }
      double grow, extra = 0, factor = 1;
      if (crosses) {
        /* The content's glyphs of all its chunks share the length: each chunk starts where it is put, and is spaced or stretched as the whole is. */
        if (pass == 0) {
          tl->multi = true;
          tl->natural += width;
          tl->total += units;
          continue;
        }
        if (!(tl->natural > 0) || tl->total == 0) {
          continue;
        }
        tl->seen += units;
        if (tl->glyphs) {
          factor = tl->length / tl->natural;
          grow = width * (factor - 1);
        }
        else {
          extra = tl->total > 1 ? (tl->length - tl->natural) / (double) (tl->total - 1) : 0;
          grow = extra * (double) units - (tl->seen == tl->total ? extra : 0);
        }
      }
      else {
        grow = tl->length - width;
        factor = tl->length / width;
        extra = units > 1 ? grow / (double) (units - 1) : 0;
        if (!tl->glyphs) {
          grow += extra; /* each glyph's advance takes the spacing, the last's too: the text after the span starts that much further on */
        }
      }
      if (tl->glyphs) {
        /* The stretch is along the line: about the first glyph's start in the frame the text is laid out in, turned back when that is the
         * vertical one. A glyph on a path is stretched about its own origin, where it is put. */
        GSHGEOM_Map move, stretch, back, partial, line;
        if (gshgeom_map_translate(2, x0, 0, 0, &move) != GSHGEOM_OK || gshgeom_map_scale(2, factor, 1, 1, &stretch) != GSHGEOM_OK ||
            gshgeom_map_translate(2, -x0, 0, 0, &back) != GSHGEOM_OK || !gvec_lw_compose(&move, &stretch, &partial) || !gvec_lw_compose(&partial, &back, &line)) {
          return gvec_lw_refuse(ctx, gvec_svg_instance_element(tl->inst), GVEC_LOWER_LIMIT, "a textLength stretch is past the range the waist can carry");
        }
        if (t.vertical) {
          const double down[4] = {0, -1, 1, 0}, up[4] = {0, 1, -1, 0}, none[2] = {0, 0};
          GSHGEOM_Map frame, unframe, framed;
          if (gshgeom_map_from_matrix(2, down, none, &frame) != GSHGEOM_OK || gshgeom_map_from_matrix(2, up, none, &unframe) != GSHGEOM_OK ||
              !gvec_lw_compose(&frame, &line, &framed) || !gvec_lw_compose(&framed, &unframe, &tl->map)) {
            return gvec_lw_refuse(ctx, gvec_svg_instance_element(tl->inst), GVEC_LOWER_LIMIT, "a textLength stretch is past the range the waist can carry");
          }
        }
        else {
          tl->map = line;
        }
        tl->factor = factor;
        for (size_t g = ga; g < gb; g++) {
          glyphs[g].group = (uint32_t) (k + 1);
          glyphs[g].cell_x0 = x0 + (glyphs[g].cell_x0 - x0) * factor;
          glyphs[g].cell_x1 = x0 + (glyphs[g].cell_x1 - x0) * factor;
          if (tp_index) {
            /* On a path the glyphs are put by their own places, so those are stretched here. */
            glyphs[g].x = x0 + (glyphs[g].x - x0) * factor;
            glyphs[g].advance *= factor;
          }
        }
      }
      else if (units > 1) {
        for (size_t g = ga; g < gb; g++) {
          double shift = extra * (double) unit[g - ga];
          glyphs[g].x += shift;
          glyphs[g].cell_x0 += shift;
          glyphs[g].cell_x1 += shift;
        }
      }
      for (size_t g = gb; g < glyph_count; g++) {
        glyphs[g].x += grow;
        glyphs[g].cell_x0 += grow;
        glyphs[g].cell_x1 += grow;
      }
      pen_x += grow;
    }
    /* The anchor of the chunk's first character moves the whole chunk by its whole advance. */
    /* `start` and `end` are the line's: at the right of a right-to-left span. */
    double anchor = t.styles[t.chars[i].style].anchor;
    if (t.styles[t.chars[i].style].rtl && anchor != 0.5) {
      anchor = 1.0 - anchor;
    }
    if (t.chars[i].has_anchor) {
      anchor = t.chars[i].anchor; /* a wrapped line is aligned by `text-align`, in physical terms already */
    }
    double shift = -anchor * (pen_x - start_x);
    const double pen_x_end = pen_x + shift;
    for (size_t g = chunk_first_glyph; shift != 0 && g < glyph_count; g++) {
      glyphs[g].x += shift;
      glyphs[g].cell_x0 += shift;
      glyphs[g].cell_x1 += shift;
    }
    if (tp_index) {
      /* Each glyph is put on the path, its middle at the distance its middle is along the line, turned to the path's direction there, the
       * baseline on the path; a glyph whose middle is past an end of the path is not drawn. */
      const GSHGEOM_Measured * m = t.tpaths[tp_index - 1].measured;
      double length = m ? gshgeom_measured_length(m) : 0;
      for (size_t g = chunk_first_glyph; g < glyph_count; g++) {
        tglyph * gl = &glyphs[g];
        double mid = gl->cell_x0 + gl->advance / 2;
        GSHGEOM_Measured_Frame fr;
        const bool right = t.tpaths[tp_index - 1].right;
        if (!m || !(mid >= 0 && mid <= length) || gshgeom_measured_at_clamped(m, right ? length - mid : mid, &fr) != GSHGEOM_OK || !fr.has_tangent) {
          gl->hidden = true;
          continue;
        }
        double ox = gl->x - mid, oy = gl->y;
        double tx = right ? -fr.tangent.x : fr.tangent.x, ty = right ? -fr.tangent.y : fr.tangent.y;
        gl->x = fr.point.x + ox * tx - oy * ty;
        gl->y = fr.point.y + ox * ty + oy * tx;
        /* Vertical text is laid out turned a quarter: the glyph's own turn stays, and the path's is measured from the line pointing down. */
        gl->path_angle = gmath_atan2(ty, tx) * (180.0 / 3.14159265358979323846) - (t.vertical ? 90.0 : 0.0);
        gl->rotate += gl->path_angle;
        gl->on_path = true;
        {
          /* The cell, turned to the path's direction about the point the glyph sits at: the box of the glyph where it is drawn. */
          const double cx[2] = {gl->cell_x0 - mid, gl->cell_x1 - gl->trail - mid}, cy[2] = {gl->cell_y0 - oy, gl->cell_y1 - oy};
          for (int q = 0; q < 4; q++) {
            const double px = fr.point.x + cx[q & 1] * tx - cy[q >> 1] * ty, py = fr.point.y + cx[q & 1] * ty + cy[q >> 1] * tx;
            if (q == 0 || px < gl->placed_box[0]) gl->placed_box[0] = px;
            if (q == 0 || py < gl->placed_box[1]) gl->placed_box[1] = py;
            if (q == 0 || px > gl->placed_box[2]) gl->placed_box[2] = px;
            if (q == 0 || py > gl->placed_box[3]) gl->placed_box[3] = py;
          }
          gl->placed = true;
        }
        gl->pivot = g;
        gl->frame[0] = fr.point.x, gl->frame[1] = fr.point.y, gl->frame[2] = tx, gl->frame[3] = ty, gl->frame[4] = mid;
      }
      /* The text after the path goes on from where the text on it ended (the end of the line is clamped to the path). */
      pen_x = before_x;
      pen_y = before_y;
      GSHGEOM_Measured_Frame end;
      double end_s = pen_x_end;
      if (m && gshgeom_measured_at_clamped(m, end_s, &end) == GSHGEOM_OK) {
        /* The pen goes on in the frame the text is laid out in. */
        pen_x = t.vertical ? end.point.y : end.point.x;
        pen_y = t.vertical ? -end.point.x : end.point.y;
      }
    }
    /* The lines of the decorations that cover characters of this chunk, across the glyphs of those characters. */
    for (size_t d = 0; d < t.decor_count; d++) {
      const tdecor * dec = &t.decors[d];
      size_t ca = dec->start > i ? dec->start : i, cb = dec->end < j ? dec->end : j;
      if (ca >= cb) {
        continue;
      }
      size_t ga = SIZE_MAX, gb = 0;
      for (size_t g = chunk_first_glyph; g < glyph_count; g++) {
        if (glyphs[g].ch >= ca && glyphs[g].ch < cb) {
          if (ga == SIZE_MAX) {
            ga = g;
          }
          gb = g + 1;
        }
      }
      if (ga == SIZE_MAX) {
        continue;
      }
      /* Glyphs that are turned, or that are not on one baseline, each take their own piece of the line: a line across them would not be on
       * them. (The references draw it so.) */
      bool cut = tp_index != 0;
      for (size_t g = ga; g < gb && !cut; g++) {
        /* In vertical text a glyph of an upright script and one on its side are set on different baselines of the line (the central one and the
         * alphabetic one): that is the script's own place in the line, and the line of the decoration is one across them (the browsers and the
         * references draw it so), not a piece for each baseline. */
        cut = glyphs[g].rotate - (glyphs[g].sideways ? 90.0 : 0.0) != 0 || (!t.vertical && glyphs[g].base != glyphs[ga].base);
      }
      /* The first available font (the first that has U+0020) and the size of the element that declares the decoration give the lines' place and thickness, whatever
       * font its characters are found in (CSS Text Decoration 4, 2.4 and 2.7; both browsers). Fonts without a space give the face of the first glyph. */
      const tstyle * ds = &t.styles[dec->style];
      const GFNT_Face * face = NULL;
      bool found = false;
      const gvec_lw_font_ask ask = font_ask_of(ds);
      r = gvec_lw_font_face(ctx, &ask, ' ', &face, &found, NULL, NULL);
      if (r != GVEC_OK) {
        return r;
      }
      if (!found) {
        face = glyphs[ga].face;
      }
      uint16_t upem = 0;
      if (!face || gfnt_face_units_per_em(face, &upem, NULL) != GFNT_OK || upem == 0 || !(ds->size > 0)) {
        continue;
      }
      double sc = ds->size / (double) upem;
      GFNT_LineMetrics line;
      const GFNT_Post * post = NULL;
      const GFNT_Os2 * os2 = NULL;
      if (gfnt_face_line_metrics(face, GFNT_LINE_METRICS_FONT, NULL, &line, NULL) != GFNT_OK) {
        line.ascent = upem;
        line.descent = 0;
      }
      if (gfnt_face_post(face, &post, NULL) != GFNT_OK) {
        post = NULL;
      }
      if (gfnt_face_os2(face, &os2, NULL) != GFNT_OK) {
        os2 = NULL;
      }
      double under_position = post && post->underline_thickness ? (double) post->underline_position * sc : -0.1 * ds->size;
      double under_thickness = post && post->underline_thickness ? (double) post->underline_thickness * sc : 0.05 * ds->size;
      double strike_position = os2 && os2->strikeout_size ? (double) os2->strikeout_position * sc : 0.3 * ds->size;
      double strike_thickness = os2 && os2->strikeout_size ? (double) os2->strikeout_size * sc : under_thickness;
      /* The references draw a line for each span: it is cut where the span of the characters changes. */
      for (size_t sa = ga; sa < gb;) {
      size_t sb = sa + 1;
      while (sb < gb && glyphs[sb].style == glyphs[sa].style) {
        sb++;
      }
      for (unsigned kind = 1; kind <= 4; kind <<= 1) {
        if (!(dec->flags & kind)) {
          continue;
        }
        /* On a path the line is cut at each glyph, as each is put on the path; elsewhere it is one line across the span. */
        for (size_t ga0 = sa; ga0 < sb; ga0 = cut ? ga0 + 1 : sb) {
          size_t gb0 = cut ? ga0 + 1 : sb;
          if (tp_index && glyphs[ga0].hidden) {
            continue;
          }
          if (glyphs[ga0].cell_x0 == glyphs[gb0 - 1].cell_x1) {
            continue; /* a line of no width under a zero width space: not even a stroke of it is drawn */
          }
          drect line_template;
          drect * dr = &line_template;
          memset(dr, 0, sizeof *dr);
          dr->x0 = glyphs[ga0].cell_x0;
          dr->x1 = glyphs[gb0 - 1].cell_x1;
          double base = glyphs[ga0].base;
          dr->center = kind == 1 ? base - under_position : kind == 2 ? base - (double) line.ascent * sc : base - strike_position;
          dr->thickness = kind == 4 ? strike_thickness : under_thickness;
          if (dec->thickness_kind == 1) {
            dr->thickness = dec->thickness;
          }
          else if (dec->thickness_kind == 2) {
            dr->thickness = dec->thickness / 100.0 * ds->size;
          }
          /* `text-underline-position` and `text-underline-offset` (CSS Text Decoration 4, "Underline Offset Origin (Zero Position)"): each position has a zero
           * position and a positive direction, and the line lies outside the zero position, its thickness toward the positive side, moved by the offset.
           * `auto` is this library's choice, the face's underline position (the line centered on it), and its offset is from the alphabetic baseline;
           * `from-font` must use the face's metric, which OpenType's `post` gives as the top of the line; `under` is the text-under edge of the text
           * the line is drawn across (the lowest of them: "Any automatic adjustments made to accommodate descendant content are maintained"). In a
           * vertical typographic mode (vertical text that is not `sideways`) `left` is the text-under edge and `right` the text-over edge, outward,
           * and an underline on the over side sends an overline to the under side. The frame the line is set in has the under side at +y. */
          const double offset = dec->has_offset ? (dec->offset_percent ? dec->offset / 100.0 * ds->size : dec->offset) : 0;
          const bool typographic_vertical = t.vertical && ds->orientation != 2;
          const int side = typographic_vertical ? dec->underline_side : 0;
          if (kind == 1 && dec->underline_position == 0 && side == 0 && dec->has_offset) {
            dr->center = base + offset + dr->thickness / 2;
          }
          else if (kind == 1 && dec->underline_position == 1 && side == 0) {
            dr->center = (post && post->underline_thickness ? base - (double) post->underline_position * sc : base) + offset + dr->thickness / 2;
          }
          else if ((kind == 1 && (dec->underline_position == 2 || side != 0)) || (kind == 2 && side == 2)) {
            const size_t ca0 = cut ? ga0 : ga, cb0 = cut ? gb0 : gb;
            double under_edge = glyphs[ca0].cell_y1, over_edge = glyphs[ca0].cell_y0;
            for (size_t g = ca0 + 1; g < cb0; g++) {
              under_edge = glyphs[g].cell_y1 > under_edge ? glyphs[g].cell_y1 : under_edge;
              over_edge = glyphs[g].cell_y0 < over_edge ? glyphs[g].cell_y0 : over_edge;
            }
            if (kind == 1 && side == 2) {
              dr->center = over_edge - offset - dr->thickness / 2;
            }
            else if (kind == 1) {
              dr->center = under_edge + offset + dr->thickness / 2;
            }
            else {
              dr->center = under_edge + dr->thickness / 2;
            }
          }
          dr->has_color = dec->has_color;
          dr->color = dec->color;
          dr->inst = dec->inst;
          dr->over_text = kind == 4;
          dr->mapped = false;
          if (tp_index) {
            const double * fm = glyphs[ga0].frame;
            const double matrix[4] = {fm[2], -fm[3], fm[3], fm[2]};
            const double shift[2] = {fm[0] - fm[4] * fm[2], fm[1] - fm[4] * fm[3]};
            dr->mapped = gshgeom_map_from_matrix(2, matrix, shift, &dr->map) == GSHGEOM_OK;
          }
          else {
            /* The glyph's own turn, about its origin, in the frame the text is laid out in; then the frame's. */
            GSHGEOM_Map turn;
            gshgeom_map_identity(2, &turn);
            double angle = glyphs[ga0].rotate - (glyphs[ga0].sideways ? 90.0 : 0.0);
            if (angle != 0 && cut) {
              const tglyph * pv = &glyphs[glyphs[ga0].pivot];
              GSHGEOM_Map move, back, rot, partial;
              if (gshgeom_map_translate(2, pv->x, pv->y, 0, &move) != GSHGEOM_OK || gshgeom_map_translate(2, -pv->x, -pv->y, 0, &back) != GSHGEOM_OK ||
                  gshgeom_map_rotate(GSHGEOM_ANGLE_DEGREES, angle, &rot) != GSHGEOM_OK || !gvec_lw_compose(&move, &rot, &partial) ||
                  !gvec_lw_compose(&partial, &back, &turn)) {
                return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "a turned piece of a text decoration is past the range the waist can carry");
              }
              dr->mapped = true;
            }
            if (t.vertical) {
              const double matrix[4] = {0, -1, 1, 0};
              const double shift[2] = {0, 0};
              GSHGEOM_Map frame;
              if (gshgeom_map_from_matrix(2, matrix, shift, &frame) != GSHGEOM_OK || !gvec_lw_compose(&frame, &turn, &dr->map)) {
                return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "a piece of a text decoration is past the range the waist can carry");
              }
              dr->mapped = true;
            }
            else if (dr->mapped) {
              dr->map = turn;
            }
          }
          r = push_lines(ctx, e, &rects, &rect_count, &rect_capacity, dr, dec->line_style);
          if (r != GVEC_OK) {
            return r;
          }
        }
      }
      sa = sb;
      }
    }
    i = j;
  }
  if (r != GVEC_OK) {
    break;
  }
  }
  if (r != GVEC_OK) {
    return r;
  }
  r = emphasis_marks(ctx, &t, e, glyphs, &glyph_count, glyph_capacity);
  if (r != GVEC_OK) {
    return r;
  }
  if (t.vertical) {
    for (size_t g = 0; g < glyph_count; g++) {
      tglyph * gl = &glyphs[g];
      if (gl->on_path) {
        continue; /* Put on a path, it is in the element's space already. */
      }
      double x0 = -gl->cell_y1, x1 = -gl->cell_y0, y0 = gl->cell_x0, y1 = gl->cell_x1;
      double nx = -gl->y, ny = gl->x;
      gl->x = nx;
      gl->y = ny;
      gl->cell_x0 = x0;
      gl->cell_x1 = x1;
      gl->cell_y0 = y0;
      gl->cell_y1 = y1;
    }
  }
  /* The box the text's paint is placed in: the union of its glyphs' cells (the text's height is the font's, not the outlines'). */
  cells_box(glyphs, 0, glyph_count, t.vertical, &out->box);
  if (g_text_probe && g_text_probe->glyphs) {
    g_text_probe->glyphs(g_text_probe->user, e, &t, glyphs, glyph_count);
  }
  /* One run for each stretch of glyphs of one span and one face (a rotated glyph is a run of its own), between the lines that go under the
   * text and the lines that go over it. */
  out->pieces = gvec_arena_array(&ctx->arena, glyph_count + rect_count + 1, sizeof *out->pieces, sizeof(void *));
  if (!out->pieces) {
    return GVEC_ERR_OOM;
  }
  for (int pass = 0; r == GVEC_OK && pass < 3; pass++) {
    if (pass != 1) {
      for (size_t k = 0; r == GVEC_OK && k < rect_count; k++) {
        if (rects[k].over_text != (pass == 2) || !(rects[k].thickness > 0)) {
          continue;
        }
        gvec_lw_geometry geometry;
        const GSHSCENE_Resource * rect = NULL;
        if (rects[k].wavy) {
          /* A wave of the line's thickness, four thicknesses long and one thickness high (above and below its center), as a band of that thickness along it:
           * the top edge forward and the bottom edge back. */
          const double thick = rects[k].thickness, wavelength = 4 * thick;
          size_t steps = (size_t) gmath_ceil((rects[k].x1 - rects[k].x0) / (wavelength / 8));
          steps = steps < 2 ? 2 : steps;
          if (steps > 8192) {
            return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "a wavy text decoration has more pieces than the lowering draws");
          }
          double * polygon = gvec_arena_array(&ctx->arena, 2 * (steps + 1) * 2, sizeof *polygon, sizeof *polygon);
          if (!polygon) {
            return GVEC_ERR_OOM;
          }
          for (size_t i = 0; i <= steps; i++) {
            const double x = rects[k].x0 + (rects[k].x1 - rects[k].x0) * (double) i / (double) steps;
            const double y = rects[k].center + thick * gmath_sin(6.283185307179586 * (x - rects[k].x0) / wavelength);
            const double ys[2] = {y - thick / 2, y + thick / 2};
            for (int side = 0; side < 2; side++) {
              const size_t at = side == 0 ? i : 2 * (steps + 1) - 1 - i;
              GSHGEOM_Point in = {x, ys[side], 0}, moved = in;
              if (rects[k].mapped && gshgeom_map_apply_point(&rects[k].map, in, &moved) != GSHGEOM_OK) {
                return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "a piece of a text decoration is past the range the waist can carry");
              }
              polygon[2 * at] = moved.x;
              polygon[2 * at + 1] = moved.y;
            }
          }
          r = gvec_lw_points_path(ctx, polygon, 4 * (steps + 1), &geometry, &rect);
        }
        else if (rects[k].mapped) {
          /* A piece that is turned is made turned, not mapped, so that its paint stays in the element's space as a glyph's does. */
          const double y0 = rects[k].center - rects[k].thickness / 2, y1 = y0 + rects[k].thickness;
          const double corners[4][2] = {{rects[k].x0, y0}, {rects[k].x1, y0}, {rects[k].x1, y1}, {rects[k].x0, y1}};
          double polygon[8];
          for (int c = 0; c < 4; c++) {
            GSHGEOM_Point in = {corners[c][0], corners[c][1], 0}, moved;
            if (gshgeom_map_apply_point(&rects[k].map, in, &moved) != GSHGEOM_OK) {
              return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "a piece of a text decoration is past the range the waist can carry");
            }
            polygon[2 * c] = moved.x;
            polygon[2 * c + 1] = moved.y;
          }
          r = gvec_lw_points_path(ctx, polygon, 8, &geometry, &rect);
        }
        else {
          r = gvec_lw_rect_path(ctx, rects[k].x0, rects[k].center - rects[k].thickness / 2, rects[k].x1 - rects[k].x0, rects[k].thickness, &geometry, &rect);
        }
        if (r != GVEC_OK) {
          break;
        }
        if (geometry != GVEC_LW_GEOMETRY_PATH) {
          continue;
        }
        out->pieces[out->count].run = rect;
        out->pieces[out->count].text = NULL;
        out->pieces[out->count].no_text = NULL;
        out->pieces[out->count].inst = rects[k].inst;
        out->pieces[out->count].decoration = true;
        out->pieces[out->count].has_color = rects[k].has_color;
        out->pieces[out->count].color = rects[k].color;
        out->pieces[out->count].box.empty = 1;
        out->pieces[out->count].embolden = 0;
        gshgeom_map_identity(2, &out->pieces[out->count].map);
        out->count++;
      }
      continue;
    }
    /* Where the characters of the glyphs' clusters begin, in order: each cluster ends where the next begins. */
    size_t * starts = gvec_arena_array(&ctx->arena, glyph_count ? glyph_count : 1, sizeof *starts, sizeof(double));
    size_t start_count = 0;
    if (!starts) {
      return GVEC_ERR_OOM;
    }
    for (size_t g = 0; g < glyph_count; g++) {
      if (!glyphs[g].mark) {
        starts[start_count++] = glyphs[g].ch;
      }
    }
    qsort(starts, start_count, sizeof *starts, by_character);
    for (size_t g = 0; r == GVEC_OK && g < glyph_count;) {
      size_t h = g + 1;
      /* FL: a glyph of colour pixels is a piece of its own, an image where the others are an outline run (CBDT) */
      tcolor colour;
      bool is_colour = false;
      if (glyphs[g].face && glyphs[g].id != GFNT_GLYPH_NONE && !glyphs[g].hidden && t.styles[glyphs[g].style].visible && !glyphs[g].sideways) {
        r = color_bitmap_glyph(ctx, e, glyphs[g].face, glyphs[g].id, glyphs[g].size, glyphs[g].x, glyphs[g].y, &colour, &is_colour);
        if (r != GVEC_OK) {
          break;
        }
      }
      if (!is_colour && glyphs[g].face && !gfnt_face_has_outlines(glyphs[g].face)) {
        /* A face of bitmaps only has nothing to draw for a glyph its strike does not carry (the zero-width joiner and the variation selector of
         * an emoji sequence, a .notdef): the glyph is blank, not missing. */
        g = h;
        continue;
      }
      const double slant = is_colour || t.vertical || glyphs[g].mark ? 0 : synthetic_slant(glyphs[g].face, &t.styles[glyphs[g].style]);
      while (!is_colour && h < glyph_count && !glyphs[g].mark && !glyphs[h].mark && glyphs[g].squeeze == 0 && glyphs[h].squeeze == 0 && !(glyphs[g].on_path && glyphs[g].group) && (slant == 0 || glyphs[h].y == glyphs[g].y) && glyphs[h].style == glyphs[g].style && glyphs[h].face == glyphs[g].face && same_coords(&glyphs[h], &glyphs[g]) && glyphs[h].group == glyphs[g].group &&
          glyphs[h].size == glyphs[g].size && glyphs[h].hidden == glyphs[g].hidden && glyphs[h].rotate == glyphs[g].rotate && (glyphs[g].rotate == 0 || glyphs[h].pivot == glyphs[g].pivot)) {
        h++;
      }
      const tstyle * st = &t.styles[glyphs[g].style];
      if (!st->visible || glyphs[g].hidden) {
        g = h;
        continue;
      }
      if (is_colour) {
        gvec_lw_text_piece * cp = &out->pieces[out->count];
        memset(cp, 0, sizeof *cp);
        cp->image = colour.image;
        cp->image_width = colour.width;
        cp->image_height = colour.height;
        cp->image_map = colour.map;
        cp->inst = st->inst;
        cells_box(glyphs, g, h, t.vertical, &cp->box);
        gshgeom_map_identity(2, &cp->map);
        out->count++;
        g = h;
        continue;
      }
      const GSHSCENE_Resource * resource = NULL;
      const GSHSCENE_Resource * text = NULL, * no_text = NULL;
      if (glyphs[g].mark == 2) {
        /* A mark no face has: the shape it names, drawn here. */
        r = synthetic_mark(ctx, e, &glyphs[g], &resource);
        if (r != GVEC_OK) {
          break;
        }
        if (!resource) {
          g = h;
          continue;
        }
      }
      else {
      GSHSCENE_Glyph * list = gvec_arena_array(&ctx->arena, h - g, sizeof *list, sizeof(double));
      if (!list) {
        return GVEC_ERR_OOM;
      }
      /* A character with nothing to draw may have no glyph: a space in a face without one, and what the line layout leaves without a glyph of its own. It
       * stays a cell of the text (its advance, its part of the box and of a decoration), and only the run goes without it: the scene would report an id
       * the face does not have. */
      size_t drawn = 0;
      for (size_t k = g; k < h; k++) {
        if (glyphs[k].id == GFNT_GLYPH_NONE) {
          continue;
        }
        list[drawn].id = glyphs[k].id;
        list[drawn].x = glyphs[k].x;
        list[drawn].y = glyphs[k].y;
        list[drawn].outline = NULL;
        drawn++;
      }
      const GSHSCENE_Resource * face_resource = NULL;
      GFNT_Variation variation = {glyphs[g].coords, glyphs[g].coord_count, 0};
      r = gvec_lw_scene_face(ctx, glyphs[g].face, glyphs[g].coord_count ? &variation : NULL, &face_resource);
      if (r != GVEC_OK) {
        break;
      }
      GSHSCENE_Glyph_Run run;
      memset(&run, 0, sizeof run);
      run.source = GSHSCENE_GLYPHS_FROM_FONT;
      run.face = face_resource;
      run.size = glyphs[g].size;
      run.hint_mode = GSHSCENE_HINT_NONE;
      run.glyph_count = drawn;
      run.glyphs = list;
      GSHSCENE_Result gr = gshscene_store_intern_glyph_run(ctx->store, &run, &resource);
      gshscene_resource_release(face_resource);
      if (gr != GSHSCENE_OK) {
        r = gr == GSHSCENE_ERR_OOM ? GVEC_ERR_OOM : gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the text is past what the waist can carry");
        break;
      }
      r = gvec_lw_hold(ctx, resource);
      if (r != GVEC_OK) {
        break;
      }
      r = run_texts(ctx, e, &t, glyphs, g, h, drawn, starts, start_count, &text, &no_text);
      if (r != GVEC_OK) {
        break;
      }
      }
      gvec_lw_text_piece * piece = &out->pieces[out->count];
      piece->run = resource;
      piece->text = text;
      piece->no_text = no_text;
      piece->inst = st->inst;
      piece->decoration = false;
      /* An emphasis mark is painted with `text-emphasis-color` alone; a character's glyphs with the span's fill and stroke. */
      piece->has_color = glyphs[g].mark != 0;
      piece->color = glyphs[g].mark_color;
      piece->image = NULL;
      piece->embolden = t.vertical || glyphs[g].mark ? 0 : synthetic_embolden(glyphs[g].face, st, glyphs[g].size);
      cells_box(glyphs, g, h, t.vertical, &piece->box);
      /* The glyph's own turn (the rotate list, a sideways glyph's quarter, the path's), and the stretch of its text's length, which comes
       * after: the stretch is along the line, and a glyph on a path has its own line. */
      gshgeom_map_identity(2, &piece->map);
      const tglyph * gl = &glyphs[g];
      if (gl->group || gl->rotate != 0) {
        const tglyph * pv = &glyphs[gl->pivot];
        GSHGEOM_Map chain[5];
        size_t n = 0;
        bool good = true;
        if (gl->on_path && gl->group) {
          /* Move to the origin, the glyph's own turn, the stretch along its line, the path's turn, back. */
          good = gshgeom_map_translate(2, pv->x, pv->y, 0, &chain[n]) == GSHGEOM_OK;
          n++;
          good = good && gshgeom_map_rotate(GSHGEOM_ANGLE_DEGREES, gl->path_angle, &chain[n]) == GSHGEOM_OK;
          n++;
          good = good && gshgeom_map_scale(2, t.lengths[gl->group - 1].factor, 1, 1, &chain[n]) == GSHGEOM_OK;
          n++;
          good = good && gshgeom_map_rotate(GSHGEOM_ANGLE_DEGREES, gl->rotate - gl->path_angle, &chain[n]) == GSHGEOM_OK;
          n++;
          good = good && gshgeom_map_translate(2, -pv->x, -pv->y, 0, &chain[n]) == GSHGEOM_OK;
          n++;
        }
        else if (gl->rotate != 0) {
          good = gshgeom_map_translate(2, pv->x, pv->y, 0, &chain[n]) == GSHGEOM_OK;
          n++;
          good = good && gshgeom_map_rotate(GSHGEOM_ANGLE_DEGREES, gl->rotate, &chain[n]) == GSHGEOM_OK;
          n++;
          good = good && gshgeom_map_translate(2, -pv->x, -pv->y, 0, &chain[n]) == GSHGEOM_OK;
          n++;
        }
        GSHGEOM_Map whole;
        if (good && n) {
          whole = chain[0];
          for (size_t c = 1; good && c < n; c++) {
            GSHGEOM_Map next;
            good = gvec_lw_compose(&whole, &chain[c], &next);
            whole = next;
          }
        }
        else {
          gshgeom_map_identity(2, &whole);
        }
        if (good && gl->group && !gl->on_path) {
          good = gvec_lw_compose(&t.lengths[gl->group - 1].map, &whole, &piece->map);
        }
        else if (good) {
          piece->map = whole;
        }
        if (!good) {
          r = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "a turn or a stretch of a glyph is past the range the waist can carry");
          break;
        }
      }
      if (glyphs[g].squeeze != 0) {
        /* A composition of `text-combine-upright` too wide for its em is drawn narrower across the column, about the glyph's own origin, before its
         * turn: font has already set the glyphs' places at that scale. */
        const double sq[4] = {glyphs[g].squeeze, 0, 0, 1}, shift[2] = {glyphs[g].x * (1 - glyphs[g].squeeze), 0};
        GSHGEOM_Map narrow, composed;
        if (gshgeom_map_from_matrix(2, sq, shift, &narrow) != GSHGEOM_OK || !gvec_lw_compose(&piece->map, &narrow, &composed)) {
          r = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "a composition of text-combine-upright is past the range the waist can carry");
          break;
        }
        piece->map = composed;
      }
      if (slant != 0) {
        /* leaned about the baseline the run sits on: x' = x - slant * (y - baseline), before the glyph's own turn */
        const double lean[4] = {1, -slant, 0, 1}, shift[2] = {slant * glyphs[g].y, 0};
        GSHGEOM_Map skew, composed;
        if (gshgeom_map_from_matrix(2, lean, shift, &skew) != GSHGEOM_OK || !gvec_lw_compose(&piece->map, &skew, &composed)) {
          r = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the lean of a glyph is past the range the waist can carry");
          break;
        }
        piece->map = composed;
      }
      out->count++;
      g = h;
    }
  }
  if (r != GVEC_OK) {
    return r;
  }
  if (g_text_probe && g_text_probe->pieces) {
    g_text_probe->pieces(g_text_probe->user, e, out);
  }
  *usable = true;
  return GVEC_OK;
}

GVEC_Result gvec_lw_text_layout(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, gvec_lw_text * out, bool * usable) {
  GSHGEOM_Measured * held[TPATH_MAX];
  memset(held, 0, sizeof held);
  GVEC_Result r = text_layout(ctx, inst, out, usable, held);
  for (size_t i = 0; i < TPATH_MAX; i++) {
    gshgeom_measured_destroy(held[i]);
  }
  return r;
}

bool gvec_lw_instance_within(const GVEC_Svg_Instance * inst, const GVEC_Svg_Instance * ancestor) {
  /* By element: two layouts of one text make an instance each of its spans, and a text holds no element twice. */
  const GVEC_Svg_Element * want = gvec_svg_instance_element(ancestor);
  for (; inst; inst = gvec_svg_instance_parent(inst)) {
    if (gvec_svg_instance_element(inst) == want) {
      return true;
    }
  }
  return false;
}

GVEC_Result gvec_lw_text_span_box(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * span, GSHGEOM_Bounds * box, bool * ok) {
  box->empty = 1;
  *ok = false;
  const GVEC_Svg_Instance * text = gvec_svg_instance_parent(span);
  while (text && gvec_svg_element_kind(gvec_svg_instance_element(text)) != GVEC_SVG_KIND_TEXT) {
    text = gvec_svg_instance_parent(text);
  }
  if (!text) {
    return GVEC_OK;
  }
  gvec_lw_text laid;
  bool usable = true;
  GVEC_Result r = gvec_lw_text_layout(ctx, text, &laid, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  *ok = true;
  for (size_t i = 0; i < laid.count; i++) {
    const GSHGEOM_Bounds * b = &laid.pieces[i].box;
    if (b->empty || !gvec_lw_instance_within(laid.pieces[i].inst, span)) {
      continue;
    }
    if (box->empty) {
      *box = *b;
      continue;
    }
    if (b->min.x < box->min.x) box->min.x = b->min.x;
    if (b->min.y < box->min.y) box->min.y = b->min.y;
    if (b->max.x > box->max.x) box->max.x = b->max.x;
    if (b->max.y > box->max.y) box->max.y = b->max.y;
  }
  return GVEC_OK;
}
