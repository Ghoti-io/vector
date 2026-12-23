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
 * @file lower_text_flow.c
 *
 * Wrapped text (SVG 2, 11.4.1 and 11.7): a `text` with an `inline-size` is laid out in a rectangle that size wide (tall, in vertical text) and as tall as it needs, and
 * one with a `shape-inside` flows into that shape. This library has no line breaker of its own: the paragraph layout (`layout-inline`) breaks the lines (UAX 14 as CSS Text 3
 * tailors it: `line-break`, `word-break`, `overflow-wrap`, `hyphens`, `text-wrap-mode`, `text-wrap-style`), aligns and justifies them, gives each line box the height of what
 * is on it, and in a shape cuts the shape across each line box and fills its stretches. What this file does is SVG's: it reads the properties and hands them over in the
 * layout's terms, puts the area where the first character's `x` and `y` say (the first baseline is `y`), reads each line's glyphs back as one text chunk, and applies
 * `text-anchor` (the paragraph layout knows `text-align`, which wins when it says more than `start`).
 *
 * Text that is not wrapped and has a tab or a line feed that `white-space` keeps ("Multi-line text via 'white-space'", SVG 2, 11.6.1) is laid out here too, for where its
 * lines and its tabs are; its glyphs are made chunk by chunk by `lower_text.c`, for `x`, `y`, `dx`, `dy` and `rotate` do apply to it (gvec_lw_text_lines()).
 *
 * What is dropped from the lines, as CSS Text 3 drops it: the spaces at a line's end (they hang), and a line feed that the white space keeps as a break; and, in a shape,
 * the text that does not fit (it is not drawn). What the spec says of wrapped text is applied: the `dx`, `dy`, `rotate`, `textLength` and the other absolute positions are ignored.
 */

#include <ghoti.io/vector/macros.h>

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "../svg_grammar.h"
#include "lower_internal.h"
#include "lower_text_types.h"

/** What the properties of the text element say about its lines, apart from what the paragraph layout is given. */
typedef struct wrap_props {
  double size;           ///< `inline-size`.
  double indent;         ///< `text-indent`: how far the first line (or the lines it names) begins from the edge its direction starts at; negative pulls it out.
  bool indent_hanging;   ///< `hanging`: every line but the first (and the ones `each-line` names) is indented instead.
  bool indent_each_line; ///< `each-line`: a line that follows a forced break counts as a first line.
  int align;             ///< `text-align`: 0 `start` (the `text-anchor` says), 1 `end`, 2 `center`, 3 `left`, 4 `right`, 5 `justify`.
  int align_last;        ///< `text-align-last`: the same, and -1 for `auto` (the last line is as `text-align` says, `justify` being `start`).
} wrap_props;

/* A length of the text element, read as its `inline-size` is: a percentage is of the viewport's width, or of its height in vertical text. */
static bool inline_size_of(tctx * t, const GVEC_Svg_Instance * inst, const GVEC_Svg_Style_Value * v, double * out) {
  *out = 0;
  if (v->kind == GVEC_SVG_STYLE_LENGTH || v->kind == GVEC_SVG_STYLE_NUMBER) {
    *out = v->number;
    return true;
  }
  if (v->kind != GVEC_SVG_STYLE_KEYWORD || !v->keyword) {
    return false;
  }
  const size_t length = strlen(v->keyword);
  if (length > 0 && v->keyword[length - 1] == '%') {
    size_t at = 0;
    double number;
    if (!gvec_svg_scan_number(v->keyword, length, &at, &number, NULL) || at + 1 != length) {
      return false;
    }
    double vw, vh;
    gvec_svg_instance_viewport(inst, &vw, &vh);
    *out = number * (t->vertical ? vh : vw) / 100.0;
    return true;
  }
  return gvec_lw_text_spacing_of(inst, v, 0, false, out);
}

static GVEC_Result keyword_of(tctx * t, const GVEC_Svg_Instance * inst, GVEC_Svg_Property property, GVEC_Svg_Style_Value * v, bool * ok) {
  GVEC_Result r = gvec_lw_read_property(t->lw, inst, property, GVEC_LOWER_STYLE, v, ok);
  if (r != GVEC_OK || !*ok) {
    t->refused = true;
  }
  return r;
}

/* The `inline-size` of the text element. `*on` is false when it has none (or one of nothing). */
static GVEC_Result read_size(tctx * t, const GVEC_Svg_Instance * inst, wrap_props * p, bool * on) {
  GVEC_Svg_Style_Value v;
  bool ok;
  *on = false;
  memset(p, 0, sizeof *p);
  GVEC_Result r = keyword_of(t, inst, GVEC_SVG_PROP_INLINE_SIZE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    return r;
  }
  if (gvec_lw_keyword_is(&v, "auto")) {
    return GVEC_OK;
  }
  double size;
  if (!inline_size_of(t, inst, &v, &size) || !(size > 0) || size - size != 0) {
    return GVEC_OK; /* zero turns the area off (SVG 2, 11.4.1), and a value that is not a length is not one */
  }
  p->size = size;
  *on = true;
  return GVEC_OK;
}

