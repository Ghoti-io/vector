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
 * @file lower_text_types.h
 *
 * What the lowering of `text` is made of: the spans' styles, the characters with the positions they were given, the lists and lengths and decorations of the
 * elements, and the glyphs a layout puts down. `lower_text.c` reads the content and lays it out; `lower_text_shape.c` shapes and places a chunk's characters with the paragraph layout (`layout-inline`); `lower_text_flow.c` reads the properties
 * of a wrapping area (SVG 2, 11.7) and has the paragraph layout lay the text into it: this library has no line breaker of its own.
 */

#ifndef GHOTI_IO_GVEC_SVG_LOWER_TEXT_TYPES_H
#define GHOTI_IO_GVEC_SVG_LOWER_TEXT_TYPES_H

#include <string.h>

#include <ghoti.io/vector/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ghoti.io/font/shape.h>
#include <ghoti.io/font/variation.h>
#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/shape-geometry/along.h>
#include <ghoti.io/shape-geometry/map.h>

#include "../style/svg_style.h"
#include "lower_internal.h"

#define FEATURE_MAX 40u
#define VARIATION_MAX 16u ///< How many axes of `font-variation-settings` a span keeps.
#define AXES_MAX 32u      ///< How many axes of one face a location holds.

/** The `parent` of the style of the text element: it is inside no element of the text. */
#define TSTYLE_ROOT UINT32_MAX

