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
 * @file svg_instance.c
 *
 * The style context and its instances (C3), the element interface over the typed document, feeding the cascade (C4)
 * and the viewports the percentages are resolved against (C6).
 */

#include <ghoti.io/vector/macros.h>

#include <string.h>

#include <ghoti.io/cutil/safemath.h>

#include "../svg_internal.h"
#include "svg_style.h"
#include "svg_used.h"

//-----------------------------------------------------------------------------
// The element interface
//-----------------------------------------------------------------------------

static const GVEC_Svg_Element * element_of(GMARK_CSS_Element_Handle handle) {
  return ((const gvec_svg_handle *) handle)->element;
}

static bool cb_local_name(void * user, GMARK_CSS_Element_Handle handle, GMARK_CSS_String * out) {
  (void) user;
  const GVEC_Svg_Element * e = element_of(handle);
  out->data = e->name;
  out->length = strlen(e->name);
  return true;
}

static bool cb_namespace_uri(void * user, GMARK_CSS_Element_Handle handle, GMARK_CSS_String * out) {
  (void) user;
  const GVEC_Svg_Element * e = element_of(handle);
  if (!e->ns) {
    return false;
  }
  out->data = e->ns;
  out->length = strlen(e->ns);
  return true;
}

static bool cb_attribute(void * user, GMARK_CSS_Element_Handle handle, const GMARK_CSS_String * ns,
    const GMARK_CSS_String * name, GMARK_CSS_String * out) {
  (void) user;
  const GVEC_Svg_Element * e = element_of(handle);
  for (size_t i = 0; i < e->attribute_count; i++) {
    const GVEC_Svg_Attribute * a = &e->attributes[i];
    if (strlen(a->name) != name->length || memcmp(a->name, name->data, name->length) != 0) {
      continue;
    }
    /* An attribute with no namespace is the one asked for with none; a foreign attribute of the same local name is not. */
    if (ns && ns->length) {
      if (!a->ns || strlen(a->ns) != ns->length || memcmp(a->ns, ns->data, ns->length) != 0) {
        continue;
      }
    }
    else if (a->ns) {
      continue;
    }
    out->data = a->raw;
    out->length = a->raw_length;
    return true;
  }
  return false;
}

/* The tree callbacks below walk the document's tree, not the instance's: a selector sees an element where the document has it. The clone a `use`
 * made is matched as the element it clones, in a tree that ends at what the `use` names. */
static const gvec_svg_shadow * shadow_of(GMARK_CSS_Element_Handle handle) {
  return ((const gvec_svg_handle *) handle)->shadow;
}

/* The parent, in the tree `handle` is in. */
static const GVEC_Svg_Element * parent_of(GMARK_CSS_Element_Handle handle) {
  const gvec_svg_shadow * shadow = shadow_of(handle);
  const GVEC_Svg_Element * e = element_of(handle);
  return shadow && shadow->root == e ? NULL : e->node.parent;
}

/* The handle of `e`, an element of the tree `from` is in. */
static GMARK_CSS_Element_Handle element_handle(GMARK_CSS_Element_Handle from, const GVEC_Svg_Element * e) {
  const gvec_svg_shadow * shadow = shadow_of(from);
  if (!e) {
    return NULL;
  }
  return shadow ? (GMARK_CSS_Element_Handle) &shadow->handles[e->order - shadow->root->order] : (GMARK_CSS_Element_Handle) &e->handle;
}

static GMARK_CSS_Element_Handle cb_containing_host(void * user, GMARK_CSS_Element_Handle handle) {
  (void) user;
  const gvec_svg_shadow * shadow = shadow_of(handle);
  return shadow ? (GMARK_CSS_Element_Handle) &shadow->host->handle : NULL;
}

/* The sheets of the document reach the tree of a `use` (SVG 2, 5.6.1): they are looked up in it as in the document. */
static const void * cb_tree_scope(void * user, GMARK_CSS_Element_Handle handle) {
  (void) user;
  (void) handle;
  return NULL;
}

static GMARK_CSS_Element_Handle cb_parent(void * user, GMARK_CSS_Element_Handle handle) {
  (void) user;
  return element_handle(handle, parent_of(handle));
}

static bool cb_id(void * user, GMARK_CSS_Element_Handle handle, GMARK_CSS_String * out) {
  (void) user;
  const GVEC_Svg_Element * e = element_of(handle);
  if (!e->id) {
    return false;
  }
  out->data = e->id;
  out->length = strlen(e->id);
  return true;
}

static bool is_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

/* The `class` attribute's value: the raw text, whose white-space-separated words are the classes. */
static bool class_value(const GVEC_Svg_Element * e, const char ** text, size_t * length) {
  for (size_t i = 0; i < e->attribute_count; i++) {
    const GVEC_Svg_Attribute * a = &e->attributes[i];
    if (!a->ns && strcmp(a->name, "class") == 0) {
      *text = a->raw;
      *length = a->raw_length;
      return true;
    }
  }
  return false;
}

/* The `index`th class, and the number there are when `index` is past them. */
static size_t class_scan(const GVEC_Svg_Element * e, size_t index, GMARK_CSS_String * out) {
  const char * t;
  size_t n;
  if (!class_value(e, &t, &n)) {
    return 0;
  }
  size_t count = 0;
  size_t i = 0;
  while (i < n) {
    while (i < n && is_space(t[i])) {
      i++;
    }
    size_t start = i;
    while (i < n && !is_space(t[i])) {
      i++;
    }
    if (i > start) {
      if (out && count == index) {
        out->data = t + start;
        out->length = i - start;
      }
      count++;
    }
  }
  return count;
}

static size_t cb_class_count(void * user, GMARK_CSS_Element_Handle handle) {
  (void) user;
  return class_scan(element_of(handle), (size_t) -1, NULL);
}

static bool cb_class_at(void * user, GMARK_CSS_Element_Handle handle, size_t index, GMARK_CSS_String * out) {
  (void) user;
  GMARK_CSS_String s = {NULL, 0};
  size_t count = class_scan(element_of(handle), index, &s);
  if (index >= count) {
    return false;
  }
  *out = s;
  return true;
}

static const GVEC_Svg_Element * next_element_node(const GVEC_Svg_Node * n) {
  for (; n; n = n->next) {
    if (n->is_element) {
      return n->element;
    }
  }
  return NULL;
}

static GMARK_CSS_Element_Handle cb_next_sibling(void * user, GMARK_CSS_Element_Handle handle) {
  (void) user;
  return parent_of(handle) ? element_handle(handle, next_element_node(element_of(handle)->node.next)) : NULL;
}

static GMARK_CSS_Element_Handle cb_first_child(void * user, GMARK_CSS_Element_Handle handle) {
  (void) user;
  return element_handle(handle, next_element_node(element_of(handle)->first_node));
}

