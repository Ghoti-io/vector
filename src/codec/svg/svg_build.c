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
 * @file
 *
 * The build pass: the XML parser's tree into the typed document (svg_doc.h).
 */

#include <ghoti.io/vector/macros.h>

#include <stdlib.h>
#include <string.h>

#include <ghoti.io/cutil/safemath.h>
#include <ghoti.io/markup/tree.h>

#include "../../core/core_internal.h"
#include "svg_doc.h"

#define MAX_NAMES_NOTED 256

typedef struct build_ctx {
  GVEC_Svg_Document * doc;
  const gvec_svg_build_options * options;
  const GVEC_Limits * limits;
  GVEC_Diagnostics * diag;
  gvec_svg_parse_context parse;
  uint32_t next_order;
  uint32_t base_next;    ///< The order the next element has in the document as written (a build again).
  GVEC_Result error;
  const char * noted[MAX_NAMES_NOTED];
  size_t noted_count;
  bool noted_overflow;
  bool script_noted;
  bool animation_noted;
} build_ctx;

static const char * const k_units[] = {"userSpaceOnUse", "objectBoundingBox"};
static const char * const k_xml_space[] = {"default", "preserve"};
static const char * const k_spread[] = {"pad", "reflect", "repeat"};
static const char * const k_marker_units[] = {"userSpaceOnUse", "strokeWidth"};
static const char * const k_length_adjust[] = {"spacing", "spacingAndGlyphs"};
static const char * const k_method[] = {"align", "stretch"};
static const char * const k_side[] = {"left", "right"};
static const char * const k_spacing[] = {"auto", "exact"};
static const char * const k_zoom_pan[] = {"disable", "magnify"};

static void note(build_ctx * ctx, GVEC_Diag_Severity severity, GVEC_Diag_Code code, uint32_t detail, size_t line,
    size_t column, size_t offset, const char * element, const char * message) {
  gvec_diag_add(ctx->diag, severity, code, detail, line, column, offset, element, message);
}

/* True the first time a name is seen (up to a bound), so a notice is issued once per name. */
static bool first_time(build_ctx * ctx, const char * prefix, const char * name) {
  char key[160];
  size_t pl = strlen(prefix), nl = strlen(name);
  if (pl + nl + 1 > sizeof key) {
    return false;
  }
  memcpy(key, prefix, pl);
  memcpy(key + pl, name, nl + 1);
  for (size_t i = 0; i < ctx->noted_count; i++) {
    if (strcmp(ctx->noted[i], key) == 0) {
      return false;
    }
  }
  if (ctx->noted_count == MAX_NAMES_NOTED) {
    ctx->noted_overflow = true;
    return false;
  }
  char * copy = gvec_arena_strndup(&ctx->doc->arena, key, pl + nl);
  if (!copy) {
    ctx->error = GVEC_ERR_OOM;
    return false;
  }
  ctx->noted[ctx->noted_count++] = copy;
  return true;
}

static bool is_text_reader(GVEC_Svg_Kind kind) {
  switch (kind) {
  case GVEC_SVG_KIND_TITLE: case GVEC_SVG_KIND_DESC: case GVEC_SVG_KIND_STYLE: case GVEC_SVG_KIND_SCRIPT:
  case GVEC_SVG_KIND_TEXT: case GVEC_SVG_KIND_TSPAN: case GVEC_SVG_KIND_TEXT_PATH: case GVEC_SVG_KIND_A:
  case GVEC_SVG_KIND_FOREIGN_OBJECT: case GVEC_SVG_KIND_METADATA: case GVEC_SVG_KIND_FOREIGN:
  case GVEC_SVG_KIND_UNKNOWN:
    return true;
  default:
    return false;
  }
}

static bool is_animation(GVEC_Svg_Kind kind) {
  return kind == GVEC_SVG_KIND_ANIMATE || kind == GVEC_SVG_KIND_ANIMATE_MOTION ||
      kind == GVEC_SVG_KIND_ANIMATE_TRANSFORM || kind == GVEC_SVG_KIND_SET || kind == GVEC_SVG_KIND_DISCARD ||
      kind == GVEC_SVG_KIND_MPATH;
}

static const char * const * keywords_for(GVEC_Svg_Grammar g, size_t * count) {
#define K(table) (*count = sizeof table / sizeof table[0], table)
  switch (g) {
  case GVEC_SVG_GRAMMAR_ENUM_UNITS: return K(k_units);
  case GVEC_SVG_GRAMMAR_ENUM_XML_SPACE: return K(k_xml_space);
  case GVEC_SVG_GRAMMAR_ENUM_SPREAD: return K(k_spread);
  case GVEC_SVG_GRAMMAR_ENUM_MARKER_UNITS: return K(k_marker_units);
  case GVEC_SVG_GRAMMAR_ENUM_LENGTH_ADJUST: return K(k_length_adjust);
  case GVEC_SVG_GRAMMAR_ENUM_METHOD: return K(k_method);
  case GVEC_SVG_GRAMMAR_ENUM_SIDE: return K(k_side);
  case GVEC_SVG_GRAMMAR_ENUM_SPACING: return K(k_spacing);
  case GVEC_SVG_GRAMMAR_ENUM_ZOOM_PAN: return K(k_zoom_pan);
  default: return NULL;
  }
#undef K
}