/* `text-align` and `text-align-last` as codes (see wrap_props); `justify-all` is `justify`, `match-parent` is `start`. */
static int align_of(const char * text) {
  if (!text) {
    return 0;
  }
  return strcmp(text, "end") == 0 ? 1 : strcmp(text, "center") == 0 ? 2 : strcmp(text, "left") == 0 ? 3 : strcmp(text, "right") == 0 ? 4
      : (strcmp(text, "justify") == 0 || strcmp(text, "justify-all") == 0) ? 5 : 0;
}

/* One term of a `text-indent`: a number of `px` or `%` (of the `inline-size`), or 0. */
static bool indent_term(const char * s, size_t n, double size, double * out) {
  size_t at = 0;
  double number;
  if (!gvec_svg_scan_number(s, n, &at, &number, NULL)) {
    return false;
  }
  if (at == n) {
    *out = number; /* a bare 0 */
    return number == 0;
  }
  if (at + 2 == n && s[at] == 'p' && s[at + 1] == 'x') {
    *out = number;
    return true;
  }
  if (at + 1 == n && s[at] == '%') {
    *out = number * size / 100.0;
    return true;
  }
  return false;
}

/* `text-indent`: a length or a percentage (or `calc()` of those), then `hanging` and `each-line` in either order. A percentage is of the `inline-size`, so
 * that a text with no `inline-size` and a percentage has none to be of: no indent. */
static void read_indent(const char * text, wrap_props * p) {
  p->indent = 0;
  p->indent_hanging = p->indent_each_line = false;
  if (!text) {
    return;
  }
  const size_t n = strlen(text);
  size_t i = 0;
  bool have = false;
  while (i < n) {
    while (i < n && text[i] == ' ') {
      i++;
    }
    size_t start = i;
    int depth = 0;
    while (i < n && (text[i] != ' ' || depth > 0)) {
      depth += text[i] == '(';
      depth -= text[i] == ')';
      i++;
    }
    const size_t len = i - start;
    if (len == 0) {
      continue;
    }
    if (len == 7 && memcmp(text + start, "hanging", 7) == 0) {
      p->indent_hanging = true;
    }
    else if (len == 9 && memcmp(text + start, "each-line", 9) == 0) {
      p->indent_each_line = true;
    }
    else if (!have) {
      double value = 0;
      if (len > 6 && memcmp(text + start, "calc(", 5) == 0 && text[start + len - 1] == ')') {
        /* calc(<term> + <term>) or calc(<term> - <term>) */
        const char * inner = text + start + 5;
        const size_t m = len - 6;
        size_t plus = 0;
        char op = 0;
        for (size_t k = 1; k + 2 < m; k++) {
          if (inner[k - 1] == ' ' && inner[k + 1] == ' ' && (inner[k] == '+' || inner[k] == '-')) {
            plus = k;
            op = inner[k];
            break;
          }
        }
        double a, b;
        if (op && indent_term(inner, plus - 1, p->size, &a) && indent_term(inner + plus + 2, m - plus - 2, p->size, &b)) {
          value = op == '+' ? a + b : a - b;
          have = true;
        }
        else if (!op && indent_term(inner, m, p->size, &value)) {
          have = true;
        }
      }
      else if (indent_term(text + start, len, p->size, &value)) {
        have = true;
      }
      p->indent = have ? value : 0;
    }
  }
}


