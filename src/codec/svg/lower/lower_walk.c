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
 * @file lower_walk.c
 *
 * The walk (P1, P5 to P8): it visits every element in the context it is drawn in, decides what is drawn or refused, and builds
 * the drawing tree the emitters record. It reads the typed document and the used values of the style layer, and nothing else
 * (D-B): no XML, no CSS text.
 */

#include <ghoti.io/vector/macros.h>

#include <string.h>
#include <strings.h>

#include <ghoti.io/cutil/safemath.h>

#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-scene/glyph.h>

#include "../../../codec/codec_internal.h"
#include "../animate/anim_internal.h"
#include "../style/svg_style.h"
#include "../svg_internal.h"
#include "lower_internal.h"

//-----------------------------------------------------------------------------
// The context
//-----------------------------------------------------------------------------

uint64_t gvec_lw_key(uint64_t element_key, uint64_t chain, gvec_lw_role role) {
  uint8_t buf[24];
  uint64_t parts[3] = {element_key, chain, (uint64_t) role};
  for (int p = 0; p < 3; p++) {
    for (int i = 0; i < 8; i++) {
      buf[p * 8 + i] = (uint8_t) (parts[p] >> (8 * i));
    }
  }
  return gvec_svg_hash64(buf, sizeof buf);
}

bool gvec_lw_compose(const GSHGEOM_Map * outer, const GSHGEOM_Map * inner, GSHGEOM_Map * out) {
  GSHGEOM_Map product;
  if (gshgeom_map_compose(outer, inner, &product) != GSHGEOM_OK) {
    return false;
  }
  return gvec_lw_normal(&product, out);
}

bool gvec_lw_invert(const GSHGEOM_Map * map, GSHGEOM_Map * out) {
  double a = map->m[0][0], b = map->m[0][1], c = map->m[1][0], d = map->m[1][1];
  double det = a * d - b * c;
  if (!(det != 0) || det - det != 0) {
    return false;
  }
  const double linear[4] = {d / det, -b / det, -c / det, a / det};
  const double shift[2] = {-(linear[0] * map->t[0] + linear[1] * map->t[1]), -(linear[2] * map->t[0] + linear[3] * map->t[1])};
  GSHGEOM_Map inverse;
  return gshgeom_map_from_matrix(2, linear, shift, &inverse) == GSHGEOM_OK && gvec_lw_normal(&inverse, out);
}

bool gvec_lw_normal(const GSHGEOM_Map * map, GSHGEOM_Map * out) {
  GSHGEOM_Map identity;
  if (gshgeom_map_identity(2, &identity) != GSHGEOM_OK) {
    return false;
  }
  /* The version of a retained scene composes every item with the maps of the groups above it, which are identities here, and a
   * product has no negative zero. Doing the same here, once, is what makes the list that is recorded and the list that is
   * emitted equal in every bit. */
  return gshgeom_map_compose(&identity, map, out) == GSHGEOM_OK;
}

gvec_lw_node * gvec_lw_new_node(gvec_lw_ctx * ctx, gvec_lw_kind kind) {
  gvec_lw_node * node = gvec_arena_alloc(&ctx->arena, sizeof *node, 8);
  if (!node) {
    return NULL;
  }
  node->kind = kind;
  node->opacity = 1;
  node->site = GVEC_LW_NO_SITE;
  switch (kind) {
  case GVEC_LW_FILL:
  case GVEC_LW_STROKE:
    node->items = node->weight = node->nodes = node->occurrences = 1;
    break;
  case GVEC_LW_GROUP:
  case GVEC_LW_CLIP:
    node->items = node->weight = 2; /* a push and a pop */
    node->nodes = node->occurrences = 1;
    break;
  case GVEC_LW_USE:
    node->items = 1;
    node->weight = 1;
    node->nodes = 2; /* the hidden container and the instance */
    node->occurrences = 2; /* the instance, and its target drawn through it */
    break;
  }
  node->container_site = GVEC_LW_NO_SITE;
  if (gshgeom_map_identity(2, &node->map) != GSHGEOM_OK) {
    return NULL;
  }
  return node;
}

static size_t saturating_add(size_t a, size_t b) {
  return a > SIZE_MAX - b ? SIZE_MAX : a + b;
}

/* Whether `parent` can take `count` more children of the given totals without the tree leaving the scene's limits. */
static bool room(const gvec_lw_ctx * ctx, const gvec_lw_node * parent, size_t weight, size_t occurrences, size_t nodes, size_t items) {
  bool fits = saturating_add(parent->weight, weight) <= ctx->caps.expansion &&
              saturating_add(parent->occurrences, occurrences) <= ctx->caps.expansion &&
              saturating_add(parent->nodes, nodes) <= ctx->caps.nodes;
  /* The items of a list are known where the list begins: at the root, and in a picture. */
  if (parent == &ctx->root) {
    fits = fits && saturating_add(parent->items, items) <= ctx->caps.list_items;
  }
  else if (parent->kind == GVEC_LW_USE) {
    fits = fits && saturating_add(parent->inner_items, items) <= ctx->caps.list_items;
  }
  return fits;
}

static void link_child(gvec_lw_node * parent, gvec_lw_node * child) {
  if (parent->last) {
    parent->last->next = child;
  }
  else {
    parent->first = child;
  }
  parent->last = child;
  parent->weight = saturating_add(parent->weight, child->weight);
  parent->occurrences = saturating_add(parent->occurrences, child->occurrences);
  parent->nodes = saturating_add(parent->nodes, child->nodes);
  if (parent->kind == GVEC_LW_USE) {
    parent->inner_items = saturating_add(parent->inner_items, child->items);
  }
  else {
    parent->items = saturating_add(parent->items, child->items);
  }
  parent->content = parent->content || child->content;
}

static const GVEC_Svg_Element * site_element(const gvec_lw_ctx * ctx, uint32_t site);

GVEC_Result gvec_lw_append(gvec_lw_ctx * ctx, gvec_lw_node * parent, gvec_lw_node * child) {
  if (!room(ctx, parent, child->weight, child->occurrences, child->nodes, child->items)) {
    const GVEC_Svg_Element * element = child->site != GVEC_LW_NO_SITE ? site_element(ctx, child->site) : NULL;
    return element ? gvec_lw_refuse(ctx, element, GVEC_LOWER_LIMIT, "the drawing is larger than the scene's limits allow") : GVEC_OK;
  }
  link_child(parent, child);
  return GVEC_OK;
}

GVEC_Result gvec_lw_append_pair(gvec_lw_ctx * ctx, gvec_lw_node * parent, gvec_lw_node * first, gvec_lw_node * second) {
  if (!room(ctx, parent, saturating_add(first->weight, second->weight), saturating_add(first->occurrences, second->occurrences),
          saturating_add(first->nodes, second->nodes), saturating_add(first->items, second->items))) {
    const GVEC_Svg_Element * element = first->site != GVEC_LW_NO_SITE ? site_element(ctx, first->site) : NULL;
    return element ? gvec_lw_refuse(ctx, element, GVEC_LOWER_LIMIT, "the drawing is larger than the scene's limits allow") : GVEC_OK;
  }
  link_child(parent, first);
  link_child(parent, second);
  return GVEC_OK;
}

GVEC_Result gvec_lw_append_all(gvec_lw_ctx * ctx, gvec_lw_node * parent, gvec_lw_node * const * nodes, size_t count) {
  size_t weight = 0, occurrences = 0, node_count = 0, items = 0;
  for (size_t i = 0; i < count; i++) {
    weight = saturating_add(weight, nodes[i]->weight);
    occurrences = saturating_add(occurrences, nodes[i]->occurrences);
    node_count = saturating_add(node_count, nodes[i]->nodes);
    items = saturating_add(items, nodes[i]->items);
  }
  if (!room(ctx, parent, weight, occurrences, node_count, items)) {
    const GVEC_Svg_Element * element = count && nodes[0]->site != GVEC_LW_NO_SITE ? site_element(ctx, nodes[0]->site) : NULL;
    return element ? gvec_lw_refuse(ctx, element, GVEC_LOWER_LIMIT, "the drawing is larger than the scene's limits allow") : GVEC_OK;
  }
  for (size_t i = 0; i < count; i++) {
    link_child(parent, nodes[i]);
  }
  return GVEC_OK;
}

/* The element a node's site names: a lowering of an SVG image's document records its nodes' sites in the lowering of the document that
 * names it, at the `image` element. */
static const GVEC_Svg_Element * site_element(const gvec_lw_ctx * ctx, uint32_t site) {
  return ctx->parent ? site_element(ctx->parent, site) : ctx->sites[site].element;
}

uint32_t gvec_lw_new_site(gvec_lw_ctx * ctx, const GVEC_Svg_Element * element, uint64_t key) {
  if (ctx->parent) {
    (void) element;
    return gvec_lw_new_site(ctx->parent, ctx->parent_element, key);
  }
  if (ctx->site_count == ctx->site_capacity) {
    size_t capacity = ctx->site_capacity ? ctx->site_capacity * 2 : 64, bytes;
    if (capacity > UINT32_MAX - 1 || !gcu_safe_mul_size(capacity, sizeof *ctx->sites, &bytes)) {
      return GVEC_LW_NO_SITE;
    }
    void * fresh = gvec_realloc(ctx->allocator, ctx->sites, bytes);
    if (!fresh) {
      return GVEC_LW_NO_SITE;
    }
    ctx->sites = fresh;
    ctx->site_capacity = capacity;
  }
  gvec_lw_site * site = &ctx->sites[ctx->site_count];
  /* A trace outlives the lowering, and with it the animated document: a site names the element as written. */
  site->element = ctx->animated ? gvec_anim_written_element(ctx->document, element) : element;
  site->key = key;
  site->use_depth = ctx->use_depth;
  return (uint32_t) ctx->site_count++;
}

GVEC_Result gvec_lw_hold(gvec_lw_ctx * ctx, const GSHSCENE_Resource * resource) {
  if (ctx->held_count == ctx->held_capacity) {
    size_t capacity = ctx->held_capacity ? ctx->held_capacity * 2 : 32, bytes;
    if (!gcu_safe_mul_size(capacity, sizeof *ctx->held, &bytes)) {
      gshscene_resource_release(resource);
      return GVEC_ERR_OOM;
    }
    void * fresh = gvec_realloc(ctx->allocator, (void *) ctx->held, bytes);
    if (!fresh) {
      gshscene_resource_release(resource);
      return GVEC_ERR_OOM;
    }
    ctx->held = fresh;
    ctx->held_capacity = capacity;
  }
  ctx->held[ctx->held_count++] = resource;
  return GVEC_OK;
}

/* Whether a document may have an `@font-face` rule: only a sheet of its own has one. */
static bool has_sheet(const GVEC_Svg_Document * document) {
  for (size_t i = 0; i < document->element_count; i++) {
    if (document->elements[i]->kind == GVEC_SVG_KIND_STYLE) {
      return true;
    }
  }
  return false;
}

GVEC_Result gvec_lw_begin(gvec_lw_ctx * ctx, const GVEC_Doc * doc, const GVEC_Lower_Options * options, GSHSCENE_Store * store,
    GVEC_Diagnostics * diagnostics) {
  return gvec_lw_begin_in(ctx, doc, options, store, diagnostics, NULL, options ? options->base_uri : NULL, true);
}

GVEC_Result gvec_lw_begin_in(gvec_lw_ctx * ctx, const GVEC_Doc * doc, const GVEC_Lower_Options * options, GSHSCENE_Store * store,
    GVEC_Diagnostics * diagnostics, gvec_lw_ctx * parent, const char * base, bool animate) {
  memset(ctx, 0, sizeof *ctx);
  ctx->doc = doc;
  ctx->document = gvec_svg_document(doc);
  if (!ctx->document || !store) {
    return GVEC_ERR_INVALID;
  }
  const bool timed = options && (options->flags & GVEC_LOWER_ANIMATED);
  const bool animated = animate && (timed || ctx->document->has_time);
  double t = timed ? options->animation_time_ms : 0;
  if (animated) {
    if (!(t >= 0) || t - t != 0) {
      return GVEC_ERR_INVALID;
    }
    if (ctx->document->has_time) {
      t += ctx->document->time_begin * 1000;
      t = t < ctx->document->time_end * 1000 ? t : ctx->document->time_end * 1000;
    }
    /* The document at the time (design A1 to A12); past max_animation_intervals it is reported and drawn without its animation. */
    GVEC_Result ar = gvec_svg_animate(ctx->document, t, diagnostics, &ctx->animated);
    if (ar == GVEC_ERR_OOM) {
      return ar;
    }
    if (ctx->animated) {
      ctx->document = ctx->animated;
    }
    ctx->animation_live = ar == GVEC_OK;
  }
  ctx->allocator = doc->allocator;
  ctx->diagnostics = diagnostics;
  ctx->options = options;
  ctx->store = store;
  if (parent) {
    ctx->res = parent->res;
    ctx->res_depth = parent->res_depth + 1;
  }
  else {
    gvec_res_init(&ctx->res_own, ctx->allocator, options);
    ctx->res = &ctx->res_own;
  }
  ctx->base = base;
  if (gshgeom_map_identity(2, &ctx->to_host) != GSHGEOM_OK) {
    return GVEC_ERR_INTERNAL;
  }
  if (options) {
    ctx->scene_allocator = options->scene_allocator;
    ctx->scene_limits = options->scene_limits;
    ctx->tracing = options->trace != NULL;
  }
  gvec_arena_init(&ctx->arena, ctx->allocator);
  ctx->max_depth = ctx->document->limits.max_depth;
  {
    GSHSCENE_Limits defaults;
    gshscene_limits_default(&defaults);
    const GSHSCENE_Limits * given = ctx->scene_limits;
#define GVEC_LW_CAP(field) (given && given->field ? given->field : defaults.field)
    ctx->caps.node_depth = GVEC_LW_CAP(max_node_depth);
    ctx->caps.open = GVEC_LW_CAP(max_depth);
    ctx->caps.picture_depth = GVEC_LW_CAP(max_picture_depth);
    ctx->caps.list_items = GVEC_LW_CAP(max_list_items);
    ctx->caps.expansion = GVEC_LW_CAP(max_expansion);
    ctx->caps.nodes = GVEC_LW_CAP(max_nodes);
#undef GVEC_LW_CAP
    ctx->caps.marker_instances = ctx->caps.nodes / 2;
    if (options && options->max_marker_instances && options->max_marker_instances < ctx->caps.marker_instances) {
      ctx->caps.marker_instances = options->max_marker_instances;
    }
  }
  size_t count = gvec_svg_element_count(ctx->document);
  ctx->refused = gvec_alloc(ctx->allocator, count * sizeof *ctx->refused);
  if (count && !ctx->refused) {
    gvec_arena_destroy(&ctx->arena);
    return GVEC_ERR_OOM;
  }
  if (ctx->refused) {
    memset(ctx->refused, 0, count * sizeof *ctx->refused);
  }
  /* With fonts, the units that need a face (`ex`, `ch`, `cap`, `ic`, `lh` of a `normal` line height) are the face's; without them, the fallbacks. */
  gvec_svg_font_hooks hooks;
  const bool fonted = ctx->options && ctx->options->fonts;
  if (fonted) {
    ctx->page_fonts = ctx->options->page_font && !ctx->document->image && (!parent || parent->page_fonts);
    gvec_fonts_style_hooks(ctx, &hooks);
    /* A nested document (an external `use`) is read through its parent's engine, so it shares it. An image is read alone, and the viewport its
     * `vw` and `vh` are of is its own; and so are its fonts, where either document or the page has rules that give some. */
    const bool alone = ctx->document->image && parent &&
        (parent->page_fonts || has_sheet(ctx->document) || has_sheet(parent->document) || ctx->document->viewport_width != parent->document->viewport_width || ctx->document->viewport_height != parent->document->viewport_height);
    hooks.reuse = parent && parent->style && !alone ? parent->style->engine : NULL;
  }
  GVEC_Result r = gvec_svg_style_context_new_with_fonts(ctx->document, diagnostics, ctx->allocator, fonted ? &hooks : NULL, &ctx->style);
  if (r == GVEC_OK && ctx->animation_live) {
    gvec_svg_style_set_time(ctx->style, t);
  }
  if (r == GVEC_OK) {
    ctx->style->res = ctx->res;
    ctx->style->base = ctx->base;
    ctx->style->res_depth = ctx->res_depth;
    gvec_svg_style_set_external(ctx->style, gvec_lw_external_property, ctx);
    r = gvec_svg_style_resolve_references(ctx->style);
  }
  if (r != GVEC_OK) {
    gvec_lw_end(ctx);
    return r == GVEC_ERR_LIMIT ? GVEC_ERR_LIMIT : r;
  }
  if (gshgeom_map_identity(2, &ctx->root.map) != GSHGEOM_OK) {
    gvec_lw_end(ctx);
    return GVEC_ERR_INTERNAL;
  }
  ctx->root.opacity = 1;
  ctx->root.weight = 2; /* the scene's root group and the drawing's */
  ctx->root.occurrences = 2;
  ctx->root.nodes = 2;
  ctx->levels = 2;
  return GVEC_OK;
}