static GMARK_CSS_Element_Handle cb_last_child(void * user, GMARK_CSS_Element_Handle handle) {
  (void) user;
  const GVEC_Svg_Element * last = NULL;
  for (const GVEC_Svg_Element * c = next_element_node(element_of(handle)->first_node); c; c = next_element_node(c->node.next)) {
    last = c;
  }
  return element_handle(handle, last);
}

static GMARK_CSS_Element_Handle cb_previous_sibling(void * user, GMARK_CSS_Element_Handle handle) {
  (void) user;
  const GVEC_Svg_Element * e = element_of(handle);
  if (!parent_of(handle)) {
    return NULL;
  }
  const GVEC_Svg_Element * previous = NULL;
  for (const GVEC_Svg_Element * c = next_element_node(e->node.parent->first_node); c && c != e; c = next_element_node(c->node.next)) {
    previous = c;
  }
  return element_handle(handle, previous);
}

static size_t cb_sibling_index(void * user, GMARK_CSS_Element_Handle handle) {
  (void) user;
  const GVEC_Svg_Element * e = element_of(handle);
  if (!parent_of(handle)) {
    return 1;
  }
  size_t index = 1;
  for (const GVEC_Svg_Element * c = next_element_node(e->node.parent->first_node); c && c != e; c = next_element_node(c->node.next)) {
    index++;
  }
  return index;
}

static size_t cb_sibling_count(void * user, GMARK_CSS_Element_Handle handle) {
  (void) user;
  const GVEC_Svg_Element * e = element_of(handle);
  if (!parent_of(handle)) {
    return 1;
  }
  size_t count = 0;
  for (const GVEC_Svg_Element * c = next_element_node(e->node.parent->first_node); c; c = next_element_node(c->node.next)) {
    count++;
  }
  return count;
}

static int cb_compare_order(void * user, GMARK_CSS_Element_Handle a, GMARK_CSS_Element_Handle b) {
  (void) user;
  uint32_t x = element_of(a)->order, y = element_of(b)->order;
  return x < y ? -1 : x > y ? 1 : 0;
}

static uint32_t cb_child_content(void * user, GMARK_CSS_Element_Handle handle) {
  (void) user;
  uint32_t content = 0;
  for (const GVEC_Svg_Node * n = element_of(handle)->first_node; n; n = n->next) {
    if (n->is_element) {
      content |= GMARK_CSS_CHILD_ELEMENT;
    }
    else if (n->text_length) {
      content |= GMARK_CSS_CHILD_TEXT;
      for (size_t i = 0; i < n->text_length; i++) {
        if (!is_space(n->text[i])) {
          content |= GMARK_CSS_CHILD_TEXT_NONSPACE;
          break;
        }
      }
    }
  }
  return content;
}

/* `:target` is the element the load's fragment named. */
static uint64_t cb_state(void * user, GMARK_CSS_Element_Handle handle) {
  (void) user;
  const gvec_svg_shadow * shadow = shadow_of(handle);
  if (shadow && shadow->external) {
    return shadow->root == element_of(handle) ? GMARK_CSS_STATE_TARGET : 0;
  }
  return (element_of(handle)->flags & GVEC_SVG_ELEMENT_TARGET) ? GMARK_CSS_STATE_TARGET : 0;
}

void gvec_svg_element_interface(GMARK_CSS_Element_Interface * table, void * user) {
  memset(table, 0, sizeof *table);
  table->size = sizeof *table;
  table->user = user;
  table->parent = cb_parent;
  table->local_name = cb_local_name;
  table->namespace_uri = cb_namespace_uri;
  table->id = cb_id;
  table->class_count = cb_class_count;
  table->class_at = cb_class_at;
  table->attribute = cb_attribute;
  table->previous_sibling = cb_previous_sibling;
  table->next_sibling = cb_next_sibling;
  table->sibling_index = cb_sibling_index;
  table->sibling_count = cb_sibling_count;
  table->compare_order = cb_compare_order;
  table->first_child = cb_first_child;
  table->last_child = cb_last_child;
  table->child_content = cb_child_content;
  table->state = cb_state;
  table->containing_host = cb_containing_host;
  table->tree_scope = cb_tree_scope;
}

//-----------------------------------------------------------------------------
// The environment
//-----------------------------------------------------------------------------

/* A document has no fonts, so the metrics a font would give are the ones the style engine assumes when it is given no callbacks (CSS Values 4, 6.1.1),
 * a function of the document alone. A lowering that is given fonts has its own engine whose font units are the faces'
 * (gvec_svg_style_context_new_with_fonts()). */
void gvec_svg_environment(GMARK_CSS_Environment * env, double width, double height, GVEC_Color_Scheme scheme, void * user) {
  *env = gmark_css_environment_default();
  env->small_viewport.width = env->large_viewport.width = env->dynamic_viewport.width = width;
  env->small_viewport.height = env->large_viewport.height = env->dynamic_viewport.height = height;
  env->color_scheme = scheme == GVEC_COLOR_SCHEME_DARK ? GMARK_CSS_SCHEME_DARK : GMARK_CSS_SCHEME_LIGHT;
  env->user = user;
}

//-----------------------------------------------------------------------------
// The context
//-----------------------------------------------------------------------------

GVEC_Result gvec_svg_style_context_new(const GVEC_Svg_Document * document, GVEC_Diagnostics * diagnostics,
    const GVEC_Allocator * allocator, GVEC_Svg_Style_Context ** out_context) {
  return gvec_svg_style_context_new_with_fonts(document, diagnostics, allocator, NULL, out_context);
}

