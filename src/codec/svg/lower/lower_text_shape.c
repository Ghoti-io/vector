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
 * @file lower_text_shape.c
 *
 * The CSS text layout step of SVG's text layout (SVG 2, 11.10): a run of characters, in the styles of their spans, shaped and placed on one line by
 * the paragraph layout (`layout-inline`), and handed back as the glyphs `lower_text.c` positions, anchors, puts on paths and paints. This file is the
 * only place the lowering shapes text. What is SVG's stays in `lower_text.c`: the per-character `x`, `y`, `dx`, `dy` and `rotate`, the chunks,
 * `text-anchor`, `textLength`, `textPath`, the decorations, the emphasis marks and the paint.
 *
 * Two functions: building the paragraph from the characters and their styles (`paragraph_of`), and reading the layout back into glyphs
 * (`glyphs_of`). The call in between asks for one line of unbounded width, so the paragraph layout breaks nothing: a character that would break a line
 * there is set as a space (SVG 2, 11.10 says a line feed is a space in text that is not wrapped; the others are controls the face has no use for).
 */

#include <ghoti.io/vector/macros.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ghoti.io/font/cmap.h>
#include <ghoti.io/font/metrics.h>
#include <ghoti.io/font/shape.h>
#include <ghoti.io/font/variation.h>
#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/unicode/utf.h>

#include "../svg_grammar.h"
#include "../style/svg_style.h"
#include "lower_internal.h"
#include "lower_text_types.h"

/* The most faces one span of text uses. */
#define SPAN_FACES_MAX 16u

/* Whether a character is of a cursive script, whose letters are joined, so that no space is put between them (CSS Text 3, 7.2). */
static bool cursive(uint32_t cp) {
  return (cp >= 0x0600 && cp <= 0x077F) || (cp >= 0x08A0 && cp <= 0x08FF) || (cp >= 0xFB50 && cp <= 0xFDFF) || (cp >= 0xFE70 && cp <= 0xFEFF);
}

/* Whether a character is a combining mark, which belongs to the grapheme cluster of the character before it. */
static bool combining(uint32_t cp) {
  return (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x0483 && cp <= 0x0489) || (cp >= 0x0591 && cp <= 0x05BD) || (cp >= 0x064B && cp <= 0x065F) ||
      cp == 0x0670 || (cp >= 0x06D6 && cp <= 0x06DC) || (cp >= 0x0900 && cp <= 0x0903) || (cp >= 0x093A && cp <= 0x094F) || (cp >= 0x1AB0 && cp <= 0x1AFF) ||
      (cp >= 0x1DC0 && cp <= 0x1DFF) || (cp >= 0x20D0 && cp <= 0x20FF) || (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0xFE20 && cp <= 0xFE2F);
}

/* The character the paragraph layout is given for `cp`. The layout ends a line at LF, CR, VT, FF, NEL, LS and PS, and advances a tab to a stop, and this text
 * is one line. So LF, CR, LS and PS (the segment breaks and line separators, which CSS Text 3 sets as a space in text that is not wrapped: "Carriage returns
 * ... are treated identically to spaces") and a tab the white space does not keep are a space; VT, FF and NEL are controls, which CSS Text 3 says are shown as a visible glyph, so they are
 * U+FFFE, a noncharacter that every face draws as its missing-glyph box. A character that cannot be written in UTF-8 is U+FFFD. */
static uint32_t layout_character(uint32_t cp, bool newline) {
  if (newline) {
    return 0x0A; /* a line feed the white space keeps: the layout ends the line there */
  }
  if (cp == 0x09 || cp == 0x0A || cp == 0x0D || cp == 0x2028 || cp == 0x2029) {
    return ' ';
  }
  if (cp == 0x0B || cp == 0x0C || cp == 0x85) {
    return 0xFFFE;
  }
  if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
    return 0xFFFD;
  }
  return cp;
}

/* The character the paragraph has for one of the text: a kept line feed and a kept tab are themselves, which the layout breaks the line at and takes to a stop. */
static uint32_t paragraph_character(const tchar * c) {
  return c->tab ? 0x09 : layout_character(c->cp, c->newline);
}

static size_t utf8_length(uint32_t cp) {
  return cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
}

static size_t utf8_write(uint32_t cp, char * out) {
  if (cp < 0x80) {
    out[0] = (char) cp;
    return 1;
  }
  if (cp < 0x800) {
    out[0] = (char) (0xC0 | (cp >> 6));
    out[1] = (char) (0x80 | (cp & 0x3F));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = (char) (0xE0 | (cp >> 12));
    out[1] = (char) (0x80 | ((cp >> 6) & 0x3F));
    out[2] = (char) (0x80 | (cp & 0x3F));
    return 3;
  }
  out[0] = (char) (0xF0 | (cp >> 18));
  out[1] = (char) (0x80 | ((cp >> 12) & 0x3F));
  out[2] = (char) (0x80 | ((cp >> 6) & 0x3F));
  out[3] = (char) (0x80 | (cp & 0x3F));
  return 4;
}

static GFNT_F16Dot16 fixed_of(double v) {
  const double scaled = v * 65536.0;
  return (GFNT_F16Dot16) (scaled > 2147483000.0 ? 2147483000.0 : scaled < -2147483000.0 ? -2147483000.0 : scaled);
}

/* Where a face is drawn in its design space for a span: the font matching's axes (CSS Fonts 4, "apply font matching variations": `wght` is the
 * weight, `wdth` the stretch, `slnt` the negated oblique angle and `ital` 1 for italic, each clamped to the axis), then `opsz` from the font size
 * (`font-optical-sizing: auto`), then the settings the author gave, which have the last word. Every face of a fallback has its own axes, so each
 * has its own location; an axis a face lacks is ignored, and a face with none (or one this cannot move) is drawn at its default. For a face of the page the
 * page has matched it and read its rule, so its axes take the place of the matching here. */
typedef struct tloc {
  GFNT_F2Dot14 coords[AXES_MAX];
  size_t count;
} tloc;

static void location_of(const GFNT_Face * face, const GVEC_Page_Font * page, const tstyle * st, tloc * out) {
  out->count = 0;
  size_t n = 0;
  if (!page->axes && page->variation) {
    /* The page says where the face is, and not in the axes' own coordinates: it is drawn there. */
    if (page->variation->count <= AXES_MAX) {
      out->count = page->variation->count;
      memcpy(out->coords, page->variation->coords, out->count * sizeof out->coords[0]);
    }
    return;
  }
  if (!face || gfnt_face_axis_count(face, &n, NULL) != GFNT_OK || n == 0 || n > AXES_MAX) {
    return;
  }
  GFNT_F16Dot16 user[AXES_MAX];
  bool has_ital = false;
  for (size_t a = 0; a < n; a++) {
    GFNT_Axis axis;
    if (gfnt_face_axis_at(face, a, &axis, NULL) != GFNT_OK) {
      return;
    }
    has_ital = has_ital || axis.tag == GFNT_TAG('i', 't', 'a', 'l');
  }
  for (size_t a = 0; a < n; a++) {
    GFNT_Axis axis;
    gfnt_face_axis_at(face, a, &axis, NULL);
    double value = (double) axis.def / 65536.0;
    if (page->axes) {
      value = (double) page->axes[a] / 65536.0;
      if (axis.tag == GFNT_TAG('o', 'p', 's', 'z') && !page->optical_size_set && !st->optical_none) {
        value = st->size;
      }
    }
    else if (axis.tag == GFNT_TAG('w', 'g', 'h', 't')) {
      value = st->weight;
    }
    else if (axis.tag == GFNT_TAG('w', 'd', 't', 'h')) {
      value = st->width;
    }
    else if (axis.tag == GFNT_TAG('s', 'l', 'n', 't')) {
      if (st->italic == 2 || (st->italic == 1 && !has_ital)) {
        value = -st->oblique;
      }
    }
    else if (axis.tag == GFNT_TAG('i', 't', 'a', 'l')) {
      if (st->italic == 1) {
        value = 1;
      }
    }
    else if (axis.tag == GFNT_TAG('o', 'p', 's', 'z')) {
      if (!st->optical_none) {
        value = st->size;
      }
    }
    for (size_t k = 0; k < st->var_count; k++) {
      if (st->var_tags[k] == axis.tag) {
        value = st->var_values[k];
      }
    }
    user[a] = fixed_of(value);
  }
  if (gfnt_face_normalize(face, user, n, out->coords, AXES_MAX, NULL) != GFNT_OK) {
    return; /* No `fvar`, or an `avar` this does not read: the face is drawn at its default. */
  }
  out->count = n;
  bool moved = false;
  for (size_t a = 0; a < n; a++) {
    moved = moved || out->coords[a] != 0;
  }
  if (!moved) {
    out->count = 0; /* The default instance: the same as no location, and the same resource. */
  }
}

