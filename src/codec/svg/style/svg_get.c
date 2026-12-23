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
 * @file svg_get.c
 *
 * The generic reads (C12): one tagged read of a property of an instance, lengths and numbers as used values (C6), and the
 * computed value as text with where the cascade got it.
 */

#include <ghoti.io/vector/macros.h>

#include <stdio.h>
#include <string.h>

#include <ghoti.io/math/basic.h>

#include "svg_style.h"
#include "svg_used.h"

const char * gvec_svg_pool_string(GVEC_Svg_Style_Context * context, const char * text, size_t length) {
  return gvec_arena_strndup(&context->arena, text, length);
}

GVEC_Result gvec_svg_computed(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance, GVEC_Svg_Property property,
    const GMARK_CSS_Computed_Style ** out_style, const GMARK_CSS_Value ** out_value) {
  context = gvec_svg_owner(context, instance);
  const GMARK_CSS_Computed_Style * style = NULL;
  GVEC_Result r = gvec_svg_instance_style(context, instance, &style);
  if (r != GVEC_OK) {
    return r;
  }
  if (out_style) {
    *out_style = style;
  }
  if (out_value) {
    *out_value = gmark_css_computed_root(style, context->engine->reg.reads[property]);
  }
  return GVEC_OK;
}

double gvec_svg_basis(const GVEC_Svg_Instance * instance, gvec_svg_prop_basis basis) {
  double w = instance->viewport_width, h = instance->viewport_height;
  switch (basis) {
  case GVEC_SVG_BASIS_WIDTH:
    return w;
  case GVEC_SVG_BASIS_HEIGHT:
    return h;
  case GVEC_SVG_BASIS_DIAGONAL:
    /* SVG 2, 8.9 "Units": the normalised diagonal, sqrt((w^2 + h^2) / 2). */
    return gmath_sqrt((w * w + h * h) / 2.0);
  default:
    return 0;
  }
}

/* Keywords are ASCII case-insensitive; `word` is lower case. */
static bool is_keyword(const GMARK_CSS_Value * v, const char * word) {
  if (v->kind != GMARK_CSS_VAL_KEYWORD || strlen(word) != v->text.length) {
    return false;
  }
  for (size_t i = 0; i < v->text.length; i++) {
    char c = v->text.data[i];
    if (c >= 'A' && c <= 'Z') {
      c = (char) (c - 'A' + 'a');
    }
    if (c != word[i]) {
      return false;
    }
  }
  return true;
}

bool gvec_svg_length_of_value(const GMARK_CSS_Value * v, double basis, double * out, bool * out_auto) {
  *out_auto = false;
  switch (v->kind) {
  case GMARK_CSS_VAL_ZERO:
    *out = 0;
    return true;
  case GMARK_CSS_VAL_NUMBER:
  case GMARK_CSS_VAL_INTEGER:
    *out = gvec_svg_clamp_number(v->number);
    return true;
  case GMARK_CSS_VAL_PERCENTAGE:
    *out = gvec_svg_clamp_number(v->number * basis / 100.0);
    return true;
  case GMARK_CSS_VAL_DIMENSION:
    if (gmark_css_unit_type(v->unit) != GMARK_CSS_UNIT_TYPE_LENGTH) {
      return false;
    }
    if (v->unit == GMARK_CSS_UNIT_PX) {
      *out = gvec_svg_clamp_number(v->number);
      return true;
    }
    /* Anything else that survives to a computed value is an absolute length not yet in px. */
    if (!gmark_css_unit_to_canonical(v->unit, v->number, out)) {
      return false;
    }
    *out = gvec_svg_clamp_number(*out);
    return true;
  case GMARK_CSS_VAL_KEYWORD:
    if (is_keyword(v, "auto") || is_keyword(v, "none")) {
      *out = 0;
      *out_auto = true;
      return true;
    }
    return false;
  case GMARK_CSS_VAL_LIST:
    return v->child_count == 1 && gvec_svg_length_of_value(&v->children[0], basis, out, out_auto);
  case GMARK_CSS_VAL_FUNCTION:
    if (v->math) {
      GMARK_CSS_Math_Env env;
      memset(&env, 0, sizeof env);
      env.has_percent_basis = true;
      env.percent_basis = basis;
      bool resolved = false;
      double value = 0;
      if (gmark_css_math_resolve(v->math, &env, NULL, &value, &resolved) == GMARK_CSS_OK && resolved) {
        *out = gmark_css_math_clamp(value, v->range_lo, v->range_hi);
        return true;
      }
    }
    return false;
  default:
    return false;
  }
}