/** What a span says about the face and the line: read once for each element of the text. */
typedef struct tstyle {
  const GVEC_Svg_Instance * inst;
  uint32_t parent;    ///< The style of the element this one is inside, or TSTYLE_ROOT for the text element's own.
  uint32_t depth;     ///< How many elements it is inside: 0 for the text element.
  const char ** families;
  const bool * family_named; ///< For each family, whether it is a name: not a generic family's keyword.
  size_t family_count;
  double size, weight, width, anchor;
  bool synthesis_weight;    ///< `font-synthesis-weight` allows emboldening a face that is lighter than the weight asked for (`none` does not).
  bool synthesis_style;     ///< `font-synthesis-style` allows leaning an upright face where italic or oblique is asked for (`none` does not; `oblique-only` allows only an oblique).
  bool italic_not_oblique;  ///< `font-synthesis-style: oblique-only`: an oblique face is no substitute for an italic.
  double letter_spacing, word_spacing;
  double tab_size;          ///< `tab-size`: a number of the text element's spaces, or a length in user units.
  bool tab_length;          ///< ...it is a length.
  double line_height;       ///< `line-height`, in user units, unless it is `normal`.
  bool line_normal;         ///< `line-height: normal` (or a value this does not read): the face's own ascent, descent and gap make the line.
  int dominant, alignment; ///< The baseline the text is set on (-1: `auto`), and the one a span is aligned by (-1: its parent's): see baseline_kind().
  double shift_length;     ///< The baseline-shifts of the span and its ancestors that are lengths, up positive, in user units.
  int shift_sub, shift_super; ///< How many of them are `sub` and `super`: the face says how far each is.
  double shift_normal;     ///< The percentages of a `line-height: normal`, in font sizes times user units: the face says how high its line is.
  int line_relative;       ///< `baseline-shift: top`, `center` or `bottom` of this span or one around it: 1, 2 or 3, else 0.
  uint32_t line_root;      ///< ...the style of the span that said it, whose aligned subtree moves as one (CSS Inline 3, "Baseline Alignment").
  int italic;
  GFNT_Tag language;  ///< The OpenType language system of the text's `lang`, or 0.
  GLAYINLINE_ContentLanguage content_language; ///< Which of the languages the layout's rules for CJK punctuation and Japanese line breaking know the text's `lang` is, or none.
  int tailoring;      ///< The case tailoring of that language (GUNI_LANG_*).
  int orientation;    ///< `text-orientation` in vertical text: 0 mixed, 1 upright, 2 sideways.
  double oblique;     ///< The angle of `font-style: oblique`, in degrees (14 when the style gives none).
  bool optical_none;  ///< `font-optical-sizing: none`: an `opsz` axis stays where the face has it.
  GFNT_Tag var_tags[VARIATION_MAX]; ///< `font-variation-settings`: the axes it sets, and to what.
  double var_values[VARIATION_MAX];
  size_t var_count;
  bool visible;
  GFNT_ShapeFeature features[FEATURE_MAX]; ///< The OpenType features the span asks for, as the shaper takes them: kerning, ligatures, caps, numerals, settings.
  size_t feature_count;
  double size_adjust; ///< `font-size-adjust`: the x-height to size ratio the text keeps, or 0 for none.
  int transform;      ///< `text-transform`: 0 none, 1 uppercase, 2 lowercase, 3 capitalize.
  bool full_width;    ///< `text-transform: full-width`.
  bool rtl, bidi_override; ///< `direction: rtl`; `unicode-bidi: bidi-override` (or isolate-override): the order is the direction's, not the algorithm's.
  GFNT_ShapeCaps caps;         ///< `font-variant-caps`, which the shaper resolves (the face's features, CSS's fallbacks, or synthetic small capitals).
  GFNT_ShapePosition position; ///< `font-variant-position`, likewise (the face's `sups`/`subs`, or synthetic forms for the whole run).
  unsigned forbid_synthesis;   ///< `font-synthesis-small-caps: none` and `font-synthesis-position: none`, as GFNT_SYNTHESIS_NO_*.
  int emphasis;                ///< `text-emphasis-style`: 0 none, then EMPH_DOT to EMPH_SESAME, or EMPH_STRING.
  bool emphasis_open;          ///< `open` (a hollow shape); `filled` otherwise.
  uint32_t emphasis_text[8];   ///< For a string: its first grapheme cluster ("The UA may truncate ... strings consisting of more than one grapheme cluster").
  size_t emphasis_length;
  bool emphasis_under;         ///< `text-emphasis-position`: `under` (else `over`).
  bool emphasis_left;          ///< ...and `left` (else `right`).
  GVEC_Svg_Color emphasis_color; ///< `text-emphasis-color`; `currentcolor` is the waist's foreground, as `color` is.
  int combine;                 ///< `text-combine-upright`: 0 none, 1 all, or 2 to 4 for `digits` and its integer.
  /* `text-autospace`, `text-autospace-size` and `text-spacing-trim` (CSS Text 4) of the element: its own, handed to the paragraph layout as the values of its span, and as the values
   * of the boundary at the start of a span whose element contains that boundary (lower_text_shape.c). same_font() leaves them out: they change neither the shaping nor where a span ends. */
  unsigned autospace;          ///< `text-autospace` as AUTOSPACE_* bits: `normal` is ALPHA and NUMERIC, `no-autospace` is none, `auto` is AUTOSPACE_AUTO.
  int trim_kind;               ///< `text-spacing-trim`: TRIM_KEYWORDS (the three positions below), TRIM_AUTO or TRIM_ALL.
  int trim_start, trim_adjacent, trim_end; ///< For TRIM_KEYWORDS: the TRIM_START_*, TRIM_ADJACENT_* and TRIM_END_* of the three positions.
  double autospace_size;       ///< `text-autospace-size`: the gap `text-autospace` inserts, as a multiple of 1ic (0.125 initially).
} tstyle;

/** What a style asks the fonts for. */
static inline gvec_lw_font_ask font_ask_of(const tstyle * st) {
  gvec_lw_font_ask ask; /* (field by field: C++ tests read this header) */
  memset(&ask, 0, sizeof ask);
  ask.families = st->families;
  ask.named = st->family_named;
  ask.family_count = st->family_count;
  ask.weight = st->weight;
  ask.italic = st->italic;
  ask.oblique = st->oblique;
  ask.italic_not_oblique = st->italic_not_oblique;
  ask.width = st->width;
  ask.language = st->language;
  return ask;
}