/* `text-autospace`, `text-autospace-size` and `text-spacing-trim` (CSS Text 4) of an element, as the paragraph layout takes them for a span: all three given, because the style layer
 * computes a value for each (the initial one where nothing says otherwise, and 0 is a value). `text-autospace` is `normal`, `no-autospace`, `ideograph-alpha` or `ideograph-numeric`
 * with `insert` or `replace` (`auto` is `normal`, which the text leaves to the user agent; `punctuation` is refused where the style is read, lower_text.c). `text-spacing-trim` is
 * handed over as its three positions, except `trim-all` and `auto` (`normal` again), which have none. */
static void spacing_of(const tstyle * st, GLAYINLINE_TextSpacingValues * out) {
  memset(out, 0, sizeof *out);
  const unsigned bits = st->autospace & (AUTOSPACE_IDEOGRAPH_ALPHA | AUTOSPACE_IDEOGRAPH_NUMERIC);
  out->text_autospace_set = true;
  out->text_autospace = (st->autospace & AUTOSPACE_AUTO) || bits == (AUTOSPACE_IDEOGRAPH_ALPHA | AUTOSPACE_IDEOGRAPH_NUMERIC) ? GLAYINLINE_TEXT_AUTOSPACE_NORMAL
      : bits == AUTOSPACE_IDEOGRAPH_ALPHA ? GLAYINLINE_TEXT_AUTOSPACE_ALPHA
      : bits == AUTOSPACE_IDEOGRAPH_NUMERIC ? GLAYINLINE_TEXT_AUTOSPACE_NUMERIC : GLAYINLINE_TEXT_AUTOSPACE_NONE;
  out->text_autospace_replace = (st->autospace & AUTOSPACE_REPLACE) != 0;
  out->text_autospace_size_set = true;
  out->text_autospace_size = st->autospace_size;
  out->text_spacing_trim_set = true;
  if (st->trim_kind == TRIM_ALL) {
    out->text_spacing_trim = GLAYINLINE_TEXT_SPACING_TRIM_TRIM_ALL;
  }
  else if (st->trim_kind == TRIM_KEYWORDS) {
    out->text_spacing_trim = GLAYINLINE_TEXT_SPACING_TRIM_POSITIONS;
    out->text_spacing_trim_start = st->trim_start == TRIM_START_TRIM ? GLAYINLINE_TRIM_START_TRIM
        : st->trim_start == TRIM_START_SPACE_FIRST ? GLAYINLINE_TRIM_START_SPACE_FIRST : GLAYINLINE_TRIM_START_SPACE;
    out->text_spacing_trim_adjacent = st->trim_adjacent == TRIM_ADJACENT_SPACE ? GLAYINLINE_TRIM_ADJACENT_SPACE : GLAYINLINE_TRIM_ADJACENT_TRIM;
    out->text_spacing_trim_end = st->trim_end == TRIM_END_TRIM ? GLAYINLINE_TRIM_END_TRIM
        : st->trim_end == TRIM_END_SPACE ? GLAYINLINE_TRIM_END_SPACE : GLAYINLINE_TRIM_END_ALLOW;
  }
  else {
    out->text_spacing_trim = GLAYINLINE_TEXT_SPACING_TRIM_NORMAL; /* `auto` is the user agent's choice: `normal` */
  }
}

/* How far from a run of spaces its face is looked for, when no font has a space. */
#define NEIGHBOR_REACH 64