GVEC_Result gvec_svg_used_length(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance, GVEC_Svg_Property property,
    double * out, bool * out_auto) {
  context = gvec_svg_owner(context, instance);
  const GMARK_CSS_Value * v = NULL;
  GVEC_Result r = gvec_svg_computed(context, instance, property, NULL, &v);
  if (r != GVEC_OK) {
    return r;
  }
  bool is_auto = false;
  double value = 0;
  if (!v || !gvec_svg_length_of_value(v, gvec_svg_basis(instance, (gvec_svg_prop_basis) gvec_svg_prop_rows[property].basis), &value, &is_auto)) {
    return GVEC_ERR_UNSUPPORTED;
  }
  *out = value;
  *out_auto = is_auto;
  return GVEC_OK;
}

GVEC_Result gvec_svg_has_percentage(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance, GVEC_Svg_Property property, bool * out) {
  const GMARK_CSS_Value * v = NULL;
  GVEC_Result r = gvec_svg_computed(context, instance, property, NULL, &v);
  double value;
  GMARK_CSS_Unit unit;
  bool percent = false;
  *out = r == GVEC_OK && v &&
      (v->kind == GMARK_CSS_VAL_PERCENTAGE ||
          (v->kind == GMARK_CSS_VAL_FUNCTION && !(v->math && gmark_css_math_numeric(v->math, &value, &unit, &percent) && !percent)));
  return r;
}

GVEC_Result gvec_svg_passed_parameters(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance, const char * fragment, gvec_arena * arena,
    const GVEC_Link_Parameter ** out, size_t * count) {
  const GMARK_CSS_Computed_Style * style = NULL;
  *out = NULL;
  *count = 0;
  GVEC_Result r = gvec_svg_computed(context, instance, GVEC_SVG_PROP_COLOR, &style, NULL);
  if (r != GVEC_OK || !style) {
    return r;
  }
  GMARK_CSS_Link_Parameters list;
  gmark_css_link_parameters_init(&list, NULL);
  GMARK_CSS_Status status = gmark_css_link_parameters_add_element(&list, style);
  if (status == GMARK_CSS_OK && fragment) {
    status = gmark_css_link_parameters_add_fragment(&list, style, fragment, strlen(fragment));
  }
  if (status != GMARK_CSS_OK) {
    r = status == GMARK_CSS_E_OOM ? GVEC_ERR_OOM : GVEC_ERR_UNSUPPORTED;
  }
  else if (list.count) {
    GVEC_Link_Parameter * copy = gvec_arena_alloc(arena, list.count * sizeof *copy, _Alignof(GVEC_Link_Parameter));
    for (size_t i = 0; copy && i < list.count; i++) {
      copy[i].name = gvec_arena_strndup(arena, list.items[i].name.data, list.items[i].name.length);
      copy[i].value = gvec_arena_strndup(arena, list.items[i].value.data, list.items[i].value.length);
      if (!copy[i].name || !copy[i].value) {
        copy = NULL;
      }
    }
    *out = copy;
    *count = copy ? list.count : 0;
    r = copy ? GVEC_OK : GVEC_ERR_OOM;
  }
  gmark_css_link_parameters_clear(&list);
  return r;
}

/* The computed value as the engine writes it, in the context's memory. */
static GVEC_Result serialize_value(GVEC_Svg_Style_Context * context, const GMARK_CSS_Value * v, const char ** out) {
  char * text = NULL;
  size_t length = 0;
  GMARK_CSS_Serialize_Options options = gmark_css_serialize_options_default();
  options.numbers = GMARK_CSS_NUMBERS_EXACT; /* the text is read again, and not shown */
  GMARK_CSS_Status status = gmark_css_serialize_value_buffer(v, &options, &text, &length);
  if (status != GMARK_CSS_OK) {
    return status == GMARK_CSS_E_OOM ? GVEC_ERR_OOM : GVEC_ERR_INTERNAL;
  }
  const char * kept = gvec_svg_pool_string(context, text, length);
  gmark_css_serialize_buffer_free(NULL, text);
  if (!kept) {
    return GVEC_ERR_OOM;
  }
  *out = kept;
  return GVEC_OK;
}

/* The words of a keyword list. */
static bool has_word(const char * list, const char * word) {
  const size_t n = strlen(word);
  for (const char * k = list; *k;) {
    while (*k == ' ') {
      k++;
    }
    const char * start = k;
    while (*k && *k != ' ') {
      k++;
    }
    if ((size_t) (k - start) == n && memcmp(start, word, n) == 0) {
      return true;
    }
  }
  return false;
}