GVEC_Result gvec_svg_style_context_new_with_fonts(const GVEC_Svg_Document * document, GVEC_Diagnostics * diagnostics,
    const GVEC_Allocator * allocator, const gvec_svg_font_hooks * hooks, GVEC_Svg_Style_Context ** out_context) {
  if (!document || !out_context) {
    return GVEC_ERR_INVALID;
  }
  GVEC_Svg_Style_Context * context = gvec_alloc(allocator, sizeof *context);
  if (!context) {
    return GVEC_ERR_OOM;
  }
  memset(context, 0, sizeof *context);
  context->document = document;
  context->allocator = allocator;
  context->diagnostics = diagnostics;
  context->limits = document->limits;
  context->viewport_width = document->viewport_width;
  context->viewport_height = document->viewport_height;
  context->color_scheme = document->color_scheme;
  gvec_arena_init(&context->arena, allocator);
  gvec_arena_init(&context->animation_scratch, allocator);

  size_t parameter_count = 0;
  GVEC_Result r = hooks || gvec_svg_parameters(document, &parameter_count)
                      ? gvec_svg_engine_make_private(allocator, context->viewport_width, context->viewport_height, context->color_scheme,
                              context->limits.max_custom_expansion, hooks, document, &context->engine)
                        : gvec_svg_engine_acquire(allocator, context->viewport_width, context->viewport_height, context->color_scheme,
                              context->limits.max_custom_expansion, &context->engine);
  if (r != GVEC_OK) {
    gvec_svg_style_context_free(context);
    return r;
  }
  for (size_t k = 0; k < GVEC_ONCE_COUNT; k++) {
    context->once[k] = gvec_arena_alloc(&context->arena, (document->element_count + 7) / 8 + 1, 1);
    if (!context->once[k]) {
      gvec_svg_style_context_free(context);
      return GVEC_ERR_OOM;
    }
  }
  context->style_options = gmark_css_style_options_default();
  context->style_options.presentation.table = &context->engine->reg.table;
  context->style_options.parse.allocator = allocator;
  context->style_options.candidates.allocator = allocator;
  context->style_options.parse.max_input_bytes = context->limits.max_style_bytes;
  context->style_options.parse.max_declarations = context->limits.max_declarations;
  /* A shorthand counts its longhands among the candidates, and `font` has dozens. */
  size_t candidates = 0;
  if (!gcu_safe_mul_size(context->limits.max_declarations, 64, &candidates) || candidates > ((size_t) 1 << 28)) {
    candidates = (size_t) 1 << 28;
  }
  context->style_options.candidates.max_candidates = candidates;
  *out_context = context;
  return GVEC_OK;
}

void gvec_svg_style_context_free(GVEC_Svg_Style_Context * context) {
  if (!context) {
    return;
  }
  for (size_t i = 0; i < context->style_count; i++) {
    if (context->styles[i]) {
      gmark_css_computed_free(context->styles[i]);
    }
  }
  gmark_css_computed_free(context->host_root);
  gvec_svg_style_animation_free(context);
  for (size_t i = 0; i < GVEC_PSEUDO_COUNT; i++) {
    gmark_css_selector_list_free(context->pseudos[i]);
  }
  gmark_css_selector_match_context_free(context->match);
  gmark_css_rule_index_free(context->rules);
  gmark_css_atrule_set_free(context->atrules);
  gvec_svg_style_profiles_free(context);
  gmark_css_conditions_free(context->conditions);
  gvec_free(context->allocator, context->styles);
  gvec_free(context->allocator, context->clone_parents);
  gvec_svg_engine_release(context->engine);
  gvec_arena_destroy(&context->arena);
  gvec_free(context->allocator, context);
}

size_t gvec_svg_style_context_override_count(const GVEC_Svg_Style_Context * context) {
  (void) context;
  size_t n = 0;
  for (size_t i = 0; i < GVEC_SVG_PROP_COUNT; i++) {
    n += gvec_svg_prop_rows[i].source == GVEC_SVG_SOURCE_OVERRIDDEN;
  }
  return n;
}

bool gvec_svg_style_context_override_at(
    const GVEC_Svg_Style_Context * context, size_t index, GVEC_Svg_Property * out_property, const char ** out_note) {
  (void) context;
  for (size_t i = 0; i < GVEC_SVG_PROP_COUNT; i++) {
    if (gvec_svg_prop_rows[i].source != GVEC_SVG_SOURCE_OVERRIDDEN) {
      continue;
    }
    if (index-- == 0) {
      if (out_property) {
        *out_property = (GVEC_Svg_Property) i;
      }
      if (out_note) {
        *out_note = gvec_svg_prop_rows[i].note;
      }
      return true;
    }
  }
  return false;
}

//-----------------------------------------------------------------------------
// Instances
//-----------------------------------------------------------------------------

static GVEC_Result make_instance(GVEC_Svg_Style_Context * context, const GVEC_Svg_Element * element,
    const GVEC_Svg_Instance * parent, const GVEC_Svg_Instance * use, double vw, double vh, GVEC_Svg_Instance ** out) {
  size_t bound = 0;
  if (!gcu_safe_add_size(context->limits.max_elements, context->limits.max_reference_expansion, &bound) ||
      context->instances >= bound) {
    gvec_diag_add(context->diagnostics, GVEC_DIAG_ERROR, GVEC_DIAG_LIMIT, GVEC_LIMIT_REFERENCE_EXPANSION, element->node.line,
        element->node.column, element->node.offset, element->name,
        "more instances of elements than the document and its references allow");
    return GVEC_ERR_LIMIT;
  }
  GVEC_Svg_Instance * instance = gvec_arena_alloc(&context->arena, sizeof *instance, 8);
  if (!instance) {
    return GVEC_ERR_OOM;
  }
  instance->handle.element = element;
  instance->element = element;
  instance->parent = parent;
  instance->use = use;
  instance->owner = context;
  instance->viewport_width = vw;
  instance->viewport_height = vh;
  instance->depth = parent ? parent->depth + 1 : 0;
  context->instances++;
  *out = instance;
  return GVEC_OK;
}

bool gvec_svg_view_box_of(const GVEC_Svg_Element * e, GVEC_Svg_View_Box * out) {
  const GVEC_Svg_Attribute * a = gvec_svg_element_find_attribute(e, "viewBox");
  return a && gvec_svg_attribute_class(a) == GVEC_SVG_ATTR_TYPED && gvec_svg_attribute_view_box(a, out);
}

const GVEC_Svg_Instance * gvec_svg_instance_root(GVEC_Svg_Style_Context * context) {
  if (!context || !context->document->root) {
    return NULL;
  }
  GVEC_Svg_Instance * root = NULL;
  if (make_instance(context, context->document->root, NULL, NULL, context->viewport_width, context->viewport_height, &root) != GVEC_OK) {
    return NULL;
  }
  GVEC_Svg_View_Box box;
  if (context->document->fills_viewport || (context->document->image && gvec_svg_view_box_of(root->element, &box))) {
    /* An image is the size it is drawn at, whatever its own style says. One with no viewBox keeps its used size, which is then its viewBox's. */
    root->has_override_width = root->has_override_height = true;
    root->override_width = context->viewport_width;
    root->override_height = context->viewport_height;
  }
  return root;
}

/* Whether an element of this kind establishes a viewport for its children. */
static bool establishes_viewport(const GVEC_Svg_Element * e) {
  switch (e->kind) {
  case GVEC_SVG_KIND_SVG:
  case GVEC_SVG_KIND_SYMBOL:
  case GVEC_SVG_KIND_MARKER:
  case GVEC_SVG_KIND_PATTERN:
    return true;
  default:
    return false;
  }
}

/* The usable `viewBox` of an element: positive size, or none. */
static bool usable_view_box(const GVEC_Svg_Element * e, GVEC_Svg_View_Box * out) {
  return gvec_svg_view_box_of(e, out) && out->width > 0 && out->height > 0;
}