/* The span of the paragraph layout for the characters of one element's style. */
static GVEC_Result span_of(tctx * t, const GVEC_Svg_Element * e, size_t first, size_t last, const tstyle * st, bool spaced, bool lined, uint32_t only_cp, GLAYINLINE_TextStyle * out, bool * kept) {
  gvec_lw_ctx * ctx = t->lw;
  const GFNT_Face * faces[SPAN_FACES_MAX];
  size_t ranks[SPAN_FACES_MAX]; /* the place in the font-family list of the family each face is of: the shaper prefers the earlier */
  size_t face_count = 0;
  const GFNT_Face * previous = NULL;
  size_t previous_rank = 0;
  GVEC_Page_Font page, pages[SPAN_FACES_MAX]; /* what the page says of each face, for those that are the page's */
  const gvec_lw_font_ask ask = font_ask_of(st);
  memset(&page, 0, sizeof page);
  uint32_t previous_cp = 0xFFFFFFFFu;
  for (size_t i = first; i < (only_cp ? first + 1 : last); i++) {
    const uint32_t cp = only_cp ? only_cp : t->chars[i].cp;
    /* A soft hyphen shows as a hyphen where a line ends at it, set in the first face of the list that has U+2010, else U+002D: so the faces that have those are in
     * the list too, as the characters' own faces are (the family list is looked through, not only the faces the text's characters came from). */
    const uint32_t wanted[3] = {cp, 0x2010, 0x2D};
    for (size_t w = 0; w < (cp == 0xAD ? 3u : 1u); w++) {
      const GFNT_Face * face = NULL;
      size_t rank = 0;
      bool found;
      if (w == 0 && cp == previous_cp && previous) {
        face = previous;
        rank = previous_rank;
      }
      else {
        GVEC_Result r = gvec_lw_font_face(ctx, &ask, wanted[w], &face, &found, &rank, &page);
        if (r != GVEC_OK) {
          return r;
        }
        if (w > 0 && !found) {
          continue; /* a hyphen no family has is not a face to add */
        }
        if (!found) {
          face = face_count ? faces[0] : NULL;
        }
        if (w == 0) {
          previous = face;
          previous_rank = rank;
          previous_cp = cp;
        }
      }
      if (!face) {
        continue;
      }
      bool have = false;
      for (size_t k = 0; k < face_count; k++) {
        if (faces[k] == face) {
          have = true;
          ranks[k] = rank < ranks[k] ? rank : ranks[k];
        }
      }
      if (!have) {
        if (face_count == SPAN_FACES_MAX) {
          *kept = false;
          return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the text needs more faces than the lowering keeps");
        }
        ranks[face_count] = rank;
        pages[face_count] = page;
        faces[face_count++] = face;
      }
    }
  }
  /* The shaper takes each character from the first face of the list that maps it, so the list is in the order of the families: a character the
   * first family has is not taken from a later one because the text began with a character only the later one had. A stable insertion sort. */
  for (size_t k = 1; k < face_count; k++) {
    const GFNT_Face * fk = faces[k];
    const size_t rk = ranks[k];
    const GVEC_Page_Font pk = pages[k];
    size_t j = k;
    while (j > 0 && ranks[j - 1] > rk) {
      faces[j] = faces[j - 1];
      ranks[j] = ranks[j - 1];
      pages[j] = pages[j - 1];
      j--;
    }
    faces[j] = fk;
    ranks[j] = rk;
    pages[j] = pk;
  }
  if (face_count == 0) {
    /* No font given has a space, and the characters are only that. A space needs no glyph to take its room, and the strut of a line is the text's font
     * whatever it maps (CSS Inline 3): the face is the one of the nearest other character of the text. */
    bool blank = true;
    for (size_t i = first; !only_cp && i < last; i++) {
      blank = blank && layout_character(t->chars[i].cp, false) == ' ';
    }
    blank = blank && (!only_cp || only_cp == ' ');
    for (size_t away = 0; blank && face_count == 0 && away < NEIGHBOR_REACH; away++) {
      const size_t beside[2] = {last + away < t->count ? last + away : SIZE_MAX, away < first ? first - 1 - away : SIZE_MAX};
      for (size_t b = 0; b < 2 && face_count == 0; b++) {
        if (beside[b] == SIZE_MAX || layout_character(t->chars[beside[b]].cp, false) == ' ') {
          continue;
        }
        const GFNT_Face * face = NULL;
        bool found;
        GVEC_Result r = gvec_lw_font_face(ctx, &ask, t->chars[beside[b]].cp, &face, &found, NULL, &page);
        if (r != GVEC_OK) {
          return r;
        }
        if (found) {
          pages[face_count] = page;
          faces[face_count++] = face;
        }
      }
    }
  }
  if (face_count == 0) {
    /* No font given has any of the characters. Each is the box of a missing glyph, of the first available font: the first of the list that has U+0020 (CSS Fonts 4, 5.2). */
    const GFNT_Face * face = NULL;
    bool found;
    GVEC_Result r = gvec_lw_font_face(ctx, &ask, ' ', &face, &found, NULL, &page);
    if (r != GVEC_OK) {
      return r;
    }
    if (found) {
      pages[face_count] = page;
      faces[face_count++] = face;
    }
  }
  if (face_count == 0) {
    *kept = false;
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_TEXT, "no face of the fonts given has the text's characters, or a space");
  }
  const GFNT_Face ** list = gvec_arena_array(&ctx->arena, face_count, sizeof *list, sizeof(void *));
  GFNT_Variation * located = gvec_arena_array(&ctx->arena, face_count, sizeof *located, sizeof(void *));
  const GFNT_Variation ** at = gvec_arena_array(&ctx->arena, face_count, sizeof *at, sizeof(void *));
  GFNT_ShapeFeature * features = gvec_arena_array(&ctx->arena, FEATURE_MAX + 2, sizeof *features, sizeof(void *));
  if (!list || !located || !at || !features) {
    return GVEC_ERR_OOM;
  }
  /* Each face has its own axes, so its own place in them. */
  for (size_t k = 0; k < face_count; k++) {
    list[k] = faces[k];
    tloc loc;
    location_of(faces[k], &pages[k], st, &loc);
    at[k] = NULL;
    if (loc.count) {
      GFNT_F2Dot14 * kept = gvec_arena_array(&ctx->arena, loc.count, sizeof *kept, sizeof *kept);
      if (!kept) {
        return GVEC_ERR_OOM;
      }
      memcpy(kept, loc.coords, loc.count * sizeof *kept);
      located[k] = (GFNT_Variation) {kept, loc.count, 0};
      at[k] = &located[k];
    }
  }
  size_t feature_count = 0;
  for (size_t i = 0; i < st->feature_count; i++) {
    features[feature_count++] = st->features[i];
  }
  if (spaced) {
    /* Letters that are spaced apart are not joined into ligatures (CSS Text 3, 7.2). */
    const GFNT_Tag offs[2] = {GFNT_TAG('l', 'i', 'g', 'a'), GFNT_TAG('c', 'l', 'i', 'g')};
    for (size_t o = 0; o < 2; o++) {
      bool asked = false;
      for (size_t k = 0; k < feature_count; k++) {
        asked = asked || features[k].tag == offs[o];
      }
      if (!asked) {
        features[feature_count++] = (GFNT_ShapeFeature) {offs[o], 0, 0, GFNT_SHAPE_END};
      }
    }
  }
  *kept = true;
  memset(out, 0, sizeof *out);
  out->faces = list;
  out->face_count = face_count;
  out->size = st->size;
  out->language = st->language;
  out->content_language = st->content_language;
  spacing_of(st, &out->spacing); /* the element's own, for what lies inside the span; the boundary at its start is given where the spans are laid out in order (gvec_lw_text_para_make) */
  out->start_boundary = out->spacing;
  out->features = feature_count ? features : NULL;
  out->feature_count = feature_count;
  bool ruled = false;
  for (size_t k = 0; k < face_count; k++) {
    ruled = ruled || pages[k].feature_count;
  }
  if (ruled) {
    /* A list for each face: its rule's features, then the style's, which so have the last word (CSS Fonts 4, "Feature and variation precedence"). */
    const GFNT_ShapeFeature ** each = gvec_arena_array(&ctx->arena, face_count, sizeof *each, sizeof(void *));
    size_t * counts = gvec_arena_array(&ctx->arena, face_count, sizeof *counts, sizeof *counts);
    if (!each || !counts) {
      return GVEC_ERR_OOM;
    }
    for (size_t k = 0; k < face_count; k++) {
      const size_t rules = pages[k].feature_count;
      GFNT_ShapeFeature * all = gvec_arena_array(&ctx->arena, rules + feature_count + 1, sizeof *all, sizeof(void *));
      if (!all) {
        return GVEC_ERR_OOM;
      }
      for (size_t i = 0; i < rules; i++) {
        all[i] = (GFNT_ShapeFeature) {pages[k].features[i].tag, pages[k].features[i].value, 0, GFNT_SHAPE_END};
      }
      memcpy(all + rules, features, feature_count * sizeof *all);
      each[k] = all;
      counts[k] = rules + feature_count;
    }
    out->face_features = each;
    out->face_feature_counts = counts;
  }
  out->face_variations = at;
  out->letter_spacing = st->letter_spacing;
  out->word_spacing = st->word_spacing;
  if (lined && !st->line_normal) {
    out->line_height.kind = GLAYINLINE_LINE_HEIGHT_LENGTH;
    out->line_height.value = st->line_height > 0 ? st->line_height : 0;
  }
  out->caps = st->caps;
  out->position = st->position;
  out->forbid_synthesis = st->forbid_synthesis;
  if (st->size_adjust > 0) {
    out->size_adjust.metric = GLAYINLINE_SIZE_ADJUST_EX_HEIGHT;
    out->size_adjust.value = st->size_adjust;
  }
  out->text_orientation = st->orientation == 1 ? GLAYINLINE_SPAN_ORIENT_UPRIGHT : st->orientation == 2 ? GLAYINLINE_SPAN_ORIENT_SIDEWAYS : GLAYINLINE_SPAN_ORIENT_MIXED;
  if (st->combine == 1) {
    out->text_combine_upright = GLAYINLINE_TEXT_COMBINE_ALL;
  }
  else if (st->combine > 1) {
    out->text_combine_upright = GLAYINLINE_TEXT_COMBINE_DIGITS;
    out->combine_digits = (unsigned) st->combine;
  }
  return GVEC_OK;
}

