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
 * @file svg_fonthooks.c
 *
 * The font-relative units of a style (`ex`, `ch`, `cap`, `ic`, a `normal` line height), answered from the fonts of a lowering.  They are of the
 * style side: they read a computed `font-family` through the markup library's CSS values, which the lowering objects do not reference.
 */

#include <ghoti.io/vector/macros.h>

#include <string.h>

#include <ghoti.io/font/cmap.h>
#include <ghoti.io/font/metrics.h>
#include <ghoti.io/markup/css/css_value.h>

#include "svg_style.h"
#include "svg_used.h"
#include "../lower/lower_internal.h"

//-----------------------------------------------------------------------------
// The font-relative units of a style
//-----------------------------------------------------------------------------

/* The names of a serialised `font-family`, split in place: commas separate, and a name may be in quotes. */
static size_t split_families(char * text, const char ** names, bool * named, size_t capacity) {
  size_t n = 0;
  char * at = text;
  while (*at && n < capacity) {
    while (*at == ' ' || *at == ',') {
      at++;
    }
    if (!*at) {
      break;
    }
    char quote = *at == '"' || *at == '\'' ? *at : 0;
    if (quote) {
      at++;
    }
    char * start = at;
    while (*at && (quote ? *at != quote : *at != ',')) {
      at++;
    }
    char * end = at;
    if (!quote) {
      while (end > start && end[-1] == ' ') {
        end--;
      }
    }
    const bool more = *at != 0;
    *end = 0;
    if (end > start) {
      named[n] = quote || !gvec_lw_family_generic(start);
      names[n++] = start;
    }
    if (more) {
      at++;
    }
  }
  return n;
}

/* The slant a face is matched by: the same as the text lowering's, so that a metric is read of the face the text is set in. */
static int slant_of(GMARK_CSS_Font_Style style) {
  return style == GMARK_CSS_FONT_STYLE_ITALIC ? 1 : style == GMARK_CSS_FONT_STYLE_OBLIQUE ? 2 : 0;
}

/* Whether the glyph whose advance is asked for is set upright in a vertical line, so that the advance is the vertical one (CSS Writing Modes 4). */
static bool set_upright(const GMARK_CSS_Font_Query * q, GMARK_CSS_Font_Metric metric) {
  if (q->writing_mode != GMARK_CSS_WRITING_MODE_VERTICAL_RL && q->writing_mode != GMARK_CSS_WRITING_MODE_VERTICAL_LR) {
    return false;
  }
  return q->text_orientation == GMARK_CSS_TEXT_ORIENTATION_UPRIGHT || (metric == GMARK_CSS_METRIC_IC && q->text_orientation == GMARK_CSS_TEXT_ORIENTATION_MIXED);
}

/* The face the query asks about, for the character `cp`: the one text of the style is set in, whether the document, the page or the caller's fonts have it.
 * NULL when none does. `*page` is as gvec_lw_font_face() has it. */
static const GFNT_Face * query_face(gvec_lw_ctx * ctx, const GMARK_CSS_Font_Query * q, uint32_t cp, GVEC_Page_Font * page) {
  const char * names[16];
  bool named[16];
  size_t count = 0;
  char * buffer = NULL;
  if (q->family) {
    size_t length = 0;
    if (gmark_css_serialize_value_buffer(q->family, NULL, &buffer, &length) != GMARK_CSS_OK) {
      return NULL;
    }
    count = split_families(buffer, names, named, 16);
  }
  const GFNT_Face * face = NULL;
  bool found = false;
  const gvec_lw_font_ask ask = {.families = names, .named = named, .family_count = count, .weight = q->weight, .italic = slant_of(q->style),
      .oblique = q->has_oblique_angle ? q->oblique_degrees : 14, .width = q->width_percent};
  GVEC_Result r = count ? gvec_lw_font_face(ctx, &ask, cp, &face, &found, NULL, page) : GVEC_OK;
  if (buffer) {
    gmark_css_serialize_buffer_free(NULL, buffer);
  }
  return r == GVEC_OK && found ? face : NULL;
}

/* The advance of the glyph of `cp` in `face` as a fraction of the em; false when the face has none. */
static bool advance_em(const GFNT_Face * face, const GFNT_Variation * at, uint32_t cp, double * em) {
  uint16_t upem = 0;
  uint32_t glyph = 0;
  int32_t advance = 0;
  if (gfnt_face_units_per_em(face, &upem, NULL) != GFNT_OK || upem == 0 || gfnt_face_glyph_for_codepoint(face, cp, &glyph, NULL) != GFNT_OK ||
      glyph == 0 || gfnt_face_glyph_advance(face, glyph, at, &advance, NULL) != GFNT_OK) {
    return false;
  }
  *em = (double) advance / (double) upem;
  return true;
}