/* A marker's `markerWidth` or `markerHeight`: a length in user units, default 3 (SVG 2, 11.6.2). */
static double marker_extent(const GVEC_Svg_Element * e, const char * name) {
  const GVEC_Svg_Attribute * a = gvec_svg_element_find_attribute(e, name);
  GVEC_Svg_Length length;
  if (a && gvec_svg_attribute_class(a) == GVEC_SVG_ATTR_TYPED && gvec_svg_attribute_length(a, &length) &&
      length.unit == GVEC_SVG_UNIT_NONE && length.value >= 0) {
    return length.value;
  }
  return 3;
}

/*
 * The viewport the children of `instance` are laid out in, for the basis of their percentages (C6): the viewBox size when the
 * element has a usable one, else the size of the viewport itself. The `width` and `height` a `use` gives its referent override
 * its own.
 */
static GVEC_Result children_viewport(
    GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance, double * out_w, double * out_h) {
  const GVEC_Svg_Element * e = instance->element;
  GVEC_Svg_View_Box box;
  if (!establishes_viewport(e)) {
    *out_w = instance->viewport_width;
    *out_h = instance->viewport_height;
    return GVEC_OK;
  }
  double w = instance->viewport_width, h = instance->viewport_height;
  if (e->kind == GVEC_SVG_KIND_MARKER) {
    w = marker_extent(e, "markerWidth");
    h = marker_extent(e, "markerHeight");
  }
  else if (e->kind != GVEC_SVG_KIND_PATTERN) {
    /* `svg` and `symbol`: the used `width` and `height`, `auto` being 100% of the containing viewport. */
    double used[2];
    bool is_auto[2];
    GVEC_Result r = gvec_svg_used_length(context, instance, GVEC_SVG_PROP_WIDTH, &used[0], &is_auto[0]);
    if (r == GVEC_OK) {
      r = gvec_svg_used_length(context, instance, GVEC_SVG_PROP_HEIGHT, &used[1], &is_auto[1]);
    }
    if (r == GVEC_ERR_UNSUPPORTED) {
      /* The element has no usable style and is refused when it is read; what is inside it is still made, in the viewport around it. */
      used[0] = used[1] = 0;
      is_auto[0] = is_auto[1] = true;
      r = GVEC_OK;
    }
    if (r != GVEC_OK) {
      return r;
    }
    if (!is_auto[0]) {
      w = used[0];
    }
    if (!is_auto[1]) {
      h = used[1];
    }
    if (instance->has_override_width) {
      w = instance->override_width;
    }
    if (instance->has_override_height) {
      h = instance->override_height;
    }
  }
  if (usable_view_box(e, &box)) {
    w = box.width;
    h = box.height;
  }
  *out_w = w;
  *out_h = h;
  return GVEC_OK;
}

GVEC_Result gvec_svg_instance_child(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * parent,
    const GVEC_Svg_Element * element, const GVEC_Svg_Instance ** out_instance) {
  if (!context || !parent || !element || !out_instance || gvec_svg_element_parent(element) != parent->element) {
    return GVEC_ERR_INVALID;
  }
  context = gvec_svg_owner(context, parent);
  double w, h;
  GVEC_Result r = children_viewport(context, parent, &w, &h);
  if (r != GVEC_OK) {
    return r;
  }
  GVEC_Svg_Instance * made = NULL;
  r = make_instance(context, element, parent, parent->use, w, h, &made);
  if (r == GVEC_OK) {
    made->handle.shadow = parent->handle.shadow;
    *out_instance = made;
  }
  return r;
}

/* The pseudo-element as the engine's rules are asked for it. */
static GVEC_Result pseudo_list(GVEC_Svg_Style_Context * context, GVEC_Pseudo pseudo, const GMARK_CSS_Selector_List ** out) {
  static const char * const names[GVEC_PSEUDO_COUNT] = {NULL, "::first-line", "::first-letter"};
  if (!context->pseudos[pseudo]) {
    GMARK_CSS_Selector_List * list = NULL;
    GMARK_CSS_Selector_Result result;
    memset(&result, 0, sizeof result);
    const GMARK_CSS_Status status = gmark_css_selector_parse(names[pseudo], strlen(names[pseudo]), NULL, &list, &result);
    gmark_css_selector_result_free(&result);
    if (status != GMARK_CSS_OK || !list) {
      return status == GMARK_CSS_E_OOM ? GVEC_ERR_OOM : GVEC_ERR_UNSUPPORTED;
    }
    context->pseudos[pseudo] = list;
  }
  *out = context->pseudos[pseudo];
  return GVEC_OK;
}

/* The elements of the host's tree that `instance`, of an element in the clone a `use` makes, inherits from (GVEC_Host_Style_Fn), in the context's
 * buffer. `*count` is 0 for an instance in no clone. */
static GVEC_Result clone_parents(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance, size_t * count) {
  *count = 0;
  for (const GVEC_Svg_Instance * p = instance->use ? instance->parent : NULL; p; p = p->parent) {
    const GMARK_Tree_Node * node = gvec_svg_element_markup(p->owner->document, p->element);
    if (!node) {
      *count = 0; /* Not of the host's tree: there is nothing it could compute the chain from. */
      break;
    }
    if (*count == context->clone_parent_capacity) {
      const size_t capacity = context->clone_parent_capacity ? context->clone_parent_capacity * 2 : 16;
      const GMARK_Tree_Node ** grown = gvec_realloc(context->allocator, context->clone_parents, capacity * sizeof *grown);
      if (!grown) {
        return GVEC_ERR_OOM;
      }
      context->clone_parents = grown;
      context->clone_parent_capacity = capacity;
    }
    context->clone_parents[(*count)++] = node;
    if (!p->use) {
      break; /* The outermost `use`: it inherits as the tree says. */
    }
  }
  return GVEC_OK;
}

/* What the host document's style sheets declare (GVEC_Load_Options::host_style) for an instance, which is of an element, or for its pseudo-element
 * `pseudo`; `*text` NULL for nothing. */
static GVEC_Result host_declarations(
    GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance, GVEC_Pseudo pseudo, const char ** text, size_t * length) {
  const GVEC_Svg_Document * base = context->document->base ? context->document->base : context->document;
  const GMARK_Tree_Node * node = base->host_style ? gvec_svg_element_markup(context->document, instance->element) : NULL;
  *text = NULL;
  *length = 0;
  if (!node) {
    return GVEC_OK;
  }
  size_t count;
  GVEC_Result r = clone_parents(context, instance, &count);
  if (r != GVEC_OK) {
    return r;
  }
  const char * said = base->host_style(base->host_user, node, pseudo, count ? context->clone_parents : NULL, count, length);
  *text = said && *length ? said : NULL;
  return GVEC_OK;
}