void gvec_lw_end(gvec_lw_ctx * ctx) {
  for (size_t i = 0; i < ctx->nested_count; i++) {
    gvec_lw_end(ctx->nested[i]);
    gvec_free(ctx->allocator, ctx->nested[i]);
  }
  gvec_free(ctx->allocator, ctx->nested);
  for (size_t i = 0; i < ctx->svg_doc_count; i++) {
    gvec_doc_free(ctx->svg_docs[i]);
  }
  gvec_free(ctx->allocator, ctx->svg_docs);
  for (size_t i = 0; i < ctx->held_count; i++) {
    gshscene_resource_release(ctx->held[i]);
  }
  gvec_free(ctx->allocator, (void *) ctx->held);
  gvec_free(ctx->allocator, ctx->sites);
  gvec_free(ctx->allocator, ctx->refused);
  gvec_free(ctx->allocator, ctx->font_faces);
  gvec_lw_page_faces_free(ctx);
  gvec_free(ctx->allocator, ctx->use_stack);
  gvec_lw_foreign_free(ctx);
  gvec_lw_image_cache_free(ctx);
  for (size_t i = 0; i < ctx->table_count; i++) {
    gvec_free(ctx->allocator, ctx->tables[i].site);
    gvec_free(ctx->allocator, ctx->tables[i].child);
  }
  gvec_free(ctx->allocator, ctx->tables);
  gvec_svg_style_context_free(ctx->style);
  gvec_svg_document_free(ctx->animated);
  ctx->animated = NULL;
  if (ctx->res == &ctx->res_own) {
    /* After every context that was made for what it loaded: their documents and urls are its entries'. */
    gvec_res_free(&ctx->res_own);
  }
  gvec_arena_destroy(&ctx->arena);
  memset(ctx, 0, sizeof *ctx);
}

GVEC_Result gvec_lw_refuse(gvec_lw_ctx * ctx, const GVEC_Svg_Element * element, GVEC_Lower_Reason reason, const char * message) {
  uint32_t bit = UINT32_C(1) << (unsigned) reason;
  ctx = gvec_lw_ctx_of(ctx, element); /* its marks are by its document's order */
  if (ctx->refused[element->order] & bit) {
    return GVEC_OK;
  }
  ctx->refused[element->order] |= bit;
  return gvec_diag_add(ctx->diagnostics, GVEC_DIAG_ERROR, GVEC_DIAG_LOWER_REFUSED, (uint32_t) reason, element->node.line,
      element->node.column, element->node.offset, element->name, message);
}

//-----------------------------------------------------------------------------
// Reading values
//-----------------------------------------------------------------------------

bool gvec_lw_keyword_is(const GVEC_Svg_Style_Value * v, const char * word) {
  if (v->kind != GVEC_SVG_STYLE_KEYWORD || !v->keyword) {
    return false;
  }
  const char * a = v->keyword;
  const char * b = word;
  for (; *a && *b; a++, b++) {
    char x = *a, y = *b;
    if (x >= 'A' && x <= 'Z') {
      x = (char) (x - 'A' + 'a');
    }
    if (x != y) {
      return false;
    }
  }
  return *a == 0 && *b == 0;
}

/*
 * Read a property. A value the style layer could not use refuses the element (`unusable` is its reason); any other failure
 * (except running out of memory) is a limit.
 *
 * @param usable Receives whether the value can be used.
 */
GVEC_Result gvec_lw_read_property(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, GVEC_Svg_Property property,
    GVEC_Lower_Reason unusable, GVEC_Svg_Style_Value * v, bool * usable) {
  GVEC_Result r = gvec_svg_get(ctx->style, inst, property, v);
  *usable = r == GVEC_OK;
  if (r == GVEC_OK || r == GVEC_ERR_OOM) {
    return r;
  }
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  if (r == GVEC_ERR_UNSUPPORTED) {
    return gvec_lw_refuse(ctx, e, unusable, "a property of the element has no value that can be drawn");
  }
  if (r == GVEC_ERR_LIMIT) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "a limit was reached reading the element's style");
  }
  return r;
}

//-----------------------------------------------------------------------------
// What every drawn element has: display, transform, opacity, and the features that are not lowered yet
//-----------------------------------------------------------------------------

typedef struct common {
  bool draw;           ///< The element is drawn (not removed by `display`, a condition, or a refusal).
  bool visible;
  GSHGEOM_Map local;   ///< The frame composed with the element's `transform`.
  double opacity;
  uint32_t composite;  ///< `mix-blend-mode` as a GSHSCENE_Composite; 0 (source-over) for `normal`.
  bool isolate;        ///< `isolation: isolate`.
  bool boxless;        ///< `display: contents` on a container: nothing of the element's own applies.
} common;

uint32_t gvec_lw_blend_operator(const char * name, size_t length) {
  static const struct {
    const char * word;
    uint32_t op;
  } modes[] = {
      {"multiply", GSHSCENE_COMPOSITE_MULTIPLY}, {"screen", GSHSCENE_COMPOSITE_SCREEN}, {"overlay", GSHSCENE_COMPOSITE_OVERLAY},
      {"darken", GSHSCENE_COMPOSITE_DARKEN}, {"lighten", GSHSCENE_COMPOSITE_LIGHTEN}, {"color-dodge", GSHSCENE_COMPOSITE_COLOR_DODGE},
      {"color-burn", GSHSCENE_COMPOSITE_COLOR_BURN}, {"hard-light", GSHSCENE_COMPOSITE_HARD_LIGHT},
      {"soft-light", GSHSCENE_COMPOSITE_SOFT_LIGHT}, {"difference", GSHSCENE_COMPOSITE_DIFFERENCE},
      {"exclusion", GSHSCENE_COMPOSITE_EXCLUSION}, {"hue", GSHSCENE_COMPOSITE_HUE}, {"saturation", GSHSCENE_COMPOSITE_SATURATION},
      {"color", GSHSCENE_COMPOSITE_COLOR}, {"luminosity", GSHSCENE_COMPOSITE_LUMINOSITY}, {"plus-lighter", GSHSCENE_COMPOSITE_PLUS},
  };
  for (size_t i = 0; i < sizeof modes / sizeof modes[0]; i++) {
    size_t k = 0;
    while (k < length && modes[i].word[k] && (name[k] >= 'A' && name[k] <= 'Z' ? name[k] + ('a' - 'A') : name[k]) == modes[i].word[k]) {
      k++;
    }
    if (k == length && !modes[i].word[k]) {
      return modes[i].op;
    }
  }
  return 0;
}

/* The operator a `mix-blend-mode` is. */
static uint32_t blend_composite(const GVEC_Svg_Style_Value * v) {
  return v->kind == GVEC_SVG_STYLE_KEYWORD && v->keyword ? gvec_lw_blend_operator(v->keyword, strlen(v->keyword)) : 0;
}

/* Whether a computed `will-change` names a property whose value may make the element an isolated group (Compositing and Blending 1: opacity,
 * a filter, a mask, a blend mode, isolation): CSS Will Change 1 has the element do now what that value would. A two-dimensional transform makes none. */
static bool will_isolate(const GVEC_Svg_Style_Value * v) {
  static const char * const names[] = {"opacity", "filter", "mask", "mask-image", "mask-border", "mask-border-source", "mix-blend-mode", "isolation", "perspective"};
  if (v->kind != GVEC_SVG_STYLE_KEYWORD || !v->keyword) {
    return false;
  }
  for (const char * p = v->keyword; *p;) {
    const size_t n = strcspn(p, ", ");
    for (size_t k = 0; k < sizeof names / sizeof names[0]; k++) {
      if (strlen(names[k]) == n && strncmp(names[k], p, n) == 0) {
        return true;
      }
    }
    p += n + strspn(p + n, ", ");
  }
  return false;
}

/* The element of the filter group being filled is rendered, though it may paint nothing. A filter is applied to what an element renders,
 * and an element with no visible paint renders an empty image: the filter's primitives that need no source (a flood, an image, a
 * turbulence, a tile of a flood) still draw (Filter Effects 1, 3). An element that is not rendered at all (`display`, a condition, an
 * opacity of zero, a shape with no geometry, a reference to nothing) has no filtered result. */
static void mark_rendered(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst) {
  if (ctx->filter_owner == inst) {
    ctx->filter_rendered = true;
  }
}

GVEC_Result gvec_lw_contents(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, bool * contents) {
  GVEC_Svg_Style_Value v;
  bool usable;
  *contents = false;
  GVEC_Result r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_DISPLAY, GVEC_LOWER_STYLE, &v, &usable);
  *contents = r == GVEC_OK && usable && gvec_lw_keyword_is(&v, "contents");
  return r;
}

/*
 * The part of an element's preparation every kind shares. Sets `draw` false, with a refusal where one is due, when the element
 * is not drawn.
 *
 * @param leaf Shapes and the elements that are only refused: nothing is checked if they cannot be seen.
 */
static GVEC_Result prepare(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, bool leaf, common * c) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  GVEC_Svg_Style_Value v;
  bool usable;
  GVEC_Result r;
  c->draw = false;
  c->visible = true;
  c->opacity = 1;
  c->composite = 0;
  c->isolate = false;
  c->boxless = false;
  if (gvec_svg_element_conditional_false(e)) {
    return GVEC_OK;
  }
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_DISPLAY, GVEC_LOWER_STYLE, &v, &usable);
  if (r != GVEC_OK || !usable || gvec_lw_keyword_is(&v, "none")) {
    return r;
  }
  if (gvec_lw_keyword_is(&v, "contents")) {
    /* A container that is hoisted draws what it holds in the frame around it, with nothing of its own; a leaf is not displayed. */
    const GVEC_Svg_Kind kind = gvec_svg_element_kind(e);
    if (kind == GVEC_SVG_KIND_G || kind == GVEC_SVG_KIND_A || kind == GVEC_SVG_KIND_USE) {
      c->local = *frame;
      c->draw = true;
      c->boxless = true;
      return GVEC_OK;
    }
    if (kind != GVEC_SVG_KIND_SYMBOL) {
      return GVEC_OK;
    }
  }
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_VISIBILITY, GVEC_LOWER_STYLE, &v, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  c->visible = !(gvec_lw_keyword_is(&v, "hidden") || gvec_lw_keyword_is(&v, "collapse"));
  if (leaf && !c->visible) {
    mark_rendered(ctx, inst); /* a hidden element is rendered, and paints nothing: its filter's primitives that need no source draw */
    return GVEC_OK;
  }
  /* The features of the later stories refuse the element whole, so that nothing is half drawn. */
  /* `clip-path`, `mask` and `filter` are lowered by the wrappers around the element (lower_clip.c, lower_mask.c, lower_filter.c). */
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_MIX_BLEND_MODE, GVEC_LOWER_STYLE, &v, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  c->composite = ctx->blend_moved == inst ? 0 : blend_composite(&v);
  if (ctx->blend_moved == inst) {
    ctx->blend_moved = NULL;
  }
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_ISOLATION, GVEC_LOWER_STYLE, &v, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  c->isolate = gvec_lw_keyword_is(&v, "isolate");
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_WILL_CHANGE, GVEC_LOWER_STYLE, &v, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  c->isolate = c->isolate || will_isolate(&v);
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_TRANSFORM, GVEC_LOWER_STYLE, &v, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  GSHGEOM_Map own_map = v.transform.map;
  if (v.transform.depends_on_box && ctx->transform_moved != inst && gvec_svg_element_kind(e) != GVEC_SVG_KIND_SYMBOL) {
    bool known;
    r = gvec_lw_box_transform(ctx, inst, &v.transform, &own_map, &known);
    if (r != GVEC_OK) {
      return r;
    }
    if (!known) {
      return gvec_lw_refuse(ctx, e, GVEC_LOWER_TRANSFORM_BOX, "a transform with percentages of a bounding box of an element that holds what the lowering does not box");
    }
  }
  if (ctx->transform_moved == inst) {
    c->local = *frame; /* the element's transform is the filter instance's map */
    ctx->transform_moved = NULL;
  }
  else if (gvec_svg_element_kind(e) == GVEC_SVG_KIND_SYMBOL) {
    c->local = *frame; /* A symbol has no transform in SVG 1.1, and the reference corpus follows that. */
  }
  else if (!gvec_lw_compose(frame, &own_map, &c->local)) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the element's transform leaves the range the waist can carry");
  }
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_OPACITY, GVEC_LOWER_STYLE, &v, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  c->opacity = v.kind == GVEC_SVG_STYLE_NUMBER ? v.number : 1;
  c->draw = c->opacity > 0; /* Opacity zero draws nothing, whatever is inside. */
  if (ctx->opacity_moved == inst) {
    c->opacity = 1; /* the filter's group carries it */
    ctx->opacity_moved = NULL;
  }
  return GVEC_OK;
}

/*
 * Enter a wrapper (an opacity group or a clip): the walk is one level deeper and one clip or group more open until it leaves.
 * Refuses the element when the scene's limits would not hold what is inside.
 */
GVEC_Result gvec_lw_wrap_enter(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, bool * entered) {
  *entered = false;
  if (ctx->levels + 2 > ctx->caps.node_depth || ctx->open + 1 > ctx->caps.open) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the drawing nests deeper than the scene's limits allow");
  }
  ctx->levels++;
  ctx->open++;
  *entered = true;
  return GVEC_OK;
}

void gvec_lw_wrap_leave(gvec_lw_ctx * ctx) {
  ctx->levels--;
  ctx->open--;
}

/*
 * A group node for an element's opacity, entered, or NULL when it has none to carry. `skip` is set when the element was refused
 * for the limits (then nothing is entered). A caller that gets a group leaves it with wrap_leave().
 */
static GVEC_Result opacity_group(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, const common * c, gvec_lw_node ** out, bool * skip) {
  double opacity = c->opacity;
  *out = NULL;
  *skip = false;
  if (!(opacity < 1) && c->composite == 0 && !c->isolate) {
    return GVEC_OK; /* Nothing makes this element a stacking context. */
  }
  bool entered;
  GVEC_Result r = gvec_lw_wrap_enter(ctx, e, &entered);
  if (r != GVEC_OK || !entered) {
    *skip = true;
    return r;
  }
  gvec_lw_node * g = gvec_lw_new_node(ctx, GVEC_LW_GROUP);
  if (!g) {
    return GVEC_ERR_OOM;
  }
  g->opacity = opacity;
  g->composite = c->composite;
  g->isolate = c->isolate;
  g->key = gvec_lw_key(e->key, ctx->chain, GVEC_LW_ROLE_OPACITY);
  g->site = gvec_lw_new_site(ctx, e, g->key);
  if (g->site == GVEC_LW_NO_SITE) {
    return GVEC_ERR_OOM;
  }
  *out = g;
  return GVEC_OK;
}