/* The computed value of `text-spacing-trim` (CSS Text 4, "CJK Punctuation Spacing"): "the keyword auto, the keyword trim-all, or three keywords, one per controlled
 * position (start, adjacent, end)". The registry keeps a keyword grammar as specified, so the value it holds (`normal`, `trim-end`, `space-all`) is expanded here: `normal`
 * is `space-start trim-adjacent allow-end`, `space-all` is `space-start space-adjacent space-end`, `trim-both` is `trim-start trim-adjacent trim-end`, and a value of
 * keywords for some positions takes the others from `trim-start trim-adjacent allow-end` ("Omitted values are taken from the set trim-start trim-adjacent allow-end").
 * The text is written to `out`, which holds the longest of them. */
static void spacing_trim_computed(const char * specified, char out[48]) {
  const char * start = "trim-start", * adjacent = "trim-adjacent", * end = "allow-end";
  if (strcmp(specified, "auto") == 0 || strcmp(specified, "trim-all") == 0) {
    snprintf(out, 48, "%s", specified);
    return;
  }
  if (strcmp(specified, "normal") == 0) {
    start = "space-start";
  }
  else if (strcmp(specified, "space-all") == 0) {
    start = "space-start";
    adjacent = "space-adjacent";
    end = "space-end";
  }
  else if (strcmp(specified, "trim-both") == 0) {
    end = "trim-end";
  }
  else {
    start = has_word(specified, "space-start") ? "space-start" : has_word(specified, "space-first") ? "space-first" : "trim-start";
    adjacent = has_word(specified, "space-adjacent") ? "space-adjacent" : "trim-adjacent";
    end = has_word(specified, "trim-end") ? "trim-end" : has_word(specified, "space-end") ? "space-end" : "allow-end";
  }
  snprintf(out, 48, "%s %s %s", start, adjacent, end);
}

/* The computed value of a property as text: the registry's, but for the properties whose computed value the registry cannot hold (the one above). */
static GVEC_Result serialize_computed(GVEC_Svg_Style_Context * context, GVEC_Svg_Property property, const GMARK_CSS_Value * v, const char ** out) {
  GVEC_Result r = serialize_value(context, v, out);
  if (r != GVEC_OK || property != GVEC_SVG_PROP_TEXT_SPACING_TRIM) {
    return r;
  }
  char expanded[48];
  spacing_trim_computed(*out, expanded);
  const char * kept = gvec_svg_pool_string(context, expanded, strlen(expanded));
  if (!kept) {
    return GVEC_ERR_OOM;
  }
  *out = kept;
  return GVEC_OK;
}

GVEC_Result gvec_svg_get(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance, GVEC_Svg_Property property,
    GVEC_Svg_Style_Value * out_value) {
  context = gvec_svg_owner(context, instance);
  if (!context || !instance || !out_value || (unsigned) property >= GVEC_SVG_PROP_COUNT) {
    return GVEC_ERR_INVALID;
  }
  memset(out_value, 0, sizeof *out_value);
  const gvec_svg_prop_row * row = &gvec_svg_prop_rows[property];
  if (row->type == GVEC_SVG_PT_SHORTHAND) {
    /* No value of its own, but the style that has none must be there to say so: an element that has no style says it of every property. */
    const GMARK_CSS_Computed_Style * style = NULL;
    GVEC_Result shorthand = gvec_svg_instance_style(context, instance, &style);
    out_value->kind = GVEC_SVG_STYLE_NONE;
    return shorthand;
  }
  if (row->type == GVEC_SVG_PT_TRANSFORM) {
    out_value->kind = GVEC_SVG_STYLE_TRANSFORM;
    return gvec_svg_used_transform(context, instance, &out_value->transform);
  }
  const GMARK_CSS_Value * v = NULL;
  GVEC_Result r = gvec_svg_computed(context, instance, property, NULL, &v);
  if (r != GVEC_OK) {
    return r;
  }
  if (!v) {
    out_value->kind = GVEC_SVG_STYLE_NONE;
    return GVEC_OK;
  }
  switch ((gvec_svg_prop_type) row->type) {
  case GVEC_SVG_PT_KEYWORD:
    out_value->kind = GVEC_SVG_STYLE_KEYWORD;
    return serialize_computed(context, property, v, &out_value->keyword);
  case GVEC_SVG_PT_NUMBER:
    if (v->kind != GMARK_CSS_VAL_NUMBER && v->kind != GMARK_CSS_VAL_INTEGER && v->kind != GMARK_CSS_VAL_ZERO) {
      out_value->kind = GVEC_SVG_STYLE_NONE;
      return GVEC_OK;
    }
    out_value->kind = GVEC_SVG_STYLE_NUMBER;
    out_value->number = v->kind == GMARK_CSS_VAL_ZERO ? 0 : gvec_svg_clamp_number(v->number);
    return GVEC_OK;
  case GVEC_SVG_PT_LENGTH: {
    double value;
    bool is_auto;
    if (!gvec_svg_length_of_value(v, gvec_svg_basis(instance, (gvec_svg_prop_basis) row->basis), &value, &is_auto)) {
      out_value->kind = GVEC_SVG_STYLE_NONE;
      return GVEC_OK;
    }
    out_value->kind = GVEC_SVG_STYLE_LENGTH;
    out_value->number = value;
    out_value->length_auto = is_auto;
    return GVEC_OK;
  }
  case GVEC_SVG_PT_COLOR:
    out_value->kind = GVEC_SVG_STYLE_COLOR;
    return gvec_svg_used_color(context, instance, v, instance->element, &out_value->color);
  case GVEC_SVG_PT_PAINT:
    out_value->kind = GVEC_SVG_STYLE_PAINT;
    return gvec_svg_used_paint(context, instance, v, &out_value->paint);
  case GVEC_SVG_PT_DASHARRAY:
    return gvec_svg_used_dasharray(context, instance, v, out_value);
  case GVEC_SVG_PT_REFS:
    return gvec_svg_used_references(context, instance, v, out_value);
  case GVEC_SVG_PT_TRANSFORM:
  case GVEC_SVG_PT_SHORTHAND:
  case GVEC_SVG_PT_COUNT:
    break;
  }
  return GVEC_ERR_INTERNAL;
}