/* The bits of `text-autospace`. Neither `insert` nor `replace` is `insert`, and `insert` alone or `replace` alone leaves the keywords of `normal`. */
#define AUTOSPACE_IDEOGRAPH_ALPHA 1u
#define AUTOSPACE_IDEOGRAPH_NUMERIC 2u
#define AUTOSPACE_PUNCTUATION 4u
#define AUTOSPACE_REPLACE 8u
#define AUTOSPACE_AUTO 16u

/* The shapes of `text-spacing-trim`: the style layer's computed value is `auto`, `trim-all`, or the three positions (start, adjacent, end). The initial value,
 * `normal`, is space-start trim-adjacent allow-end; `space-all` is space-start space-adjacent space-end and `trim-both` is trim-start trim-adjacent trim-end;
 * `trim-all` and `auto` have no positions. */
#define TRIM_KEYWORDS 0
#define TRIM_AUTO 1
#define TRIM_ALL 2
#define TRIM_START_SPACE 0
#define TRIM_START_TRIM 1
#define TRIM_START_SPACE_FIRST 2
#define TRIM_ADJACENT_SPACE 0
#define TRIM_ADJACENT_TRIM 1
#define TRIM_END_SPACE 0
#define TRIM_END_TRIM 1
#define TRIM_END_ALLOW 2

/* The shapes of `text-emphasis-style`, and a string. */
#define EMPH_DOT 1
#define EMPH_CIRCLE 2
#define EMPH_DOUBLE_CIRCLE 3
#define EMPH_TRIANGLE 4
#define EMPH_SESAME 5
#define EMPH_STRING 6

static inline bool same_features(const tstyle * a, const tstyle * b) {
  if (a->feature_count != b->feature_count) {
    return false;
  }
  for (size_t i = 0; i < a->feature_count; i++) {
    if (a->features[i].tag != b->features[i].tag || a->features[i].value != b->features[i].value) {
      return false;
    }
  }
  return true;
}

static inline bool same_variations(const tstyle * a, const tstyle * b) {
  if (a->var_count != b->var_count) {
    return false;
  }
  for (size_t i = 0; i < a->var_count; i++) {
    if (a->var_tags[i] != b->var_tags[i] || a->var_values[i] != b->var_values[i]) {
      return false;
    }
  }
  return true;
}

/* Whether two spans ask for one font: their characters are shaped together, so kerning and joining run across the boundary. */
static inline bool same_font(const tstyle * a, const tstyle * b) {
  if (a->size != b->size || a->weight != b->weight || a->width != b->width || a->italic != b->italic || a->italic_not_oblique != b->italic_not_oblique || a->orientation != b->orientation || a->language != b->language || a->oblique != b->oblique || a->optical_none != b->optical_none || !same_variations(a, b) || a->family_count != b->family_count || !same_features(a, b) || a->size_adjust != b->size_adjust || a->rtl != b->rtl || a->bidi_override != b->bidi_override || a->dominant != b->dominant || a->alignment != b->alignment ||
      a->shift_length != b->shift_length || a->shift_sub != b->shift_sub || a->shift_super != b->shift_super || a->shift_normal != b->shift_normal || a->line_root != b->line_root || a->caps != b->caps || a->position != b->position ||
      a->forbid_synthesis != b->forbid_synthesis || a->combine != b->combine) {
    return false;
  }
  for (size_t i = 0; i < a->family_count; i++) {
    if (a->family_named[i] != b->family_named[i] || strcmp(a->families[i], b->families[i]) != 0) {
      return false;
    }
  }
  return true;
}

/** tchar::written of a character that stands for nothing of its own in the content. */
#define GVEC_LW_NOT_WRITTEN UINT32_MAX