/* The tree an element's content is recorded under: its opacity group when it has one. */
#define TARGET(group, parent) ((group) ? (group) : (parent))

GVEC_Result gvec_lw_attach(gvec_lw_ctx * ctx, gvec_lw_node * parent, gvec_lw_node * node) {
  return node->content ? gvec_lw_append(ctx, parent, node) : GVEC_OK;
}

//-----------------------------------------------------------------------------
// The walk
//-----------------------------------------------------------------------------

static GVEC_Result lw_element(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent);

GVEC_Result gvec_lw_element(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent) {
  return lw_element(ctx, inst, frame, parent);
}

GVEC_Result gvec_lw_children(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  for (const GVEC_Svg_Element * child = gvec_svg_element_first_child(e); child; child = gvec_svg_element_next_sibling(child)) {
    const GVEC_Svg_Instance * ci = NULL;
    GVEC_Result r = gvec_svg_instance_child(ctx->style, inst, child, &ci);
    if (r == GVEC_ERR_LIMIT) {
      /* More instances than the document and its references allow: reported by the style layer; stop here. */
      return gvec_lw_refuse(ctx, child, GVEC_LOWER_LIMIT, "more elements are drawn than the limits allow");
    }
    if (r != GVEC_OK) {
      return r;
    }
    r = lw_element(ctx, ci, frame, parent);
    if (r != GVEC_OK) {
      return r;
    }
  }
  return GVEC_OK;
}

/* `g` and `a`: the transform is the frame of the children, and nothing else is drawn. */
static GVEC_Result lw_group(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent) {
  common c;
  GVEC_Result r = prepare(ctx, inst, frame, false, &c);
  if (r != GVEC_OK || !c.draw) {
    return r;
  }
  mark_rendered(ctx, inst);
  gvec_lw_node * group;
  bool skip;
  r = opacity_group(ctx, gvec_svg_instance_element(inst), &c, &group, &skip);
  if (r != GVEC_OK || skip) {
    return r;
  }
  r = gvec_lw_children(ctx, inst, &c.local, TARGET(group, parent));
  if (group) {
    gvec_lw_wrap_leave(ctx);
    if (r == GVEC_OK) {
      r = gvec_lw_attach(ctx, parent, group);
    }
  }
  return r;
}

/* `switch`: the child it selected, in the frame of its own transform. */
static GVEC_Result lw_switch(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent) {
  common c;
  GVEC_Result r = prepare(ctx, inst, frame, false, &c);
  if (r != GVEC_OK || !c.draw) {
    return r;
  }
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  const GVEC_Svg_Element * selected = gvec_svg_element_switch_selected(e);
  if (!selected) {
    return GVEC_OK;
  }
  mark_rendered(ctx, inst);
  gvec_lw_node * group;
  bool skip;
  r = opacity_group(ctx, e, &c, &group, &skip);
  if (r != GVEC_OK || skip) {
    return r;
  }
  const GVEC_Svg_Instance * ci = NULL;
  r = gvec_svg_instance_child(ctx->style, inst, selected, &ci);
  if (r == GVEC_ERR_LIMIT) {
    r = gvec_lw_refuse(ctx, selected, GVEC_LOWER_LIMIT, "more elements are drawn than the limits allow");
  }
  else if (r == GVEC_OK) {
    r = lw_element(ctx, ci, &c.local, TARGET(group, parent));
  }
  if (group) {
    gvec_lw_wrap_leave(ctx);
    if (r == GVEC_OK) {
      r = gvec_lw_attach(ctx, parent, group);
    }
  }
  return r;
}

/* The paint of a fill and its rule, or the reason there is none. */
static GVEC_Result fill_of(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, GSHSCENE_Paint * paint, GSHGEOM_Fill_Rule * rule,
    gvec_lw_paint_decision * decision) {
  GVEC_Svg_Style_Value v, n;
  bool usable;
  *decision = GVEC_LW_PAINT_REFUSED;
  GVEC_Result r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_FILL, GVEC_LOWER_UNSUPPORTED_COLOR_SPACE, &v, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  GVEC_Svg_Paint fill = v.paint;
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_FILL_OPACITY, GVEC_LOWER_STYLE, &n, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  double fill_opacity = n.kind == GVEC_SVG_STYLE_NUMBER ? n.number : 1;
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_FILL_RULE, GVEC_LOWER_STYLE, &n, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  *rule = gvec_lw_keyword_is(&n, "evenodd") ? GSHGEOM_FILL_EVEN_ODD : GSHGEOM_FILL_NONZERO;
  return gvec_lw_paint_of(ctx, inst, &fill, fill_opacity, paint, decision);
}

bool gvec_lw_absolute_length(const GVEC_Svg_Length * length, double * out) {
  switch (length->unit) {
  case GVEC_SVG_UNIT_NONE:
  case GVEC_SVG_UNIT_PX:
    *out = length->value;
    return true;
  case GVEC_SVG_UNIT_IN:
    *out = length->value * 96.0;
    return true;
  case GVEC_SVG_UNIT_CM:
    *out = length->value * 96.0 / 2.54;
    return true;
  case GVEC_SVG_UNIT_MM:
    *out = length->value * 96.0 / 25.4;
    return true;
  case GVEC_SVG_UNIT_Q:
    *out = length->value * 96.0 / 101.6;
    return true;
  case GVEC_SVG_UNIT_PT:
    *out = length->value * 96.0 / 72.0;
    return true;
  case GVEC_SVG_UNIT_PC:
    *out = length->value * 16.0;
    return true;
  default:
    return false;
  }
}

GVEC_Result gvec_lw_unit_length(gvec_lw_ctx * ctx, const GVEC_Svg_Element * owner, const GVEC_Svg_Length * length, double * out,
    bool * usable) {
  *usable = true;
  if (gvec_lw_absolute_length(length, out)) {
    return GVEC_OK;
  }
  const GVEC_Svg_Instance * at = NULL;
  GVEC_Svg_Style_Value v;
  GVEC_Result r;
  switch (length->unit) {
  case GVEC_SVG_UNIT_EM:
    r = gvec_lw_instance_of(ctx, owner, &at);
    if (r != GVEC_OK) {
      return r;
    }
    r = gvec_svg_get(ctx->style, at, GVEC_SVG_PROP_FONT_SIZE, &v);
    if (r != GVEC_OK) {
      *usable = false;
      return r == GVEC_ERR_OOM ? r : GVEC_OK;
    }
    *out = length->value * v.number;
    return GVEC_OK;
  case GVEC_SVG_UNIT_REM:
  case GVEC_SVG_UNIT_EX:
  case GVEC_SVG_UNIT_CH:
  case GVEC_SVG_UNIT_CAP:
  case GVEC_SVG_UNIT_IC:
  case GVEC_SVG_UNIT_LH:
  case GVEC_SVG_UNIT_REX:
  case GVEC_SVG_UNIT_RCAP:
  case GVEC_SVG_UNIT_RCH:
  case GVEC_SVG_UNIT_RIC:
  case GVEC_SVG_UNIT_RLH: {
    r = gvec_lw_instance_of(ctx, owner, &at);
    if (r != GVEC_OK) {
      return r;
    }
    double one = 0;
    r = gvec_fonts_relative_unit(ctx, at, length->unit, &one);
    if (r != GVEC_OK) {
      *usable = false;
      return r == GVEC_ERR_OOM ? r : GVEC_OK;
    }
    *out = length->value * one;
    return GVEC_OK;
  }
  case GVEC_SVG_UNIT_VW:
  case GVEC_SVG_UNIT_VH:
  case GVEC_SVG_UNIT_VMIN:
  case GVEC_SVG_UNIT_VMAX: {
    const double w = ctx->document->unit_width, h = ctx->document->unit_height;
    const double side = length->unit == GVEC_SVG_UNIT_VW ? w : length->unit == GVEC_SVG_UNIT_VH ? h : length->unit == GVEC_SVG_UNIT_VMIN ? (w < h ? w : h) : (w > h ? w : h);
    *out = length->value * side / 100.0;
    return GVEC_OK;
  }
  default:
    *usable = false;
    return GVEC_OK;
  }
}

/* The length of an attribute of a `line` in user units; `usable` is false when the unit needs the cascade (the element is refused). */
static GVEC_Result line_coordinate(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const char * name, bool horizontal, double * out,
    bool * usable) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  const GVEC_Svg_Attribute * attribute = gvec_svg_element_find_attribute(e, name);
  GVEC_Svg_Length length;
  *out = 0;
  *usable = true;
  if (!attribute || !gvec_svg_attribute_length(attribute, &length)) {
    return GVEC_OK; /* Absent, or invalid (reported when the document was loaded): 0. */
  }
  if (length.unit == GVEC_SVG_UNIT_PERCENT) {
    double w, h;
    gvec_svg_instance_viewport(inst, &w, &h);
    *out = length.value * (horizontal ? w : h) / 100.0;
    return GVEC_OK;
  }
  GVEC_Result r = gvec_lw_unit_length(ctx, e, &length, out, usable);
  if (r != GVEC_OK || *usable) {
    return r;
  }
  return gvec_lw_refuse(ctx, e, GVEC_LOWER_STYLE, "a length of the line is in a unit the lowering does not know");
}

GVEC_Result gvec_lw_centerline_of(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, gvec_lw_geometry * geometry,
    const GSHSCENE_Resource ** path, bool * usable) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  *path = NULL;
  *usable = true;
  GVEC_Svg_Kind kind = gvec_svg_element_kind(e);
  if (kind == GVEC_SVG_KIND_RECT || kind == GVEC_SVG_KIND_CIRCLE || kind == GVEC_SVG_KIND_ELLIPSE) {
    return gvec_lw_primitive_of(ctx, inst, geometry, path, usable);
  }
  if (kind != GVEC_SVG_KIND_LINE) {
    return gvec_lw_path_of(ctx, e, inst, true, geometry, path);
  }
  double x1, y1, x2, y2;
  GVEC_Result r = line_coordinate(ctx, inst, "x1", true, &x1, usable);
  if (r == GVEC_OK && *usable) {
    r = line_coordinate(ctx, inst, "y1", false, &y1, usable);
  }
  if (r == GVEC_OK && *usable) {
    r = line_coordinate(ctx, inst, "x2", true, &x2, usable);
  }
  if (r == GVEC_OK && *usable) {
    r = line_coordinate(ctx, inst, "y2", false, &y2, usable);
  }
  if (r != GVEC_OK || !*usable) {
    return r;
  }
  return gvec_lw_line_path(ctx, x1, y1, x2, y2, geometry, path);
}

/* The node of a path painted under the element's map: a fill, or a stroke when `style` is given. */
static GVEC_Result shape_node(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, const GSHGEOM_Map * map, const GSHSCENE_Resource * path,
    const GSHSCENE_Paint * paint, GSHGEOM_Fill_Rule rule, const GSHSCENE_Resource * style, gvec_lw_node ** out) {
  gvec_lw_node * node = gvec_lw_new_node(ctx, style ? GVEC_LW_STROKE : GVEC_LW_FILL);
  *out = node;
  if (!node) {
    return GVEC_ERR_OOM;
  }
  node->map = *map;
  node->resource = path;
  node->style = style;
  node->rule = rule;
  node->paint = *paint;
  node->crisp = ctx->item_crisp;
  node->content = true;
  node->key = gvec_lw_key(e->key, ctx->chain, style ? GVEC_LW_ROLE_STROKE : GVEC_LW_ROLE_SHAPE);
  node->site = gvec_lw_new_site(ctx, e, node->key);
  return node->site == GVEC_LW_NO_SITE ? GVEC_ERR_OOM : GVEC_OK;
}

/* A shape that paints nothing (`fill` and `stroke` of none or of no alpha, no markers) is still rendered when it has geometry, and its
 * filter draws what it makes without a source. One of no geometry (a rect of no width, an empty path) is not rendered (SVG 2, 11.4), and has
 * no filtered result. The geometry is read only for a filtered element, so an unfiltered shape is lowered as it was. */
static GVEC_Result rendered_without_paint(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst) {
  if (ctx->filter_owner != inst) {
    return GVEC_OK;
  }
  gvec_lw_geometry geometry;
  const GSHSCENE_Resource * path = NULL;
  bool usable;
  GVEC_Result r = gvec_lw_centerline_of(ctx, inst, &geometry, &path, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  if (geometry == GVEC_LW_GEOMETRY_LIMIT) {
    return gvec_lw_refuse(ctx, gvec_svg_instance_element(inst), GVEC_LOWER_LIMIT, "the element's geometry is past the range the waist can carry");
  }
  if (geometry == GVEC_LW_GEOMETRY_PATH) {
    mark_rendered(ctx, inst);
  }
  return GVEC_OK;
}

static GVEC_Result lw_shape(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  GVEC_Svg_Kind kind = gvec_svg_element_kind(e);
  common c;
  GVEC_Result r = prepare(ctx, inst, frame, true, &c);
  if (r != GVEC_OK || !c.draw) {
    return r;
  }
  ctx->item_local = c.local;
  {
    GVEC_Svg_Style_Value sr;
    bool sr_usable;
    r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_SHAPE_RENDERING, GVEC_LOWER_STYLE, &sr, &sr_usable);
    if (r != GVEC_OK || !sr_usable) {
      return r;
    }
    ctx->item_crisp = gvec_lw_keyword_is(&sr, "crispedges") || gvec_lw_keyword_is(&sr, "optimizespeed");
  }
  GSHSCENE_Paint paint;
  GSHGEOM_Fill_Rule rule = GSHGEOM_FILL_NONZERO;
  gvec_lw_paint_decision fill_decision;
  r = fill_of(ctx, inst, &paint, &rule, &fill_decision);
  if (r != GVEC_OK || fill_decision == GVEC_LW_PAINT_REFUSED) {
    return r;
  }
  gvec_lw_stroke stroke;
  r = gvec_lw_stroke_of(ctx, inst, &c.local, &stroke);
  if (r != GVEC_OK || stroke.decision == GVEC_LW_PAINT_REFUSED) {
    return r;
  }
  bool filled = fill_decision == GVEC_LW_PAINT_DRAW; /* A line has no area: its fill path is empty. */
  bool stroked = stroke.decision == GVEC_LW_PAINT_DRAW;
  bool marked = true; /* Every shape has markers (SVG 2, 13.7). */
  if (!filled && !stroked && !marked) {
    return GVEC_OK;
  }
  gvec_lw_node * fill_node = NULL;
  gvec_lw_node * stroke_node = NULL;
  gvec_lw_geometry geometry;
  const GSHSCENE_Resource * path = NULL;
  if (filled) {
    if (kind == GVEC_SVG_KIND_RECT || kind == GVEC_SVG_KIND_CIRCLE || kind == GVEC_SVG_KIND_ELLIPSE) {
      bool usable;
      r = gvec_lw_primitive_of(ctx, inst, &geometry, &path, &usable);
      if (r != GVEC_OK || !usable) {
        return r;
      }
    } else {
      r = gvec_lw_path_of(ctx, e, inst, false, &geometry, &path);
      if (r != GVEC_OK) {
        return r;
      }
    }
    if (geometry == GVEC_LW_GEOMETRY_LIMIT) {
      return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the element's geometry is past the range the waist can carry");
    }
    if (geometry == GVEC_LW_GEOMETRY_PATH) {
      r = shape_node(ctx, e, &c.local, path, &paint, rule, NULL, &fill_node);
      if (r != GVEC_OK) {
        return r;
      }
    }
  }
  if (stroked) {
    bool usable;
    r = gvec_lw_centerline_of(ctx, inst, &geometry, &path, &usable);
    if (r != GVEC_OK || !usable) {
      return r;
    }
    if (geometry == GVEC_LW_GEOMETRY_LIMIT) {
      return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the element's geometry is past the range the waist can carry");
    }
    if (geometry == GVEC_LW_GEOMETRY_PATH) {
      r = gvec_lw_stroke_path(ctx, e, &stroke, path, &path);
      if (r != GVEC_OK || !path) {
        return r;
      }
      r = shape_node(ctx, e, &stroke.map, path, &stroke.paint, GSHGEOM_FILL_NONZERO, stroke.style, &stroke_node);
      if (r != GVEC_OK) {
        return r;
      }
    }
  }
  gvec_lw_marker_set markers = {NULL, 0, false};
  if (marked) {
    r = gvec_lw_markers(ctx, inst, &c.local, &markers);
    if (r != GVEC_OK || markers.refused) {
      return r;
    }
  }
  size_t parts = (fill_node != NULL) + (stroke_node != NULL) + (markers.count > 0);
  if (!parts) {
    return rendered_without_paint(ctx, inst);
  }
  gvec_lw_part order[3] = {GVEC_LW_PART_FILL, GVEC_LW_PART_STROKE, GVEC_LW_PART_MARKERS};
  if (parts > 1) {
    bool usable;
    r = gvec_lw_paint_order(ctx, inst, order, &usable);
    if (r != GVEC_OK || !usable) {
      return r;
    }
  }
  size_t total = (fill_node != NULL) + (stroke_node != NULL) + markers.count;
  gvec_lw_node ** sequence = gvec_arena_alloc(&ctx->arena, total * sizeof *sequence, sizeof(void *));
  if (!sequence) {
    return GVEC_ERR_OOM;
  }
  size_t n = 0;
  bool used[3] = {false, false, false}; /* Each part once, whatever the order says: a node linked twice would close a loop. */
  for (int i = 0; i < 3; i++) {
    if (order[i] >= 3 || used[order[i]]) {
      continue;
    }
    used[order[i]] = true;
    if (order[i] == GVEC_LW_PART_FILL && fill_node) {
      sequence[n++] = fill_node;
    }
    else if (order[i] == GVEC_LW_PART_STROKE && stroke_node) {
      sequence[n++] = stroke_node;
    }
    else if (order[i] == GVEC_LW_PART_MARKERS) {
      for (size_t k = 0; k < markers.count; k++) {
        sequence[n++] = markers.nodes[k];
      }
    }
  }
  gvec_lw_node * group;
  bool skip;
  r = opacity_group(ctx, e, &c, &group, &skip);
  if (r != GVEC_OK || skip) {
    return r;
  }
  if (ctx->levels + 1 > ctx->caps.node_depth) {
    r = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the drawing nests deeper than the scene's limits allow");
  }
  else {
    r = gvec_lw_append_all(ctx, TARGET(group, parent), sequence, n);
  }
  if (group) {
    gvec_lw_wrap_leave(ctx);
    if (r == GVEC_OK) {
      r = gvec_lw_attach(ctx, parent, group);
    }
  }
  return r;
}