/* The element whose values decide the spacing at the boundary between two spans of the text: "the innermost element that contains the boundary" (CSS Text 4, under `text-autospace`; the
 * draft gives no such rule for `text-spacing-trim`, and the same one is used). That is the nearest common ancestor of the two spans' elements in the tree of the text: for two sibling spans
 * their parent, for a parent's own text beside a child span the parent, and for a span beside the text's own text the text element. An element is its own ancestor here. */
static const tstyle * boundary_style(const tctx * t, const tstyle * before, const tstyle * after) {
  while (before != after) {
    if (before->depth == 0 && after->depth == 0) {
      return before; /* two roots do not occur: one text has one element at its root */
    }
    if (before->depth >= after->depth) {
      before = &t->styles[before->parent];
    }
    else {
      after = &t->styles[after->parent];
    }
  }
  return before;
}

/* The paragraph's options. The spacing properties are not among them: every span is given all three (its own values, and the boundary's at its start), and the paragraph's own are only
 * what a span that gives none takes, which no span of the lowering is. The direction is that of the chunk's first character. */
static void options_of(const tctx * t, const tstyle * first, GLAYINLINE_ParagraphOptions * opts) {
  memset(opts, 0, sizeof *opts);
  opts->direction = first->rtl ? GFNT_BIDI_RTL : GFNT_BIDI_LTR;
  opts->white_space_collapse = GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE; /* the characters are as the white-space processing left them... */
  opts->no_wrap = true; /* ...and one line */
  opts->writing_mode = t->vertical ? (t->vertical_lr ? GLAYINLINE_WRITING_VERTICAL_LR : GLAYINLINE_WRITING_VERTICAL_RL) : GLAYINLINE_WRITING_HORIZONTAL_TB;
  /* `css_px_per_unit` is left at 0 (the unit is a CSS pixel): it is read for the whole-pixel rounding of half-leading, which a line height `normal`
   * does not have, for a decoration's clearance and for the Japanese phrase model, and this layout asks for none of them. */
}

/* The result of a layout: one that was made to fit the layout's range is past its limit, as gvec_lw_text_para_make() has it of a paragraph. */
GLAYINLINE_Result gvec_lw_text_layout_held(GLAYINLINE_Result result, GLAYINLINE_Layout * layout, GLAYINLINE_Error * error) {
  if (result == GLAYINLINE_OK && layout->clamped) {
    glayinline_layout_free(layout);
    result = error->result = GLAYINLINE_ERR_LIMIT;
  }
  return result;
}

/* Map a failure of the paragraph layout to the lowering's result: memory, the limits, and any other as a refusal of the text that carries the shaper's own words. */
GVEC_Result gvec_lw_text_layout_failure(tctx * t, const GVEC_Svg_Element * e, const GLAYINLINE_Error * error) {
  if (error->result == GLAYINLINE_ERR_OOM || error->font.result == GFNT_ERR_OOM) {
    return GVEC_ERR_OOM;
  }
  t->refused = true;
  if (error->result == GLAYINLINE_ERR_LIMIT) {
    return gvec_lw_refuse(t->lw, e, GVEC_LOWER_LIMIT, "the text is past what the paragraph layout takes (a length, a range of sizes or a length of text)");
  }
  char message[160];
  snprintf(message, sizeof message, "the text could not be shaped with the fonts given: %s%s%s", error->message ? error->message : glayinline_result_string(error->result),
      error->font.message ? ": " : "", error->font.message ? error->font.message : "");
  return gvec_lw_refuse(t->lw, e, GVEC_LOWER_TEXT, message);
}

/* The face's own place for a run on the baseline it is set on: how far below the pen's baseline the run's alphabetic baseline lies. The span's dominant
 * baseline is put at the text position (or the baseline it is aligned by, when that is not its parent's), then the baseline-shifts lift it. The positions
 * of the baselines come from the face (CSS Inline 3, the fallbacks of 5.1): the ascent and descent, half the ascent for the mathematical, four fifths of
 * it for the hanging, half the x-height for the middle. */
static double baseline_down(const tctx * t, const tstyle * st, const GLAYINLINE_LineRun * run, GFNT_LineMetrics * line, double * s_out) {
  uint16_t upem = 0;
  if (gfnt_face_units_per_em(run->face, &upem, NULL) != GFNT_OK || upem == 0) {
    upem = 1;
  }
  const GFNT_Os2 * os2 = NULL;
  if (gfnt_face_os2(run->face, &os2, NULL) != GFNT_OK) {
    os2 = NULL;
  }
  const double size = run->size;
  const double s = size / (double) upem;
  if (gfnt_face_line_metrics(run->face, GFNT_LINE_METRICS_FONT, run->variation, line, NULL) != GFNT_OK) {
    line->ascent = upem;
    line->descent = 0;
  }
  *s_out = s;
  const double ascent = (double) line->ascent * s, descent = (double) line->descent * s;
  const double x_height = os2 && os2->x_height > 0 ? (double) os2->x_height * s : 0.5 * size;
  /* `auto` is the central baseline in vertical text, and the alphabetic one where the text is `sideways` (CSS Inline 3, 5.1): the text element's own orientation says it, since a
   * span is aligned by the baseline of what it is in. */
  int baseline = st->dominant >= 0 ? st->dominant : t->vertical && t->styles[0].orientation != 2 ? 1 : 0;
  if (st->alignment > 0 || (st->alignment == 0 && !t->vertical)) {
    baseline = st->alignment; /* (In a column a span's own alphabetic baseline on that of its parent moves nothing.) */
  }
  double down = 0;
  switch (baseline) {
  case 1: down = (ascent + descent) / 2; break;
  case 2: down = x_height / 2; break;
  case 3: down = 0.8 * ascent; break;
  case 4: down = ascent / 2; break;
  case 5: down = descent; break;
  case 6: down = ascent; break;
  case 7: down = descent; break;
  default: break;
  }
  double lift = st->shift_length;
  lift += (double) st->shift_super * (os2 && os2->superscript_y_offset != 0 ? (double) os2->superscript_y_offset * s : size / 3.0);
  lift -= (double) st->shift_sub * (os2 && os2->subscript_y_offset != 0 ? (double) os2->subscript_y_offset * s : size / 5.0);
  if (st->shift_normal != 0 && st->size > 0) {
    lift += st->shift_normal / st->size * (ascent - descent + (line->line_gap > 0 ? (double) line->line_gap * s : 0));
  }
  return down - lift;
}

/* The top and bottom of a run's inline box, down from the line's baseline: the face's ascent and descent, about which a `line-height` is put evenly. */
static void run_extent(const tctx * t, const tstyle * st, const GLAYINLINE_LineRun * run, double * top, double * bottom) {
  GFNT_LineMetrics metrics;
  double s = 0;
  const double down = baseline_down(t, st, run, &metrics, &s);
  const double ascent = (double) metrics.ascent * s, descent = (double) metrics.descent * s;
  const double half = st->line_normal ? 0 : (st->line_height - (ascent - descent)) / 2; /* (a descent is below the baseline: negative) */
  *top = down - ascent - half;
  *bottom = down - descent + half;
}

/* How far `baseline-shift: top`, `center` or `bottom` moves the run down: the aligned subtree it is in, as far as it is on this line, is put at the top, the
 * middle or the bottom of the line, which is the reach of every run's box as if each were set on the baseline. */