typedef struct tchar {
  uint32_t cp;
  uint32_t style;
  uint32_t source;    ///< Which character of the text's content, as it is written, it was made from: the same in the two readings of a wrapped text with a `::first-line`.
  uint32_t written;   ///< Where `text-transform` made `cp` of another character, that character, which a copy of the text has; ::GVEC_LW_NOT_WRITTEN for the second and later characters made of one; 0: `cp` itself.
  bool has_x, has_y, has_dy, has_rotate;
  bool collapsible;   ///< A space white space that collapses left, which a segment break in its run may remove.
  bool chunk_start;   ///< A textPath begins or ends before the character: a new chunk.
  bool newline;       ///< A line feed the white space keeps: a forced line break (CSS Text 3, 5.1), with no glyph and no room.
  bool tab;           ///< A tab the white space keeps: room up to the next tab stop (CSS Text 3, 4.1.2), and nothing drawn even where the face's space has an outline.
  bool line_start;    ///< The first character of a line after a forced break, in text that is not wrapped: a new chunk (gvec_lw_text_lines()).
  double css_x, css_y; ///< Where CSS puts the character, in the frame the text is laid out in (gvec_lw_text_lines()): what `x` and `y` move it from.
  double tab_advance, tab_trail; ///< Of a tab: how far it is to its stop on the whole line, which a chunk that begins inside the line cannot tell, and the spacing after it.
  uint32_t tpath;     ///< One more than the textPath the character is in, or 0.
  double x, y, dx, dy;
  double rotate; ///< Degrees, about the glyph's origin.
  bool has_anchor;    ///< The chunk this character begins is aligned by `anchor` (a wrapped line's `text-align`), not by the `text-anchor` of its style.
  double anchor;      ///< 0 the chunk starts at its place, 1 it ends there, as `text-anchor`: the physical edge.
} tchar;

/** A list of a span, applied to the characters of its content once the content is known (the tree's order, outer first, so that an inner list wins). */
typedef struct tlist {
  size_t start, end;   ///< The characters of the element's content (end is set when the content is known).
  const GVEC_Svg_Length * items;
  const double * numbers; ///< Kind 4: the angles.
  size_t count;
  int kind; ///< 0 x, 1 y, 2 dx, 3 dy, 4 rotate.
  const GVEC_Svg_Instance * inst;
} tlist;

/** A `textLength` of an element: the content from `start` to `end` is to take `length`. */
typedef struct tlength {
  size_t start, end;
  double length;
  bool glyphs; ///< `lengthAdjust` is `spacingAndGlyphs`: the glyphs are stretched too.
  const GVEC_Svg_Instance * inst;
  GSHGEOM_Map map; ///< The stretch, once laid out (spacingAndGlyphs), in the element's space: the layout frame's, turned back when vertical.
  double factor;   ///< The glyphs' stretch along the line.
  bool multi;      ///< The content spans several text chunks: its length is shared out over all of them (a first pass measures it).
  double natural;  ///< The natural width of the whole content, across its chunks.
  size_t total, seen; ///< The glyphs of the whole content, and how many the chunks so far have had.
} tlength;

/** A `text-decoration` of an element (or of an ancestor of the text): the lines are drawn across its content, with its own paint and font. */
typedef struct tdecor {
  const GVEC_Svg_Instance * inst;
  uint32_t style;
  size_t start, end;
  unsigned flags; ///< 1 underline, 2 overline, 4 line-through.
  bool has_color;       ///< `text-decoration-color` is a color (not `currentcolor`, which is the fill and stroke of the element that declares the decoration).
  GVEC_Svg_Color color;
  int line_style;       ///< `text-decoration-style`: 0 solid, 1 double, 2 dotted, 3 dashed, 4 wavy.
  int thickness_kind;   ///< `text-decoration-thickness`: 0 auto or from-font (the face's), 1 a length, 2 a percentage of the font size.
  double thickness;     ///< The length in user units, or the percentage.
  bool has_offset;      ///< `text-underline-offset` is a length or a percentage.
  bool offset_percent;
  double offset;
  int underline_position; ///< `text-underline-position` of the declaring element: 0 auto, 1 from-font, 2 under.
  int underline_side;     ///< Its `left` (1) or `right` (2), for vertical typographic modes; 0 for neither.
} tdecor;