//-----------------------------------------------------------------------------
// `image`
//-----------------------------------------------------------------------------

/* `image`: the raster the `href` names, drawn as the waist draws an image (IP14): a fill of the rectangle its paint maps the image to, with the
 * image paint, under the element's map. When the image is sliced (or placed so that it reaches past its viewport) and `overflow` clips, the
 * viewport is a clip around the fill. Opacity, `clip-path`, `mask` and `filter` are the wrappers of every element (lw_element). */

/* An image that is an SVG document: an instance of a picture holding the document, in the document's own size (clipped to it), placed in the
 * image's viewport by the same map as a raster. The document is lowered by a context of its own, which keeps the nodes it makes (they are in
 * this lowering's tree, in this lowering's arena of nodes) and records their sites at the `image` element. `*out` stays NULL when the
 * document draws nothing. */
GVEC_Result gvec_lw_svg_image_node(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, const GSHGEOM_Map * local, const gvec_lw_image * image,
    const GSHGEOM_Map * placed, gvec_lw_node ** out) {
  *out = NULL;
  GSHGEOM_Map map;
  if (!gvec_lw_compose(local, placed, &map)) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the image is placed past the range the waist can carry");
  }
  if (ctx->levels + 4 > ctx->caps.node_depth || ctx->picture_depth + 1 > ctx->caps.picture_depth || ctx->open + 1 > ctx->caps.open) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the image nests pictures deeper than the scene's limits allow");
  }
  gvec_lw_geometry geometry;
  const GSHSCENE_Resource * rect = NULL;
  GVEC_Result r = gvec_lw_rect_path(ctx, 0, 0, image->width, image->height, &geometry, &rect);
  if (r != GVEC_OK) {
    return r;
  }
  if (geometry != GVEC_LW_GEOMETRY_PATH) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the image's size is past the range the waist can carry");
  }
  gvec_lw_node * use = gvec_lw_new_node(ctx, GVEC_LW_USE);
  gvec_lw_node * clip = gvec_lw_new_node(ctx, GVEC_LW_CLIP);
  if (!use || !clip) {
    return GVEC_ERR_OOM;
  }
  use->map = map;
  use->key = gvec_lw_key(e->key, ctx->chain, GVEC_LW_ROLE_INSTANCE);
  use->container_key = gvec_lw_key(e->key, ctx->chain, GVEC_LW_ROLE_CONTAINER);
  use->site = gvec_lw_new_site(ctx, e, use->key);
  use->container_site = gvec_lw_new_site(ctx, e, use->container_key);
  clip->resource = rect;
  clip->rule = GSHGEOM_FILL_NONZERO;
  gshgeom_map_identity(2, &clip->map);
  clip->key = gvec_lw_key(e->key, ctx->chain, GVEC_LW_ROLE_CLIP);
  clip->site = gvec_lw_new_site(ctx, e, clip->key);
  if (use->site == GVEC_LW_NO_SITE || use->container_site == GVEC_LW_NO_SITE || clip->site == GVEC_LW_NO_SITE) {
    return GVEC_ERR_OOM;
  }
  /* The document's own lowering. */
  GVEC_Doc * document = NULL;
  r = gvec_lw_image_document(ctx, e, image, &document);
  if (r != GVEC_OK || !document) {
    return r;
  }
  gvec_lw_ctx * nested = gvec_alloc(ctx->allocator, sizeof *nested);
  if (!nested) {
    return GVEC_ERR_OOM;
  }
  if (ctx->nested_count == ctx->nested_capacity) {
    size_t capacity = ctx->nested_capacity ? ctx->nested_capacity * 2 : 4, bytes;
    void * fresh = gcu_safe_mul_size(capacity, sizeof *ctx->nested, &bytes) ? gvec_realloc(ctx->allocator, ctx->nested, bytes) : NULL;
    if (!fresh) {
      gvec_free(ctx->allocator, nested);
      return GVEC_ERR_OOM;
    }
    ctx->nested = fresh;
    ctx->nested_capacity = capacity;
  }
  r = gvec_lw_begin_in(nested, document, ctx->options, ctx->store, ctx->diagnostics, ctx, image->uri, true);
  if (r != GVEC_OK) {
    gvec_free(ctx->allocator, nested);
    return r;
  }
  ctx->nested[ctx->nested_count++] = nested;
  nested->parent = ctx;
  nested->parent_element = e;
  nested->image_nesting = ctx->image_nesting + 1;
  nested->source_hash = image->source_hash;
  uint8_t buf[16];
  for (int i = 0; i < 8; i++) {
    buf[i] = (uint8_t) (ctx->chain >> (8 * i));
    buf[8 + i] = (uint8_t) (e->key >> (8 * i));
  }
  nested->chain = gvec_svg_hash64(buf, sizeof buf);
  nested->use_depth = ctx->use_depth + 1;
  /* The picture is one more level and one more list; its clip is open and one level more. */
  nested->levels = ctx->levels + 3;
  nested->open = 1;
  nested->picture_depth = ctx->picture_depth + 1;
  r = gvec_lw_walk(nested);
  if (r != GVEC_OK) {
    return r;
  }
  for (gvec_lw_node * child = nested->root.first; child;) {
    gvec_lw_node * next = child->next;
    child->next = NULL;
    r = gvec_lw_append(ctx, clip, child);
    if (r != GVEC_OK) {
      return r;
    }
    child = next;
  }
  if (!nested->root.content) {
    return GVEC_OK;
  }
  clip->content = true;
  r = gvec_lw_append(ctx, use, clip);
  if (r != GVEC_OK) {
    return r;
  }
  use->content = true;
  *out = use;
  return GVEC_OK;
}

static GVEC_Result lw_image(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  common c;
  GVEC_Result r = prepare(ctx, inst, frame, true, &c);
  if (r != GVEC_OK || !c.draw) {
    return r;
  }
  ctx->item_crisp = false;
  gvec_lw_image_state state;
  gvec_lw_image_geometry g;
  r = gvec_lw_image_geometry_of(ctx, inst, &state, &g);
  if (r != GVEC_OK) {
    return r;
  }
  if (state != GVEC_LW_IMAGE_READY) {
    if (state == GVEC_LW_IMAGE_NOTHING && g.disabled) {
      return gvec_diag_add(ctx->diagnostics, GVEC_DIAG_NOTICE, GVEC_DIAG_RENDERING_DISABLED, 0, e->node.line, e->node.column, e->node.offset,
          e->name, "an image of no width or no height disables the rendering of the element");
    }
    return GVEC_OK;
  }
  uint32_t magnify, minify;
  bool usable;
  r = gvec_lw_image_filters(ctx, inst, &magnify, &minify, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  GVEC_Svg_Style_Value overflow;
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_OVERFLOW, GVEC_LOWER_STYLE, &overflow, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  const bool clips = !(gvec_lw_keyword_is(&overflow, "visible") || gvec_lw_keyword_is(&overflow, "auto"));
  GSHGEOM_Map placed;
  if (!gvec_lw_image_place(&g.image, &g.par, g.x, g.y, g.width, g.height, &placed)) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the image is placed past the range the waist can carry");
  }
  gvec_lw_node * fill = NULL;
  if (g.image.svg) {
    r = gvec_lw_svg_image_node(ctx, e, &c.local, &g.image, &placed, &fill);
    if (r != GVEC_OK || !fill) {
      return r;
    }
  }
  else {
    GSHSCENE_Paint paint;
    const GSHSCENE_Resource * path = NULL;
    bool ok;
    r = gvec_lw_image_paint(ctx, e, &g.image, &placed, magnify, minify, &paint, &path, &ok);
    if (r != GVEC_OK || !ok) {
      return r;
    }
    r = shape_node(ctx, e, &c.local, path, &paint, GSHGEOM_FILL_NONZERO, NULL, &fill);
    if (r != GVEC_OK) {
      return r;
    }
  }
  /* The viewport clips what reaches past it: only a slice does (`meet` and `none` fit inside it). */
  gvec_lw_node * clip = NULL;
  if (clips && g.par.align != GVEC_SVG_ALIGN_NONE && g.par.slice) {
    gvec_lw_geometry geometry;
    const GSHSCENE_Resource * rect = NULL;
    r = gvec_lw_rect_path(ctx, g.x, g.y, g.width, g.height, &geometry, &rect);
    if (r != GVEC_OK) {
      return r;
    }
    if (geometry != GVEC_LW_GEOMETRY_PATH) {
      return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the image's viewport is past the range the waist can carry");
    }
    clip = gvec_lw_new_node(ctx, GVEC_LW_CLIP);
    if (!clip) {
      return GVEC_ERR_OOM;
    }
    clip->map = c.local;
    clip->resource = rect;
    clip->rule = GSHGEOM_FILL_NONZERO;
    clip->key = gvec_lw_key(e->key, ctx->chain, GVEC_LW_ROLE_CLIP);
    clip->site = gvec_lw_new_site(ctx, e, clip->key);
    if (clip->site == GVEC_LW_NO_SITE) {
      return GVEC_ERR_OOM;
    }
  }
  gvec_lw_node * group;
  bool skip;
  r = opacity_group(ctx, e, &c, &group, &skip);
  if (r != GVEC_OK || skip) {
    return r;
  }
  gvec_lw_node * target = TARGET(group, parent);
  bool clip_entered = false;
  if (clip) {
    r = gvec_lw_wrap_enter(ctx, e, &clip_entered);
  }
  if (r == GVEC_OK && (!clip || clip_entered)) {
    r = gvec_lw_append(ctx, clip ? clip : target, fill);
    if (clip) {
      gvec_lw_wrap_leave(ctx);
      if (r == GVEC_OK) {
        r = gvec_lw_attach(ctx, target, clip);
      }
    }
  }
  if (group) {
    gvec_lw_wrap_leave(ctx);
    if (r == GVEC_OK) {
      r = gvec_lw_attach(ctx, parent, group);
    }
  }
  return r;
}

//-----------------------------------------------------------------------------
// `foreignObject`
//-----------------------------------------------------------------------------

/* The caller's picture of the content, at the element's rectangle, clipped to it unless `overflow` says otherwise (design F1). A hidden element
 * is no exception: what is in it may say `visibility: visible`, which the caller's styles know. */
static GVEC_Result lw_foreign_object(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  common c;
  GVEC_Result r = prepare(ctx, inst, frame, false, &c);
  if (r != GVEC_OK || !c.draw) {
    return r;
  }
  if (!c.visible) {
    mark_rendered(ctx, inst); /* as prepare() has it for a leaf: rendered, though it may paint nothing */
  }
  ctx->item_crisp = false;
  gvec_lw_node * content;
  r = gvec_lw_foreign_node(ctx, inst, &c.local, &content);
  if (r != GVEC_OK || !content) {
    return r;
  }
  gvec_lw_node * group;
  bool skip;
  r = opacity_group(ctx, e, &c, &group, &skip);
  if (r != GVEC_OK || skip) {
    return r;
  }
  gvec_lw_node * target = TARGET(group, parent);
  r = gvec_lw_attach(ctx, target, content);
  if (group) {
    gvec_lw_wrap_leave(ctx);
    if (r == GVEC_OK) {
      r = gvec_lw_attach(ctx, parent, group);
    }
  }
  return r;
}

//-----------------------------------------------------------------------------
// `text`
//-----------------------------------------------------------------------------

/* The most nodes one piece of a text is drawn with: its fill, the stroke that emboldens it, and its stroke. */
#define PIECE_NODES 3

/* The pieces i0..i1 of a laid-out text as nodes, appended to `sequence` at `*n`: each filled and stroked with the paint of the span it is of, in
 * the span's paint order. The pieces are placed under `local`, the map of the text's space. */
