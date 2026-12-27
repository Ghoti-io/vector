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
 * @file svg_registry.c
 *
 * The property view (C1, C2): the registry of `markup`, with the properties the SVG 2 CR has and the pin lacks
 * registered, the ones the pin defines differently overridden (each reported), and the presentation attribute table
 * extended with the two attributes of the CR's list that the served drafts dropped.
 */

#include <ghoti.io/vector/macros.h>

#include <string.h>

#include "svg_style.h"

/* The presentation attributes that the table of `markup` does not have, on elements in the SVG namespace: those of the CR's list (chapter 6.6) that the
 * served draft dropped, and `pathLength`, which the draft makes the attribute of the property `path-length` (9.6.2). */
static const struct {
  const char * attribute;
  const char * property;
  const char * elements; /* NULL: every element */
} k_added_attributes[] = {
    {"color-rendering", "color-rendering", NULL},
    {"glyph-orientation-horizontal", "glyph-orientation-horizontal", NULL},
    {"pathLength", "path-length", "path,circle,ellipse,line,polygon,polyline,rect"},
};
#define ADDED_COUNT (sizeof k_added_attributes / sizeof k_added_attributes[0])

static GVEC_Result translate(GMARK_CSS_Status status) {
  return status == GMARK_CSS_E_OOM ? GVEC_ERR_OOM : GVEC_ERR_INTERNAL;
}

GVEC_Svg_Property_Source gvec_svg_property_source(GVEC_Svg_Property property) {
  if ((unsigned) property >= GVEC_SVG_PROP_COUNT) {
    return GVEC_SVG_PROPERTY_GENERATED;
  }
  return (GVEC_Svg_Property_Source) gvec_svg_prop_rows[property].source;
}

static GVEC_Result build_table(const GVEC_Allocator * allocator, gvec_svg_registry * out) {
  const GMARK_CSS_Presentation_Table * base = gmark_css_presentation_table_svg2();
  size_t count = base->count + ADDED_COUNT;
  GMARK_CSS_Presentation_Row * rows = gvec_alloc(allocator, count * sizeof *rows);
  if (!rows) {
    return GVEC_ERR_OOM;
  }
  memcpy(rows, base->rows, base->count * sizeof *rows);
  for (size_t i = 0; i < ADDED_COUNT; i++) {
    GMARK_CSS_Presentation_Row * row = &rows[base->count + i];
    memset(row, 0, sizeof *row);
    row->attribute = k_added_attributes[i].attribute;
    row->property = k_added_attributes[i].property;
    row->svg_namespace_only = true;
    row->elements = k_added_attributes[i].elements;
    row->syntax = GMARK_CSS_PRESENTATION_CSS;
  }
  out->rows = rows;
  out->row_count = count;
  out->table.rows = rows;
  out->table.count = count;
  return GVEC_OK;
}

/* The shorthand `text-spacing` (CSS Text 4): `none | auto | <spacing-trim> || <autospace>` (its row of the table has the grammar and the reason). The registry of the pin has the shorthand with the grammar of its older
 * `text-spacing-trim`, which refuses trim-adjacent, space-adjacent, trim-end, space-end, allow-end and every combination of keywords, so a value this library's
 * `text-spacing-trim` takes is dropped in the shorthand. It is registered again with the pinned grammar of both longhands, and expanded here: `none` is `space-all` and
 * `no-autospace`, `auto` is `auto` for both, `normal` is `normal` for both (the draft's note says so, its grammar does not list it), and a value is its keywords of `text-autospace` and the others (those of `text-spacing-trim`), each group parsed as the
 * longhand's own value, a group that is not there being the initial value `normal` ("If no <autospace> value is given, 'text-autospace' is set to its initial value", and
 * the same of the other). The shorthand does not set `text-autospace-size`. */

static bool spacing_word_is_autospace(const char * word, size_t n) {
  static const char * const autospace[] = {"no-autospace", "ideograph-alpha", "ideograph-numeric", "punctuation", "insert", "replace"};
  for (size_t i = 0; i < sizeof autospace / sizeof autospace[0]; i++) {
    if (strlen(autospace[i]) == n && memcmp(autospace[i], word, n) == 0) {
      return true;
    }
  }
  return false;
}