/** A `textPath`: the path it follows, where the text starts on it, and the path measured (by the layout). */
#define TPATH_MAX 16
typedef struct ttpath {
  const GVEC_Svg_Element * path;
  const GVEC_Svg_Path_Segment * segments; ///< The `path` attribute's own data (SVG 2), which is preferred to `href`; else NULL.
  size_t segment_count;
  GSHGEOM_Map map;   ///< The referenced element's own `transform`, which the path is under.
  bool mapped;
  bool right;        ///< `side="right"`: the text is on the other side of the path, which it runs along backwards.
  double offset;
  bool percent;
  GSHGEOM_Measured * measured;
} ttpath;

/** An element of the text as the walk is in it: its own instance and style, and those it has on the first line where a `::first-line` has a style. */
typedef struct tspan {
  const GVEC_Svg_Instance * inst;
  const GVEC_Svg_Instance * line; ///< As it is on the first line; NULL where that is no other.
  uint32_t style;
  uint32_t line_style;
  bool boxless; ///< `display: contents`: no positions, decorations or other properties of a box of its own.
} tspan;

typedef struct tctx {
  gvec_lw_ctx * lw;
  const GVEC_Svg_Instance * text;    ///< The text element.
  bool first_line;                   ///< Its `::first-line` has a style.
  uint32_t line_root;                ///< ...that style.
  bool on_line;                      ///< The walk is on the first formatted line, and that matters to it.
  size_t line_end;                   ///< The characters before the first forced line break and it, where the walk met one while on that line; else SIZE_MAX.
  bool letter;                       ///< Its `::first-letter` has a style and its text has not been found yet.
  bool dutch;                        ///< The text element's language is Dutch, whose initial "ij" is one letter.
  const char * punctuation;          ///< The text of a node that ends in punctuation that a first letter in a later one makes first-letter text; NULL for none.
  size_t punctuation_length;
  size_t punctuation_start, punctuation_end; ///< Its characters.
  tspan punctuation_span;            ///< The element it is in.
  uint32_t source;                   ///< How many characters of the content have been read.
  tstyle * styles;
  size_t style_count, style_capacity;
  tchar * chars;
  size_t count, capacity;
  tlist * lists;
  size_t list_count, list_capacity;
  tlength * lengths;
  size_t length_count, length_capacity;
  tdecor * decors;
  size_t decor_count, decor_capacity;
  bool last_space;
  bool refused;
  ttpath tpaths[TPATH_MAX];
  size_t tpath_count;
  uint32_t current_tpath;
  bool pending_break;
  size_t open_break; ///< One more than the collapsible space a segment break made whose following character is not known yet; 0 for none.
  bool vertical_lr; ///< ...and the lines go to the right (`vertical-lr`), not to the left.
  bool vertical; ///< `writing-mode` of the text is vertical: the layout is made in a frame turned a quarter, and the glyphs are put back.
  /** A wrapped text (gvec_lw_text_flow() laid it out): its glyphs are placed already, and a text chunk is a line. `line_glyph_end[k]` is the number of glyphs there are
   * once line `k` is in. */
  bool wrapped;
  size_t * line_glyph_end;
  size_t wrapped_line_count;
  /** Text that is not wrapped and has a kept tab or line feed: `css_x`, `css_y`, `line_start` and `tab_advance` of its characters are set. */
  bool lined;
} tctx;

#define TEXT_DEPTH_MAX 64