GVEC_Result gvec_svg_pseudo_declared(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * text, GVEC_Pseudo pseudo, bool * out) {
  size_t length;
  context = gvec_svg_owner(context, text);
  const char * declared;
  GVEC_Result r = host_declarations(context, text, pseudo, &declared, &length);
  if (r != GVEC_OK) {
    return r;
  }
  *out = declared != NULL;
  r = *out ? GVEC_OK : gvec_svg_style_sheets(context);
  if (r != GVEC_OK || *out || !context->rules || !gmark_css_rule_index_has_pseudo_element_rules(context->rules)) {
    return r == GVEC_ERR_OOM ? r : GVEC_OK; /* What is wrong with a sheet is said where a style is computed. */
  }
  const GMARK_CSS_Selector_List * list;
  if ((r = pseudo_list(context, pseudo, &list)) != GVEC_OK) {
    return r;
  }
  GMARK_CSS_Candidates * set = NULL;
  GMARK_CSS_Status status = gmark_css_candidates_new(context->engine->reg.registry, NULL, &context->style_options.candidates, &set);
  if (status == GMARK_CSS_OK) {
    status = gmark_css_rules_collect(context->rules, context->match, &text->handle, list, set, NULL, NULL);
  }
  /* A failure is one the style's computation has too, where it is reported. */
  *out = status != GMARK_CSS_OK || gmark_css_candidates_count(set) > 0;
  gmark_css_candidates_free(set);
  return status == GMARK_CSS_E_OOM ? GVEC_ERR_OOM : GVEC_OK;
}

/* An instance of `box`'s element, inheriting from `parent`, matched against the rules as `origin` is. */
static GVEC_Result make_derived(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * box, const GVEC_Svg_Instance * parent, const GVEC_Svg_Instance * origin, GVEC_Pseudo pseudo,
    const GVEC_Svg_Instance ** out) {
  GVEC_Svg_Instance * made = NULL;
  GVEC_Result r = make_instance(gvec_svg_owner(context, box), box->element, parent, box->use, box->viewport_width, box->viewport_height, &made);
  if (r == GVEC_OK) {
    made->handle = origin->handle;
    made->origin = origin;
    made->pseudo = pseudo;
    *out = made;
  }
  return r;
}

GVEC_Result gvec_svg_instance_first_line(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * text, const GVEC_Svg_Instance ** out) {
  return make_derived(context, text, text, text, GVEC_PSEUDO_FIRST_LINE, out);
}

GVEC_Result gvec_svg_instance_on_first_line(
    GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * ordinary, const GVEC_Svg_Instance * parent, const GVEC_Svg_Instance ** out) {
  return make_derived(context, ordinary, parent, ordinary, GVEC_PSEUDO_NONE, out);
}

GVEC_Result gvec_svg_instance_first_letter(
    GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * text, const GVEC_Svg_Instance * box, const GVEC_Svg_Instance ** out) {
  return make_derived(context, box, box, text, GVEC_PSEUDO_FIRST_LETTER, out);
}

GVEC_Pseudo gvec_svg_instance_pseudo(const GVEC_Svg_Instance * instance) {
  return instance->pseudo;
}

const GVEC_Svg_Instance * gvec_svg_instance_ordinary(const GVEC_Svg_Instance * instance) {
  return instance->origin && instance->pseudo == GVEC_PSEUDO_NONE ? instance->origin : instance;
}

/* The shadow tree of the `use`s of `target`, made once: only a style sheet asks for it. */
static GVEC_Result shadow_for(GVEC_Svg_Style_Context * context, const GVEC_Svg_Element * target, const GVEC_Svg_Element * host, bool external, const gvec_svg_shadow ** out) {
  const GVEC_Svg_Document * doc = context->document;
  *out = NULL;
  GVEC_Result r = gvec_svg_style_sheets(context);
  if (r != GVEC_OK || !context->rules) {
    return r == GVEC_ERR_OOM ? r : GVEC_OK; /* What is wrong with a sheet is said where a style is computed. */
  }
  if (!context->shadows) {
    context->shadows = gvec_arena_array(&context->arena, doc->element_count, sizeof(gvec_svg_shadow *), sizeof(void *));
    if (!context->shadows) {
      return GVEC_ERR_OOM;
    }
    memset(context->shadows, 0, doc->element_count * sizeof(gvec_svg_shadow *));
  }
  gvec_svg_shadow * shadow = context->shadows[target->order];
  if (!shadow) {
    shadow = gvec_arena_alloc(&context->arena, sizeof *shadow, sizeof(void *));
    gvec_svg_handle * handles = gvec_arena_array(&context->arena, target->subtree_size, sizeof *handles, sizeof(void *));
    if (!shadow || !handles) {
      return GVEC_ERR_OOM;
    }
    for (size_t i = 0; i < target->subtree_size; i++) {
      handles[i].element = doc->elements[target->order + i];
      handles[i].shadow = shadow;
    }
    shadow->root = target;
    shadow->host = host;
    shadow->external = external;
    shadow->handles = handles;
    context->shadows[target->order] = shadow;
  }
  *out = shadow;
  return GVEC_OK;
}

GVEC_Result gvec_svg_instance_use_in(GVEC_Svg_Style_Context * context, GVEC_Svg_Style_Context * use_context,
    const GVEC_Svg_Instance * use_instance, const GVEC_Svg_Element * target, const GVEC_Svg_Instance ** out_instance) {
  if (!context || !use_context || !use_instance || !target || !out_instance || use_instance->element->kind != GVEC_SVG_KIND_USE) {
    return GVEC_ERR_INVALID;
  }
  /* The referent is drawn in the use's viewport; a symbol or svg establishes its own from the width and height of the use
   * when it gives them, and from its own otherwise (SVG 2, 5.6). The referent's own percentages (of its width and height)
   * are resolved against the use's viewport. When the referent is an element of another document, `context` is that document's
   * and `use_context` the use's: the clone is made (and styled, by `context`'s rules) in the first and inherits from the use, whose
   * style the second made. */
  GVEC_Svg_Instance * clone = NULL;
  GVEC_Result r = make_instance(
      context, target, use_instance, use_instance, use_instance->viewport_width, use_instance->viewport_height, &clone);
  if (r != GVEC_OK) {
    return r;
  }
  r = shadow_for(context, target, use_instance->element, context != use_context, &clone->handle.shadow);
  if (r != GVEC_OK) {
    return r;
  }
  if (target->kind == GVEC_SVG_KIND_SVG || target->kind == GVEC_SVG_KIND_SYMBOL) {
    double used[2];
    bool is_auto[2];
    r = gvec_svg_used_length(use_context, use_instance, GVEC_SVG_PROP_WIDTH, &used[0], &is_auto[0]);
    if (r == GVEC_OK) {
      r = gvec_svg_used_length(use_context, use_instance, GVEC_SVG_PROP_HEIGHT, &used[1], &is_auto[1]);
    }
    if (r == GVEC_ERR_UNSUPPORTED) {
      used[0] = used[1] = 0;
      is_auto[0] = is_auto[1] = true;
      r = GVEC_OK;
    }
    if (r != GVEC_OK) {
      return r;
    }
    clone->has_override_width = !is_auto[0];
    clone->override_width = used[0];
    clone->has_override_height = !is_auto[1];
    clone->override_height = used[1];
  }
  *out_instance = clone;
  return GVEC_OK;
}