/* The other properties of the text element that bear on its lines, in the terms the paragraph layout takes them. */
static GVEC_Result read_flow(tctx * t, const GVEC_Svg_Instance * inst, wrap_props * p, twrap * w) {
  GVEC_Svg_Style_Value v;
  bool ok;
  memset(w, 0, sizeof *w);
  GLAYINLINE_ParagraphOptions * o = &w->options;
  GVEC_Result r = keyword_of(t, inst, GVEC_SVG_PROP_TEXT_WRAP_MODE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    return r;
  }
  /* The characters are as the white-space processing left them: a kept line feed is a forced break, the rest is preserved, and `nowrap` takes only that break. */
  o->white_space_collapse = GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE;
  o->no_wrap = gvec_lw_keyword_is(&v, "nowrap");
  r = keyword_of(t, inst, GVEC_SVG_PROP_TEXT_WRAP_STYLE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    return r;
  }
  /* `pretty` and `stable` are `auto`: the specification leaves the choice to the user agent, and the paragraph layout's `pretty` is its own policy, not the browsers'. */
  o->text_wrap_style = gvec_lw_keyword_is(&v, "balance") ? GLAYINLINE_TEXT_WRAP_BALANCE : GLAYINLINE_TEXT_WRAP_AUTO;
  r = keyword_of(t, inst, GVEC_SVG_PROP_OVERFLOW_WRAP, &v, &ok);
  if (r != GVEC_OK || !ok) {
    return r;
  }
  o->overflow_wrap = gvec_lw_keyword_is(&v, "anywhere") ? GLAYINLINE_OVERFLOW_WRAP_ANYWHERE
      : gvec_lw_keyword_is(&v, "break-word")            ? GLAYINLINE_OVERFLOW_WRAP_BREAK_WORD
                                                        : GLAYINLINE_OVERFLOW_WRAP_NORMAL;
  r = keyword_of(t, inst, GVEC_SVG_PROP_WORD_BREAK, &v, &ok);
  if (r != GVEC_OK || !ok) {
    return r;
  }
  o->word_break = gvec_lw_keyword_is(&v, "break-all") ? GLAYINLINE_WORD_BREAK_BREAK_ALL
      : gvec_lw_keyword_is(&v, "keep-all")            ? GLAYINLINE_WORD_BREAK_KEEP_ALL
      : gvec_lw_keyword_is(&v, "break-word")          ? GLAYINLINE_WORD_BREAK_BREAK_WORD
                                                      : GLAYINLINE_WORD_BREAK_NORMAL;
  r = keyword_of(t, inst, GVEC_SVG_PROP_LINE_BREAK, &v, &ok);
  if (r != GVEC_OK || !ok) {
    return r;
  }
  o->line_break = gvec_lw_keyword_is(&v, "loose") ? GLAYINLINE_LINE_BREAK_LOOSE
      : gvec_lw_keyword_is(&v, "anywhere")        ? GLAYINLINE_LINE_BREAK_ANYWHERE
      : gvec_lw_keyword_is(&v, "strict")          ? GLAYINLINE_LINE_BREAK_STRICT
                                                  : GLAYINLINE_LINE_BREAK_NORMAL;
  r = keyword_of(t, inst, GVEC_SVG_PROP_HYPHENS, &v, &ok);
  if (r != GVEC_OK || !ok) {
    return r;
  }
  /* `auto` is a dictionary's decision, and no dictionary is given: it breaks at the soft hyphens, as `manual` does. */
  o->hyphens = gvec_lw_keyword_is(&v, "none") ? GLAYINLINE_HYPHENS_NONE : GLAYINLINE_HYPHENS_MANUAL;
  GVEC_Svg_Style_Specified sp;
  r = gvec_svg_get_specified(t->lw->style, inst, GVEC_SVG_PROP_TEXT_INDENT, &sp);
  if (r != GVEC_OK) {
    return r;
  }
  read_indent(sp.computed, p);
  o->text_indent = p->indent;
  o->hanging_indent = p->indent_hanging;
  o->indent_each_line = p->indent_each_line;
  r = gvec_svg_get_specified(t->lw->style, inst, GVEC_SVG_PROP_TEXT_ALIGN, &sp);
  if (r != GVEC_OK) {
    return r;
  }
  p->align = align_of(sp.computed);
  static const GLAYINLINE_Align aligns[] = {GLAYINLINE_ALIGN_START, GLAYINLINE_ALIGN_END, GLAYINLINE_ALIGN_CENTER, GLAYINLINE_ALIGN_LEFT, GLAYINLINE_ALIGN_RIGHT, GLAYINLINE_ALIGN_JUSTIFY};
  static const GLAYINLINE_AlignLast lasts[] = {GLAYINLINE_ALIGN_LAST_START, GLAYINLINE_ALIGN_LAST_END, GLAYINLINE_ALIGN_LAST_CENTER, GLAYINLINE_ALIGN_LAST_LEFT, GLAYINLINE_ALIGN_LAST_RIGHT,
      GLAYINLINE_ALIGN_LAST_JUSTIFY};
  o->align = aligns[p->align];
  r = gvec_svg_get_specified(t->lw->style, inst, GVEC_SVG_PROP_TEXT_ALIGN_LAST, &sp);
  if (r != GVEC_OK) {
    return r;
  }
  p->align_last = sp.computed && strcmp(sp.computed, "auto") == 0 ? -1 : align_of(sp.computed);
  o->align_last = p->align_last < 0 ? GLAYINLINE_ALIGN_LAST_AUTO : lasts[p->align_last];
  r = gvec_svg_get_specified(t->lw->style, inst, GVEC_SVG_PROP_TEXT_JUSTIFY, &sp);
  if (r != GVEC_OK) {
    return r;
  }
  o->justify = !sp.computed ? GLAYINLINE_JUSTIFY_AUTO
      : strcmp(sp.computed, "none") == 0 ? GLAYINLINE_JUSTIFY_NONE
      : strcmp(sp.computed, "inter-word") == 0 ? GLAYINLINE_JUSTIFY_INTER_WORD
      : strcmp(sp.computed, "inter-character") == 0 || strcmp(sp.computed, "distribute") == 0 ? GLAYINLINE_JUSTIFY_INTER_CHARACTER
                                                                                               : GLAYINLINE_JUSTIFY_AUTO;
  w->strut = true;
  return GVEC_OK;
}

GVEC_Result gvec_lw_text_wraps(tctx * t, const GVEC_Svg_Instance * inst, bool * out) {
  *out = false;
  if (t->tpath_count > 0 || t->count == 0) {
    return GVEC_OK; /* text on a path is not wrapped: a path is its own line */
  }
  wrap_props props;
  GVEC_Result r = read_size(t, inst, &props, out);
  if (r != GVEC_OK || t->refused || *out) {
    return r;
  }
  GVEC_Svg_Style_Value v;
  bool ok;
  r = keyword_of(t, inst, GVEC_SVG_PROP_SHAPE_INSIDE, &v, &ok);
  for (size_t i = 0; r == GVEC_OK && ok && i < v.reference_count; i++) {
    const char * text = v.references[i].text;
    *out = *out || (text && strcmp(text, "auto") != 0 && strcmp(text, "none") != 0);
  }
  return r;
}