static GVEC_Result text_pieces(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const gvec_lw_text * text_in,
    const GSHGEOM_Map * local, size_t i0, size_t i1, gvec_lw_node ** sequence, size_t * count) {
  const gvec_lw_text text = *text_in;
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  GVEC_Result r = GVEC_OK;
  bool usable;
  size_t n = *count;
  for (size_t i = i0; i < i1; i++) {
    const GVEC_Svg_Instance * span = text.pieces[i].inst;
    GSHGEOM_Map piece_map;
    if (!gvec_lw_compose(local, &text.pieces[i].map, &piece_map)) {
      return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the text's stretch is past the range the waist can carry");
    }
    GVEC_Svg_Style_Value v;
    gvec_lw_node * fill_node = NULL;
    gvec_lw_node * stroke_node = NULL;
    gvec_lw_node * bold_node = NULL;
    if (text.pieces[i].image) {
      /* A glyph of colour pixels is an image fill under the glyph's own map: its paint is its pixels, whatever the span's fill says. */
      gvec_lw_image im;
      memset(&im, 0, sizeof im);
      im.resource = text.pieces[i].image;
      im.width = text.pieces[i].image_width;
      im.height = text.pieces[i].image_height;
      uint32_t magnify, minify;
      r = gvec_lw_image_filters(ctx, span, &magnify, &minify, &usable);
      if (r != GVEC_OK || !usable) {
        return r;
      }
      GSHSCENE_Paint image_paint;
      const GSHSCENE_Resource * image_path = NULL;
      bool placed_ok;
      r = gvec_lw_image_paint(ctx, e, &im, &text.pieces[i].image_map, magnify, minify, &image_paint, &image_path, &placed_ok);
      if (r != GVEC_OK || !placed_ok) {
        return r;
      }
      r = shape_node(ctx, e, &piece_map, image_path, &image_paint, GSHGEOM_FILL_NONZERO, NULL, &fill_node);
      if (r != GVEC_OK) {
        return r;
      }
    }
    else {
    /* `text-rendering` of the text element (not of a span) says whether the glyphs are antialiased; `shape-rendering` does not affect text. */
    r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_TEXT_RENDERING, GVEC_LOWER_STYLE, &v, &usable);
    if (r != GVEC_OK || !usable) {
      return r;
    }
    ctx->item_crisp = gvec_lw_keyword_is(&v, "optimizespeed");
    ctx->paint_box_set = true;
    /* A piece that is turned (a glyph on a path, a rotated character) is drawn under its turn; the paint is not turned with it. */
    ctx->paint_pre_set = gvec_lw_invert(&text.pieces[i].map, &ctx->paint_pre) && text.pieces[i].map.kind != 0;
    GSHSCENE_Paint paint;
    GSHGEOM_Fill_Rule rule = GSHGEOM_FILL_NONZERO;
    gvec_lw_paint_decision fill_decision;
    gvec_lw_stroke stroke;
    memset(&stroke, 0, sizeof stroke);
    if (text.pieces[i].has_color) {
      /* A decoration that has a color of its own, and an emphasis mark, is that color alone, with the opacity of the fill of the element that declares it
       * (or of the span the mark is in). */
      GVEC_Svg_Style_Value opacity;
      GVEC_Svg_Paint own;
      memset(&own, 0, sizeof own);
      own.kind = GVEC_SVG_PAINT_COLOR;
      own.color = text.pieces[i].color;
      r = gvec_lw_read_property(ctx, span, GVEC_SVG_PROP_FILL_OPACITY, GVEC_LOWER_STYLE, &opacity, &usable);
      if (r == GVEC_OK && usable) {
        r = gvec_lw_paint_of(ctx, span, &own, opacity.kind == GVEC_SVG_STYLE_NUMBER ? opacity.number : 1, &paint, &fill_decision);
      }
      else if (r == GVEC_OK) {
        fill_decision = GVEC_LW_PAINT_REFUSED;
      }
      stroke.decision = GVEC_LW_PAINT_NONE;
    }
    else {
      r = fill_of(ctx, span, &paint, &rule, &fill_decision);
      if (r == GVEC_OK && fill_decision != GVEC_LW_PAINT_REFUSED) {
        r = gvec_lw_stroke_of(ctx, span, &piece_map, &stroke);
      }
    }
    ctx->paint_box_set = false;
    ctx->paint_pre_set = false;
    if (r != GVEC_OK || fill_decision == GVEC_LW_PAINT_REFUSED || stroke.decision == GVEC_LW_PAINT_REFUSED) {
      return r;
    }
    if (fill_decision == GVEC_LW_PAINT_DRAW) {
      r = shape_node(ctx, e, &piece_map, text.pieces[i].run, &paint, rule, NULL, &fill_node);
      if (r != GVEC_OK) {
        return r;
      }
      fill_node->text = text.pieces[i].text;
      if (text.pieces[i].embolden > 0) {
        /* Synthetic bold: the outline grown by a stroke in the fill's own paint, drawn with the fill. */
        const GSHSCENE_Resource * bold_style = NULL;
        r = gvec_lw_stroke_plain(ctx, e, text.pieces[i].embolden, &bold_style);
        if (r != GVEC_OK) {
          return r;
        }
        r = shape_node(ctx, e, &piece_map, text.pieces[i].run, &paint, GSHGEOM_FILL_NONZERO, bold_style, &bold_node);
        if (r != GVEC_OK) {
          return r;
        }
        bold_node->text = text.pieces[i].no_text;
      }
    }
    if (stroke.decision == GVEC_LW_PAINT_DRAW) {
      const GSHSCENE_Resource * stroked = NULL;
      r = gvec_lw_stroke_path(ctx, e, &stroke, text.pieces[i].run, &stroked);
      if (r != GVEC_OK || !stroked) {
        return r;
      }
      r = shape_node(ctx, e, &stroke.map, stroked, &stroke.paint, GSHGEOM_FILL_NONZERO, stroke.style, &stroke_node);
      if (r != GVEC_OK) {
        return r;
      }
      /* A stroke that draws the run itself says its characters where no fill does. */
      if (stroked == text.pieces[i].run) {
        stroke_node->text = fill_node ? text.pieces[i].no_text : text.pieces[i].text;
      }
    }
    }
    if (!fill_node && !stroke_node) {
      continue;
    }
    gvec_lw_node * pair[PIECE_NODES];
    size_t parts = 0;
    gvec_lw_part order[3] = {GVEC_LW_PART_FILL, GVEC_LW_PART_STROKE, GVEC_LW_PART_MARKERS};
    if (fill_node && stroke_node) {
      r = gvec_lw_paint_order(ctx, span, order, &usable);
      if (r != GVEC_OK || !usable) {
        return r;
      }
    }
    bool used[3] = {false, false, false};
    for (int k = 0; k < 3; k++) {
      if (order[k] >= 3 || used[order[k]]) {
        continue;
      }
      used[order[k]] = true;
      if (order[k] == GVEC_LW_PART_FILL && fill_node) {
        pair[parts++] = fill_node;
        if (bold_node) {
          pair[parts++] = bold_node; /* the emboldening goes with the fill, over it */
        }
      }
      else if (order[k] == GVEC_LW_PART_STROKE && stroke_node) {
        pair[parts++] = stroke_node;
      }
    }
    /* Each run has its own nodes, told apart by its place among them. */
    uint64_t salt = (uint64_t) (i + 1) * UINT64_C(0x9E3779B97F4A7C15);
    for (size_t k = 0; k < parts; k++) {
      pair[k]->key = gvec_lw_key(e->key, ctx->chain ^ salt ^ (pair[k] == stroke_node ? UINT64_C(0xA5A5A5A5) : pair[k] == bold_node ? UINT64_C(0x5A5A5A5A) : 0), pair[k] == stroke_node || pair[k] == bold_node ? GVEC_LW_ROLE_STROKE : GVEC_LW_ROLE_SHAPE);
      pair[k]->site = gvec_lw_new_site(ctx, e, pair[k]->key);
      if (pair[k]->site == GVEC_LW_NO_SITE) {
        return GVEC_ERR_OOM;
      }
    }
    /* `text-shadow` of the span: a filter of the run, which draws the shadows under it. */
    if (!text.pieces[i].image && parts > 0 && !text.pieces[i].decoration) {
      GVEC_Svg_Style_Specified shadow_value;
      r = gvec_svg_get_specified(ctx->style, span, GVEC_SVG_PROP_TEXT_SHADOW, &shadow_value);
      if (r != GVEC_OK) {
        return r;
      }
      if (shadow_value.computed && strcmp(shadow_value.computed, "none") != 0) {
        bool shadow_ok;
        const GSHSCENE_Resource * shadow_filter = NULL;
        r = gvec_lw_text_shadow_filter(ctx, e, local, shadow_value.computed, &shadow_ok, &shadow_filter);
        if (r != GVEC_OK) {
          return r;
        }
        if (shadow_ok) {
          gvec_lw_node * shadow_group = gvec_lw_new_node(ctx, GVEC_LW_GROUP);
          if (!shadow_group) {
            return GVEC_ERR_OOM;
          }
          shadow_group->opacity = 1;
          shadow_group->filter = shadow_filter;
          shadow_group->key = gvec_lw_key(e->key, ctx->chain ^ salt ^ UINT64_C(0xF11F11F1), GVEC_LW_ROLE_FILTER);
          shadow_group->site = gvec_lw_new_site(ctx, e, shadow_group->key);
          if (shadow_group->site == GVEC_LW_NO_SITE) {
            return GVEC_ERR_OOM;
          }
          for (size_t k = 0; k < parts; k++) {
            r = gvec_lw_attach(ctx, shadow_group, pair[k]);
            if (r != GVEC_OK) {
              return r;
            }
          }
          pair[0] = shadow_group;
          parts = 1;
        }
      }
    }
    for (size_t k = 0; k < parts; k++) {
      sequence[n++] = pair[k];
    }
  }
  *count = n;
  return GVEC_OK;
}

/* What makes a span a group of its own around all it holds. */
typedef struct span_group {
  const GVEC_Svg_Instance * span; /* the outermost such span between the owner and the piece; NULL when there is none */
  bool filtered;
  double opacity;
} span_group;

/* Whether two instances are of one span, or of one pseudo-element: it has one on the first line and one off it, and a text that is read twice has them of each reading. */
static bool same_span(const GVEC_Svg_Instance * a, const GVEC_Svg_Instance * b) {
  if (!a || !b) {
    return a == b;
  }
  a = gvec_svg_instance_ordinary(a);
  b = gvec_svg_instance_ordinary(b);
  return a == b || (gvec_svg_instance_element(a) == gvec_svg_instance_element(b) && gvec_svg_instance_pseudo(a) == gvec_svg_instance_pseudo(b));
}

/* The outermost of the spans that hold a piece of `piece`, itself included and `owner` excluded, that has a `filter` or an opacity below one. */
static GVEC_Result group_of_span(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * owner, const GVEC_Svg_Instance * piece, span_group * out, bool * abandon) {
  memset(out, 0, sizeof *out);
  /* A span is one group on the first line and off it: neither property is inherited. */
  for (const GVEC_Svg_Instance * at = piece; at && !same_span(at, owner); at = gvec_svg_instance_parent(at)) {
    const GVEC_Svg_Instance * s = gvec_svg_instance_ordinary(at);
    GVEC_Svg_Style_Value filter, opacity;
    bool usable;
    bool boxless;
    GVEC_Result r = gvec_lw_contents(ctx, s, &boxless);
    if (r != GVEC_OK) {
      return r;
    }
    if (boxless) {
      continue; /* a span with no box has no `filter` and no opacity */
    }
    r = gvec_lw_read_property(ctx, s, GVEC_SVG_PROP_FILTER, GVEC_LOWER_STYLE, &filter, &usable);
    if (r == GVEC_OK && usable) {
      r = gvec_lw_read_property(ctx, s, GVEC_SVG_PROP_OPACITY, GVEC_LOWER_STYLE, &opacity, &usable);
    }
    if (r != GVEC_OK || !usable) {
      *abandon = !usable;
      return r;
    }
    const double alpha = opacity.kind == GVEC_SVG_STYLE_NUMBER ? (opacity.number < 0 ? 0 : (opacity.number > 1 ? 1 : opacity.number)) : 1;
    if (filter.reference_count != 0 || alpha < 1) {
      out->span = s;
      out->filtered = filter.reference_count != 0;
      out->opacity = alpha;
    }
  }
  return GVEC_OK;
}

static GVEC_Result text_level(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * text_inst, const GVEC_Svg_Instance * owner, bool filtered,
    const gvec_lw_text * text, const common * c, const GSHGEOM_Map * local, size_t i0, size_t i1, gvec_lw_node ** sequence, size_t * n, bool * abandon);

/* The pieces i0..i1 of a text, all inside the span `owner`, as one group that is faded by `alpha`. */
static GVEC_Result text_span_opacity(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * text_inst, const GVEC_Svg_Instance * owner, bool filtered, double alpha,
    const gvec_lw_text * text, const common * c, const GSHGEOM_Map * local, size_t i0, size_t i1, gvec_lw_node ** sequence, size_t * n, bool * abandon) {
  if (!(alpha > 0)) {
    return GVEC_OK; /* opacity zero draws nothing, whatever is inside */
  }
  if (!(alpha < 1)) {
    return text_level(ctx, text_inst, owner, filtered, text, c, local, i0, i1, sequence, n, abandon);
  }
  common cc = *c;
  cc.opacity = alpha;
  cc.composite = 0;
  cc.isolate = false;
  gvec_lw_node * group;
  bool skip;
  size_t m = 0;
  /* A pseudo-element's group, and those in it, are of elements that may have one outside it too. */
  const uint64_t saved_chain = ctx->chain;
  const GVEC_Pseudo pseudo = gvec_svg_instance_pseudo(owner);
  if (pseudo != GVEC_PSEUDO_NONE) {
    ctx->chain = gvec_lw_key(ctx->chain, (uint64_t) pseudo, GVEC_LW_ROLE_OPACITY);
  }
  GVEC_Result r = opacity_group(ctx, gvec_svg_instance_element(owner), &cc, &group, &skip);
  if (r != GVEC_OK || skip) {
    ctx->chain = saved_chain;
    return r;
  }
  gvec_lw_node ** inner = gvec_arena_alloc(&ctx->arena, PIECE_NODES * (i1 - i0) * sizeof *inner, sizeof(void *));
  r = inner ? text_level(ctx, text_inst, owner, filtered, text, c, local, i0, i1, inner, &m, abandon) : GVEC_ERR_OOM;
  if (r == GVEC_OK) {
    r = gvec_lw_append_all(ctx, group, inner, m);
  }
  ctx->chain = saved_chain;
  gvec_lw_wrap_leave(ctx);
  if (r == GVEC_OK && group->content) {
    sequence[(*n)++] = group;
  }
  return r;
}

/* The pieces i0..i1 of a text, all of the span `owner`'s, under the groups its `filter` makes: the filter's region is the box of the cells of the
 * span (a filter on a span is applied to the span's own glyphs, and what the text draws around them is not in it). */