static double line_shift(const tctx * t, const tstyle * st, const GLAYINLINE_Line * line, const tpara * p) {
  double top = 0, bottom = 0, own_top = 0, own_bottom = 0;
  bool any = false, own = false;
  for (size_t i = 0; i < line->run_count; i++) {
    const GLAYINLINE_LineRun * run = &line->runs[i];
    if (run->hanging) {
      continue;
    }
    const tstyle * other = &t->styles[t->chars[p->char_at[run->start]].style];
    double a, b;
    run_extent(t, other, run, &a, &b);
    top = any && top < a ? top : a;
    bottom = any && bottom > b ? bottom : b;
    any = true;
    if (other->line_root == st->line_root) {
      own_top = own && own_top < a ? own_top : a;
      own_bottom = own && own_bottom > b ? own_bottom : b;
      own = true;
    }
  }
  return st->line_relative == 1 ? top - own_top : st->line_relative == 3 ? bottom - own_bottom : (top + bottom - own_top - own_bottom) / 2;
}

void gvec_lw_text_para_free(tpara * p) {
  if (p) {
    glayinline_paragraph_free(p->paragraph);
    p->paragraph = NULL;
  }
}

/* The stops of a kept tab (CSS Text 3, `tab-size`): a number is of the spaces of the block, which is the text element, with its letter- and word-spacing; a length
 * is itself. A size of 0 draws no tab: the layout takes 0 for its own default, so it gets the least it can tell from nothing. */
#define TAB_WIDTH_MAX 1e6
static double tab_width_of(const tstyle * st, double space) {
  const double width = st->tab_length ? st->tab_size : st->tab_size * space;
  return !(width > 1.0 / 1024) ? 1.0 / 1024 : width > TAB_WIDTH_MAX ? TAB_WIDTH_MAX : width;
}

/* The advance of the text element's space, its letter- and word-spacing with it. */
static GVEC_Result space_of(tctx * t, const GVEC_Svg_Element * e, double * out) {
  *out = 0;
  if (!(t->styles[0].size > 0) || t->styles[0].size - t->styles[0].size != 0) {
    return GVEC_OK;
  }
  GLAYINLINE_TextSpan span;
  memset(&span, 0, sizeof span);
  span.length = 1;
  bool kept = false;
  GVEC_Result r = span_of(t, e, 0, 0, &t->styles[0], false, false, ' ', &span.style, &kept);
  if (r != GVEC_OK || !kept) {
    return r;
  }
  span.style.text_combine_upright = GLAYINLINE_TEXT_COMBINE_NONE;
  GLAYINLINE_ParagraphOptions opts;
  memset(&opts, 0, sizeof opts);
  opts.no_wrap = true;
  GLAYINLINE_Error error;
  glayinline_error_clear(&error);
  GLAYINLINE_Paragraph * paragraph = NULL;
  GLAYINLINE_Layout layout;
  memset(&layout, 0, sizeof layout);
  GLAYINLINE_Result lr = glayinline_paragraph_create(" ", 1, &span, 1, &opts, t->lw->arena.allocator, &paragraph, &error);
  if (lr == GLAYINLINE_OK) {
    lr = glayinline_paragraph_layout(paragraph, GLAYINLINE_UNBOUNDED, &layout, &error);
  }
  if (lr == GLAYINLINE_OK && layout.line_count && layout.lines[0].run_count && layout.lines[0].runs[0].glyph_count) {
    *out = layout.lines[0].runs[0].glyphs[0].advance;
  }
  glayinline_layout_free(&layout);
  glayinline_paragraph_free(paragraph);
  return lr == GLAYINLINE_OK ? GVEC_OK : gvec_lw_text_layout_failure(t, e, &error);
}