/** Where the lines of a wrapped text may lie: the shape, or a rectangle that begins at 0 and has no end down the page. */
typedef struct tbox {
  GLAYINLINE_Shape * shape;
  double width;  ///< Without a shape.
  double below;  ///< Receives the position below the first line box.
} tbox;

static GLAYINLINE_Result box_segments(void * ctx, double top, double height, GLAYINLINE_Segment * segments, size_t capacity, size_t * count, double * next_top) {
  const tbox * b = ctx;
  if (b->shape) {
    return glayinline_shape_boxes(b->shape, top, height, segments, capacity, count, next_top); /* a box of no height is answered as the shape answers it: the layout's first question about a line is about its position alone */
  }
  segments[0].start = 0;
  segments[0].width = b->width;
  *count = 1;
  return GLAYINLINE_OK;
}

/* The end of the first line box is the end of the flow. */
static GLAYINLINE_Result stop_below_first(void * ctx, const GLAYINLINE_FlowEvent * event, GLAYINLINE_FlowAnswer * answer) {
  if (event->kind == GLAYINLINE_FLOW_EVENT_LINE_END) {
    ((tbox *) ctx)->below = event->top;
    answer->stop = true;
  }
  return GLAYINLINE_OK;
}

/** One of the paragraphs a wrapped text is laid in: its only one, or that of its first line or of the lines after it. */
typedef struct tpart {
  tpara para;
  GLAYINLINE_Layout layout;
  bool empty; ///< No character is in it: there is no layout.
} tpart;

static void parts_free(tpart parts[2]) {
  for (size_t k = 0; k < 2; k++) {
    glayinline_layout_free(&parts[k].layout);
    gvec_lw_text_para_free(&parts[k].para);
  }
}

/* Lay the text out: `parts[0]` of the characters of `t`, all its lines, or with `rest` its first line, and `parts[1]` of those of `rest` the lines after it (CSS
 * Pseudo-Elements 4, "::first-line": the line is the one the text breaks at in that style, and what follows is in its own). The characters of `rest` after the
 * first line, with their decorations, take the place of the ones `t` has there. */
static GVEC_Result lay_parts(tctx * t, tctx * rest, const GVEC_Svg_Element * e, tbox * box, const twrap * wrap, tpart parts[2], GLAYINLINE_Error * error, GLAYINLINE_Result * laid) {
  GLAYINLINE_FlowOptions flow;
  memset(&flow, 0, sizeof flow);
  flow.boxes = box_segments;
  flow.ctx = box;
  *laid = GLAYINLINE_OK;
  twrap first = *wrap;
  first.strut_style = rest ? t->line_root : 0;
  GVEC_Result r = gvec_lw_text_para_make(t, 0, t->count, &first, &parts[0].para, &parts[0].empty);
  if (r != GVEC_OK || t->refused || parts[0].empty) {
    return r;
  }
  if (box->shape) {
    *laid = glayinline_shape_extent(box->shape, &flow.top, &flow.block_limit);
    flow.policy = GLAYINLINE_FLOW_STOP; /* the text that does not fit in the shape is not drawn */
    if (*laid != GLAYINLINE_OK) {
      return GVEC_OK;
    }
  }
  tpart * const a = &parts[0];
  if (!rest) {
    *laid = box->shape ? glayinline_paragraph_layout_boxes(a->para.paragraph, &flow, &a->layout, error)
                       : glayinline_paragraph_layout(a->para.paragraph, box->width, &a->layout, error);
    *laid = gvec_lw_text_layout_held(*laid, &a->layout, error);
    return GVEC_OK;
  }
  tpart * const b = &parts[1];
  rest->vertical = t->vertical;
  rest->vertical_lr = t->vertical_lr;
  b->empty = true;
  if (rest->count) {
    r = gvec_lw_text_para_make(rest, 0, rest->count, wrap, &b->para, &b->empty);
    if (r != GVEC_OK || rest->refused) {
      t->refused = t->refused || rest->refused;
      return r;
    }
  }
  /* Where the text is the same in both the paragraph layout chooses the stop (`text-wrap` is of all the lines together); a `text-transform` of the line makes another text of it. */
  GLAYINLINE_FlowOptions one = flow;
  if (!b->empty && a->para.length == b->para.length && memcmp(a->para.text, b->para.text, a->para.length) == 0) {
    size_t stop = 0;
    *laid = glayinline_first_line_stop(a->para.paragraph, b->para.paragraph, &flow, &stop, error);
    if (*laid != GLAYINLINE_OK) {
      return GVEC_OK;
    }
    one.end_byte = stop;
    one.stop_compatible = b->para.paragraph;
  }
  one.on_event = stop_below_first;
  *laid = gvec_lw_text_layout_held(glayinline_paragraph_layout_boxes(a->para.paragraph, &one, &a->layout, error), &a->layout, error);
  if (*laid != GLAYINLINE_OK) {
    return GVEC_OK;
  }
  /* The first character after the line, and the one of the other reading that was made from what it was. */
  const size_t next = a->layout.next_byte;
  const size_t cut = next < a->para.length ? a->para.char_at[next] : t->count;
  size_t from = rest->count, start = b->empty ? 0 : b->para.length;
  if (a->layout.line_count && cut < t->count) {
    for (from = 0; from < rest->count && rest->chars[from].source < t->chars[cut].source; from++) {
    }
    for (start = 0; !b->empty && start < b->para.length && b->para.char_at[start] < from; start++) {
    }
  }
  if (b->empty || start >= b->para.length) {
    gvec_lw_text_para_free(&b->para);
    b->empty = true;
  }
  else {
    flow.start_byte = start;
    flow.line_base = a->layout.line_count;
    flow.top = box->below;
    *laid = gvec_lw_text_layout_held(glayinline_paragraph_layout_boxes(b->para.paragraph, &flow, &b->layout, error), &b->layout, error);
    if (*laid == GLAYINLINE_ERR_INVALID) {
      t->refused = true;
      *laid = GLAYINLINE_OK;
      return gvec_lw_refuse(t->lw, e, GVEC_LOWER_TEXT, "the first line ends inside a character of the lines after it (its ::first-line has other characters)");
    }
    if (*laid != GLAYINLINE_OK) {
      return GVEC_OK;
    }
    for (size_t i = 0; i <= b->para.length; i++) {
      b->para.char_at[i] = b->para.char_at[i] >= from ? b->para.char_at[i] - from + cut : cut;
    }
  }
  memcpy(t->chars + cut, rest->chars + from, (rest->count - from) * sizeof *t->chars);
  t->count = cut + rest->count - from;
  size_t kept = 0;
  for (size_t d = 0; d < t->decor_count; d++) {
    if (t->decors[d].start < cut) {
      t->decors[kept] = t->decors[d];
      t->decors[kept].end = t->decors[kept].end < cut ? t->decors[kept].end : cut;
      kept++;
    }
  }
  for (size_t d = 0; d < rest->decor_count; d++) {
    if (rest->decors[d].end > from) {
      t->decors[kept] = rest->decors[d];
      t->decors[kept].start = (rest->decors[d].start > from ? rest->decors[d].start : from) - from + cut;
      t->decors[kept].end = rest->decors[d].end - from + cut;
      kept++;
    }
  }
  t->decor_count = kept;
  return GVEC_OK;
}