GVEC_Result gvec_svg_instance_use(
    GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * use_instance, const GVEC_Svg_Instance ** out_instance) {
  if (!context || !use_instance || !out_instance || use_instance->element->kind != GVEC_SVG_KIND_USE) {
    return GVEC_ERR_INVALID;
  }
  const GVEC_Svg_Element * target = gvec_svg_element_href_target(use_instance->element);
  if (!target) {
    return GVEC_ERR_INVALID;
  }
  context = gvec_svg_owner(context, use_instance);
  return gvec_svg_instance_use_in(context, context, use_instance, target, out_instance);
}

const GVEC_Svg_Element * gvec_svg_instance_element(const GVEC_Svg_Instance * instance) {
  return instance ? instance->element : NULL;
}

const GVEC_Svg_Instance * gvec_svg_instance_parent(const GVEC_Svg_Instance * instance) {
  return instance ? instance->parent : NULL;
}

const GVEC_Svg_Instance * gvec_svg_instance_use_context(const GVEC_Svg_Instance * instance) {
  return instance ? instance->use : NULL;
}

void gvec_svg_instance_override(
    const GVEC_Svg_Instance * instance, bool * has_width, double * out_width, bool * has_height, double * out_height) {
  bool w = instance && instance->has_override_width;
  bool h = instance && instance->has_override_height;
  if (has_width) {
    *has_width = w;
  }
  if (has_height) {
    *has_height = h;
  }
  if (w && out_width) {
    *out_width = instance->override_width;
  }
  if (h && out_height) {
    *out_height = instance->override_height;
  }
}

void gvec_svg_instance_set_viewport(const GVEC_Svg_Instance * instance, double width, double height) {
  GVEC_Svg_Instance * mine = (GVEC_Svg_Instance *)instance; /* made by this library's arena, never a caller's constant */
  mine->viewport_width = width;
  mine->viewport_height = height;
}

void gvec_svg_instance_viewport(const GVEC_Svg_Instance * instance, double * out_width, double * out_height) {
  if (!instance) {
    return;
  }
  if (out_width) {
    *out_width = instance->viewport_width;
  }
  if (out_height) {
    *out_height = instance->viewport_height;
  }
}

//-----------------------------------------------------------------------------
// Styles
//-----------------------------------------------------------------------------

static GVEC_Result keep_style(GVEC_Svg_Style_Context * context, GMARK_CSS_Computed_Style * style) {
  if (context->style_count == context->style_capacity) {
    size_t capacity = context->style_capacity ? context->style_capacity * 2 : 64;
    GMARK_CSS_Computed_Style ** grown = gvec_realloc(context->allocator, context->styles, capacity * sizeof *grown);
    if (!grown) {
      return GVEC_ERR_OOM;
    }
    context->styles = grown;
    context->style_capacity = capacity;
  }
  context->styles[context->style_count++] = style;
  return GVEC_OK;
}

GVEC_Result gvec_svg_style_diag(GVEC_Svg_Style_Context * context, GVEC_Diag_Severity severity, GVEC_Diag_Code code, uint32_t detail,
    const GVEC_Svg_Element * e, const GVEC_Svg_Attribute * a, const char * message) {
  return gvec_diag_add(context->diagnostics, severity, code, detail, a ? a->line : e->node.line, a ? a->column : e->node.column,
      a ? a->offset : e->node.offset, e->name, message);
}

/* What was dropped, once for the element (it is the same whichever instance is drawn). */
static GVEC_Result report_dropped(GVEC_Svg_Style_Context * context, const GVEC_Svg_Element * e, const GMARK_CSS_Computed_Style * style) {
  size_t total = gmark_css_computed_diagnostic_total(style);
  for (size_t i = 0; i < total; i++) {
    GMARK_CSS_Style_Diagnostic d;
    if (!gmark_css_computed_diagnostic(style, i, &d)) {
      break;
    }
    const GVEC_Svg_Attribute * a = NULL;
    const char * name = d.source == GMARK_CSS_STYLE_SOURCE_STYLE_ATTRIBUTE ? "style" : NULL;
    char buffer[96];
    if (!name && d.name.length < sizeof buffer) {
      memcpy(buffer, d.name.data, d.name.length);
      buffer[d.name.length] = 0;
      name = buffer;
    }
    if (name) {
      a = gvec_svg_element_find_attribute(e, name);
    }
    uint32_t detail = d.offset > UINT32_MAX ? UINT32_MAX : (uint32_t) d.offset;
    GVEC_Result r = gvec_svg_style_diag(context, GVEC_DIAG_WARNING, GVEC_DIAG_STYLE_INVALID, d.source == GMARK_CSS_STYLE_SOURCE_STYLE_ATTRIBUTE ? detail : 0,
        e, a,
        d.kind == GMARK_CSS_STYLE_DIAG_UNKNOWN_PROPERTY ? "a declaration names no property of the registry and was dropped"
        : d.kind == GMARK_CSS_STYLE_DIAG_UNJUDGEABLE   ? "a declaration's value cannot be judged by the engine and was dropped"
                                                       : "a declaration or presentation attribute is not a value of its property and was dropped");
    if (r == GVEC_ERR_OOM) {
      return r;
    }
  }
  return GVEC_OK;
}

bool gvec_svg_once_first(GVEC_Svg_Style_Context * context, gvec_svg_once kind, const GVEC_Svg_Element * e) {
  size_t bit = e->order;
  uint8_t mask = (uint8_t) (1u << (bit & 7));
  bool was = (context->once[kind][bit >> 3] & mask) != 0;
  context->once[kind][bit >> 3] |= mask;
  return !was;
}

/* Whether `width` and `height` are plain attributes of the element, which no style changes (SVG 2, 6.6, "Presentation attributes", gives the two
 * properties to the outermost `svg`, `foreignObject`, `image` and `rect` alone). An `svg` in a foreignObject is an outermost one. */
static bool size_is_attribute(const GVEC_Svg_Instance * instance) {
  switch (instance->element->kind) {
  case GVEC_SVG_KIND_SYMBOL:
  case GVEC_SVG_KIND_USE:
    return true;
  case GVEC_SVG_KIND_SVG:
    return instance->parent && instance->parent->element->kind != GVEC_SVG_KIND_FOREIGN_OBJECT;
  default:
    return false;
  }
}