/* Parse `text` as a value of `property` and hand it to the shorthand's sink as the longhand at `index`. */
static GMARK_CSS_Status spacing_emit(const GMARK_CSS_Registry * registry, const GMARK_CSS_Longhand_Sink * sink, size_t index, const char * property, const char * text,
    size_t length) {
  GMARK_CSS_Property_Value parsed;
  memset(&parsed, 0, sizeof parsed);
  GMARK_CSS_Status status = gmark_css_parse_property_text(registry, property, strlen(property), text, length, NULL, &parsed);
  if (status == GMARK_CSS_OK) {
    status = parsed.outcome == GMARK_CSS_PROP_RESULT_VALID && parsed.set ? sink->emit(sink->user, index, gmark_css_value_set_root(parsed.set)) : GMARK_CSS_E_INVALID;
  }
  gmark_css_property_value_free(&parsed);
  return status;
}

static GMARK_CSS_Status spacing_hook(void * user, const GMARK_CSS_Value * value, const GMARK_CSS_Longhand_Sink * sink) {
  const GMARK_CSS_Registry * registry = *(GMARK_CSS_Registry * const *) user;
  char * text = NULL;
  size_t length = 0;
  GMARK_CSS_Status status = gmark_css_serialize_value_buffer(value, NULL, &text, &length);
  if (status != GMARK_CSS_OK) {
    return status;
  }
  char trim[96], autospace[96];
  size_t trim_length = 0, autospace_length = 0;
  if (length == 4 && memcmp(text, "none", 4) == 0) {
    memcpy(trim, "space-all", 9);
    trim_length = 9;
    memcpy(autospace, "no-autospace", 12);
    autospace_length = 12;
  }
  else if (length == 6 && memcmp(text, "normal", 6) == 0) {
    memcpy(trim, "normal", 6);
    trim_length = 6;
    memcpy(autospace, "normal", 6);
    autospace_length = 6;
  }
  else if (length == 4 && memcmp(text, "auto", 4) == 0) {
    memcpy(trim, "auto", 4);
    trim_length = 4;
    memcpy(autospace, "auto", 4);
    autospace_length = 4;
  }
  else {
    for (const char * k = text; k < text + length;) {
      while (k < text + length && *k == ' ') {
        k++;
      }
      const char * word = k;
      while (k < text + length && *k != ' ') {
        k++;
      }
      const size_t n = (size_t) (k - word);
      if (n == 0) {
        continue;
      }
      char * group = spacing_word_is_autospace(word, n) ? autospace : trim;
      size_t * used = group == autospace ? &autospace_length : &trim_length;
      if (*used + n + 1 > sizeof trim) {
        status = GMARK_CSS_E_INVALID;
        break;
      }
      if (*used) {
        group[(*used)++] = ' ';
      }
      memcpy(group + *used, word, n);
      *used += n;
    }
    if (status == GMARK_CSS_OK && trim_length == 0) {
      memcpy(trim, "normal", 6);
      trim_length = 6;
    }
    if (status == GMARK_CSS_OK && autospace_length == 0) {
      memcpy(autospace, "normal", 6);
      autospace_length = 6;
    }
  }
  gmark_css_serialize_buffer_free(NULL, text);
  if (status != GMARK_CSS_OK) {
    return status;
  }
  status = spacing_emit(registry, sink, 0, "text-spacing-trim", trim, trim_length);
  return status != GMARK_CSS_OK ? status : spacing_emit(registry, sink, 1, "text-autospace", autospace, autospace_length);
}