/** Parse a TYPED attribute by its grammar into `a`; returns the parse status. */
static gvec_svg_parse_status parse_typed(gvec_svg_parse_context * parse, GVEC_Svg_Kind kind, GVEC_Svg_Attribute * a,
    GVEC_Svg_Grammar g, gvec_svg_parse_error * err) {
  const char * s = a->raw;
  size_t n = a->raw_length;
  gvec_svg_value * v = &a->value;
  (void) kind;
  size_t kcount = 0;
  const char * const * words = keywords_for(g, &kcount);
  if (words) {
    size_t index;
    gvec_svg_parse_status st = gvec_svg_parse_keyword(s, n, words, kcount, &index, err);
    if (st == GVEC_SVG_PARSE_OK) {
      v->keyword.index = index;
      v->keyword.word = words[index];
      a->value_kind = GVEC_SVG_VALUE_KEYWORD;
    }
    return st;
  }
  switch (g) {
  case GVEC_SVG_GRAMMAR_ID: {
    /* An id with white space in it is an author's error and an id all the same (DOM, "ID": any value but the empty string). */
    if (n == 0) {
      err->offset = 0;
      err->reason = "an id may not be empty";
      return GVEC_SVG_PARSE_INVALID;
    }
    v->string = a->raw;
    a->value_kind = GVEC_SVG_VALUE_STRING;
    return GVEC_SVG_PARSE_OK;
  }
  case GVEC_SVG_GRAMMAR_STRING:
    v->string = a->raw;
    a->value_kind = GVEC_SVG_VALUE_STRING;
    return GVEC_SVG_PARSE_OK;
  case GVEC_SVG_GRAMMAR_TABINDEX:
    a->value_kind = GVEC_SVG_VALUE_INTEGER;
    return gvec_svg_parse_integer(s, n, &v->integer, err);
  case GVEC_SVG_GRAMMAR_HREF: {
    gvec_svg_parse_status st = gvec_svg_parse_reference(s, n, parse, &v->reference, err);
    a->value_kind = GVEC_SVG_VALUE_REFERENCE;
    return st;
  }
  case GVEC_SVG_GRAMMAR_SYSTEM_LANGUAGE:
    a->value_kind = GVEC_SVG_VALUE_LANGUAGES;
    return gvec_svg_parse_language_list(s, n, parse, (const char ***) &v->languages.tags, &v->languages.count, err);
  case GVEC_SVG_GRAMMAR_REQUIRED_EXTENSIONS:
    a->value_kind = GVEC_SVG_VALUE_EXTENSIONS;
    return gvec_svg_parse_extension_list(s, n, &v->count);
  case GVEC_SVG_GRAMMAR_VIEWBOX:
    a->value_kind = GVEC_SVG_VALUE_VIEW_BOX;
    return gvec_svg_parse_view_box(s, n, &v->view_box, err);
  case GVEC_SVG_GRAMMAR_PAR:
    a->value_kind = GVEC_SVG_VALUE_PRESERVE_ASPECT_RATIO;
    return gvec_svg_parse_par(s, n, &v->par, err);
  case GVEC_SVG_GRAMMAR_NUMBER: {
    a->value_kind = GVEC_SVG_VALUE_NUMBER;
    gvec_svg_parse_status st = gvec_svg_parse_number(s, n, &v->number, err);
    if (st == GVEC_SVG_PARSE_OK && v->number < 0) {
      err->offset = 0;
      err->reason = "the number may not be negative";
      return GVEC_SVG_PARSE_INVALID;
    }
    return st;
  }
  case GVEC_SVG_GRAMMAR_LENGTH:
    a->value_kind = GVEC_SVG_VALUE_LENGTH;
    return gvec_svg_parse_length(s, n, &v->length, err);
  case GVEC_SVG_GRAMMAR_COORD_LIST:
    a->value_kind = GVEC_SVG_VALUE_LENGTH_LIST;
    return gvec_svg_parse_length_list(s, n, parse, &v->lengths, err);
  case GVEC_SVG_GRAMMAR_NUMBER_LIST:
    a->value_kind = GVEC_SVG_VALUE_NUMBER_LIST;
    return gvec_svg_parse_number_list(s, n, parse, &v->numbers, err);
  case GVEC_SVG_GRAMMAR_POINTS:
    a->value_kind = GVEC_SVG_VALUE_POINTS;
    return gvec_svg_parse_points(s, n, parse, &v->numbers, err);
  case GVEC_SVG_GRAMMAR_PATH_DATA:
    a->value_kind = GVEC_SVG_VALUE_PATH;
    return gvec_svg_parse_path(s, n, parse, &v->path, err);
  case GVEC_SVG_GRAMMAR_ORIENT:
    a->value_kind = GVEC_SVG_VALUE_ORIENT;
    return gvec_svg_parse_orient(s, n, &v->orient, err);
  case GVEC_SVG_GRAMMAR_OFFSET:
    a->value_kind = GVEC_SVG_VALUE_OFFSET;
    return gvec_svg_parse_offset(s, n, &v->number, err);
  case GVEC_SVG_GRAMMAR_REF_COORD:
    a->value_kind = GVEC_SVG_VALUE_LENGTH;
    return gvec_svg_parse_ref_coord(s, n, a->name[3] == 'X', &v->length, err);
  default:
    err->offset = 0;
    err->reason = "no grammar";
    return GVEC_SVG_PARSE_INVALID;
  }
}