/* Whether anything but the presentation attributes can give the element a style. */
static bool may_be_styled(const GVEC_Svg_Style_Context * context, const GVEC_Svg_Element * e) {
  const GVEC_Svg_Document * base = context->document->base ? context->document->base : context->document;
  return context->rules || base->host_style || gvec_svg_element_find_attribute(e, "style");
}

/* What an instance inherits from: `*parent`, the style of its parent off the first line of a text, and `*on_line`, its style on that line, or NULL where the
 * parent is not on it (CSS Pseudo-Elements 4, "Inheritance and the ::first-line Pseudo-element"). The style of `instance->parent` is made. */
static GVEC_Result inherited_styles(
    GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance, const GMARK_CSS_Computed_Style ** parent, const GMARK_CSS_Computed_Style ** on_line) {
  const GVEC_Svg_Instance * box = instance->parent;
  *parent = box ? box->style : NULL;
  *on_line = NULL;
  if (!box || !box->origin) {
    return GVEC_OK;
  }
  *on_line = box->style;
  return gvec_svg_instance_style(context, box->origin, parent); /* an ordinary instance: this goes no deeper */
}

/* The style of the host document's root element, which the root-relative units of an inline `svg` are of (CSS Values 4, 6.1.2): computed once,
 * from GVEC_Load_Options::host_root_style. NULL in `*out` where the host gives none. */
GVEC_Result gvec_svg_host_root(GVEC_Svg_Style_Context * context, const GMARK_CSS_Computed_Style ** out) {
  *out = context->host_root;
  if (context->host_root_asked) {
    return GVEC_OK;
  }
  context->host_root_asked = true;
  const GVEC_Svg_Document * base = context->document->base ? context->document->base : context->document;
  const char * text = base->host_root_style;
  const size_t length = text ? strlen(text) : 0;
  if (!length) {
    return GVEC_OK;
  }
  GMARK_CSS_Style_Entry entry;
  memset(&entry, 0, sizeof entry);
  entry.keys.origin = GMARK_CSS_ORIGIN_AUTHOR;
  entry.text.data = text;
  entry.text.length = length;
  GMARK_CSS_Style_Options options = context->style_options;
  options.sources = 0;
  GMARK_CSS_Compute_Result result;
  memset(&result, 0, sizeof result);
  const GMARK_CSS_Status status = gmark_css_style_compute(context->engine->compute, NULL, NULL, &entry, 1, &options, &context->host_root, &result);
  if (status == GMARK_CSS_E_OOM) {
    return GVEC_ERR_OOM;
  }
  if (status != GMARK_CSS_OK) {
    context->host_root = NULL;
  }
  *out = context->host_root;
  return GVEC_OK;
}

/* One element's style from its parent's. A limit of the `style` attribute drops the attribute and reports it; the element is styled
 * from its presentation attributes. */
static GVEC_Result compute_one(GVEC_Svg_Style_Context * context, GVEC_Svg_Instance * instance) {
  const GVEC_Svg_Element * e = instance->element;
  GVEC_Result sheets = gvec_svg_style_sheets(context);
  if (sheets != GVEC_OK) {
    return sheets;
  }
  GMARK_CSS_Style_Options options = context->style_options;
  options.animation = gvec_svg_style_animation(context);
  const GMARK_CSS_Computed_Style * parent;
  GVEC_Result inherits = inherited_styles(context, instance, &parent, &options.first_line_parent);
  if (inherits == GVEC_OK && instance->pseudo != GVEC_PSEUDO_NONE) {
    /* The rules that match the pseudo-element are all it has: the attributes, and the user agent's rules, are its element's. */
    options.sources = 0;
    inherits = pseudo_list(context, instance->pseudo, &options.pseudo);
  }
  if (inherits == GVEC_OK && !parent) {
    inherits = gvec_svg_host_root(context, &parent);
  }
  if (inherits != GVEC_OK) {
    return inherits;
  }
  const bool element = instance->pseudo == GVEC_PSEUDO_NONE;
  GMARK_CSS_Computed_Style * style = NULL;
  GMARK_CSS_Compute_Result result;
  memset(&result, 0, sizeof result);
  /* The user agent's style sheet, as the declarations of the rules that match this element. */
  const char * rules[GVEC_SVG_UA_MAX];
  GMARK_CSS_Style_Entry entries[GVEC_SVG_UA_MAX + 2];
  size_t count = element ? gvec_svg_ua_declarations(context->document, instance, rules) : 0;
  if (element && size_is_attribute(instance) && may_be_styled(context, e)) {
    static const char * const sizes[2] = {"width", "height"};
    for (size_t i = 0; i < 2; i++) {
      GVEC_Result r = gvec_svg_size_declaration(context, e, sizes[i], &rules[count]);
      if (r != GVEC_OK) {
        return r;
      }
      count += rules[count] != NULL;
    }
  }
  for (size_t i = 0; i < count; i++) {
    memset(&entries[i], 0, sizeof entries[i]);
    entries[i].keys.origin = GMARK_CSS_ORIGIN_USER_AGENT;
    entries[i].keys.rule = (uint32_t) i;
    entries[i].text.data = rules[i];
    entries[i].text.length = strlen(rules[i]);
  }
  /* What the host document's style sheets declare for the element (GVEC_Load_Options::host_style), above every sheet of the subtree and the `style`
   * attribute: it is what the host's cascade made of those too. */
  size_t host_first = SIZE_MAX;
  {
    size_t length;
    const char * text;
    /* A pseudo-element, and an element as it is on a first line, are asked about as their ordinary instance. */
    GVEC_Result declared = host_declarations(context, instance->origin ? instance->origin : instance, instance->pseudo, &text, &length);
    if (declared != GVEC_OK) {
      return declared;
    }
    if (text) {
      /* The `style` attribute is an entry too, above every rule and below the host's: an entry is never above the attribute itself. */
      const GVEC_Svg_Attribute * own = element ? gvec_svg_element_find_attribute(e, "style") : NULL;
      host_first = count;
      for (int k = own ? 0 : 1; k < 2; k++) {
        memset(&entries[count], 0, sizeof entries[count]);
        entries[count].keys.origin = GMARK_CSS_ORIGIN_AUTHOR;
        entries[count].keys.specificity.a = entries[count].keys.specificity.b = entries[count].keys.specificity.c = 0xFFFF;
        entries[count].keys.sheet = UINT32_MAX;
        entries[count].keys.rule = (uint32_t) k;
        entries[count].text.data = k ? text : gvec_svg_attribute_raw(own, &entries[count].text.length);
        if (k) {
          entries[count].text.length = length;
        }
        count++;
      }
      options.sources &= ~GMARK_CSS_STYLE_STYLE_ATTRIBUTE;
    }
  }
  /* What is wrong with an element's style is the same whichever instance of it is drawn: said once. */
  bool first = element && gvec_svg_once_first(context, GVEC_ONCE_STYLE, e);
  GMARK_CSS_Status status = gmark_css_style_compute(
      context->engine->compute, &instance->handle, parent, count ? entries : NULL, count, &options, &style, &result);
  if (status == GMARK_CSS_E_LIMIT_INPUT || status == GMARK_CSS_E_LIMIT_DECLARATIONS || status == GMARK_CSS_E_LIMIT_CANDIDATES) {
    bool bytes = status == GMARK_CSS_E_LIMIT_INPUT;
    if (first) {
      gvec_svg_style_diag(context, GVEC_DIAG_WARNING, GVEC_DIAG_LIMIT, bytes ? GVEC_LIMIT_STYLE_BYTES : GVEC_LIMIT_DECLARATIONS, e,
          gvec_svg_element_find_attribute(e, "style"),
          bytes ? "a style attribute is longer than max_style_bytes and was dropped"
                : "a style attribute has more declarations than max_declarations and was dropped");
    }
    /* The element is styled without its style attribute. */
    options.sources = element ? GMARK_CSS_STYLE_PRESENTATION_ATTRIBUTES : 0;
    if (host_first != SIZE_MAX && host_first + 2 == count) {
      entries[host_first] = entries[--count];
    }
    memset(&result, 0, sizeof result);
    status = gmark_css_style_compute(
        context->engine->compute, &instance->handle, parent, count ? entries : NULL, count, &options, &style, &result);
  }
  if (status == GMARK_CSS_OK) {
    if (first) {
      GVEC_Result r = report_dropped(context, e, style);
      if (r == GVEC_OK && result.substitution_limited > 0) {
        r = gvec_svg_style_diag(context, GVEC_DIAG_WARNING, GVEC_DIAG_LIMIT, GVEC_LIMIT_CUSTOM_EXPANSION, e, NULL,
            "a value expands past max_custom_expansion and is invalid at computed-value time");
      }
      if (r == GVEC_ERR_OOM) {
        gmark_css_computed_free(style);
        return r;
      }
    }
  }
  else {
    if (status == GMARK_CSS_E_OOM) {
      return GVEC_ERR_OOM;
    }
    if (status == GMARK_CSS_E_LIMIT_CUSTOM_PROPERTIES || status == GMARK_CSS_E_LIMIT_CUSTOM_VALUE || status == GMARK_CSS_E_LIMIT_LIST ||
        status == GMARK_CSS_E_LIMIT_DEPTH) {
      if (first) {
        gvec_svg_style_diag(context, GVEC_DIAG_ERROR, GVEC_DIAG_LIMIT, GVEC_LIMIT_CUSTOM_EXPANSION, e, NULL,
            "custom properties or values are larger than the engine's bounds allow; the element has no style");
      }
      return GVEC_ERR_LIMIT;
    }
    if (first) {
      gvec_svg_style_diag(context, GVEC_DIAG_ERROR, GVEC_DIAG_STYLE_INVALID, 0, e, NULL,
          status == GMARK_CSS_E_UNSUPPORTED ? "the engine cannot compute a property declared here; the element has no style"
                                            : "the style of the element could not be computed");
    }
    return GVEC_ERR_UNSUPPORTED;
  }
  GVEC_Result r = keep_style(context, style);
  if (r != GVEC_OK) {
    gmark_css_computed_free(style);
    return r;
  }
  instance->style = style;
  instance->style_slot = context->style_count;
  return GVEC_OK;
}