static GVEC_Result text_span_filter(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * text_inst, const GVEC_Svg_Instance * owner, const gvec_lw_text * text,
    const common * c, double alpha, size_t i0, size_t i1, gvec_lw_node ** sequence, size_t * n, bool * abandon) {
  const GVEC_Svg_Element * fe = gvec_svg_instance_element(owner);
  if (!(alpha > 0)) {
    return GVEC_OK; /* opacity zero draws nothing, whatever is inside */
  }
  gvec_lw_filter_state state;
  gvec_lw_filter_set set;
  GVEC_Result r = gvec_lw_filter_begin(ctx, owner, &c->local, &state, &set);
  if (r != GVEC_OK) {
    return r;
  }
  if (state == GVEC_LW_FILTER_REFUSED) {
    *abandon = true;
    return GVEC_OK;
  }
  if (state == GVEC_LW_FILTER_ALL) {
    return GVEC_OK;
  }
  if (state == GVEC_LW_FILTER_NONE) {
    return text_span_opacity(ctx, text_inst, owner, false, alpha, text, c, &c->local, i0, i1, sequence, n, abandon);
  }
  set.groups[0]->opacity = alpha; /* the opacity applies to the filtered result */
  gvec_lw_node * chain[GVEC_LW_FILTER_LIST_MAX + 1];
  size_t count = 0;
  if (set.outer) {
    chain[count++] = set.outer;
  }
  for (size_t k = 0; k < set.count; k++) {
    chain[count++] = set.groups[k];
  }
  size_t entered = 0;
  for (; entered < count; entered++) {
    bool ok;
    r = gvec_lw_wrap_enter(ctx, fe, &ok);
    if (r != GVEC_OK || !ok) {
      break;
    }
  }
  if (entered < count) {
    while (entered--) {
      gvec_lw_wrap_leave(ctx);
    }
    return r;
  }
  GSHGEOM_Map identity;
  const size_t saved_open = ctx->open;
  if (set.outer) {
    /* The content is a picture drawn through the instance: its own list, one more picture deep, in the text's own space. */
    if (gshgeom_map_identity(2, &identity) != GSHGEOM_OK) {
      return GVEC_ERR_INTERNAL;
    }
    if (ctx->picture_depth + 1 > ctx->caps.picture_depth) {
      while (entered--) {
        gvec_lw_wrap_leave(ctx);
      }
      *abandon = true;
      return gvec_lw_refuse(ctx, fe, GVEC_LOWER_LIMIT, "the filtered span nests pictures deeper than the scene's limits allow");
    }
    ctx->picture_depth++;
    ctx->open = 0;
  }
  gvec_lw_node ** inner = gvec_arena_alloc(&ctx->arena, PIECE_NODES * (i1 - i0) * sizeof *inner, sizeof(void *));
  size_t m = 0;
  const GSHGEOM_Map saved_host = ctx->to_host;
  if (set.outer && !gvec_lw_compose(&saved_host, &set.outer->map, &ctx->to_host)) {
    r = gvec_lw_refuse(ctx, gvec_svg_instance_element(text_inst), GVEC_LOWER_LIMIT, "the filtered text is placed past the range the waist can carry");
  }
  else {
    r = inner ? text_level(ctx, text_inst, owner, true, text, c, set.outer ? &identity : &c->local, i0, i1, inner, &m, abandon) : GVEC_ERR_OOM;
  }
  ctx->to_host = saved_host;
  if (r == GVEC_OK) {
    r = gvec_lw_append_all(ctx, set.groups[set.count - 1], inner, m);
  }
  set.groups[set.count - 1]->content = true; /* the span is rendered, though what it paints may be nothing: the filter still has its result */
  if (set.outer) {
    ctx->picture_depth--;
    ctx->open = saved_open;
  }
  for (size_t k = 0; k < count; k++) {
    gvec_lw_wrap_leave(ctx);
  }
  for (size_t k = count; r == GVEC_OK && k-- > 1;) {
    r = gvec_lw_attach(ctx, chain[k - 1], chain[k]);
  }
  if (r == GVEC_OK && chain[0]->content) {
    sequence[(*n)++] = chain[0];
  }
  return r;
}

/* The pieces i0..i1 of a text, all inside `owner` (the text itself or a span): those of one span inside it that is a group are in that group,
 * together, and the others are drawn as they come. `filtered` says that `owner` is inside a filter: another filter in there is not lowered,
 * `*abandon` is set and the text is refused whole. */
static GVEC_Result text_level(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * text_inst, const GVEC_Svg_Instance * owner, bool filtered,
    const gvec_lw_text * text, const common * c, const GSHGEOM_Map * local, size_t i0, size_t i1, gvec_lw_node ** sequence, size_t * n, bool * abandon) {
  for (size_t i = i0, j; i < i1; i = j) {
    span_group group, next;
    GVEC_Result r = group_of_span(ctx, owner, text->pieces[i].inst, &group, abandon);
    if (r != GVEC_OK || *abandon) {
      return r;
    }
    for (j = i + 1; j < i1; j++) {
      r = group_of_span(ctx, owner, text->pieces[j].inst, &next, abandon);
      if (r != GVEC_OK || *abandon) {
        return r;
      }
      if (!same_span(next.span, group.span)) {
        break;
      }
    }
    if (!group.span) {
      r = text_pieces(ctx, text_inst, text, local, i, j, sequence, n);
    }
    else if (!group.filtered) {
      r = text_span_opacity(ctx, text_inst, group.span, filtered, group.opacity, text, c, local, i, j, sequence, n, abandon);
    }
    else if (filtered) {
      *abandon = true;
      r = gvec_lw_refuse(ctx, gvec_svg_instance_element(group.span), GVEC_LOWER_FILTER, "a filter on a span inside a span that has a filter is not lowered");
    }
    else {
      r = text_span_filter(ctx, text_inst, group.span, text, c, group.opacity, i, j, sequence, n, abandon);
    }
    if (r != GVEC_OK || *abandon) {
      return r;
    }
  }
  return GVEC_OK;
}

/* `text`: its content as glyph runs, each filled and stroked with the paint of the span it is of, in the span's paint order, under the
 * opacity of the spans that hold it; a gradient or a pattern is placed in the box of the whole text. */
static GVEC_Result lw_text(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  common c;
  /* A hidden text may hold a span that is not: the layout leaves the hidden glyphs out. */
  const bool leaf = !gvec_svg_element_first_child(e);
  GVEC_Result r = prepare(ctx, inst, frame, leaf, &c);
  if (r != GVEC_OK || !c.draw) {
    return r;
  }
  if (!c.visible) {
    mark_rendered(ctx, inst);
  }
  ctx->item_local = c.local;
  ctx->item_crisp = false;
  gvec_lw_text text;
  bool usable;
  r = gvec_lw_text_layout(ctx, inst, &text, &usable);
  if (r != GVEC_OK || !usable || text.count == 0) {
    return r;
  }
  ctx->paint_box = text.box;
  gvec_lw_node ** sequence = gvec_arena_alloc(&ctx->arena, PIECE_NODES * text.count * sizeof *sequence, sizeof(void *));
  if (!sequence) {
    return GVEC_ERR_OOM;
  }
  size_t n = 0;
  bool abandon = false;
  r = text_level(ctx, inst, inst, false, &text, &c, &c.local, 0, text.count, sequence, &n, &abandon);
  if (r != GVEC_OK || abandon) {
    return r;
  }
  if (n == 0) {
    return GVEC_OK;
  }
  gvec_lw_node * group;
  bool skip;
  r = opacity_group(ctx, e, &c, &group, &skip);
  if (r != GVEC_OK || skip) {
    return r;
  }
  if (ctx->levels + 1 > ctx->caps.node_depth) {
    r = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the drawing nests deeper than the scene's limits allow");
  }
  else {
    r = gvec_lw_append_all(ctx, TARGET(group, parent), sequence, n);
  }
  if (group) {
    gvec_lw_wrap_leave(ctx);
    if (r == GVEC_OK) {
      r = gvec_lw_attach(ctx, parent, group);
    }
  }
  return r;
}

//-----------------------------------------------------------------------------
// Viewports: `svg`, and `symbol` drawn by a `use`
//-----------------------------------------------------------------------------

static GVEC_Result read_length(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, GVEC_Svg_Property property, double fallback,
    double * out, bool * usable) {
  GVEC_Svg_Style_Value v;
  GVEC_Result r = gvec_lw_read_property(ctx, inst, property, GVEC_LOWER_STYLE, &v, usable);
  if (r != GVEC_OK || !*usable) {
    return r;
  }
  *out = v.kind == GVEC_SVG_STYLE_LENGTH && !v.length_auto ? v.number : fallback;
  return GVEC_OK;
}

/* The viewport of an `svg` or a `symbol` instance: its place `x`, `y`, its size `w`, `h`, and `inner`, the map of its content to the space of the
 * element (the translation to the viewport and the viewBox's map, a symbol's reference point included).  *state is 0 when it is made, 1 when the
 * viewport or the viewBox has no size (the element is not rendered), 2 when the numbers pass the range the waist carries (*why says which). */
GVEC_Result gvec_lw_viewport_inner(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, double * out_x, double * out_y, double * out_w, double * out_h,
    GSHGEOM_Map * out_inner, int * state, const char ** why) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  *state = 0;
  *why = NULL;
  bool outermost = gvec_svg_instance_parent(inst) == NULL;
  double vw, vh;
  gvec_svg_instance_viewport(inst, &vw, &vh);
  double x = 0, y = 0, w = vw, h = vh;
  bool usable;
  GVEC_Result r;
  if (!outermost) {
    r = read_length(ctx, inst, GVEC_SVG_PROP_X, 0, &x, &usable);
    if (r != GVEC_OK || !usable) {
      *state = 3;
      return r;
    }
    r = read_length(ctx, inst, GVEC_SVG_PROP_Y, 0, &y, &usable);
    if (r != GVEC_OK || !usable) {
      *state = 3;
      return r;
    }
  }
  r = read_length(ctx, inst, GVEC_SVG_PROP_WIDTH, vw, &w, &usable);
  if (r != GVEC_OK || !usable) {
    *state = 3;
    return r;
  }
  r = read_length(ctx, inst, GVEC_SVG_PROP_HEIGHT, vh, &h, &usable);
  if (r != GVEC_OK || !usable) {
    *state = 3;
    return r;
  }
  bool has_w, has_h;
  double ow = 0, oh = 0;
  gvec_svg_instance_override(inst, &has_w, &ow, &has_h, &oh);
  if (has_w) {
    w = ow;
  }
  if (has_h) {
    h = oh;
  }
  GVEC_Svg_View_Box box;
  bool has_box = gvec_svg_view_box_of(e, &box);
  const bool image = outermost && ctx->document->image;
  const bool synthesized = image && !has_box;
  if (synthesized) {
    box.x = box.y = 0;
    box.width = w;
    box.height = h;
    has_box = true;
    w = vw;
    h = vh;
  }
  if (!(w > 0) || !(h > 0) || (has_box && (!(box.width > 0) || !(box.height > 0)))) {
    *state = 1;
    return GVEC_OK;
  }
  GSHGEOM_Map view;
  bool has_view = false;
  if (has_box) {
    GVEC_Svg_Preserve_Aspect_Ratio par = {GVEC_SVG_ALIGN_X_MID_Y_MID, 0, 0};
    const GVEC_Svg_Attribute * p = gvec_svg_element_find_attribute(e, "preserveAspectRatio");
    if (p && gvec_svg_attribute_class(p) == GVEC_SVG_ATTR_TYPED) {
      gvec_svg_attribute_preserve_aspect_ratio(p, &par);
    }
    if (image && (ctx->document->image_stretched || (synthesized && !ctx->document->view_count))) {
      par.align = GVEC_SVG_ALIGN_NONE;
    }
    if (!gvec_lw_viewbox_map(&box, &par, w, h, &view)) {
      *state = 2;
      *why = "the viewBox is past the range the waist can carry";
      return GVEC_OK;
    }
    has_view = true;
  }
  if (gvec_svg_element_kind(e) == GVEC_SVG_KIND_SYMBOL) {
    /* A symbol's reference point is placed at its x, y instead of the corner of its viewport; one that is not given moves
     * nothing in its direction (SVG 2, 5.5.1). The point is in the content's coordinates, after the viewBox. */
    for (int axis = 0; axis < 2; axis++) {
      const GVEC_Svg_Attribute * ref_attribute = gvec_svg_element_find_attribute(e, axis ? "refY" : "refX");
      GVEC_Svg_Length length;
      if (!ref_attribute || gvec_svg_attribute_class(ref_attribute) != GVEC_SVG_ATTR_TYPED || !gvec_svg_attribute_length(ref_attribute, &length)) {
        continue;
      }
      double v;
      if (length.unit == GVEC_SVG_UNIT_PERCENT) { /* the keywords: 0%, 50% and 100% of the viewBox, or of the viewport without one */
        double origin = has_box ? (axis ? box.y : box.x) : 0;
        double extent = has_box ? (axis ? box.height : box.width) : (axis ? h : w);
        v = origin + extent * length.value / 100.0;
      }
      else {
        bool unit_usable;
        GVEC_Result ur = gvec_lw_unit_length(ctx, e, &length, &v, &unit_usable);
        if (ur != GVEC_OK) {
          return ur;
        }
        if (!unit_usable) {
          *state = 2;
          *why = "a symbol reference point is in a unit the lowering does not know";
          return GVEC_OK;
        }
      }
      GSHGEOM_Point at, ref;
      memset(&ref, 0, sizeof ref);
      ref.x = axis ? 0 : v;
      ref.y = axis ? v : 0;
      if (has_view) {
        if (gshgeom_map_apply_point(&view, ref, &at) != GSHGEOM_OK) {
          *state = 2;
          *why = "the reference point is past the range the waist can carry";
          return GVEC_OK;
        }
      }
      else {
        at = ref;
      }
      if (axis) {
        y -= at.y;
      }
      else {
        x -= at.x;
      }
    }
  }
  GSHGEOM_Map inner;
  if (gshgeom_map_translate(2, x, y, 0, &inner) != GSHGEOM_OK) {
    *state = 2;
    *why = "the viewport is past the range the waist can carry";
    return GVEC_OK;
  }
  if (has_view && !gvec_lw_compose(&inner, &view, &inner)) {
    *state = 2;
    *why = "the viewBox is past the range the waist can carry";
    return GVEC_OK;
  }
  if (outermost && ctx->document->has_view_matrix) {
    const double * m = ctx->document->view_matrix;
    const double rows[4] = {m[0], m[2], m[1], m[3]}, t[2] = {m[4], m[5]};
    if (gshgeom_map_from_matrix(2, rows, t, &view) != GSHGEOM_OK || !gvec_lw_compose(&inner, &view, &inner)) {
      *state = 2;
      *why = "the fragment's transform is past the range the waist can carry";
      return GVEC_OK;
    }
  }
  *out_x = x;
  *out_y = y;
  *out_w = w;
  *out_h = h;
  *out_inner = inner;
  return GVEC_OK;
}

static GVEC_Result lw_viewport(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  common c;
  GVEC_Result r = prepare(ctx, inst, frame, false, &c);
  if (r != GVEC_OK || !c.draw) {
    return r;
  }
  double x, y, w, h;
  GSHGEOM_Map inner;
  int state;
  const char * why;
  r = gvec_lw_viewport_inner(ctx, inst, &x, &y, &w, &h, &inner, &state, &why);
  if (r != GVEC_OK || state == 3) {
    return r;
  }
  if (state == 1) {
    return gvec_diag_add(ctx->diagnostics, GVEC_DIAG_NOTICE, GVEC_DIAG_RENDERING_DISABLED, 0, e->node.line, e->node.column,
        e->node.offset, e->name, "a viewport or viewBox of no size disables the rendering of the element");
  }
  mark_rendered(ctx, inst);
  if (state == 2) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, why);
  }
  bool usable;
  GSHGEOM_Map children_frame;
  if (!gvec_lw_compose(&c.local, &inner, &children_frame)) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the viewport is past the range the waist can carry");
  }
  GVEC_Svg_Style_Value overflow;
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_OVERFLOW, GVEC_LOWER_STYLE, &overflow, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  /* `auto` clips a viewport inside another one (SVG 2, 3.8); the outermost has no scrolling mechanism here, and is not clipped. */
  const GVEC_Svg_Instance * above = gvec_svg_instance_parent(inst);
  const bool outermost = !above || gvec_svg_element_kind(gvec_svg_instance_element(above)) == GVEC_SVG_KIND_FOREIGN_OBJECT;
  bool clips = !(gvec_lw_keyword_is(&overflow, "visible") || (outermost && gvec_lw_keyword_is(&overflow, "auto")));
  gvec_lw_node * clip = NULL;
  if (clips) {
    gvec_lw_geometry geometry;
    const GSHSCENE_Resource * rect = NULL;
    r = gvec_lw_rect_path(ctx, x, y, w, h, &geometry, &rect);
    if (r != GVEC_OK) {
      return r;
    }
    if (geometry != GVEC_LW_GEOMETRY_PATH) {
      return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the viewport is past the range the waist can carry");
    }
    clip = gvec_lw_new_node(ctx, GVEC_LW_CLIP);
    if (!clip) {
      return GVEC_ERR_OOM;
    }
    clip->map = c.local;
    clip->resource = rect;
    clip->rule = GSHGEOM_FILL_NONZERO;
    clip->key = gvec_lw_key(e->key, ctx->chain, GVEC_LW_ROLE_CLIP);
    clip->site = gvec_lw_new_site(ctx, e, clip->key);
    if (clip->site == GVEC_LW_NO_SITE) {
      return GVEC_ERR_OOM;
    }
  }
  gvec_lw_node * group;
  bool skip;
  r = opacity_group(ctx, e, &c, &group, &skip);
  if (r != GVEC_OK || skip) {
    return r;
  }
  gvec_lw_node * target = TARGET(group, parent);
  bool clip_entered = false;
  if (clip) {
    r = gvec_lw_wrap_enter(ctx, e, &clip_entered);
  }
  if (r == GVEC_OK && (!clip || clip_entered)) {
    r = gvec_lw_children(ctx, inst, &children_frame, clip ? clip : target);
    if (clip) {
      gvec_lw_wrap_leave(ctx);
      if (r == GVEC_OK) {
        r = gvec_lw_attach(ctx, target, clip);
      }
    }
  }
  if (group) {
    gvec_lw_wrap_leave(ctx);
    if (r == GVEC_OK) {
      r = gvec_lw_attach(ctx, parent, group);
    }
  }
  return r;
}