/* Where the frame of the lowering has the line's baseline (the central axis of a column) given the layout's own coordinates: the layout's frame is physical, the
 * lowering's is a horizontal one that vertical text is turned a quarter into (down the column is +x, and the page's x is -y, whichever way the columns go). */
static double frame_across(const tctx * t, const GLAYINLINE_Layout * layout, double across) {
  if (!t->vertical) {
    return across;
  }
  return t->vertical_lr ? -across : layout->width - across;
}

/* The `li`-th line of the text, and the paragraph it is of. */
static const tpart * part_of(const tpart parts[2], size_t li) {
  return li < parts[0].layout.line_count ? &parts[0] : &parts[1];
}

static const GLAYINLINE_Line * line_of(const tpart parts[2], size_t li) {
  const size_t before = parts[0].layout.line_count;
  return li < before ? &parts[0].layout.lines[li] : &parts[1].layout.lines[li - before];
}

GVEC_Result gvec_lw_text_flow(tctx * t, tctx * rest, const GVEC_Svg_Instance * inst, tglyph * glyphs, size_t glyph_capacity, bool * wrapped) {
  gvec_lw_ctx * ctx = t->lw;
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  *wrapped = false;
  wrap_props props;
  memset(&props, 0, sizeof props);
  bool size_on;
  GVEC_Result r = read_size(t, inst, &props, &size_on);
  if (r != GVEC_OK || t->refused || t->tpath_count > 0 || t->count == 0) {
    return r; /* text on a path is not wrapped: a path is its own line */
  }
  /* The area is the shape the text flows into if it has one (it is what `shape-inside` is for, whatever the `inline-size`), else the rectangle. */
  tarea * area = NULL;
  r = gvec_lw_text_area_make(t, inst, &area);
  if (r != GVEC_OK || t->refused || (!size_on && !area)) {
    return r;
  }
  twrap wrap;
  r = read_flow(t, inst, &props, &wrap);
  if (r != GVEC_OK || t->refused) {
    gvec_lw_text_area_free(area);
    return r;
  }
  /* The place the area is put, which the first character's own position gives; the other positions are ignored (SVG 2, 11.2.2). */
  const double x0 = t->chars[0].has_x ? t->chars[0].x : 0;
  const double y0 = t->chars[0].has_y ? t->chars[0].y : 0;
  tpart parts[2];
  memset(parts, 0, sizeof parts);
  GLAYINLINE_Error error;
  glayinline_error_clear(&error);
  GLAYINLINE_Result lr = GLAYINLINE_OK;
  tbox box = {area ? gvec_lw_text_area_shape(area) : NULL, props.size, 0};
  const bool room = !area || box.shape; /* a shape may have no room at all */
  r = room ? lay_parts(t, rest, e, &box, &wrap, parts, &error, &lr) : GVEC_OK;
  if (r == GVEC_OK && !t->refused && lr != GLAYINLINE_OK) {
    r = gvec_lw_text_layout_failure(t, e, &error);
    t->refused = true;
  }
  if (r != GVEC_OK || t->refused || !room || parts[0].empty) {
    /* Refused, or nothing of the text is in the paragraph (or the shape has no room): nothing is drawn. */
    parts_free(parts);
    gvec_lw_text_area_free(area);
    if (r == GVEC_OK && !t->refused) {
      t->count = 0;
      *wrapped = true;
    }
    return r;
  }
  const size_t n = t->count;
  for (size_t i = 0; i < n; i++) {
    tchar * c = &t->chars[i];
    c->has_x = c->has_y = c->has_dy = c->has_rotate = c->chunk_start = false;
    c->x = c->y = c->dx = c->dy = c->rotate = 0;
  }
  t->length_count = 0; /* textLength is not applied to wrapped text (SVG 2, 11.2.1) */
  if (parts[0].layout.stopped_by_budget || parts[1].layout.stopped_by_budget) {
    /* The search for room for the text ran out of its budget: the text would be drawn short of what its author wrote, and that is a refusal, not the shape's end. */
    t->refused = true;
    r = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the search for room for the text in its shape was cut short (the shape is too intricate for the text, or has too many narrow stretches)");
  }
  const size_t line_total = parts[0].layout.line_count + parts[1].layout.line_count;
  size_t * from_c = NULL, * to_c = NULL, * full_c = NULL;
  double * line_left = NULL, * line_width = NULL;
  double * frame = NULL;
  bool * keep = NULL;
  size_t * moved = NULL;
  if (r == GVEC_OK) {
    from_c = gvec_arena_array(&ctx->arena, line_total + 1, sizeof *from_c, sizeof *from_c);
    to_c = gvec_arena_array(&ctx->arena, line_total + 1, sizeof *to_c, sizeof *to_c);
    full_c = gvec_arena_array(&ctx->arena, line_total + 1, sizeof *full_c, sizeof *full_c);
    line_left = gvec_arena_array(&ctx->arena, line_total + 1, sizeof *line_left, sizeof(double));
    line_width = gvec_arena_array(&ctx->arena, line_total + 1, sizeof *line_width, sizeof(double));
    frame = gvec_arena_array(&ctx->arena, line_total + 1, sizeof *frame, sizeof(double));
    keep = gvec_arena_array(&ctx->arena, n + 1, sizeof *keep, 1);
    moved = gvec_arena_array(&ctx->arena, n + 1, sizeof *moved, sizeof *moved);
    t->line_glyph_end = gvec_arena_array(&ctx->arena, line_total + 1, sizeof *t->line_glyph_end, sizeof *t->line_glyph_end);
    if (!from_c || !to_c || !full_c || !line_left || !line_width || !frame || !keep || !moved || !t->line_glyph_end) {
      r = GVEC_ERR_OOM;
    }
  }
  /* Which characters are on each line, and where the line's baseline is in the lowering's frame. */
  for (size_t li = 0; r == GVEC_OK && li < line_total; li++) {
    const tpart * part = part_of(parts, li);
    const tpara * para = &part->para;
    const GLAYINLINE_Line * line = line_of(parts, li);
    const size_t last_char = para->length ? para->char_at[para->length - 1] : 0;
    const size_t first = line->start >= para->length ? last_char + 1 : para->char_at[line->start];
    size_t end = line->end >= para->length ? last_char + 1 : para->char_at[line->end];
    full_c[li] = end;
    for (size_t k = 0; k < line->run_count; k++) {
      if (line->runs[k].hanging && line->runs[k].start < para->length && para->char_at[line->runs[k].start] < end) {
        end = para->char_at[line->runs[k].start]; /* the spaces that hang off a line's end, and the line feed that ends it, are not on it */
      }
    }
    from_c[li] = first;
    to_c[li] = end > first ? end : first;
    frame[li] = frame_across(t, &part->layout, line->baseline);
    line_left[li] = t->vertical ? line->box.y : line->box.x;
    line_width[li] = t->vertical ? line->box.height : line->box.width;
  }
  /* A rectangle is put where the first character says: its first baseline is `y`, and the lines below it follow the layout's own spacing. */
  const double ysign = t->vertical_lr ? -1.0 : 1.0;
  /* The rectangle is anchored by the text's own `text-anchor` as a line of its width would be (SVG 2, 11.4.1): at its start, its middle or its end. */
  const double rect_anchor = t->styles[0].rtl ? 1.0 - t->styles[0].anchor : t->styles[0].anchor;
  const double rect_left = area ? 0 : x0 - rect_anchor * props.size;
  const double shift_block = !area && r == GVEC_OK && line_total ? y0 - frame[0] : 0;
  /* Each line is a chunk of its own, at the place the layout put it; `text-anchor` moves it within its stretch when `text-align` does not say where. */
  size_t line_count = 0, glyph_count = 0, out = 0;
  gvec_lw_text_probe_line * seen = NULL;
  const gvec_lw_text_probe * probe = gvec_lw_text_probe_get();
  if (r == GVEC_OK && probe && probe->lines) {
    seen = gvec_arena_array(&ctx->arena, line_total + 1, sizeof *seen, sizeof(double));
    if (!seen) {
      r = GVEC_ERR_OOM;
    }
  }
  for (size_t li = 0; r == GVEC_OK && li < line_total; li++) {
    const GLAYINLINE_Line * line = line_of(parts, li);
    const size_t first = from_c[li], end = to_c[li];
    if (end <= first) {
      continue;
    }
    for (size_t c = first; c < end; c++) {
      keep[c] = true;
    }
    const double band_left = line_left[li], band_width = line_width[li];
    const bool line_rtl = t->styles[t->chars[first].style].rtl;
    /* `text-align` says where the line is when it says more than `start` (the initial value, which `text-anchor` overrides); the last line of a paragraph is aligned
     * by `text-align-last`, and by `start` when that is `auto` and the rest is justified. */
    int align = props.align;
    if (line->last) {
      align = props.align_last >= 0 ? props.align_last : align == 5 ? 0 : align;
    }
    double shift_along = rect_left;
    if (align == 0) {
      double anchor = t->styles[t->chars[first].style].anchor;
      if (line_rtl && anchor != 0.5) {
        anchor = 1.0 - anchor;
      }
      shift_along += band_left + anchor * (band_width - line->extent) - line->offset;
    }
    double pen_x = 0, pen_y = 0;
    if (glyph_count + 1 > glyph_capacity) {
      t->refused = true;
      r = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the text has more glyphs than the lowering keeps");
      break;
    }
    r = gvec_lw_text_para_glyphs(t, &part_of(parts, li)->para, line, 0, n, 0, shift_along, frame[li] + shift_block, &pen_x, &pen_y, glyphs, &glyph_count, glyph_capacity);
    if (r != GVEC_OK) {
      break;
    }
    if (glyph_count > glyph_capacity) {
      t->refused = true;
      r = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the text has more glyphs than the lowering keeps");
      break;
    }
    t->line_glyph_end[line_count] = glyph_count;
    line_count++;
  }
  /* The glyph array is bounded by the capacity the lowering gives it, which the layout cannot overrun: its count was checked against it line by line above. */
  if (r == GVEC_OK) {
    /* The characters that are not on a line are dropped, and the lines' characters are numbered again. */
    for (size_t c = 0; c < n; c++) {
      moved[c] = out;
      if (keep[c]) {
        t->chars[out++] = t->chars[c];
      }
    }
    moved[n] = out;
    for (size_t g = 0; g < glyph_count; g++) {
      glyphs[g].ch = moved[glyphs[g].ch];
    }
    /* Every line that has characters begins a chunk at its first, and the test probe, when there is one, is told the lines in this numbering. */
    for (size_t li = 0, k = 0; li < line_total; li++) {
      if (to_c[li] <= from_c[li]) {
        continue;
      }
      tchar * first = &t->chars[moved[from_c[li]]];
      first->has_x = first->has_y = true;
      first->has_anchor = true; /* the glyphs are put already */
      first->anchor = 0;
      if (seen) {
        seen[k].from = moved[from_c[li]];
        seen[k].to = moved[from_c[li]] + (to_c[li] - from_c[li]);
        seen[k].dropped = full_c[li] - to_c[li];
        seen[k].left = line_left[li] + rect_left;
        seen[k].width = line_width[li];
        seen[k].baseline = ysign * (frame[li] + shift_block);
        seen[k].last = line_of(parts, li)->last;
      }
      k++;
    }
    for (size_t d = 0; d < t->decor_count; d++) {
      t->decors[d].start = moved[t->decors[d].start > n ? n : t->decors[d].start];
      t->decors[d].end = moved[t->decors[d].end > n ? n : t->decors[d].end];
    }
    if (seen) {
      probe->lines(probe->user, e, t, seen, line_count);
    }
    t->count = out;
    t->wrapped = true;
    t->wrapped_line_count = line_count;
    *wrapped = true;
  }
  parts_free(parts);
  gvec_lw_text_area_free(area);
  return r;
}