GVEC_Result gvec_svg_get_specified(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance, GVEC_Svg_Property property,
    GVEC_Svg_Style_Specified * out_specified) {
  context = gvec_svg_owner(context, instance);
  if (!context || !instance || !out_specified || (unsigned) property >= GVEC_SVG_PROP_COUNT) {
    return GVEC_ERR_INVALID;
  }
  memset(out_specified, 0, sizeof *out_specified);
  const GMARK_CSS_Computed_Style * style = NULL;
  GVEC_Result r = gvec_svg_instance_style(context, instance, &style);
  if (r != GVEC_OK) {
    return r;
  }
  GMARK_CSS_Cascade_Entry entry;
  memset(&entry, 0, sizeof entry);
  if (gmark_css_computed_specified(style, context->engine->reg.reads[property], &entry)) {
    /* A presentation attribute is an author declaration marked as a presentational hint; any other declaration that is neither the user
     * agent's nor attached to the element is a style sheet's rule. */
    out_specified->source = entry.origin == GMARK_CSS_ORIGIN_USER_AGENT ? GVEC_SVG_STYLE_FROM_USER_AGENT
                            : entry.element_attached                    ? GVEC_SVG_STYLE_FROM_STYLE_ATTRIBUTE
                            : entry.presentational_hint                 ? GVEC_SVG_STYLE_FROM_PRESENTATION
                                                                        : GVEC_SVG_STYLE_FROM_STYLE_SHEET;
    out_specified->important = entry.important;
  }
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, context->engine->reg.reads[property]);
  if (v) {
    return serialize_computed(context, property, v, &out_specified->computed);
  }
  return GVEC_OK;
}

static int hex_digit(char c) {
  return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static size_t put_utf8(char * out, uint32_t c) {
  if (c == 0 || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) {
    c = 0xFFFD;
  }
  if (c < 0x80) {
    out[0] = (char) c;
    return 1;
  }
  const size_t n = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
  for (size_t i = n; i-- > 1; c >>= 6) {
    out[i] = (char) (0x80 | (c & 0x3F));
  }
  out[0] = (char) ((n == 2 ? 0xC0 : n == 3 ? 0xE0 : 0xF0) | c);
  return n;
}

bool gvec_svg_css_string(gvec_arena * arena, const char * text, size_t n, const char ** out, size_t * out_n) {
  *out = text;
  *out_n = n;
  if (!memchr(text, '\\', n)) {
    return true;
  }
  /* A code point may be longer than its escape: `\0` is two bytes and stands for the three of U+FFFD. */
  char * to = n < SIZE_MAX / 2 ? gvec_arena_alloc(arena, 2 * n, 1) : NULL;
  size_t w = 0;
  if (!to) {
    return false;
  }
  for (size_t i = 0; i < n;) {
    if (text[i] != '\\') {
      to[w++] = text[i++];
      continue;
    }
    if (++i == n) {
      break;
    }
    if (hex_digit(text[i]) < 0) {
      if (text[i] != '\n') { /* an escaped line break is no part of the string */
        to[w++] = text[i];
      }
      i++;
      continue;
    }
    uint32_t c = 0;
    for (int k = 0; k < 6 && i < n && hex_digit(text[i]) >= 0; k++) {
      c = c * 16 + (uint32_t) hex_digit(text[i++]);
    }
    if (i < n && (text[i] == ' ' || text[i] == '\t' || text[i] == '\n')) {
      i++;
    }
    w += put_utf8(to + w, c);
  }
  *out = to;
  *out_n = w;
  return true;
}