/* `size-adjust` of the rule the face is of, which scales its metrics and the units made of them, and not the font size (CSS Fonts 5). */
static double adjusted(const GFNT_Face * face) {
  return gfnt_face_size_adjust(face) / 65536.0;
}

/* The metrics a font gives (CSS Values 4, 6.1.1). False where the fonts cannot say, and the style engine then assumes what that section says to.
 * An upright glyph's advance is not read (the font library gives horizontal advances only), so the em it assumes there is used. */
static bool fonts_metric(void * user, const GMARK_CSS_Font_Query * q, GMARK_CSS_Font_Metric metric, double * px) {
  gvec_lw_ctx * ctx = user;
  GVEC_Page_Font page;
  uint32_t cp = 0;
  switch (metric) {
  case GMARK_CSS_METRIC_EX:
  case GMARK_CSS_METRIC_ASCENT:
    cp = 'x';
    break;
  case GMARK_CSS_METRIC_CH:
    cp = '0';
    break;
  case GMARK_CSS_METRIC_CAP:
    cp = 'H';
    break;
  case GMARK_CSS_METRIC_IC:
    cp = 0x6C34;
    break;
  }
  const bool advance = metric == GMARK_CSS_METRIC_CH || metric == GMARK_CSS_METRIC_IC;
  if (!cp || (advance && set_upright(q, metric))) {
    return false;
  }
  const GFNT_Face * face = query_face(ctx, q, cp, &page);
  if (!face) {
    return false;
  }
  double em = 0;
  uint16_t upem = 0;
  if (advance) {
    if (!advance_em(face, page.variation, cp, &em)) {
      return false;
    }
  }
  else if (gfnt_face_units_per_em(face, &upem, NULL) != GFNT_OK || !upem) {
    return false;
  }
  else if (metric == GMARK_CSS_METRIC_ASCENT) {
    GFNT_LineMetrics line;
    if (gfnt_face_line_metrics(face, GFNT_LINE_METRICS_FONT, page.variation, &line, NULL) != GFNT_OK || line.ascent < 0) {
      return false;
    }
    em = (double) line.ascent / (double) upem;
  }
  else {
    const GFNT_Os2 * os2 = NULL;
    if (gfnt_face_os2(face, &os2, NULL) != GFNT_OK || !os2) {
      return false;
    }
    const int16_t v = metric == GMARK_CSS_METRIC_EX ? os2->x_height : os2->cap_height;
    if (v <= 0) {
      return false;
    }
    em = (double) v / (double) upem;
  }
  *px = q->size_px * em * adjusted(face);
  return true;
}

/* The used line height of `normal`: the face's ascent, descent and line gap (CSS Inline 3). */
static bool fonts_line_height(void * user, const GMARK_CSS_Font_Query * q, double * px) {
  gvec_lw_ctx * ctx = user;
  GVEC_Page_Font page;
  const GFNT_Face * face = query_face(ctx, q, 'x', &page);
  uint16_t upem = 0;
  GFNT_LineMetrics line;
  if (!face || gfnt_face_units_per_em(face, &upem, NULL) != GFNT_OK || !upem || gfnt_face_line_metrics(face, GFNT_LINE_METRICS_FONT, page.variation, &line, NULL) != GFNT_OK) {
    return false;
  }
  *px = q->size_px * adjusted(face) * (double) (line.ascent - line.descent + line.line_gap) / (double) upem;
  return true;
}

/* The computed value of `property` as lower-case keyword text equal to `word`. */
static bool value_is(const GMARK_CSS_Value * v, const char * word) {
  return v && v->kind == GMARK_CSS_VAL_KEYWORD && v->text.length == strlen(word) && memcmp(v->text.data, word, v->text.length) == 0;
}