GVEC_Result gvec_lw_text_para_make(tctx * t, size_t from, size_t to, const twrap * wrap, tpara * out, bool * empty) {
  gvec_lw_ctx * ctx = t->lw;
  const GVEC_Svg_Element * e = gvec_svg_instance_element(t->styles[t->chars[from].style].inst);
  tpara * p = out;
  memset(p, 0, sizeof *p);
  *empty = true;
  /* A size of nothing draws nothing and takes no room. On a line that nothing breaks those characters are not in the paragraph; in wrapped text they are, for a space of
   * such a span is still a place the line may break (CSS Text 3: white space and soft wrap opportunities do not depend on the size), and the glyphs it shapes to are left out. */
  const bool zero_counts = wrap != NULL;
  size_t candidates = 0;
  for (size_t i = from; i < to; i++) {
    const double size = t->styles[t->chars[i].style].size;
    candidates += (size > 0 || (zero_counts && size == 0)) && size - size == 0 && (wrap || !t->chars[i].newline);
  }
  if (candidates == 0) {
    return GVEC_OK;
  }
  /* The spans: a span is a run of characters of one element's style, and ends where a character that is not in the paragraph stands. */
  size_t * range = gvec_arena_array(&ctx->arena, 2 * candidates, sizeof *range, sizeof *range); /* each span's first and last character, one past */
  GLAYINLINE_TextStyle * styles = gvec_arena_array(&ctx->arena, candidates, sizeof *styles, sizeof(void *));
  bool * kept = gvec_arena_array(&ctx->arena, candidates, sizeof *kept, sizeof *kept);
  if (!range || !styles || !kept) {
    return GVEC_ERR_OOM;
  }
  size_t spans = 0, open_style = SIZE_MAX;
  for (size_t i = from; i < to; i++) {
    const tstyle * st = &t->styles[t->chars[i].style];
    /* A line of text that is not wrapped is a paragraph of its own, and the line feed that ends it is not in it. */
    if (!(st->size > 0 || (zero_counts && st->size == 0)) || st->size - st->size != 0 || (!wrap && t->chars[i].newline)) {
      open_style = SIZE_MAX;
      continue;
    }
    if (open_style != t->chars[i].style) {
      range[2 * spans] = i;
      spans++;
      open_style = t->chars[i].style;
    }
    range[2 * (spans - 1) + 1] = i + 1;
  }
  /* Spans that ask for one font (they differ in spacing, paint, line height) are one stretch of shaping, as the layout puts it: kerning and joining cross
   * from one to the next. Letters spaced apart are not joined into ligatures (CSS Text 3, 7.2), and in a stretch that is so for all of it. A span none of
   * whose faces has its characters is reported and left out. */
  for (size_t s = 0; s < spans;) {
    size_t after = s + 1;
    while (after < spans && range[2 * after] == range[2 * after - 1] &&
        same_font(&t->styles[t->chars[range[2 * s]].style], &t->styles[t->chars[range[2 * after]].style])) {
      after++;
    }
    bool spaced = false;
    for (size_t i = range[2 * s]; i < range[2 * after - 1]; i++) {
      spaced = spaced || (t->styles[t->chars[i].style].letter_spacing != 0 && !cursive(t->chars[i].cp));
    }
    for (size_t k = s; k < after; k++) {
      GVEC_Result r = span_of(t, e, range[2 * k], range[2 * k + 1], &t->styles[t->chars[range[2 * k]].style], spaced, wrap != NULL, 0, &styles[k], &kept[k]);
      if (r != GVEC_OK) {
        return r;
      }
    }
    s = after;
  }
  /* The text of the spans that are kept. */
  size_t bytes = 0, characters = 0;
  bool tabs = false;
  for (size_t k = 0; k < spans; k++) {
    for (size_t i = range[2 * k]; kept[k] && i < range[2 * k + 1]; i++) {
      bytes += utf8_length(paragraph_character(&t->chars[i]));
      tabs = tabs || t->chars[i].tab;
      characters++;
    }
  }
  if (characters == 0) {
    return GVEC_OK;
  }
  p->text = gvec_arena_array(&ctx->arena, bytes + 1, 1, 1);
  p->char_at = gvec_arena_array(&ctx->arena, bytes + 1, sizeof *p->char_at, sizeof *p->char_at);
  p->spans = gvec_arena_array(&ctx->arena, spans, sizeof *p->spans, sizeof(void *));
  if (!p->text || !p->char_at || !p->spans) {
    return GVEC_ERR_OOM;
  }
  const tstyle * first_style = NULL;
  const tstyle * before = NULL; /* the style of the span that comes before this one in the paragraph */
  for (size_t k = 0; k < spans; k++) {
    if (!kept[k]) {
      continue;
    }
    const tstyle * st = &t->styles[t->chars[range[2 * k]].style];
    first_style = first_style ? first_style : st;
    /* The spacing between the last character of the span before and the first of this one is that of the element that contains the boundary (CSS Text 4): their nearest common ancestor. The
     * first span has no boundary at its start, and the layout ignores the value it is given there. */
    spacing_of(before ? boundary_style(t, before, st) : st, &styles[k].start_boundary);
    before = st;
    const size_t start = p->length;
    for (size_t i = range[2 * k]; i < range[2 * k + 1]; i++) {
      const size_t n = utf8_write(paragraph_character(&t->chars[i]), p->text + p->length);
      for (size_t b = 0; b < n; b++) {
        p->char_at[p->length + b] = i;
      }
      p->length += n;
    }
    /* The direction of a span that has one of its own: the order of an override is the direction's; a span that points the other way from the text is an
     * embedding, which the bidirectional algorithm orders within itself. */
    if (st->bidi_override) {
      styles[k].unicode_bidi = GLAYINLINE_UNICODE_BIDI_OVERRIDE;
      styles[k].direction = st->rtl ? GLAYINLINE_SPAN_DIRECTION_RTL : GLAYINLINE_SPAN_DIRECTION_LTR;
    }
    else if (st->rtl != first_style->rtl) {
      styles[k].unicode_bidi = GLAYINLINE_UNICODE_BIDI_EMBED;
      styles[k].direction = st->rtl ? GLAYINLINE_SPAN_DIRECTION_RTL : GLAYINLINE_SPAN_DIRECTION_LTR;
    }
    p->spans[p->span_count].length = p->length - start;
    p->spans[p->span_count].style = styles[k];
    p->span_count++;
  }
  p->char_at[p->length] = p->char_at[p->length - 1];
  /* Emphasis marks take room in a wrapped line (CSS Text Decoration 4: "the effect of emphasis marks on the line height is the same as for ruby text"): each span that has
   * a `text-emphasis-style` is given to the paragraph layout as an emphasis annotation over its text, in the mark's own style (half the span's size, with the `ruby`
   * feature) and the mark as its text, so that the line box has the track the marks stand in. The marks themselves are drawn by `lower_text.c`, where the glyphs are
   * placed, and not from what the layout places for them. */
  GLAYINLINE_Annotation * notes = NULL;
  size_t note_count = 0;
  if (wrap) {
    notes = gvec_arena_array(&ctx->arena, p->span_count + 1, sizeof *notes, sizeof(void *));
    char * note_text = gvec_arena_array(&ctx->arena, 4 * 8 * (p->span_count + 1), 1, 1);
    if (!notes || !note_text) {
      return GVEC_ERR_OOM;
    }
    size_t text_used = 0;
    for (size_t k = 0, spans_seen = 0; k < spans; k++) {
      if (!kept[k]) {
        continue;
      }
      const tstyle * st = &t->styles[t->chars[range[2 * k]].style];
      const size_t index = spans_seen++;
      if (!st->emphasis || !(st->size > 0)) {
        continue;
      }
      uint32_t mark[8];
      size_t mark_length = 0;
      if (st->emphasis == EMPH_STRING) {
        memcpy(mark, st->emphasis_text, st->emphasis_length * sizeof mark[0]);
        mark_length = st->emphasis_length;
      }
      else {
        mark[0] = gvec_lw_text_emphasis_code_point(st->emphasis, st->emphasis_open);
        mark_length = mark[0] ? 1 : 0;
      }
      if (mark_length == 0) {
        continue;
      }
      tstyle mark_style = *st;
      mark_style.size = st->size / 2;
      mark_style.letter_spacing = mark_style.word_spacing = 0;
      if (mark_style.feature_count < FEATURE_MAX) {
        mark_style.features[mark_style.feature_count++] = (GFNT_ShapeFeature) {GFNT_TAG('r', 'u', 'b', 'y'), 1, 0, GFNT_SHAPE_END};
      }
      GLAYINLINE_Annotation * note = &notes[note_count];
      memset(note, 0, sizeof *note);
      bool note_kept = false;
      /* A mark no face has is drawn by the lowering as the shape it names; the track it stands in is as high as the span's own faces make it. */
      const GFNT_Face * mark_face = NULL;
      bool mark_found = false;
      const gvec_lw_font_ask ask = font_ask_of(&mark_style);
      GVEC_Result r = gvec_lw_font_face(ctx, &ask, mark[0], &mark_face, &mark_found, NULL, NULL);
      if (r == GVEC_OK) {
        r = span_of(t, e, 0, 0, &mark_style, false, false, mark_found ? mark[0] : ' ', &note->style, &note_kept);
      }
      if (r != GVEC_OK) {
        return r;
      }
      if (!note_kept) {
        continue;
      }
      size_t before = 0;
      for (size_t q = 0; q < index; q++) {
        before += p->spans[q].length;
      }
      note->base_start = before;
      note->base_end = before + p->spans[index].length;
      note->kind = GLAYINLINE_ANNOTATION_EMPHASIS;
      /* Over the text, or under it; in vertical text the marks are on the right of the column, or on the left. */
      note->position = (t->vertical ? st->emphasis_left : st->emphasis_under) ? GLAYINLINE_ANNOTATION_UNDER : GLAYINLINE_ANNOTATION_OVER;
      note->mark_kind = GLAYINLINE_EMPHASIS_MARK_STRING;
      note->text = note_text + text_used;
      for (size_t c = 0; c < mark_length; c++) {
        text_used += utf8_write(layout_character(mark[c], false), note_text + text_used);
      }
      note->text_length = (size_t) (note_text + text_used - note->text);
      note_count++;
    }
  }
  GLAYINLINE_ParagraphOptions opts;
  options_of(t, first_style, &opts);
  GLAYINLINE_TextStyle strut;
  if (wrap) {
    opts.annotations = notes;
    opts.annotation_count = note_count;
    opts.white_space_collapse = wrap->options.white_space_collapse;
    opts.no_wrap = wrap->options.no_wrap;
    opts.align = wrap->options.align;
    opts.align_last = wrap->options.align_last;
    opts.justify = wrap->options.justify;
    opts.line_break = wrap->options.line_break;
    opts.overflow_wrap = wrap->options.overflow_wrap;
    opts.word_break = wrap->options.word_break;
    opts.hyphens = wrap->options.hyphens;
    opts.text_wrap_style = wrap->options.text_wrap_style;
    opts.text_indent = wrap->options.text_indent;
    opts.hanging_indent = wrap->options.hanging_indent;
    opts.indent_each_line = wrap->options.indent_each_line;
    if (wrap->strut) {
      /* The text element's own line box is a strut on every line, also when it has no characters of its own: the primary face of its font, for the space. */
      bool strut_kept = false;
      GVEC_Result r = span_of(t, e, 0, 0, &t->styles[wrap->strut_style], false, true, ' ', &strut, &strut_kept);
      if (r != GVEC_OK) {
        return r;
      }
      if (strut_kept) {
        opts.strut = true;
        opts.strut_style = &strut;
      }
    }
  }
  if (tabs) {
    double space = 0;
    GVEC_Result r = space_of(t, e, &space);
    if (r != GVEC_OK) {
      return r;
    }
    opts.tab_width = tab_width_of(&t->styles[0], space);
    /* `tab-size` is each element's own: a span whose tabs have other stops is an inline box with the paragraph's rules and those stops. */
    GLAYINLINE_InlineBox * boxes = gvec_arena_array(&ctx->arena, p->span_count, sizeof *boxes, sizeof(void *));
    GLAYINLINE_TextRules * rules = gvec_arena_array(&ctx->arena, p->span_count, sizeof *rules, sizeof(void *));
    if (!boxes || !rules) {
      return GVEC_ERR_OOM;
    }
    size_t box_count = 0;
    for (size_t k = 0, start = 0; k < p->span_count; start += p->spans[k].length, k++) {
      const double width = tab_width_of(&t->styles[t->chars[p->char_at[start]].style], space);
      if (width == opts.tab_width || !memchr(p->text + start, 0x09, p->spans[k].length)) {
        continue;
      }
      GLAYINLINE_TextRules * rule = &rules[box_count];
      memset(rule, 0, sizeof *rule);
      rule->line_break = opts.line_break;
      rule->word_break = opts.word_break;
      rule->overflow_wrap = opts.overflow_wrap;
      rule->hyphens = opts.hyphens;
      rule->hyphenate_limit_word = opts.hyphenate_limit_word;
      rule->hyphenate_limit_before = opts.hyphenate_limit_before;
      rule->hyphenate_limit_after = opts.hyphenate_limit_after;
      rule->hanging_punctuation = opts.hanging_punctuation;
      rule->justify = opts.justify;
      rule->tab_width = width;
      GLAYINLINE_InlineBox * box = &boxes[box_count++];
      memset(box, 0, sizeof *box);
      box->start = start;
      box->end = start + p->spans[k].length;
      box->style = p->spans[k].style;
      box->style.unicode_bidi = GLAYINLINE_UNICODE_BIDI_NORMAL; /* the span itself has it */
      box->no_strut = true;
      box->text_rules = rule;
    }
    opts.boxes = boxes;
    opts.box_count = box_count;
  }
  GLAYINLINE_Error error;
  glayinline_error_clear(&error);
  GLAYINLINE_Result lr = glayinline_paragraph_create(p->text, p->length, p->spans, p->span_count, &opts, ctx->arena.allocator, &p->paragraph, &error);
  /* A length that was made shorter, or a size taken as nothing, is out of sight on a page; a drawing may be scaled up until it is not. */
  if (lr == GLAYINLINE_OK && glayinline_paragraph_clamped(p->paragraph)) {
    glayinline_paragraph_free(p->paragraph);
    lr = error.result = GLAYINLINE_ERR_LIMIT;
  }
  if (lr != GLAYINLINE_OK) {
    p->paragraph = NULL;
    return gvec_lw_text_layout_failure(t, e, &error);
  }
  *empty = false;
  return GVEC_OK;
}