gvec_svg_parse_status gvec_svg_type_value(gvec_svg_parse_context * parse, GVEC_Svg_Kind kind, const char * name, const char * raw,
    size_t length, GVEC_Svg_Attribute * out, gvec_svg_parse_error * err) {
  memset(out, 0, sizeof *out);
  out->name = name;
  out->raw = raw;
  out->raw_length = length;
  size_t nl = strlen(name);
  GVEC_Svg_Grammar g = gvec_svg_grammar_for(kind, name, nl);
  bool presentation = gvec_svg_is_presentation(kind, name, nl);
  out->presentation = presentation;
  if (presentation && strcmp(name, "d") == 0) {
    g = GVEC_SVG_GRAMMAR_PATH_DATA;
  }
  out->grammar = (uint8_t) g;
  err->offset = 0;
  err->reason = NULL;
  if (g == GVEC_SVG_GRAMMAR_NONE || g == GVEC_SVG_GRAMMAR_EVENT || g == GVEC_SVG_GRAMMAR_TRANSFORM || g == GVEC_SVG_GRAMMAR_RAW_ARIA ||
      g == GVEC_SVG_GRAMMAR_RAW_ANIM || g == GVEC_SVG_GRAMMAR_RAW_FILTER || (presentation && strcmp(name, "d") != 0) || strcmp(name, "style") == 0) {
    out->cls = GVEC_SVG_ATTR_RAW;
    return GVEC_SVG_PARSE_OK;
  }
  gvec_svg_parse_status st = parse_typed(parse, kind, out, g, err);
  out->cls = st == GVEC_SVG_PARSE_INVALID ? GVEC_SVG_ATTR_INVALID : GVEC_SVG_ATTR_TYPED;
  return st;
}