//-----------------------------------------------------------------------------
// `use`
//-----------------------------------------------------------------------------

static GVEC_Result push_use(gvec_lw_ctx * ctx, const GVEC_Svg_Element * use) {
  if (ctx->use_stack_count == ctx->use_stack_capacity) {
    size_t capacity = ctx->use_stack_capacity ? ctx->use_stack_capacity * 2 : 16, bytes;
    if (!gcu_safe_mul_size(capacity, sizeof *ctx->use_stack, &bytes)) {
      return GVEC_ERR_OOM;
    }
    void * fresh = gvec_realloc(ctx->allocator, (void *) ctx->use_stack, bytes);
    if (!fresh) {
      return GVEC_ERR_OOM;
    }
    ctx->use_stack = fresh;
    ctx->use_stack_capacity = capacity;
  }
  ctx->use_stack[ctx->use_stack_count++] = use;
  return GVEC_OK;
}

static GVEC_Result lw_use(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  common c;
  GVEC_Result r = prepare(ctx, inst, frame, false, &c);
  if (r != GVEC_OK || !c.draw) {
    return r;
  }
  const GVEC_Svg_Element * target = gvec_svg_element_href_target(e);
  gvec_lw_ctx * external = NULL; /* the context of the document of `target`, when it is in another one */
  if (!target) {
    /* Why there is no referent: a cycle, which is an error of the document (reported when it was loaded, and the use draws nothing, as
     * every renderer draws it), an expansion past the limit (diagnosed too, and refused), a reference to another document (never
     * fetched), or a reference to nothing (diagnosed; the use draws nothing). */
    if (gvec_svg_element_expansion_limited(e)) {
      return gvec_lw_refuse(ctx, e, GVEC_LOWER_EXPANSION_LIMIT, "the use instantiates more elements than the limit allows");
    }
    const GVEC_Svg_Attribute * href = gvec_svg_element_find_attribute(e, "href");
    if (!href) {
      href = gvec_svg_element_find_attribute(e, "xlink:href");
    }
    GVEC_Svg_Reference ref;
    if (href && gvec_svg_attribute_class(href) == GVEC_SVG_ATTR_TYPED && gvec_svg_attribute_reference(href, &ref) &&
        (ref.kind == GVEC_SVG_REF_EXTERNAL || ref.kind == GVEC_SVG_REF_DATA)) {
      if (ref.kind == GVEC_SVG_REF_DATA) {
        /* A `data:` URL is of no origin, and the document a use names has to be of its own document's. */
        return gvec_diag_add(ctx->diagnostics, GVEC_DIAG_WARNING, GVEC_DIAG_REFERENCE_MISSING, 0, e->node.line, e->node.column, e->node.offset, e->name,
            "a use names no element of a data: URL: nothing is drawn");
      }
      if (!gvec_res_enabled(ctx->res)) {
        return gvec_lw_refuse(ctx, e, GVEC_LOWER_EXTERNAL_REFERENCE, "the use refers to something outside the document, which is never fetched");
      }
      /* An element of another document, asked of the resolver: it is lowered by a context of that document's own. */
      bool ready;
      r = gvec_lw_external_target(ctx, inst, ref.url, &external, &target, &ready);
      if (r != GVEC_OK || !ready) {
        return r;
      }
    }
    else {
      return GVEC_OK;
    }
  }
  for (size_t i = 0; i < ctx->use_stack_count; i++) {
    if (ctx->use_stack[i] == e) {
      return GVEC_OK; /* a cycle through the instances: an error of the document, drawn as nothing */
    }
  }
  double x = 0, y = 0;
  bool usable = true;
  if (!c.boxless) {
    r = read_length(ctx, inst, GVEC_SVG_PROP_X, 0, &x, &usable);
    if (r != GVEC_OK || !usable) {
      return r;
    }
    r = read_length(ctx, inst, GVEC_SVG_PROP_Y, 0, &y, &usable);
    if (r != GVEC_OK || !usable) {
      return r;
    }
  }
  GSHGEOM_Map shift, placement;
  if (gshgeom_map_translate(2, x, y, 0, &shift) != GSHGEOM_OK || !gvec_lw_compose(&c.local, &shift, &placement)) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the use is placed past the range the waist can carry");
  }
  const GVEC_Svg_Instance * clone = NULL;
  if (external) {
    /* The use's own style is made before the clone is: the clone inherits from it, and the other document's context only reads it. */
    const GMARK_CSS_Computed_Style * use_style;
    r = gvec_svg_instance_style(ctx->style, inst, &use_style);
    if (r == GVEC_OK) {
      r = gvec_svg_instance_use_in(external->style, ctx->style, inst, target, &clone);
    }
  }
  else {
    r = gvec_svg_instance_use(ctx->style, inst, &clone);
  }
  if (r == GVEC_ERR_LIMIT) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_EXPANSION_LIMIT, "the use instantiates more elements than the limit allows");
  }
  if (r != GVEC_OK) {
    return r;
  }
  gvec_lw_node * use = gvec_lw_new_node(ctx, GVEC_LW_USE);
  gvec_lw_node * group;
  if (!use) {
    return GVEC_ERR_OOM;
  }
  use->map = placement;
  use->key = gvec_lw_key(e->key, ctx->chain, GVEC_LW_ROLE_INSTANCE);
  use->container_key = gvec_lw_key(e->key, ctx->chain, GVEC_LW_ROLE_CONTAINER);
  use->site = gvec_lw_new_site(ctx, e, use->key);
  use->container_site = gvec_lw_new_site(ctx, e, use->container_key);
  if (use->site == GVEC_LW_NO_SITE || use->container_site == GVEC_LW_NO_SITE) {
    return GVEC_ERR_OOM;
  }
  bool skip;
  r = opacity_group(ctx, e, &c, &group, &skip);
  if (r != GVEC_OK || skip) {
    return r;
  }
  /* The instance is a level and its target another, and the picture is a list of its own. */
  if (ctx->levels + 3 > ctx->caps.node_depth || ctx->picture_depth + 1 > ctx->caps.picture_depth) {
    if (group) {
      gvec_lw_wrap_leave(ctx);
    }
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the use nests pictures deeper than the scene's limits allow");
  }
  /* The referent is drawn inside the use: its keys are those of the chain through the use. */
  uint64_t saved_chain = ctx->chain;
  size_t saved_open = ctx->open;
  ctx->levels += 2;
  ctx->picture_depth++;
  ctx->open = 0;
  uint8_t buf[16];
  for (int i = 0; i < 8; i++) {
    buf[i] = (uint8_t) (saved_chain >> (8 * i));
    buf[8 + i] = (uint8_t) (e->key >> (8 * i));
  }
  ctx->chain = gvec_svg_hash64(buf, sizeof buf);
  ctx->use_depth++;
  /* `context-fill` and `context-stroke` in the referent are the paints of the `use`. */
  const gvec_lw_context saved_context = ctx->context;
  const GSHGEOM_Map saved_host = ctx->to_host;
  gvec_lw_context_piece pieces[2];
  r = gvec_lw_context_paint(ctx, inst, GVEC_SVG_PROP_FILL, &pieces[0], &usable);
  if (r == GVEC_OK && usable) {
    r = gvec_lw_context_paint(ctx, inst, GVEC_SVG_PROP_STROKE, &pieces[1], &usable);
  }
  if (r == GVEC_OK && usable && external && (pieces[0].paint.kind == GVEC_SVG_PAINT_SERVER || pieces[1].paint.kind == GVEC_SVG_PAINT_SERVER)) {
    /* A paint server is an element of the document that names it: the other document's elements cannot be filled with it. */
    r = gvec_lw_refuse(ctx, e, GVEC_LOWER_CONTEXT_PAINT, "the use of an element of another document has a paint server as its fill or stroke, which that element's context-fill or context-stroke would name");
    usable = false;
  }
  if (r == GVEC_OK && usable) {
    /* A gradient among them is placed in the box of what the use draws, in the use's space: the picture's space is that moved by `x` and `y`. */
    GSHGEOM_Map unshift, back;
    GSHGEOM_Bounds box;
    bool asked = false, known = false;
    for (int i = 0; r == GVEC_OK && i < 2; i++) {
      gvec_lw_context_piece * piece = &pieces[i];
      if (piece->carried) {
        gvec_lw_context_carry(piece, &placement);
        continue;
      }
      piece->inst = NULL;
      if (piece->paint.kind != GVEC_SVG_PAINT_SERVER) {
        continue;
      }
      if (!asked) {
        asked = true;
        r = gvec_lw_element_box(ctx, clone, &box, &known);
        known = r == GVEC_OK && known && gshgeom_map_translate(2, -x, -y, 0, &unshift) == GSHGEOM_OK && gvec_lw_normal(&unshift, &back);
        if (known) {
          /* The box is of the target as the picture has it; in the use's space it is moved by `x` and `y`. */
          box.min.x += x;
          box.max.x += x;
          box.min.y += y;
          box.max.y += y;
        }
      }
      if (known) {
        piece->inst = inst;
        piece->back = back;
        piece->box = box;
        piece->box_set = true;
      }
    }
    ctx->context.set = true;
    ctx->context.fill = pieces[0];
    ctx->context.stroke = pieces[1];
    if (r == GVEC_OK) {
      r = push_use(ctx, e);
    }
    if (r == GVEC_OK) {
      GSHGEOM_Map identity;
      if (!gvec_lw_compose(&saved_host, &placement, &ctx->to_host)) {
        r = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the use is placed past the range the waist can carry");
      }
      else if (external) {
        gvec_lw_external_sync(ctx, external);
        r = gshgeom_map_identity(2, &identity) == GSHGEOM_OK ? lw_element(external, clone, &identity, use) : GVEC_ERR_INTERNAL;
        gvec_lw_external_done(ctx, external);
      }
      else {
        r = gshgeom_map_identity(2, &identity) == GSHGEOM_OK ? lw_element(ctx, clone, &identity, use) : GVEC_ERR_INTERNAL;
      }
      ctx->use_stack_count--;
    }
  }
  ctx->context = saved_context;
  ctx->to_host = saved_host;
  ctx->use_depth--;
  ctx->chain = saved_chain;
  ctx->levels -= 2;
  ctx->picture_depth--;
  ctx->open = saved_open;
  if (r == GVEC_OK) {
    mark_rendered(ctx, inst);
    r = gvec_lw_attach(ctx, TARGET(group, parent), use);
  }
  if (group) {
    gvec_lw_wrap_leave(ctx);
    if (r == GVEC_OK) {
      r = gvec_lw_attach(ctx, parent, group);
    }
  }
  return r;
}

//-----------------------------------------------------------------------------
// Elements that are refused whole
//-----------------------------------------------------------------------------

/* An element of a kind that is only refused: unless it is removed by a condition or by `display` (or, for a leaf, cannot be seen),
 * it is refused whole with `reason`. */
static GVEC_Result lw_refused_kind(
    gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, GVEC_Lower_Reason reason, const char * message, bool leaf) {
  GVEC_Svg_Style_Value v;
  bool usable;
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  if (gvec_svg_element_conditional_false(e)) {
    return GVEC_OK;
  }
  GVEC_Result r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_DISPLAY, GVEC_LOWER_STYLE, &v, &usable);
  if (r != GVEC_OK || !usable || gvec_lw_keyword_is(&v, "none") || gvec_lw_keyword_is(&v, "contents")) {
    return r;
  }
  if (leaf) {
    r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_VISIBILITY, GVEC_LOWER_STYLE, &v, &usable);
    if (r != GVEC_OK || !usable || gvec_lw_keyword_is(&v, "hidden") || gvec_lw_keyword_is(&v, "collapse")) {
      return r;
    }
  }
  return gvec_lw_refuse(ctx, e, reason, message);
}

static GVEC_Result lw_content(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  if (ctx->depth >= ctx->max_depth) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the drawing nests deeper than the limit allows once references are expanded");
  }
  GVEC_Result r;
  ctx->depth++;
  switch (gvec_svg_element_kind(e)) {
  case GVEC_SVG_KIND_G:
  case GVEC_SVG_KIND_A:
    r = lw_group(ctx, inst, frame, parent);
    break;
  case GVEC_SVG_KIND_SWITCH:
    r = lw_switch(ctx, inst, frame, parent);
    break;
  case GVEC_SVG_KIND_SVG: {
    bool contents;
    r = gvec_lw_contents(ctx, inst, &contents);
    if (r == GVEC_OK && !contents) {
      r = lw_viewport(ctx, inst, frame, parent);
    }
    else if (r == GVEC_OK && inst != gvec_svg_instance_root(ctx->style) && !gvec_svg_element_conditional_false(e)) {
      r = gvec_lw_children(ctx, inst, frame, parent); /* the outermost `svg` has a box, or none */
    }
    break;
  }
  case GVEC_SVG_KIND_SYMBOL: {
    /* A symbol is drawn only as the referent of a use. */
    const GVEC_Svg_Instance * use = gvec_svg_instance_use_context(inst);
    r = use && gvec_svg_instance_parent(inst) == use ? lw_viewport(ctx, inst, frame, parent) : GVEC_OK;
    break;
  }
  case GVEC_SVG_KIND_USE:
    r = lw_use(ctx, inst, frame, parent);
    break;
  case GVEC_SVG_KIND_PATH:
  case GVEC_SVG_KIND_POLYGON:
  case GVEC_SVG_KIND_POLYLINE:
  case GVEC_SVG_KIND_LINE:
  case GVEC_SVG_KIND_RECT:
  case GVEC_SVG_KIND_CIRCLE:
  case GVEC_SVG_KIND_ELLIPSE:
    r = lw_shape(ctx, inst, frame, parent);
    break;
  case GVEC_SVG_KIND_TEXT:
    r = lw_text(ctx, inst, frame, parent);
    break;
  case GVEC_SVG_KIND_IMAGE:
    r = lw_image(ctx, inst, frame, parent);
    break;
  case GVEC_SVG_KIND_FOREIGN_OBJECT:
    r = ctx->options && ctx->options->foreign ? lw_foreign_object(ctx, inst, frame, parent)
                                              : lw_refused_kind(ctx, inst, GVEC_LOWER_FOREIGN_OBJECT, "the content of a foreignObject is drawn by the caller's callback, and none was given", false);
    break;
  case GVEC_SVG_KIND_AUDIO:
  case GVEC_SVG_KIND_VIDEO:
  case GVEC_SVG_KIND_CANVAS:
  case GVEC_SVG_KIND_IFRAME:
    r = lw_refused_kind(ctx, inst, GVEC_LOWER_EMBEDDED_CONTENT, "embedded content is never rendered by this library", true);
    break;
  default:
    /* Never rendered by definition: definitions, descriptions, paint servers, markers, clip paths, masks, filters, styles,
     * scripts, animation, and what SVG 2 does not define. They are not refusals. */
    r = GVEC_OK;
    break;
  }
  ctx->depth--;
  /* The element and everything under it are done: its style is not read again. */
  gvec_svg_instance_release(ctx->style, inst);
  return r;
}