GVEC_Result gvec_lw_text_para_glyphs(tctx * t, const tpara * p, const GLAYINLINE_Line * line, size_t from, size_t to, double along0, double start_x, double start_y,
    double * pen_x, double * pen_y, tglyph * glyphs, size_t * glyph_count, size_t glyph_capacity) {
  (void) glyph_capacity;
  if (line->run_count) {
    const bool vertical = t->vertical;
    double ox = 0, oy = 0; /* the dx and dy of the characters, which move the pen where each character is first met */
    size_t last_base_ch = SIZE_MAX, last_base_index = 0;
    size_t comb_first = SIZE_MAX; /* the first glyph of the composition being read, or none */
    double comb_start = 0;
    double end_along = along0;
    /* A line that ends at a soft hyphen shows a hyphen, a run of its own that stands for no text: the hyphen is the soft hyphen's glyph, so the character the line
     * ends with (which the layout shapes as an invisible glyph of no advance) is left out, and the hyphen's glyph belongs to it. */
    bool hyphened = false;
    for (size_t ri = 0; ri < line->run_count; ri++) {
      hyphened = hyphened || line->runs[ri].hyphen;
    }
    const size_t shy_char = hyphened && line->end > 0 && line->end <= p->length ? p->char_at[line->end - 1] : SIZE_MAX;
    for (size_t ri = 0; ri < line->run_count; ri++) {
      const GLAYINLINE_LineRun * run = &line->runs[ri];
      if (run->hanging) {
        continue; /* a space that hangs off the line's end is not on the line */
      }
      end_along = run->pos + run->advance;
      const size_t run_style = t->chars[p->char_at[run->start]].style;
      const tstyle * st = &t->styles[run_style];
      GFNT_LineMetrics metrics;
      double s = 0;
      double down = baseline_down(t, st, run, &metrics, &s);
      if (st->line_relative) {
        const double moved = line_shift(t, st, line, p);
        down += moved;
      }
      const bool is_upright = vertical && run->orientation == GLAYINLINE_ORIENT_RUN_UPRIGHT;
      const bool sideways = vertical && !is_upright && !run->combined;
      const GFNT_F2Dot14 * coords = run->variation ? run->variation->coords : NULL;
      const size_t coord_count = run->variation ? run->variation->count : 0;
      if (run->combined && comb_first == SIZE_MAX) {
        /* The dx and dy of the composition's first character move it; the others' are used up with it. */
        const size_t first_ch = p->char_at[run->start];
        ox += t->chars[first_ch].dx;
        oy += t->chars[first_ch].dy;
        for (size_t c = first_ch; c < to && p->char_at[run->end - 1] >= c; c++) {
          t->chars[c].dx = t->chars[c].dy = 0;
        }
      }
      for (size_t g = 0; g < run->glyph_count; g++) {
        const GLAYINLINE_PlacedGlyph * pg = &run->glyphs[g];
        const size_t ch = run->hyphen ? shy_char : p->char_at[pg->cluster];
        if (ch == SIZE_MAX || t->styles[t->chars[ch].style].size == 0) {
          continue; /* a character of size 0 draws nothing */
        }
        if (!run->hyphen && ch == shy_char) {
          continue; /* the soft hyphen the line ends at: its hyphen is drawn instead */
        }
        if (run->hyphen && ch != SIZE_MAX && g == 0) {
          uint32_t shown = 0;
          t->chars[ch].cp = gfnt_face_glyph_for_codepoint(run->face, 0x2010, &shown, NULL) == GFNT_OK && shown != 0 && shown == pg->glyph ? 0x2010u : 0x2Du;
        }
        const double along = (vertical ? pg->pen_y : pg->pen_x) - along0;
        tglyph * out = &glyphs[(*glyph_count)++];
        memset(out, 0, sizeof *out);
        out->face = run->face;
        out->coords = coords;
        out->coord_count = coord_count;
        /* A kept tab is an advance and not a glyph (CSS Text 3, 4.1.2), a line feed a break, and a space is never drawn as the box of a missing glyph. */
        out->id = t->chars[ch].tab || t->chars[ch].newline || (pg->glyph == 0 && layout_character(t->chars[ch].cp, false) == ' ') ? GFNT_GLYPH_NONE : pg->glyph;
        out->style = t->chars[ch].style;
        out->ch = ch;
        out->hyphen = run->hyphen;
        if (run->combined) {
          /* A composition of `text-combine-upright` (CSS Writing Modes 4, "Layout Rules"): one upright character of the column, an em square whose middle
           * is the column's middle; its glyphs, composed left to right and fitted into the em, are centered in it across the column and their em box
           * is along it. In the frame the column is laid out in, along the line is +x and across it +y is the column's left. */
          const double em = t->styles[t->chars[ch].style].size;
          if (comb_first == SIZE_MAX) {
            comb_start = start_x + along + ox;
          }
          out->x = comb_start + (pg->y - pg->pen_y);
          out->y = start_y + oy - (pg->x - line->baseline);
          out->cell_x0 = comb_start;
          out->cell_x1 = comb_start + em;
          out->cell_y0 = start_y + oy - em / 2;
          out->cell_y1 = start_y + oy + em / 2;
          out->advance = comb_first == SIZE_MAX ? em : 0;
          out->base = start_y + oy;
          const size_t head = p->char_at[run->start];
          out->rotate = t->chars[head].has_rotate ? t->chars[head].rotate : 0;
          if (comb_first == SIZE_MAX) {
            comb_first = (size_t) (out - glyphs);
            out->combine_first = true;
          }
          out->pivot = comb_first;
          out->size = run->size;
          out->combined = true;
          out->squeeze = run->combine_scale;
          if (pg->advance != 0) {
            /* The glyph that carries the em ends the composition; what it carries beyond the em is the spacing after it. */
            glyphs[comb_first].trail = pg->advance > em ? pg->advance - em : 0;
            for (size_t k = comb_first; k < *glyph_count; k++) {
              glyphs[k].cell_x1 = comb_start + em + glyphs[comb_first].trail;
            }
            comb_first = SIZE_MAX;
          }
          continue;
        }
        ox += t->chars[ch].dx;
        oy += t->chars[ch].dy;
        t->chars[ch].dx = t->chars[ch].dy = 0; /* A character shaped into several glyphs moves the pen once. */
        const double pen_along = start_x + along + ox;
        out->sideways = sideways;
        double cy0, cy1;
        if (vertical) {
          /* The glyph's place along the column is its own, and its place across is the layout's, measured from the central axis. */
          out->x = start_x + ((pg->y - along0) + ox);
          const double central = ((double) metrics.ascent + (double) metrics.descent) * s / 2;
          const double axis = start_y + oy + (down - central);
          out->y = axis - (pg->x - line->baseline);
          cy0 = is_upright ? axis - run->size / 2 : start_y + oy + down - (double) metrics.ascent * s;
          cy1 = is_upright ? axis + run->size / 2 : start_y + oy + down - (double) metrics.descent * s;
        }
        else {
          out->x = start_x + ((pg->x - along0) + ox);
          out->y = start_y + oy + down + (pg->y - pg->pen_y);
          cy0 = start_y + oy + down - (double) metrics.ascent * s;
          cy1 = start_y + oy + down - (double) metrics.descent * s;
        }
        out->cell_x0 = pen_along;
        out->advance = pg->natural_advance;
        out->trail = pg->advance - pg->natural_advance;
        out->cell_x1 = pen_along + pg->advance;
        if (t->lined && t->chars[ch].tab) {
          /* The tab's stop is on the whole line, of which this may be a part: it is as long as it is there, and what follows it moves with it. */
          out->advance = t->chars[ch].tab_advance;
          out->trail = t->chars[ch].tab_trail;
          out->cell_x1 = pen_along + out->advance + out->trail;
          ox += out->advance + out->trail - pg->advance;
        }
        out->cell_y0 = cy0;
        out->cell_y1 = cy1;
        out->base = start_y + oy + down;
        size_t head = ch;
        while (head > from && combining(t->chars[head].cp)) {
          head--; /* A mark turns with the character it is on: the angle is that of the start of the cluster. */
        }
        out->rotate = (t->chars[head].has_rotate ? t->chars[head].rotate : 0) + (sideways ? (run->orientation == GLAYINLINE_ORIENT_RUN_CCW ? -90.0 : 90.0) : 0.0);
        const size_t own_index = (size_t) (out - glyphs);
        /* A mark the face shapes as a glyph of its own (a combining mark with no precomposed form) is in the cluster of its base: the same character
         * index, not a character of its own, so it turns with the glyph before it in that cluster. */
        const bool of_cluster_before = g > 0 && run->glyphs[g - 1].cluster == pg->cluster && last_base_ch == ch && !out->sideways;
        if ((head == ch || out->sideways) && !of_cluster_before) {
          last_base_ch = ch;
          last_base_index = own_index;
          out->pivot = own_index;
        }
        else if (of_cluster_before) {
          out->pivot = last_base_index;
        }
        else {
          out->pivot = last_base_ch == head ? last_base_index : own_index;
        }
        out->size = run->size;
        /* A synthetic small capital or sub- or superscript is drawn smaller; its advance and offsets came from the layout already scaled. */
        if ((pg->synthetic & GFNT_SYNTHETIC_SMALL_CAP) && run->small_caps_scale > 0) {
          out->size *= run->small_caps_scale;
        }
        if ((pg->synthetic & GFNT_SYNTHETIC_POSITION) && run->position_scale > 0) {
          out->size *= run->position_scale;
        }
      }
    }
    *pen_x = start_x + (end_along - along0) + ox;
    *pen_y = start_y + oy;
  }
  return GVEC_OK;
}