GVEC_Result gvec_svg_registry_new(const GVEC_Allocator * allocator, gvec_svg_registry * out) {
  GMARK_CSS_Registry_Options options;
  GMARK_CSS_Registry_Builder * builder = NULL;
  GMARK_CSS_Registry_Result result;
  GMARK_CSS_Status status;
  GVEC_Result r;
  memset(out, 0, sizeof *out);
  out->allocator = allocator;
  memset(&options, 0, sizeof options);
  options.allocator = allocator;
  status = gmark_css_registry_builder_new(&options, &builder);
  if (status != GMARK_CSS_OK) {
    return translate(status);
  }
  for (size_t i = 0; i < GVEC_SVG_PROP_COUNT; i++) {
    const gvec_svg_prop_row * row = &gvec_svg_prop_rows[i];
    if (row->source == GVEC_SVG_SOURCE_GENERATED) {
      continue;
    }
    if (row->type == GVEC_SVG_PT_SHORTHAND) {
      /* The one shorthand registered again, with the longhands and the expansion of the draft (see spacing_hook). */
      static const char * const longhands[] = {"text-spacing-trim", "text-autospace"};
      GMARK_CSS_Shorthand_Def shorthand;
      memset(&shorthand, 0, sizeof shorthand);
      shorthand.name = row->name;
      shorthand.grammar = row->grammar;
      shorthand.longhands = longhands;
      shorthand.longhand_count = 2;
      shorthand.hook = spacing_hook;
      shorthand.hook_user = &out->registry; /* the registry the hook parses the longhands' values with, which is there when the first declaration is read */
      shorthand.override = row->source == GVEC_SVG_SOURCE_OVERRIDDEN;
      memset(&result, 0, sizeof result);
      status = gmark_css_registry_register_shorthand(builder, &shorthand, &result);
      if (status != GMARK_CSS_OK) {
        gmark_css_registry_builder_free(builder);
        return translate(status);
      }
      continue;
    }
    GMARK_CSS_Property_Def def;
    memset(&def, 0, sizeof def);
    def.name = row->name;
    def.inherited = row->inherits;
    def.initial = row->initial;
    def.grammar = row->grammar;
    /* A grammar of keywords alone is its own computed value; anything else is computed by the types it is made of. */
    def.computed = strchr(row->grammar, '<') ? GMARK_CSS_COMPUTED_UNSPECIFIED : GMARK_CSS_COMPUTED_AS_SPECIFIED;
    def.override = row->source == GVEC_SVG_SOURCE_OVERRIDDEN;
    memset(&result, 0, sizeof result);
    status = gmark_css_registry_register_property(builder, &def, &result);
    if (status != GMARK_CSS_OK) {
      gmark_css_registry_builder_free(builder);
      return translate(status);
    }
  }
  /* Both browsers read `-webkit-clip-path` as a name of `clip-path`; the Compatibility Standard and the pinned data list no such alias. */
  memset(&result, 0, sizeof result);
  status = gmark_css_registry_register_alias(builder, "-webkit-clip-path", "clip-path", false, &result);
  if (status != GMARK_CSS_OK) {
    gmark_css_registry_builder_free(builder);
    return translate(status);
  }
  status = gmark_css_registry_freeze(builder, &out->registry, &result);
  if (status != GMARK_CSS_OK) {
    gmark_css_registry_builder_free(builder);
    return translate(status);
  }
  for (size_t i = 0; i < GVEC_SVG_PROP_COUNT; i++) {
    const gvec_svg_prop_row * row = &gvec_svg_prop_rows[i];
    GMARK_CSS_Property_Info info;
    GMARK_CSS_Property_Id id = gmark_css_registry_find_property(out->registry, row->name, strlen(row->name));
    GMARK_CSS_Property_Id reads = gmark_css_registry_find_property(out->registry, row->reads, strlen(row->reads));
    if (id == GMARK_CSS_PROPERTY_NONE || reads == GMARK_CSS_PROPERTY_NONE || !gmark_css_registry_property_info(out->registry, id, &info)) {
      /* The pin no longer has a property this library names: its generated layer changed under it. */
      gvec_svg_registry_free(out);
      return GVEC_ERR_INTERNAL;
    }
    /* The registered layer holds what the pin lacks and overrides what it has differently; the generated bit says which. */
    bool generated = (info.flags & GMARK_CSS_PROP_GENERATED) != 0;
    bool overrides = (info.flags & GMARK_CSS_PROP_OVERRIDE) != 0;
    bool ok = row->source == GVEC_SVG_SOURCE_GENERATED ? generated && !overrides
              : row->source == GVEC_SVG_SOURCE_REGISTERED ? !generated && !overrides
                                                           : overrides;
    if (!ok) {
      gvec_svg_registry_free(out);
      return GVEC_ERR_INTERNAL;
    }
    out->id[i] = gmark_css_registry_resolve_alias(out->registry, id);
    out->reads[i] = gmark_css_registry_resolve_alias(out->registry, reads);
  }
  out->color_scheme = gmark_css_registry_find_property(out->registry, "color-scheme", 12);
  if (out->color_scheme == GMARK_CSS_PROPERTY_NONE) {
    gvec_svg_registry_free(out);
    return GVEC_ERR_INTERNAL;
  }
  r = build_table(allocator, out);
  if (r != GVEC_OK) {
    gvec_svg_registry_free(out);
    return r;
  }
  return GVEC_OK;
}

void gvec_svg_registry_free(gvec_svg_registry * registry) {
  if (!registry) {
    return;
  }
  gmark_css_registry_free(registry->registry);
  gvec_free(registry->allocator, registry->rows);
  memset(registry, 0, sizeof *registry);
}