typedef struct tglyph {
  const GFNT_Face * face;
  const GFNT_F2Dot14 * coords; ///< The place of the face in its design space this glyph is drawn at (normalised), or NULL for the face's default.
  size_t coord_count;
  uint32_t id;
  double x, y;
  double cell_x0, cell_x1, cell_y0, cell_y1; ///< The glyph's cell: its advance wide, the face's ascent above its baseline and descent below.
  uint32_t style;
  double frame[5];  ///< On a path: the point (x, y) and the tangent (x, y) the glyph is put at, and the distance of its middle along the line.
  bool hidden;      ///< On a path: the glyph's middle is off the path's end, and it is not drawn.
  double advance;   ///< The advance of the glyph alone, without the spacing after it.
  double trail;     ///< The spacing after the glyph's cluster (letter-spacing, word-spacing), which its cell holds and the text's box does not (CSS Text: no space at the end).
  bool sideways;    ///< Vertical text: a glyph of a script that lies on its side.
  size_t ch;        ///< The character the glyph is of (its cluster's first).
  bool hyphen;      ///< The hyphen of a line broken at a soft hyphen: it stands for that soft hyphen (U+00AD).
  double base;      ///< The baseline the glyph sits on.
  double rotate;    ///< Degrees about the origin of the glyph at the start of the glyph's cluster.
  size_t pivot;     ///< That glyph's index in the text's glyphs.
  uint32_t group;   ///< One more than the textLength entry that stretches the glyphs, or 0.
  double size;      ///< The em size the glyph is drawn at (a small capital is smaller).
  bool on_path;     ///< The glyph is put on a path: its position is in the element's space already, not in the frame vertical text is laid out in.
  double path_angle; ///< On a path: the degrees the path turns the glyph by, in addition to its own rotation.
  bool placed;      ///< On a path: `placed_box` holds the box of the glyph's cell where the path puts it (the cell itself is along the line, unplaced).
  double placed_box[4]; ///< min x, min y, max x, max y of the turned cell, in the element's space.
  int mark;          ///< An emphasis mark, not a character's glyph: 1 a glyph of a face, 2 a shape drawn here (no face has the mark); 0 for a character.
  int mark_shape;    ///< For 2: EMPH_DOT to EMPH_SESAME.
  bool mark_open;    ///< For 2: hollow.
  GVEC_Svg_Color mark_color; ///< The mark's paint: `text-emphasis-color`.
  bool combined;     ///< A glyph of a `text-combine-upright` composition: the composition is one upright character of the column.
  bool combine_first; ///< ...its first glyph, which stands for the composition (an emphasis mark, a decoration's character).
  double squeeze;    ///< The horizontal scale the composition's glyphs are drawn at to fit one em (font's combine_scale), or 0 for none.
} tglyph;

static inline bool same_coords(const tglyph * a, const tglyph * b) {
  return a->coord_count == b->coord_count && (a->coord_count == 0 || a->coords == b->coords || memcmp(a->coords, b->coords, a->coord_count * sizeof a->coords[0]) == 0);
}

/** A length of a text's style (a spacing, a line height) in user units: `normal` is 0; a percentage is of the font size when `percent_of_font`, else of the viewport's width. False when it is in a unit this does not read. */
GVEC_INTERNAL_API bool gvec_lw_text_spacing_of(const GVEC_Svg_Instance * inst, const GVEC_Svg_Style_Value * v, double font_size, bool percent_of_font, double * out);

/** Lay text that is not wrapped out as CSS does, one line for each forced break, when it has a tab or a line feed that the white space keeps (nothing is done when it
 * has none). It says where each character stands before `x`, `y`, `dx` and `dy` move it (the "CSS_positions" of SVG 2, 11.5), which characters begin a line, and how long
 * each tab is. A `textLength` whose content has a forced break is dropped, as 11.5 says. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_text_lines(tctx * t, const GVEC_Svg_Instance * inst);

/** What the layout of a wrapped text asks of the paragraph layout besides the text: the properties of the text element that bear on its lines, already in the layout's terms. */
typedef struct twrap {
  GLAYINLINE_ParagraphOptions options; ///< Only the line-breaking, alignment, justification, indent, hyphen and wrap-style fields are read.
  bool strut;                          ///< The text element's own style is a strut on every line (CSS Inline 3, 2.1).
  uint32_t strut_style;                ///< Which style that is: the text element's, or its `::first-line`'s for a paragraph of that line.
} twrap;