GVEC_Result gvec_lw_text_shape_run(tctx * t, const GVEC_Fonts * fonts, size_t from, size_t to, double * pen_x, double * pen_y, tglyph * glyphs, size_t * glyph_count,
    size_t glyph_capacity) {
  gvec_lw_ctx * ctx = t->lw;
  (void) fonts; /* the faces come through the context, which has the document's own @font-face rules and the fonts */
  const GVEC_Svg_Element * e = gvec_svg_instance_element(t->styles[t->chars[from].style].inst);
  tpara p;
  bool empty;
  GVEC_Result result = gvec_lw_text_para_make(t, from, to, NULL, &p, &empty);
  if (result != GVEC_OK || empty) {
    return result;
  }
  GLAYINLINE_Error error;
  glayinline_error_clear(&error);
  GLAYINLINE_Layout layout;
  memset(&layout, 0, sizeof layout);
  GLAYINLINE_Result lr = gvec_lw_text_layout_held(glayinline_paragraph_layout(p.paragraph, GLAYINLINE_UNBOUNDED, &layout, &error), &layout, &error);
  if (lr != GLAYINLINE_OK) {
    gvec_lw_text_para_free(&p);
    return gvec_lw_text_layout_failure(t, e, &error);
  }
  if (layout.line_count != 1) {
    t->refused = true;
    result = gvec_lw_refuse(ctx, e, GVEC_LOWER_TEXT, "the paragraph layout broke a line of text that is not wrapped");
  }
  size_t out_glyphs = 0;
  const GLAYINLINE_Line * line = result == GVEC_OK ? &layout.lines[0] : NULL;
  for (size_t r = 0; line && r < line->run_count; r++) {
    out_glyphs += line->runs[r].glyph_count;
  }
  if (line && (out_glyphs > glyph_capacity || *glyph_count > glyph_capacity - out_glyphs)) {
    t->refused = true;
    result = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the text has more glyphs than the lowering keeps");
    line = NULL;
  }
  if (line && line->run_count) {
    const double start_x = *pen_x, start_y = *pen_y;
    result = gvec_lw_text_para_glyphs(t, &p, line, from, to, line->runs[0].pos, start_x, start_y, pen_x, pen_y, glyphs, glyph_count, glyph_capacity);
  }
  glayinline_layout_free(&layout);
  gvec_lw_text_para_free(&p);
  return result;
}