/* The font query of an instance's computed style, as the style engine would put it (the `font-size-adjust` of it is not passed). */
static GVEC_Result query_of(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * at, GMARK_CSS_Font_Query * q) {
  GVEC_Svg_Style_Value v;
  const GMARK_CSS_Value * raw = NULL;
  memset(q, 0, sizeof *q);
  GVEC_Result r = gvec_svg_get(ctx->style, at, GVEC_SVG_PROP_FONT_SIZE, &v);
  if (r != GVEC_OK) {
    return r;
  }
  q->size_px = v.number;
  q->weight = 400;
  q->width_percent = 100;
  r = gvec_svg_computed(ctx->style, at, GVEC_SVG_PROP_FONT_FAMILY, NULL, &q->family);
  if (r != GVEC_OK) {
    return r;
  }
  if (gvec_svg_get(ctx->style, at, GVEC_SVG_PROP_FONT_WEIGHT, &v) == GVEC_OK) {
    if (v.kind == GVEC_SVG_STYLE_NUMBER) {
      q->weight = v.number;
    } else if (gvec_lw_keyword_is(&v, "bold")) {
      q->weight = 700;
    }
  }
  if (gvec_svg_computed(ctx->style, at, GVEC_SVG_PROP_FONT_STYLE, NULL, &raw) == GVEC_OK) {
    q->style = value_is(raw, "italic") ? GMARK_CSS_FONT_STYLE_ITALIC : GMARK_CSS_FONT_STYLE_NORMAL;
  }
  if (gvec_svg_computed(ctx->style, at, GVEC_SVG_PROP_WRITING_MODE, NULL, &raw) == GVEC_OK) {
    q->writing_mode = value_is(raw, "vertical-rl") ? GMARK_CSS_WRITING_MODE_VERTICAL_RL
        : value_is(raw, "vertical-lr")             ? GMARK_CSS_WRITING_MODE_VERTICAL_LR
                                                   : GMARK_CSS_WRITING_MODE_HORIZONTAL_TB;
  }
  if (gvec_svg_computed(ctx->style, at, GVEC_SVG_PROP_TEXT_ORIENTATION, NULL, &raw) == GVEC_OK) {
    q->text_orientation = value_is(raw, "upright") ? GMARK_CSS_TEXT_ORIENTATION_UPRIGHT
        : value_is(raw, "sideways")                ? GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS
                                                   : GMARK_CSS_TEXT_ORIENTATION_MIXED;
  }
  return GVEC_OK;
}

GVEC_Result gvec_fonts_relative_unit(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * at, GVEC_Svg_Unit unit, double * px) {
  const bool root = unit == GVEC_SVG_UNIT_REX || unit == GVEC_SVG_UNIT_RCAP || unit == GVEC_SVG_UNIT_RCH || unit == GVEC_SVG_UNIT_RIC ||
      unit == GVEC_SVG_UNIT_RLH;
  if (root) {
    at = gvec_svg_instance_root(ctx->style);
  }
  GMARK_CSS_Font_Query q;
  GVEC_Result r = query_of(ctx, at, &q);
  if (r != GVEC_OK) {
    return r;
  }
  if (unit == GVEC_SVG_UNIT_LH || unit == GVEC_SVG_UNIT_RLH) {
    GVEC_Svg_Style_Value v;
    r = gvec_svg_get(ctx->style, at, GVEC_SVG_PROP_LINE_HEIGHT, &v);
    if (r != GVEC_OK) {
      return r;
    }
    if (v.kind == GVEC_SVG_STYLE_NUMBER) {
      *px = v.number * q.size_px;
    } else if (v.kind == GVEC_SVG_STYLE_LENGTH) {
      *px = v.number;
    } else if (!fonts_line_height(ctx, &q, px)) {
      *px = 1.2 * q.size_px;
    }
    return GVEC_OK;
  }
  const GMARK_CSS_Font_Metric metric = unit == GVEC_SVG_UNIT_EX || unit == GVEC_SVG_UNIT_REX ? GMARK_CSS_METRIC_EX
      : unit == GVEC_SVG_UNIT_CH || unit == GVEC_SVG_UNIT_RCH                                 ? GMARK_CSS_METRIC_CH
      : unit == GVEC_SVG_UNIT_IC || unit == GVEC_SVG_UNIT_RIC                                 ? GMARK_CSS_METRIC_IC
                                                                                              : GMARK_CSS_METRIC_CAP;
  if (fonts_metric(ctx, &q, metric, px)) {
    return GVEC_OK;
  }
  if (metric == GMARK_CSS_METRIC_CAP && fonts_metric(ctx, &q, GMARK_CSS_METRIC_ASCENT, px)) {
    return GVEC_OK;
  }
  /* CSS Values 4, 6.1.1: what to assume where the font cannot say. */
  *px = q.size_px * (metric == GMARK_CSS_METRIC_IC || set_upright(&q, metric) ? 1.0 : metric == GMARK_CSS_METRIC_CAP ? 0.8 : 0.5);
  return GVEC_OK;
}

void gvec_fonts_style_hooks(gvec_lw_ctx * ctx, gvec_svg_font_hooks * hooks) {
  hooks->user = ctx;
  hooks->metric = fonts_metric;
  hooks->line_height = fonts_line_height;
  hooks->reuse = NULL;
}