/** A paragraph of the layout made of characters of the text, kept until the glyphs have been read back out of its layout. */
typedef struct tpara {
  char * text;                  ///< The characters, in UTF-8.
  size_t length;
  size_t * char_at;             ///< For each byte of the text (and one past it), the index (in the lowering's characters) of the character it is in.
  GLAYINLINE_TextSpan * spans;
  size_t span_count;
  GLAYINLINE_Paragraph * paragraph; ///< NULL until made.
} tpara;

/** The code point of a shape of `text-emphasis-style` (`EMPH_DOT` to `EMPH_SESAME`), filled or open; 0 for any other. */
GVEC_INTERNAL_API uint32_t gvec_lw_text_emphasis_code_point(int shape, bool open);

/** Make the paragraph of the characters `from` to `to` (any number of spans). `*empty` is true (and nothing is made) when no character is in it (all are of size 0, or
 * no face has them: that is reported). With `wrap` NULL the paragraph is one line that nothing breaks; with it, the lines the properties of a wrapped text ask for. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_text_para_make(tctx * t, size_t from, size_t to, const twrap * wrap, tpara * out, bool * empty);

/** Free what ::gvec_lw_text_para_make made (a paragraph not made is harmless). */
GVEC_INTERNAL_API void gvec_lw_text_para_free(tpara * p);

/** The result of a paragraph's layout: ::GLAYINLINE_ERR_LIMIT, and the layout freed, where it was made to fit the layout's range (`clamped`); @p result otherwise. */
GVEC_INTERNAL_API GLAYINLINE_Result gvec_lw_text_layout_held(GLAYINLINE_Result result, GLAYINLINE_Layout * layout, GLAYINLINE_Error * error);

/** Map a failure of the paragraph layout to the lowering's result: memory, the limits, and any other as a refusal of the text that carries the shaper's own words. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_text_layout_failure(tctx * t, const GVEC_Svg_Element * e, const GLAYINLINE_Error * error);

/** Read the glyphs of one line of the paragraph's layout into `glyphs`, in the frame the text is laid out in: along the line from `start_x` (the line's own
 * `along0` is taken as its origin), the baseline (the central axis, in vertical text) at `start_y`; characters `from` to `to` are the ones the paragraph was made of.
 * A run that hangs off the line's end is left out. `*pen_x` and `*pen_y` are left at the end of the line. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_text_para_glyphs(tctx * t, const tpara * p, const GLAYINLINE_Line * line, size_t from, size_t to, double along0, double start_x, double start_y,
    double * pen_x, double * pen_y, tglyph * glyphs, size_t * glyph_count, size_t glyph_capacity);

/** Shape and place the characters `from` to `to` (any number of spans) on one line from the pen, appending glyphs in the order they are drawn: the paragraph layout
 * does it (`lower_text_shape.c`), at unbounded width, and the `dx` and `dy` of the characters move the pen. `*pen_x` and `*pen_y` are left at the end of the line. At most
 * `glyph_capacity` glyphs are held in all; more is refused (and `t->refused` set). */
GVEC_INTERNAL_API GVEC_Result gvec_lw_text_shape_run(tctx * t, const GVEC_Fonts * fonts, size_t from, size_t to, double * pen_x, double * pen_y, tglyph * glyphs, size_t * glyph_count,
    size_t glyph_capacity);