void gvec_svg_instance_release(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance) {
  GVEC_Svg_Instance * i = (GVEC_Svg_Instance *) instance;
  context = gvec_svg_owner(context, instance);
  if (!context || !i || !i->style) {
    return;
  }
  gmark_css_computed_free(i->style);
  context->styles[i->style_slot - 1] = NULL;
  i->style = NULL;
  i->style_slot = 0;
}

GVEC_Result gvec_svg_instance_style(
    GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance, const GMARK_CSS_Computed_Style ** out) {
  GVEC_Svg_Instance * top = (GVEC_Svg_Instance *) instance;
  context = gvec_svg_owner(context, instance);
  if (top->style) {
    *out = top->style;
    return GVEC_OK;
  }
  if (top->style_failed) {
    return top->style_result;
  }
  /* The inheritance chain up to the first instance with a style, computed from the top down: no recursion, so a deep chain of
   * `use` is bounded by memory and not the stack. */
  size_t length = 0;
  for (GVEC_Svg_Instance * i = top; i && !i->style; i = (GVEC_Svg_Instance *) i->parent) {
    if (i->style_failed) {
      top->style_failed = true;
      top->style_result = i->style_result;
      return top->style_result;
    }
    length++;
  }
  GVEC_Svg_Instance ** chain = gvec_alloc(context->allocator, length * sizeof *chain);
  if (!chain) {
    return GVEC_ERR_OOM;
  }
  size_t n = 0;
  for (GVEC_Svg_Instance * i = top; i && !i->style; i = (GVEC_Svg_Instance *) i->parent) {
    chain[n++] = i;
  }
  GVEC_Result r = GVEC_OK;
  while (n > 0 && r == GVEC_OK) {
    GVEC_Svg_Instance * i = chain[--n];
    r = compute_one(gvec_svg_owner(context, i), i);
    if (r != GVEC_OK && r != GVEC_ERR_OOM) {
      i->style_failed = true;
      i->style_result = r;
    }
  }
  gvec_free(context->allocator, chain);
  if (r != GVEC_OK) {
    if (r != GVEC_ERR_OOM) {
      top->style_failed = true;
      top->style_result = r;
    }
    return r;
  }
  *out = top->style;
  return GVEC_OK;
}

GVEC_Result gvec_svg_document_instances(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * const ** out) {
  if (context->document_instances) {
    *out = context->document_instances;
    return GVEC_OK;
  }
  const GVEC_Svg_Document * doc = context->document;
  size_t n = doc->element_count;
  const GVEC_Svg_Instance ** instances = gvec_arena_array(&context->arena, n ? n : 1, sizeof *instances, 8);
  if (!instances) {
    return GVEC_ERR_OOM;
  }
  for (size_t i = 0; i < n; i++) {
    const GVEC_Svg_Element * e = doc->elements[i];
    GVEC_Result r;
    if (i == 0) {
      instances[0] = gvec_svg_instance_root(context);
      r = instances[0] ? GVEC_OK : GVEC_ERR_OOM;
    }
    else {
      r = gvec_svg_instance_child(context, instances[e->node.parent->order], e, &instances[i]);
    }
    if (r != GVEC_OK) {
      return r;
    }
  }
  context->document_instances = instances;
  *out = instances;
  return GVEC_OK;
}