/** Fill `a` from the markup attribute; classify, parse, diagnose. */
static void build_attribute(build_ctx * ctx, GVEC_Svg_Element * e, const GMARK_Tree_Attribute * view,
    const GMARK_Tree_Location * where, GVEC_Svg_Attribute * a) {
  gvec_arena * arena = &ctx->doc->arena;
  const char * local = view->local;
  a->line = where ? (uint32_t) where->line : 0;
  a->column = where ? (uint32_t) where->column : 0;
  a->offset = where ? where->offset : 0;
  a->raw = gvec_arena_strndup(arena, view->value ? view->value : "", view->value_length);
  a->raw_length = view->value_length;
  if (!a->raw) {
    ctx->error = GVEC_ERR_OOM;
    return;
  }
  const char * name = local;
  bool foreign = false;
  if (view->ns && strcmp(view->ns, GVEC_XLINK_NS) == 0) {
    size_t l = strlen(local);
    char * joined = gvec_arena_alloc(arena, l + 7, 1);
    if (!joined) {
      ctx->error = GVEC_ERR_OOM;
      return;
    }
    memcpy(joined, "xlink:", 6);
    memcpy(joined + 6, local, l);
    name = joined;
  } else if (view->ns && strcmp(view->ns, GVEC_XML_NS) == 0) {
    size_t l = strlen(local);
    char * joined = gvec_arena_alloc(arena, l + 5, 1);
    if (!joined) {
      ctx->error = GVEC_ERR_OOM;
      return;
    }
    memcpy(joined, "xml:", 4);
    memcpy(joined + 4, local, l);
    name = joined;
  } else if (view->ns) {
    foreign = true;
    a->ns = gvec_arena_strndup(arena, view->ns, strlen(view->ns));
    if (!a->ns) {
      ctx->error = GVEC_ERR_OOM;
      return;
    }
  }
  a->name = gvec_arena_strndup(arena, name, strlen(name));
  if (!a->name) {
    ctx->error = GVEC_ERR_OOM;
    return;
  }
  a->cls = GVEC_SVG_ATTR_UNKNOWN;
  a->grammar = GVEC_SVG_GRAMMAR_NONE;
  size_t nl = strlen(a->name);
  if (foreign || e->kind == GVEC_SVG_KIND_FOREIGN) {
    return; /* Editor annotations and foreign content: kept, never interpreted, never diagnosed. */
  }
  GVEC_Svg_Grammar g = gvec_svg_grammar_for(e->kind, a->name, nl);
  bool presentation = gvec_svg_is_presentation(e->kind, a->name, nl);
  a->presentation = presentation;
  a->grammar = (uint8_t) g;
  if (g == GVEC_SVG_GRAMMAR_EVENT) {
    a->cls = GVEC_SVG_ATTR_SCRIPT;
    if (!ctx->script_noted) {
      ctx->script_noted = true;
      note(ctx, GVEC_DIAG_NOTICE, GVEC_DIAG_SCRIPT_IGNORED, 0, a->line, a->column, a->offset, e->name,
          "script is kept and never evaluated");
    }
    return;
  }
  if (strcmp(a->name, "style") == 0) {
    a->cls = GVEC_SVG_ATTR_PROPERTY;
    return;
  }
  if (presentation && strcmp(a->name, "d") != 0) {
    a->cls = GVEC_SVG_ATTR_PROPERTY;
    return;
  }
  if (presentation && strcmp(a->name, "d") == 0) {
    g = GVEC_SVG_GRAMMAR_PATH_DATA;
    a->grammar = (uint8_t) g;
  }
  if (g == GVEC_SVG_GRAMMAR_NONE) {
    if (strncmp(a->name, "data-", 5) == 0 || gvec_svg_is_legacy(a->name, nl)) {
      a->cls = GVEC_SVG_ATTR_RAW;
      return;
    }
    if (first_time(ctx, "a:", a->name)) {
      note(ctx, GVEC_DIAG_NOTICE, GVEC_DIAG_UNKNOWN_ATTRIBUTE, 0, a->line, a->column, a->offset, e->name,
          "SVG 2 defines no such attribute for this element; kept and ignored");
    }
    return;
  }
  if (g == GVEC_SVG_GRAMMAR_TRANSFORM) {
    a->cls = GVEC_SVG_ATTR_PROPERTY;
    return;
  }
  if (g == GVEC_SVG_GRAMMAR_RAW_ARIA || g == GVEC_SVG_GRAMMAR_RAW_ANIM || g == GVEC_SVG_GRAMMAR_RAW_FILTER) {
    a->cls = GVEC_SVG_ATTR_RAW;
    return;
  }
  gvec_svg_parse_error err = {0, NULL};
  gvec_svg_parse_status st = parse_typed(&ctx->parse, e->kind, a, g, &err);
  switch (st) {
  case GVEC_SVG_PARSE_OK:
    a->cls = GVEC_SVG_ATTR_TYPED;
    break;
  case GVEC_SVG_PARSE_PARTIAL:
  case GVEC_SVG_PARSE_LIMIT:
    a->cls = GVEC_SVG_ATTR_TYPED;
    a->partial = 1;
    a->error_offset = err.offset;
    a->error_reason = err.reason;
    note(ctx, GVEC_DIAG_WARNING, GVEC_DIAG_ATTRIBUTE_INVALID, (uint32_t) g, a->line, a->column, a->offset, e->name,
        err.reason ? err.reason : "the attribute is partly invalid");
    break;
  case GVEC_SVG_PARSE_OOM:
    ctx->error = GVEC_ERR_OOM;
    break;
  case GVEC_SVG_PARSE_INVALID:
  default:
    a->cls = GVEC_SVG_ATTR_INVALID;
    a->value_kind = GVEC_SVG_VALUE_NONE;
    a->error_offset = err.offset;
    a->error_reason = err.reason;
    note(ctx, GVEC_DIAG_WARNING, GVEC_DIAG_ATTRIBUTE_INVALID, (uint32_t) g, a->line, a->column, a->offset, e->name,
        err.reason ? err.reason : "the attribute is invalid");
    break;
  }
}

/* Whether an override names the markup attribute: by the name the document gives it. */
static bool override_names(const gvec_svg_override * o, const GMARK_Tree_Attribute * view) {
  const char * n = o->name;
  if (view->ns && strcmp(view->ns, GVEC_XLINK_NS) == 0) {
    return strncmp(n, "xlink:", 6) == 0 && strcmp(n + 6, view->local) == 0;
  }
  if (view->ns && strcmp(view->ns, GVEC_XML_NS) == 0) {
    return strncmp(n, "xml:", 4) == 0 && strcmp(n + 4, view->local) == 0;
  }
  return !view->ns && strcmp(n, view->local) == 0;
}

static void append_node(GVEC_Svg_Element * parent, GVEC_Svg_Node * node) {
  node->parent = parent;
  if (parent->last_node) {
    parent->last_node->next = node;
  } else {
    parent->first_node = node;
  }
  parent->last_node = node;
}

static bool all_wsp(const char * s, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (!gvec_svg_is_wsp((unsigned char) s[i])) {
      return false;
    }
  }
  return true;
}

static GVEC_Svg_Element * build_element(build_ctx * ctx, const GMARK_Tree_Node * mnode, GVEC_Svg_Element * parent,
    uint32_t ordinal);