/** Lay the text of the element out in its wrapping area (SVG 2, 11.7): the paragraph layout breaks it into lines in the `inline-size` rectangle or flows it into the
 * `shape-inside` shape, the lines' glyphs are placed, each line is a chunk of the text, the other positions are dropped, and the characters the lines do not keep
 * (the spaces and line feeds at their ends, and any that did not fit) are removed. `*wrapped` is false (and nothing is changed) when the text has no `inline-size` and
 * no shape, or is on a path.
 *
 * `rest` is NULL, or, where the text's `::first-line` has a style, another reading of the text with every character in its ordinary style: `t` is then laid for the
 * first line alone, and the lines after it are laid from `rest`, whose characters replace the ones of `t` from there on. The two share their styles. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_text_flow(tctx * t, tctx * rest, const GVEC_Svg_Instance * inst, tglyph * glyphs, size_t glyph_capacity, bool * wrapped);

/** Whether the text may be wrapped: it has an `inline-size` or a `shape-inside`, and no path. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_text_wraps(tctx * t, const GVEC_Svg_Instance * inst, bool * out);

/** The shape the text flows into (`shape-inside` with what it subtracts, its padding and its margin), made by the paragraph layout from the polygons this resolves. */
typedef struct tarea tarea;

/** The area of the element's `shape-inside` (and what it subtracts); `*out` is NULL when the element has none. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_text_area_make(tctx * t, const GVEC_Svg_Instance * inst, tarea ** out);

/** The paragraph layout's shape of the area. */
GVEC_INTERNAL_API GLAYINLINE_Shape * gvec_lw_text_area_shape(const tarea * area);

/** Release the area (NULL is harmless). */
GVEC_INTERNAL_API void gvec_lw_text_area_free(tarea * area);

/** A line of a wrapped text, as the lowering made it, for a test that observes the layout (see ::gvec_lw_text_probe). The character indexes are those of the text's
 * characters after the ones no line keeps were removed, which is what a glyph's `ch` indexes. */
typedef struct gvec_lw_text_probe_line {
  size_t from, to;     ///< The characters on the line.
  size_t dropped;      ///< The characters after `to` that no line keeps (the spaces that hang at its end, a line feed).
  double left, width;  ///< The stretch of the layout's frame the line is in.
  double baseline;     ///< The line's baseline in the layout's frame.
  bool last;           ///< The last line of a paragraph.
} gvec_lw_text_probe_line;

/**
 * What a test may observe of a text's layout, and nothing else: the layout never reads what a probe returns, and a lowering with no probe set does exactly what
 * it does with one. It is for the tests (the gate that compares two layouts), not for the library's callers. Each function is optional. They run in the order
 * `lines` (only for a wrapped text), `glyphs`, `pieces`, once for each time a text is laid out; a text may be laid out more than once in one lowering (a filter on a
 * span asks for its box).
 */
typedef struct gvec_lw_text_probe {
  void * user;
  void (*lines)(void * user, const GVEC_Svg_Element * text, const tctx * t, const gvec_lw_text_probe_line * lines, size_t count);
  /** The glyphs, in the element's space, before the runs are made of them. */
  void (*glyphs)(void * user, const GVEC_Svg_Element * text, const tctx * t, const tglyph * glyphs, size_t count);
  /** The runs and decoration lines the text is made of, in the order they are drawn. */
  void (*pieces)(void * user, const GVEC_Svg_Element * text, const gvec_lw_text * out);
} gvec_lw_text_probe;

#ifdef __cplusplus
extern "C" {
#endif

/** Set the probe of every text layout from now on (NULL for none). It is one pointer, not synchronised: a test sets it while no lowering is running. */
GVEC_INTERNAL_API void gvec_lw_text_probe_set(const gvec_lw_text_probe * probe);

/** The probe set, or NULL. */
GVEC_INTERNAL_API const gvec_lw_text_probe * gvec_lw_text_probe_get(void);

#ifdef __cplusplus
}
#endif

#endif