/* How far the box of a line goes from its baseline toward the next line. */
static double below_baseline(const tctx * t, const GLAYINLINE_Line * line) {
  return !t->vertical ? line->box.y + line->box.height - line->baseline : t->vertical_lr ? line->box.x + line->box.width - line->baseline : line->baseline - line->box.x;
}

/* below_baseline() of the first line, which is unwrapped and ends in a forced break, with the style of the text's `::first-line` as its strut. */
static GVEC_Result first_line_height(tctx * t, const GVEC_Svg_Element * e, const twrap * wrap, double * out) {
  twrap own = *wrap;
  own.strut_style = t->line_root;
  tpara para;
  bool empty;
  GVEC_Result r = gvec_lw_text_para_make(t, 0, t->line_end, &own, &para, &empty);
  if (r != GVEC_OK || t->refused || empty) {
    return r;
  }
  GLAYINLINE_Error error;
  glayinline_error_clear(&error);
  GLAYINLINE_Layout layout;
  memset(&layout, 0, sizeof layout);
  GLAYINLINE_Result lr = gvec_lw_text_layout_held(glayinline_paragraph_layout(para.paragraph, GLAYINLINE_UNBOUNDED, &layout, &error), &layout, &error);
  if (lr == GLAYINLINE_OK && layout.line_count) {
    *out = below_baseline(t, &layout.lines[0]);
  }
  glayinline_layout_free(&layout);
  gvec_lw_text_para_free(&para);
  return lr == GLAYINLINE_OK ? GVEC_OK : gvec_lw_text_layout_failure(t, e, &error);
}