static void build_children(build_ctx * ctx, const GMARK_Tree_Node * mnode, GVEC_Svg_Element * e) {
  uint32_t ordinals[GVEC_SVG_KIND_COUNT];
  memset(ordinals, 0, sizeof ordinals);
  for (const GMARK_Tree_Node * child = gmark_tree_node_first_child(mnode); child && !ctx->error;
       child = gmark_tree_node_next_sibling(child)) {
    GMARK_Tree_Kind k = gmark_tree_node_kind(child);
    if (k == GMARK_TREE_KIND_ELEMENT) {
      /* The ordinal is among the siblings of the same kind, which needs the kind first. */
      const char * ns = gmark_tree_element_namespace(child);
      const char * local = gmark_tree_element_local_name(child);
      GVEC_Svg_Kind kind = GVEC_SVG_KIND_FOREIGN;
      if (ns && strcmp(ns, GVEC_SVG_NS) == 0) {
        kind = gvec_svg_kind_find(local, strlen(local));
      }
      build_element(ctx, child, e, ordinals[kind]++);
    } else if (k == GMARK_TREE_KIND_TEXT || k == GMARK_TREE_KIND_CDATA) {
      size_t length = 0;
      const char * data = gmark_tree_node_data(child, &length);
      if (!data || length == 0) {
        continue;
      }
      if (!is_text_reader(e->kind) && all_wsp(data, length)) {
        continue;
      }
      size_t total;
      if (!gcu_safe_add_size(ctx->doc->text_bytes, length, &total) || total > ctx->limits->max_text_bytes) {
        GMARK_Tree_Location where;
        memset(&where, 0, sizeof where);
        gmark_tree_node_location(child, &where);
        note(ctx, GVEC_DIAG_ERROR, GVEC_DIAG_LIMIT, GVEC_LIMIT_TEXT_BYTES, where.line, where.column, where.offset,
            e->name, "the document has more character data than max_text_bytes");
        ctx->error = GVEC_ERR_LIMIT;
        return;
      }
      ctx->doc->text_bytes = total;
      GVEC_Svg_Node * t = gvec_arena_alloc(&ctx->doc->arena, sizeof *t, 8);
      char * copy = gvec_arena_strndup(&ctx->doc->arena, data, length);
      if (!t || !copy) {
        ctx->error = GVEC_ERR_OOM;
        return;
      }
      GMARK_Tree_Location where;
      memset(&where, 0, sizeof where);
      gmark_tree_node_location(child, &where);
      t->is_element = 0;
      t->text = copy;
      t->text_length = length;
      t->line = (uint32_t) where.line;
      t->column = (uint32_t) where.column;
      t->offset = where.offset;
      append_node(e, t);
    }
  }
}