/* An element: its content, under the clips its `clip-path` makes when it has one (SVG 2, 14.3; the clips are outside the element's own
 * opacity group, which composes the same way, a clip and an opacity commuting). */
static GVEC_Result lw_element_body(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent);

/* The element being lowered and its frame are what a measure of its box needs to give a foreignObject inside it the map it is drawn under. */
static GVEC_Result lw_element(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent) {
  const GVEC_Svg_Instance * saved_inst = ctx->frame_inst;
  const GSHGEOM_Map saved_map = ctx->frame_map;
  ctx->frame_inst = inst;
  ctx->frame_map = *frame;
  GVEC_Result r = lw_element_body(ctx, inst, frame, parent);
  ctx->frame_inst = saved_inst;
  ctx->frame_map = saved_map;
  return r;
}

static GVEC_Result lw_element_body(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent) {
  bool contents;
  GVEC_Result r = gvec_lw_contents(ctx, inst, &contents);
  if (r != GVEC_OK || (contents && gvec_svg_element_kind(gvec_svg_instance_element(inst)) != GVEC_SVG_KIND_SYMBOL)) {
    /* An element with no box has no `clip-path`, `mask` or `filter`. */
    return r != GVEC_OK ? r : lw_content(ctx, inst, frame, parent);
  }
  gvec_lw_clip_state state;
  gvec_lw_node * clips[GVEC_LW_CLIP_MAX + 2 + GVEC_LW_FILTER_LIST_MAX]; /* the clips, the mask's group, and the filter's instance and groups */
  size_t count = 0;
  r = gvec_lw_clip_begin(ctx, inst, frame, &state, clips, &count);
  if (r != GVEC_OK || state == GVEC_LW_CLIP_REFUSED || state == GVEC_LW_CLIP_ALL) {
    gvec_svg_instance_release(ctx->style, inst);
    return r;
  }
  /* The mask is a group inside the clips: the clipped element is what is masked. */
  gvec_lw_mask_state masked;
  gvec_lw_node * mask_group = NULL;
  r = gvec_lw_mask_begin(ctx, inst, frame, &masked, &mask_group);
  if (r != GVEC_OK || masked == GVEC_LW_MASK_REFUSED || masked == GVEC_LW_MASK_ALL) {
    gvec_svg_instance_release(ctx->style, inst);
    return r;
  }
  if (masked == GVEC_LW_MASK_NODE) {
    /* A mask is an isolated group, so what the element blends with is the group's result: the blend belongs to the mask group. */
    GVEC_Svg_Style_Value blend;
    bool usable;
    r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_MIX_BLEND_MODE, GVEC_LOWER_STYLE, &blend, &usable);
    if (r != GVEC_OK) {
      return r;
    }
    if (usable && blend_composite(&blend) != 0) {
      mask_group->composite = blend_composite(&blend);
      ctx->blend_moved = inst;
    }
    clips[count++] = mask_group;
  }
  /* The filter is a group inside the mask: the clipped, masked element's content is what is filtered (Filter Effects: filter, then clip, mask, opacity). */
  gvec_lw_filter_state filtered;
  gvec_lw_filter_set filter;
  r = gvec_lw_filter_begin(ctx, inst, frame, &filtered, &filter);
  if (r != GVEC_OK || filtered == GVEC_LW_FILTER_REFUSED || filtered == GVEC_LW_FILTER_ALL) {
    gvec_svg_instance_release(ctx->style, inst);
    return r;
  }
  gvec_lw_node * const filter_inner = filter.outer ? filter.groups[0] : NULL; /* a rotated element: the group inside the instance that carries its transform */
  gvec_lw_node * const filter_content = filtered == GVEC_LW_FILTER_NODE ? filter.groups[filter.count - 1] : NULL; /* the innermost group */
  if (filtered == GVEC_LW_FILTER_NODE) {
    /* The opacity applies to the filtered result (FL20), so the outermost filter group carries it and the content does not. */
    GVEC_Svg_Style_Value opacity;
    bool usable;
    r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_OPACITY, GVEC_LOWER_STYLE, &opacity, &usable);
    if (r != GVEC_OK) {
      return r;
    }
    if (usable && opacity.kind == GVEC_SVG_STYLE_NUMBER) {
      filter.groups[0]->opacity = opacity.number < 0 ? 0 : (opacity.number > 1 ? 1 : opacity.number);
    }
    ctx->opacity_moved = inst;
    if (filter.outer) {
      clips[count++] = filter.outer;
      ctx->transform_moved = inst;
    }
    for (size_t i = 0; i < filter.count; i++) {
      clips[count++] = filter.groups[i];
    }
  }
  if (count == 0) {
    return lw_content(ctx, inst, frame, parent);
  }
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  size_t entered = 0;
  for (; entered < count; entered++) {
    bool ok;
    r = gvec_lw_wrap_enter(ctx, e, &ok);
    if (r != GVEC_OK || !ok) {
      break;
    }
  }
  if (entered < count) {
    while (entered--) {
      gvec_lw_wrap_leave(ctx);
    }
    gvec_svg_instance_release(ctx->style, inst);
    return r;
  }
  GSHGEOM_Map identity;
  const size_t saved_open = ctx->open;
  if (filter_inner) {
    /* The content is a picture drawn through the instance: its own list, one more picture deep, in the element's own space. */
    if (gshgeom_map_identity(2, &identity) != GSHGEOM_OK) {
      return GVEC_ERR_INTERNAL;
    }
    if (ctx->picture_depth + 1 > ctx->caps.picture_depth) {
      while (entered--) {
        gvec_lw_wrap_leave(ctx);
      }
      gvec_svg_instance_release(ctx->style, inst);
      return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the filtered element nests pictures deeper than the scene's limits allow");
    }
    ctx->picture_depth++;
    ctx->open = 0;
  }
  /* What the walk of this element records of its own rendering is its alone: a child's filter has a flag of its own. */
  const GVEC_Svg_Instance * saved_owner = ctx->filter_owner;
  const bool saved_rendered = ctx->filter_rendered;
  ctx->filter_owner = filtered == GVEC_LW_FILTER_NODE ? inst : NULL;
  ctx->filter_rendered = false;
  const GSHGEOM_Map saved_host = ctx->to_host;
  if (filter_inner && !gvec_lw_compose(&saved_host, &filter.outer->map, &ctx->to_host)) {
    r = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the filtered element is placed past the range the waist can carry");
  }
  else {
    r = lw_content(ctx, inst, filter_inner ? &identity : frame, clips[count - 1]);
  }
  ctx->to_host = saved_host;
  if (filtered == GVEC_LW_FILTER_NODE && ctx->filter_rendered) {
    /* A group of a filter is drawn when the element is rendered, though nothing is inside it (an empty group is dropped otherwise). */
    filter_content->content = true;
  }
  ctx->filter_owner = saved_owner;
  ctx->filter_rendered = saved_rendered;
  if (filter_inner) {
    ctx->picture_depth--;
    ctx->open = saved_open;
  }
  for (size_t i = 0; i < count; i++) {
    gvec_lw_wrap_leave(ctx);
  }
  for (size_t i = count; r == GVEC_OK && i-- > 1;) {
    r = gvec_lw_attach(ctx, clips[i - 1], clips[i]);
  }
  return r == GVEC_OK ? gvec_lw_attach(ctx, parent, clips[0]) : r;
}

GVEC_Result gvec_lw_root_size(gvec_lw_ctx * ctx, double * width, double * height) {
  const GVEC_Svg_Instance * root = gvec_svg_instance_root(ctx->style);
  if (!root) {
    return GVEC_ERR_OOM;
  }
  double vw, vh;
  gvec_svg_instance_viewport(root, &vw, &vh);
  if (ctx->document->image) {
    *width = vw;
    *height = vh;
    return GVEC_OK;
  }
  bool usable;
  GVEC_Result r = read_length(ctx, root, GVEC_SVG_PROP_WIDTH, vw, width, &usable);
  if (r == GVEC_OK && usable) {
    r = read_length(ctx, root, GVEC_SVG_PROP_HEIGHT, vh, height, &usable);
  }
  if (r == GVEC_OK && !usable) {
    *width = vw;
    *height = vh;
  }
  if (r != GVEC_OK) {
    return r;
  }
  /* A document that gives no size and no viewBox is as large as its drawing reaches right and down, strokes included. */
  const GVEC_Svg_Element * e = gvec_svg_instance_element(root);
  if (!gvec_svg_element_find_attribute(e, "viewBox")) {
    bool no_w = !gvec_svg_element_find_attribute(e, "width"), no_h = !gvec_svg_element_find_attribute(e, "height");
    if (no_w || no_h) {
      GSHGEOM_Bounds box;
      bool known;
      r = gvec_lw_content_box(ctx, root, &box, &known);
      if (r == GVEC_OK && known && !box.empty && box.max.x > 0 && box.max.y > 0) {
        *width = no_w ? box.max.x : *width;
        *height = no_h ? box.max.y : *height;
      }
    }
  }
  return r;
}

/* The sheets of the document's `style` elements are applied by the style layer. One it cannot apply (an `@import`, which is never fetched, or a
 * conditional rule) refuses its element: drawing without it would be drawing the wrong picture. */
GVEC_Result gvec_lw_sheets(gvec_lw_ctx * ctx) {
  GVEC_Result r = gvec_svg_style_sheets(ctx->style);
  if (r != GVEC_OK) {
    return r;
  }
  const char * why = NULL;
  const GVEC_Svg_Element * e = gvec_svg_style_sheet_refused(ctx->style, &why);
  return e ? gvec_lw_refuse(ctx, e, GVEC_LOWER_STYLESHEET, why) : GVEC_OK;
}

/* The `background-color` of the root element is the color of the viewport (CSS Backgrounds 3, 2.11.2: the root's background is the canvas's; the browsers
 * paint a standalone document's so): a fill of the whole viewport, under everything the document draws. Other elements' backgrounds are boxes of CSS
 * layout, which SVG does not have. */
static GVEC_Result lw_background_color(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * root, const GVEC_Svg_Element * root_element, double width, double height, gvec_lw_node * parent) {
  GVEC_Svg_Style_Value v;
  bool usable;
  GVEC_Result r = gvec_lw_read_property(ctx, root, GVEC_SVG_PROP_BACKGROUND_COLOR, GVEC_LOWER_STYLE, &v, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  const GVEC_Svg_Color * c = v.kind == GVEC_SVG_STYLE_COLOR ? &v.color : v.kind == GVEC_SVG_STYLE_PAINT ? &v.paint.color : NULL;
  if (!c) {
    return GVEC_OK;
  }
  GVEC_Svg_Paint given;
  memset(&given, 0, sizeof given);
  given.kind = GVEC_SVG_PAINT_COLOR;
  given.color = *c;
  GSHSCENE_Paint paint;
  gvec_lw_paint_decision decision;
  r = gvec_lw_paint_of(ctx, root, &given, 1.0, &paint, &decision);
  if (r != GVEC_OK || decision != GVEC_LW_PAINT_DRAW) {
    return r;
  }
  gvec_lw_geometry geometry;
  const GSHSCENE_Resource * rect = NULL;
  r = gvec_lw_rect_path(ctx, 0, 0, width, height, &geometry, &rect);
  if (r != GVEC_OK || geometry != GVEC_LW_GEOMETRY_PATH) {
    return r;
  }
  GSHGEOM_Map identity;
  if (gshgeom_map_identity(2, &identity) != GSHGEOM_OK) {
    return GVEC_ERR_INTERNAL;
  }
  gvec_lw_node * node = gvec_lw_new_node(ctx, GVEC_LW_FILL);
  if (!node) {
    return GVEC_ERR_OOM;
  }
  node->map = identity;
  node->resource = rect;
  node->rule = GSHGEOM_FILL_NONZERO;
  node->paint = paint;
  node->crisp = true;
  node->content = true;
  node->key = gvec_lw_key(root_element->key, ctx->chain, GVEC_LW_ROLE_BACKGROUND);
  node->site = gvec_lw_new_site(ctx, root_element, node->key);
  if (node->site == GVEC_LW_NO_SITE) {
    return GVEC_ERR_OOM;
  }
  return gvec_lw_attach(ctx, parent, node);
}

/* The root's background: its color, and the images over it, positioned in the viewport. */
static GVEC_Result lw_background(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * root, const GVEC_Svg_Element * root_element) {
  double width, height;
  GVEC_Result r = gvec_lw_root_size(ctx, &width, &height);
  if (r != GVEC_OK || !(width > 0) || !(height > 0) || width - width != 0 || height - height != 0) {
    return r;
  }
  /* Layers that blend do so with each other and with the color, and with nothing the picture is drawn on. */
  gvec_lw_node * group = NULL;
  if ((r = gvec_lw_background_group(ctx, root, &group)) != GVEC_OK ||
      (r = lw_background_color(ctx, root, root_element, width, height, group ? group : &ctx->root)) != GVEC_OK) {
    return r;
  }
  GSHGEOM_Bounds box;
  memset(&box, 0, sizeof box);
  box.max.x = width;
  box.max.y = height;
  r = gvec_lw_background_layers(ctx, root, &box, group ? group : &ctx->root);
  return r == GVEC_OK && group && group->first ? gvec_lw_attach(ctx, &ctx->root, group) : r;
}

GVEC_Result gvec_lw_walk(gvec_lw_ctx * ctx) {
  GVEC_Result sheets = gvec_lw_sheets(ctx);
  if (sheets != GVEC_OK) {
    return sheets;
  }
  const GVEC_Svg_Instance * root = gvec_svg_instance_root(ctx->style);
  if (!root) {
    return GVEC_ERR_OOM;
  }
  GSHGEOM_Map identity;
  if (gshgeom_map_identity(2, &identity) != GSHGEOM_OK) {
    return GVEC_ERR_INTERNAL;
  }
  /* A negative width or height on the root is an error that the browsers and `resvg` answer by drawing nothing. */
  const GVEC_Svg_Element * root_element = gvec_svg_instance_element(root);
  static const char * const sizes[] = {"width", "height"};
  for (size_t i = 0; i < 2 && !ctx->document->image && !ctx->document->fills_viewport; i++) {
    const GVEC_Svg_Attribute * a = gvec_svg_element_find_attribute(root_element, sizes[i]);
    size_t n = 0;
    const char * t = a ? gvec_svg_attribute_raw(a, &n) : NULL;
    while (t && n > 0 && (*t == ' ' || *t == '\t' || *t == '\n' || *t == '\r')) {
      t++;
      n--;
    }
    if (t && n > 1 && t[0] == '-' && ((t[1] >= '0' && t[1] <= '9') || t[1] == '.')) {
      return gvec_diag_add(ctx->diagnostics, GVEC_DIAG_NOTICE, GVEC_DIAG_RENDERING_DISABLED, 0, root_element->node.line,
          root_element->node.column, root_element->node.offset, root_element->name,
          "a negative width or height of the root disables the rendering of the document");
    }
  }
  GVEC_Result background = lw_background(ctx, root, root_element);
  if (background != GVEC_OK) {
    return background;
  }
  return lw_element(ctx, root, &identity, &ctx->root);
}