GVEC_Result gvec_lw_text_lines(tctx * t, const GVEC_Svg_Instance * inst) {
  gvec_lw_ctx * ctx = t->lw;
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  const size_t n = t->count;
  bool kept = false;
  for (size_t i = 0; i < n; i++) {
    kept = kept || t->chars[i].tab || t->chars[i].newline;
  }
  if (!kept) {
    return GVEC_OK;
  }
  /* "No adjustments due to 'textLength' are made to a node with a forced line break" (SVG 2, 11.5). */
  size_t lengths = 0;
  for (size_t k = 0; k < t->length_count; k++) {
    bool breaks = false;
    for (size_t i = t->lengths[k].start; i < t->lengths[k].end && i < n; i++) {
      breaks = breaks || t->chars[i].newline;
    }
    if (!breaks) {
      t->lengths[lengths++] = t->lengths[k];
    }
  }
  t->length_count = lengths;
  wrap_props props;
  memset(&props, 0, sizeof props);
  twrap wrap;
  GVEC_Result r = read_flow(t, inst, &props, &wrap);
  if (r != GVEC_OK || t->refused) {
    return r;
  }
  /* The properties that break and align lines do not apply (SVG 2, 11.6); the indent, the line height and the tab stops do. */
  const GLAYINLINE_ParagraphOptions asked = wrap.options;
  memset(&wrap.options, 0, sizeof wrap.options);
  wrap.options.white_space_collapse = GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE;
  wrap.options.no_wrap = true;
  wrap.options.justify = GLAYINLINE_JUSTIFY_NONE;
  wrap.options.text_indent = asked.text_indent;
  wrap.options.hanging_indent = asked.hanging_indent;
  wrap.options.indent_each_line = asked.indent_each_line;
  tpara para;
  bool empty;
  r = gvec_lw_text_para_make(t, 0, n, &wrap, &para, &empty);
  if (r != GVEC_OK || t->refused || empty) {
    return r;
  }
  GLAYINLINE_Error error;
  glayinline_error_clear(&error);
  GLAYINLINE_Layout layout;
  memset(&layout, 0, sizeof layout);
  /* The box is as wide as the longest line, so the lines of a right-to-left text end at one edge. */
  GLAYINLINE_Result lr = glayinline_paragraph_layout(para.paragraph, GLAYINLINE_UNBOUNDED, &layout, &error);
  lr = gvec_lw_text_layout_held(lr, &layout, &error);
  if (lr != GLAYINLINE_OK) {
    gvec_lw_text_para_free(&para);
    return gvec_lw_text_layout_failure(t, e, &error);
  }
  /* The first line's box, where it has a style of its own, is that style's: how much further down the lines after it are than here, where the text's is on every line. */
  double lower = 0;
  if (t->first_line && t->line_end < n && layout.line_count) {
    r = first_line_height(t, e, &wrap, &lower);
    if (r != GVEC_OK || t->refused) {
      glayinline_layout_free(&layout);
      gvec_lw_text_para_free(&para);
      return r;
    }
    lower = (lower - below_baseline(t, &layout.lines[0])) * (t->vertical_lr ? -1.0 : 1.0);
  }
  bool * placed = gvec_arena_array(&ctx->arena, n + 1, sizeof *placed, 1);
  if (!placed) {
    glayinline_layout_free(&layout);
    gvec_lw_text_para_free(&para);
    return GVEC_ERR_OOM;
  }
  memset(placed, 0, (n + 1) * sizeof *placed);
  for (size_t li = 0; li < layout.line_count; li++) {
    const GLAYINLINE_Line * line = &layout.lines[li];
    if (line->start >= para.length) {
      continue; /* the empty line after a last line feed */
    }
    const size_t first = para.char_at[line->start];
    const double across = frame_across(t, &layout, line->baseline);
    t->chars[first].line_start = li > 0;
    /* Where the line begins, for a line of nothing but its line feed. */
    t->chars[first].css_x = t->styles[0].rtl ? line->offset + line->extent : line->offset;
    t->chars[first].css_y = across;
    placed[first] = true;
    size_t met = SIZE_MAX;
    for (size_t k = 0; k < line->run_count; k++) {
      const GLAYINLINE_LineRun * run = &line->runs[k];
      for (size_t g = 0; g < run->glyph_count; g++) {
        const GLAYINLINE_PlacedGlyph * pg = &run->glyphs[g];
        tchar * c = &t->chars[para.char_at[pg->cluster]];
        const double along = t->vertical ? pg->pen_y : pg->pen_x;
        /* The start of a character is the side its text is read from; of one with several glyphs, the outermost of them. */
        if (para.char_at[pg->cluster] != met || (run->level & 1)) {
          c->css_x = run->level & 1 ? along + pg->advance : along;
        }
        met = para.char_at[pg->cluster];
        c->css_y = across;
        placed[met] = true;
        if (c->tab) {
          c->tab_advance = pg->natural_advance;
          c->tab_trail = pg->advance - pg->natural_advance;
        }
      }
    }
  }
  /* A character with no glyph of its own (the second of a ligature, one of size 0) is where the one before it is. */
  for (size_t i = 1; i < n; i++) {
    if (!placed[i]) {
      t->chars[i].css_x = t->chars[i - 1].css_x;
      t->chars[i].css_y = t->chars[i - 1].css_y;
    }
  }
  for (size_t i = t->line_end; i < n; i++) {
    t->chars[i].css_y += lower;
  }
  glayinline_layout_free(&layout);
  gvec_lw_text_para_free(&para);
  t->lined = true;
  return GVEC_OK;
}