static GVEC_Svg_Element * build_element(build_ctx * ctx, const GMARK_Tree_Node * mnode, GVEC_Svg_Element * parent,
    uint32_t ordinal) {
  gvec_arena * arena = &ctx->doc->arena;
  const gvec_svg_rebuild * rebuild = ctx->options->rebuild;
  uint32_t base = ctx->base_next++;
  if (rebuild && rebuild->discarded && rebuild->discarded[base]) {
    /* Discarded with its subtree: the orders of the document as written move past them, the ordinal of its kind stays used. */
    ctx->base_next += rebuild->subtree[base] - 1;
    return NULL;
  }
  GVEC_Svg_Element * e = gvec_arena_alloc(arena, sizeof *e, 8);
  if (!e) {
    ctx->error = GVEC_ERR_OOM;
    return NULL;
  }
  const char * ns = gmark_tree_element_namespace(mnode);
  const char * local = gmark_tree_element_local_name(mnode);
  GMARK_Tree_Location where;
  memset(&where, 0, sizeof where);
  gmark_tree_node_location(mnode, &where);
  e->node.is_element = 1;
  e->node.element = e;
  e->node.line = (uint32_t) where.line;
  e->node.column = (uint32_t) where.column;
  e->node.offset = where.offset;
  e->kind = GVEC_SVG_KIND_FOREIGN;
  if (ns && strcmp(ns, GVEC_SVG_NS) == 0) {
    e->kind = gvec_svg_kind_find(local, strlen(local));
  }
  e->ns = ns ? gvec_arena_strndup(arena, ns, strlen(ns)) : NULL;
  e->name = gvec_arena_strndup(arena, local, strlen(local));
  if ((ns && !e->ns) || !e->name) {
    ctx->error = GVEC_ERR_OOM;
    return NULL;
  }
  if (e->kind == GVEC_SVG_KIND_FOREIGN_OBJECT) {
    ctx->doc->has_foreign_object = true;
  }
  e->order = ctx->next_order++;
  e->handle.element = e;
  ctx->doc->elements[e->order] = e;
  if (parent) {
    append_node(parent, &e->node);
  }
  if (e->kind == GVEC_SVG_KIND_UNKNOWN && first_time(ctx, "e:", e->name)) {
    note(ctx, GVEC_DIAG_NOTICE, GVEC_DIAG_UNKNOWN_ELEMENT, 0, where.line, where.column, where.offset, e->name,
        "SVG 2 defines no such element; kept and not rendered");
  }
  if (is_animation(e->kind) && !ctx->animation_noted) {
    ctx->animation_noted = true;
    ctx->doc->has_animation = true;
    note(ctx, GVEC_DIAG_NOTICE, GVEC_DIAG_ANIMATION_NOT_APPLIED, 0, where.line, where.column, where.offset, e->name,
        "animation is applied only by a lowering at a time (GVEC_LOWER_ANIMATED); a static lowering draws the values as written");
  }
  if (e->kind == GVEC_SVG_KIND_SCRIPT && !ctx->script_noted) {
    ctx->script_noted = true;
    ctx->doc->has_script = true;
    note(ctx, GVEC_DIAG_NOTICE, GVEC_DIAG_SCRIPT_IGNORED, 0, where.line, where.column, where.offset, e->name,
        "script is kept and never evaluated");
  }
  /* Attributes. */
  size_t total = gmark_tree_element_attribute_count(mnode);
  size_t kept = 0;
  /* A build again: the overrides of this element (the ones the markup has replace its value; the others are added). */
  const gvec_svg_override * ov = NULL;
  size_t ov_count = 0;
  /* A rebuild with no override (only discards, or animations not yet begun) has a null list, which no offset may be added to. */
  if (rebuild && rebuild->override_count == 0 && rebuild->from_base) {
    rebuild->from_base[base] = e;
  } else if (rebuild) {
    size_t lo = 0, hi = rebuild->override_count;
    while (lo < hi) {
      size_t mid = lo + (hi - lo) / 2;
      if (rebuild->overrides[mid].element < base) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    ov = rebuild->overrides + lo;
    while (lo + ov_count < rebuild->override_count && ov[ov_count].element == base) {
      ov_count++;
    }
    if (rebuild->from_base) {
      rebuild->from_base[base] = e;
    }
  }
  if (base == 0 && ctx->options->view_count) {
    /* The root takes the selected view's attributes; an animation's own value of one of them is above the view's. */
    gvec_svg_override * merged = gvec_arena_array(arena, ov_count + ctx->options->view_count, sizeof *merged, 8);
    if (!merged) {
      ctx->error = GVEC_ERR_OOM;
      return NULL;
    }
    size_t n = 0;
    for (; n < ov_count; n++) {
      merged[n] = ov[n];
    }
    for (size_t v = 0; v < ctx->options->view_count; v++) {
      size_t k = 0;
      while (k < ov_count && strcmp(ov[k].name, ctx->options->view[v].name) != 0) {
        k++;
      }
      if (k == ov_count) {
        merged[n++] = ctx->options->view[v];
      }
    }
    ov = merged;
    ov_count = n;
  }
  bool * ov_used = ov_count ? gvec_arena_array(arena, ov_count, sizeof *ov_used, 1) : NULL;
  if (ov_count && !ov_used) {
    ctx->error = GVEC_ERR_OOM;
    return NULL;
  }
  if (ov_used) {
    memset(ov_used, 0, ov_count * sizeof *ov_used);
  }
  size_t capacity = total + ov_count;
  GVEC_Svg_Attribute * attributes = capacity ? gvec_arena_array(arena, capacity, sizeof(GVEC_Svg_Attribute), 8) : NULL;
  if (capacity && !attributes) {
    ctx->error = GVEC_ERR_OOM;
    return NULL;
  }
  for (size_t i = 0; i < total && !ctx->error; i++) {
    GMARK_Tree_Attribute view;
    if (gmark_tree_element_attribute_at(mnode, i, &view) != GMARK_TREE_OK) {
      continue;
    }
    if ((view.ns && strcmp(view.ns, GVEC_XMLNS_NS) == 0) || (!view.ns && strcmp(view.local, "xmlns") == 0)) {
      continue; /* A namespace declaration, not an attribute. */
    }
    GMARK_Tree_Location at;
    memset(&at, 0, sizeof at);
    bool have = gmark_tree_element_attribute_location(mnode, i, &at);
    for (size_t k = 0; k < ov_count; k++) {
      if (!ov_used[k] && override_names(&ov[k], &view)) {
        ov_used[k] = true;
        view.value = ov[k].value;
        view.value_length = ov[k].length;
        break;
      }
    }
    GVEC_Svg_Attribute * a = &attributes[kept];
    memset(a, 0, sizeof *a);
    build_attribute(ctx, e, &view, have ? &at : NULL, a);
    kept++;
    if (a->cls == GVEC_SVG_ATTR_TYPED && a->grammar == GVEC_SVG_GRAMMAR_ID && !e->id) {
      e->id = a->raw;
      if (ctx->options->target && strcmp(a->raw, ctx->options->target) == 0) {
        e->flags |= GVEC_SVG_ELEMENT_TARGET;
      }
    }
    if (a->cls == GVEC_SVG_ATTR_TYPED && a->grammar == GVEC_SVG_GRAMMAR_HREF && a->value.reference.kind != GVEC_SVG_REF_EMPTY) {
      if (strcmp(a->name, "href") == 0 || !e->href) {
        e->href = a;
      }
    }
  }
  for (size_t k = 0; k < ov_count && !ctx->error; k++) {
    if (ov_used[k]) {
      continue;
    }
    GMARK_Tree_Attribute view;
    memset(&view, 0, sizeof view);
    const char * name = ov[k].name;
    if (strncmp(name, "xlink:", 6) == 0) {
      view.ns = GVEC_XLINK_NS;
      view.local = name + 6;
    } else if (strncmp(name, "xml:", 4) == 0) {
      view.ns = GVEC_XML_NS;
      view.local = name + 4;
    } else {
      view.local = name;
    }
    view.value = ov[k].value;
    view.value_length = ov[k].length;
    GVEC_Svg_Attribute * a = &attributes[kept];
    memset(a, 0, sizeof *a);
    build_attribute(ctx, e, &view, NULL, a);
    kept++;
    if (a->cls == GVEC_SVG_ATTR_TYPED && a->grammar == GVEC_SVG_GRAMMAR_HREF && a->value.reference.kind != GVEC_SVG_REF_EMPTY) {
      if (strcmp(a->name, "href") == 0 || !e->href) {
        e->href = a;
      }
    }
  }
  e->attributes = attributes;
  e->attribute_count = kept;
  if (ctx->error) {
    return NULL;
  }
  /* The key, from the parent's. */
  e->key = gvec_svg_key_for(parent ? parent->key : 0, e->id, e->kind, e->ns, e->name, ordinal);
  build_children(ctx, mnode, e);
  e->subtree_size = ctx->next_order - e->order;
  return ctx->error ? NULL : e;
}

static int compare_ids(const void * pa, const void * pb) {
  const gvec_svg_id_entry * a = pa;
  const gvec_svg_id_entry * b = pb;
  int c = strcmp(a->id, b->id);
  if (c != 0) {
    return c;
  }
  return a->element->order < b->element->order ? -1 : a->element->order > b->element->order ? 1 : 0;
}

static GVEC_Result index_ids(build_ctx * ctx) {
  GVEC_Svg_Document * doc = ctx->doc;
  size_t count = 0;
  for (size_t i = 0; i < doc->element_count; i++) {
    if (doc->elements[i]->id) {
      count++;
    }
  }
  if (count == 0) {
    return GVEC_OK;
  }
  gvec_svg_id_entry * all = gvec_arena_array(&doc->arena, count, sizeof *all, 8);
  if (!all) {
    return GVEC_ERR_OOM;
  }
  size_t at = 0;
  for (size_t i = 0; i < doc->element_count; i++) {
    if (doc->elements[i]->id) {
      all[at].id = doc->elements[i]->id;
      all[at].element = doc->elements[i];
      at++;
    }
  }
  qsort(all, count, sizeof *all, compare_ids);
  /* The first in document order wins; later ones are diagnosed and dropped from the index. */
  size_t kept = 0;
  for (size_t i = 0; i < count; i++) {
    if (kept > 0 && strcmp(all[kept - 1].id, all[i].id) == 0) {
      GVEC_Svg_Element * dup = all[i].element;
      note(ctx, GVEC_DIAG_WARNING, GVEC_DIAG_DUPLICATE_ID, 0, dup->node.line, dup->node.column, dup->node.offset, dup->name,
          "this id is already used earlier in the document; the first one wins");
      continue;
    }
    all[kept++] = all[i];
  }
  doc->ids = all;
  doc->id_count = kept;
  return GVEC_OK;
}

/* Make every key distinct: a later element whose key an earlier one holds is re-keyed, deterministically. */
static GVEC_Result unique_keys(GVEC_Svg_Document * doc) {
  size_t slots = 16;
  while (slots < doc->element_count * 2) {
    slots <<= 1;
  }
  uint64_t * table = gvec_arena_array(&doc->arena, slots, sizeof(uint64_t), 8);
  uint8_t * used = gvec_arena_array(&doc->arena, slots, 1, 1);
  if (!table || !used) {
    return GVEC_ERR_OOM;
  }
  for (size_t i = 0; i < doc->element_count; i++) {
    GVEC_Svg_Element * e = doc->elements[i];
    uint32_t attempt = 0;
    for (;;) {
      size_t slot = (size_t) (e->key & (slots - 1));
      bool clash = false;
      while (used[slot]) {
        if (table[slot] == e->key) {
          clash = true;
          break;
        }
        slot = (slot + 1) & (slots - 1);
      }
      if (!clash) {
        used[slot] = 1;
        table[slot] = e->key;
        break;
      }
      e->flags |= GVEC_SVG_ELEMENT_KEY_COLLISION;
      e->key = gvec_svg_key_rehash(e->key, ++attempt);
    }
  }
  return GVEC_OK;
}

GVEC_Result gvec_svg_build(const void * markup_root, size_t element_count, const gvec_svg_build_options * options,
    const GVEC_Allocator * allocator, GVEC_Diagnostics * diagnostics, GVEC_Svg_Document ** out) {
  GVEC_Svg_Document * doc = gvec_alloc(allocator, sizeof *doc);
  if (!doc) {
    return GVEC_ERR_OOM;
  }
  memset(doc, 0, sizeof *doc);
  doc->allocator = allocator;
  doc->viewport_width = options->viewport_width > 0 ? options->viewport_width : GVEC_DEFAULT_VIEWPORT_WIDTH;
  doc->viewport_height = options->viewport_height > 0 ? options->viewport_height : GVEC_DEFAULT_VIEWPORT_HEIGHT;
  doc->unit_width = options->unit_width > 0 ? options->unit_width : doc->viewport_width;
  doc->unit_height = options->unit_height > 0 ? options->unit_height : doc->viewport_height;
  doc->color_scheme = options->color_scheme;
  doc->limits = *options->limits;
  gvec_arena_init(&doc->arena, allocator);
  build_ctx ctx;
  memset(&ctx, 0, sizeof ctx);
  ctx.doc = doc;
  ctx.options = options;
  ctx.limits = options->limits;
  ctx.diag = diagnostics;
  ctx.parse.arena = &doc->arena;
  ctx.parse.allocator = allocator;
  ctx.parse.max_list_items = options->limits->max_list_items;
  ctx.parse.max_path_segments = options->limits->max_path_segments;
  doc->elements = gvec_arena_array(&doc->arena, element_count ? element_count : 1, sizeof(GVEC_Svg_Element *), 8);
  if (!doc->elements) {
    gvec_svg_document_free(doc);
    return GVEC_ERR_OOM;
  }
  doc->element_count = element_count;
  doc->root = build_element(&ctx, (const GMARK_Tree_Node *) markup_root, NULL, 0);
  GVEC_Result r = ctx.error;
  if (r == GVEC_OK && doc->root) {
    doc->element_count = ctx.next_order;
    r = unique_keys(doc);
    if (r == GVEC_OK) {
      r = index_ids(&ctx);
    }
  } else if (r == GVEC_OK) {
    r = GVEC_ERR_INTERNAL;
  }
  if (ctx.noted_overflow) {
    note(&ctx, GVEC_DIAG_NOTICE, GVEC_DIAG_UNKNOWN_ATTRIBUTE, 0, 0, 0, 0, NULL,
        "more unknown names than are listed individually; the rest are kept without a notice");
  }
  if (r != GVEC_OK) {
    gvec_svg_document_free(doc);
    return r;
  }
  *out = doc;
  return GVEC_OK;
}

/** A copy of the `count` strings of `list` in the document's arena; NULL when memory ends. */
static const char * const * copy_strings(GVEC_Svg_Document * document, const char * const * list, size_t count) {
  const char ** copy = gvec_arena_array(&document->arena, count, sizeof *copy, 8);
  for (size_t i = 0; copy && i < count; i++) {
    copy[i] = gvec_arena_strndup(&document->arena, list[i], strlen(list[i]));
    if (!copy[i]) {
      return NULL;
    }
  }
  return copy;
}

GVEC_Result gvec_svg_keep_markup(GVEC_Svg_Document * document, void * tree, const void * root, size_t elements,
    const gvec_svg_build_options * options) {
  const void ** nodes = gvec_arena_array(&document->arena, elements ? elements : 1, sizeof *nodes, 8);
  if (!nodes) {
    return GVEC_ERR_OOM;
  }
  memset(nodes, 0, (elements ? elements : 1) * sizeof *nodes);
  size_t n = 0;
  for (const GMARK_Tree_Node * node = root; node && n < elements; node = gmark_tree_node_next_in_order(root, node, false)) {
    if (gmark_tree_node_kind(node) == GMARK_TREE_KIND_ELEMENT) {
      nodes[n++] = node;
    }
  }
  if (options->languages && options->language_count) {
    document->languages = copy_strings(document, options->languages, options->language_count);
    if (!document->languages) {
      return GVEC_ERR_OOM;
    }
    document->language_count = options->language_count;
  }
  if (options->extension_count) {
    document->extensions = copy_strings(document, options->extensions, options->extension_count);
    if (!document->extensions) {
      return GVEC_ERR_OOM;
    }
    document->extension_count = options->extension_count;
  }
  document->markup = tree;
  document->markup_root = root;
  document->markup_nodes = nodes;
  document->markup_elements = elements;
  return GVEC_OK;
}

void gvec_svg_document_free(GVEC_Svg_Document * document) {
  if (!document) {
    return;
  }
  const GVEC_Allocator * allocator = document->allocator;
  if (document->markup) {
    gmark_tree_document_free((GMARK_Tree_Document *) document->markup);
  }
  gvec_anim_state_free(document->anim, allocator);
  gvec_arena_destroy(&document->arena);
  gvec_free(allocator, document);
}
