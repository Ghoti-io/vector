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
 * @file svg_load.c
 *
 * Loading SVG (L8): the XML parse, the root check, the limits the parser does
 * not count, and the report of what was kept unresolved.
 */

#include <ghoti.io/vector/macros.h>

#include <string.h>

#include "../../core/core_internal.h"
#include "svg_doc.h"
#include "svg_fragment.h"
#include "svg_grammar.h"
#include "svg_internal.h"

/* A status of the XML parser that is one of our limits, as that field. */
static bool gvec_svg_limit_field(GMARK_XML_Status status, GVEC_Transport transport, GVEC_Limit_Field * out) {
  switch (status) {
  case GMARK_XML_E_LIMIT_INPUT:
    *out = transport == GVEC_TRANSPORT_GZIP ? GVEC_LIMIT_INFLATED_BYTES : GVEC_LIMIT_INPUT_BYTES;
    return true;
  case GMARK_XML_E_LIMIT_DEPTH:
    *out = GVEC_LIMIT_DEPTH;
    return true;
  case GMARK_XML_E_LIMIT_ATTRIBUTES:
    *out = GVEC_LIMIT_ATTRIBUTES;
    return true;
  case GMARK_XML_E_LIMIT_EXPANSION:
    *out = GVEC_LIMIT_ENTITY_EXPANDED_BYTES;
    return true;
  case GMARK_XML_E_LIMIT_ENTITY_DEPTH:
    *out = GVEC_LIMIT_ENTITY_DEPTH;
    return true;
  case GMARK_XML_E_LIMIT_REFERENCES:
    *out = GVEC_LIMIT_ENTITY_REFERENCES;
    return true;
  case GMARK_XML_E_LIMIT_AMPLIFICATION:
    *out = GVEC_LIMIT_ENTITY_AMPLIFICATION;
    return true;
  default:
    return false;
  }
}

/* The parser's own fixed caps, which GVEC_Limits does not expose. */
static bool gvec_svg_is_fixed_limit(GMARK_XML_Status status) {
  switch (status) {
  case GMARK_XML_E_LIMIT_VALUE:
  case GMARK_XML_E_LIMIT_NAME:
  case GMARK_XML_E_LIMIT_NODES:
  case GMARK_XML_E_LIMIT_NAMESPACES:
  case GMARK_XML_E_LIMIT_EXTERNAL_SOURCE:
  case GMARK_XML_E_LIMIT_EXTERNAL_TOTAL:
  case GMARK_XML_E_LIMIT_DECLARATIONS:
  case GMARK_XML_E_LIMIT_WORK:
    return true;
  default:
    return false;
  }
}

GVEC_Result gvec_svg_parse_failed(
    const GMARK_XML_Error * error, GVEC_Transport transport, GVEC_Diagnostics * diagnostics) {
  GVEC_Limit_Field field;
  const char * message = error->message ? error->message : "the XML parser refused the document";
  if (error->code == GMARK_XML_E_OOM) {
    gvec_diag_add(diagnostics, GVEC_DIAG_ERROR, GVEC_DIAG_XML, (uint32_t) error->code, error->line, error->column,
        error->byte_offset, NULL, message);
    return GVEC_ERR_OOM;
  }
  if (gvec_svg_limit_field(error->code, transport, &field)) {
    gvec_diag_add(diagnostics, GVEC_DIAG_ERROR, GVEC_DIAG_LIMIT, (uint32_t) field, error->line, error->column,
        error->byte_offset, NULL, message);
    return GVEC_ERR_LIMIT;
  }
  gvec_diag_add(diagnostics, GVEC_DIAG_ERROR, GVEC_DIAG_XML, (uint32_t) error->code, error->line, error->column,
      error->byte_offset, NULL, message);
  if (gvec_svg_is_fixed_limit(error->code)) {
    return GVEC_ERR_LIMIT;
  }
  if (error->code == GMARK_XML_E_INVALID) {
    /* The options are ours; the parser refusing them is our defect. */
    return GVEC_ERR_INTERNAL;
  }
  return GVEC_ERR_FORMAT;
}

/* The local name of a node's nearest element ancestor, or NULL. */
static const char * gvec_svg_parent_element(const GMARK_Tree_Node * node) {
  for (const GMARK_Tree_Node * p = gmark_tree_node_parent(node); p; p = gmark_tree_node_parent(p)) {
    if (gmark_tree_node_kind(p) == GMARK_TREE_KIND_ELEMENT) {
      return gmark_tree_element_local_name(p);
    }
  }
  return NULL;
}

static GVEC_Result gvec_svg_finish(GVEC_Doc * doc, GMARK_Tree_Document * tree, GMARK_Tree_Node * root, const GMARK_Tree_Location * where,
    const GVEC_Limits * limits, const GVEC_Load_Options * load_options, GVEC_Diagnostics * diagnostics);

GVEC_Result gvec_svg_load(GVEC_Doc * doc, const unsigned char * data, size_t size, const GVEC_Limits * limits,
    const GVEC_Load_Options * load_options, GVEC_Diagnostics * diagnostics) {
  GMARK_XML_Parse_Options options;
  GMARK_XML_Error error;
  GMARK_Tree_Document * tree = NULL;
  GMARK_Tree_Node * root;
  GMARK_Tree_Location location;
  GMARK_XML_Status status;
  size_t input_cap =
      doc->transport == GVEC_TRANSPORT_GZIP ? limits->max_inflated_bytes : limits->max_input_bytes;

  memset(&error, 0, sizeof(error));
  gvec_svg_xml_options(limits, input_cap, doc->allocator, &options);
  status = gmark_xml_parse(size ? (const void *) data : (const void *) "", size, &options, &tree, &error);
  if (status != GMARK_XML_OK) {
    GVEC_Result r = gvec_svg_parse_failed(&error, doc->transport, diagnostics);
    gmark_xml_error_free(&error);
    return r;
  }
  gmark_xml_error_free(&error);

  root = gmark_tree_document_element(tree);
  memset(&location, 0, sizeof(location));
  if (root) {
    gmark_tree_node_location(root, &location);
  }
  if (!root || !gmark_tree_element_is(root, GMARK_TREE_NS_SVG, "svg")) {
    gvec_diag_add(diagnostics, GVEC_DIAG_ERROR, GVEC_DIAG_NOT_SVG, 0, location.line, location.column,
        location.offset, root ? gmark_tree_element_local_name(root) : NULL,
        "the root element is not svg in the SVG namespace");
    gmark_tree_document_free(tree);
    return GVEC_ERR_FORMAT;
  }

  return gvec_svg_finish(doc, tree, root, &location, limits, load_options, diagnostics);
}

/* Free a tree this load owns; a tree the caller lent (NULL here) is theirs. */
static void drop_tree(GMARK_Tree_Document * tree) {
  if (tree) {
    gmark_tree_document_free(tree);
  }
}

/* Room for the four numbers of a viewBox. */
#define VIEW_BOX_TEXT (4 * GVEC_SVG_NUMBER_TEXT + 4)

/* Give the root `box` for its viewBox; `text` holds the value. */
static void give_view_box(gvec_svg_fragment * fragment, const GVEC_Svg_View_Box * box, char text[VIEW_BOX_TEXT]) {
  const double v[4] = {box->x, box->y, box->width, box->height};
  size_t n = 0;
  for (size_t i = 0; i < 4; i++) {
    n += gvec_svg_format_number(text + n, v[i], 17);
    text[n++] = i < 3 ? ' ' : 0;
  }
  gvec_svg_override * o = &fragment->view[fragment->view_count++];
  memset(o, 0, sizeof *o);
  o->name = "viewBox";
  o->value = text;
  o->length = n - 1;
}

/* What the load's fragment asks of the root. */
static GVEC_Result read_view(GVEC_Doc * doc, GMARK_Tree_Node * root, const GMARK_Tree_Location * where, const GVEC_Limits * limits,
    const GVEC_Load_Options * options, gvec_svg_fragment * out, char text[VIEW_BOX_TEXT]) {
  GVEC_Result r = GVEC_OK;
  memset(out, 0, sizeof *out);
  if (options && options->fragment) {
    r = gvec_svg_fragment_read(root, options->fragment, doc->allocator, out);
  }
  if (r == GVEC_OK && out->has_space) {
    /* The part of the document it selects is of the size it has without one, which its style gives: it is loaded for that first. */
    GVEC_Load_Options plain = *options;
    GVEC_Natural_Size size;
    GVEC_Svg_View_Box box;
    plain.fragment = NULL;
    plain.image = plain.fills_viewport = false;
    r = gvec_svg_finish(doc, NULL, root, where, limits, &plain, NULL);
    if (r == GVEC_OK) {
      r = gvec_svg_doc_natural_size(doc, &size);
      gvec_svg_free(doc);
    }
    if (r == GVEC_OK && gvec_svg_fragment_space(out, &size, &box)) {
      give_view_box(out, &box, text);
    }
  }
  if (r != GVEC_OK) {
    gvec_free(doc->allocator, out->text);
    out->text = NULL;
  }
  return r;
}

/* The load after the parse: count and cap the elements, build the typed document from `root`, keep what is to be kept. `tree` is the parsed
 * document, owned and freed here, or NULL for a tree that is the caller's. */
static GVEC_Result gvec_svg_finish(GVEC_Doc * doc, GMARK_Tree_Document * tree, GMARK_Tree_Node * root, const GMARK_Tree_Location * where,
    const GVEC_Limits * limits, const GVEC_Load_Options * load_options, GVEC_Diagnostics * diagnostics) {
  gvec_svg_doc * svg;
  size_t elements = 0;
  GMARK_Tree_Location location = *where;
  /* The elements cap, which the parser does not count (its own cap is on
   * nodes of every kind); and the external references it kept unresolved. */
  for (GMARK_Tree_Node * node = root; node; node = gmark_tree_node_next_in_order(root, node, false)) {
    GMARK_Tree_Kind kind = gmark_tree_node_kind(node);
    if (kind == GMARK_TREE_KIND_ELEMENT) {
      if (++elements > limits->max_elements) {
        GMARK_Tree_Location at;
        memset(&at, 0, sizeof(at));
        gmark_tree_node_location(node, &at);
        gvec_diag_add(diagnostics, GVEC_DIAG_ERROR, GVEC_DIAG_LIMIT, GVEC_LIMIT_ELEMENTS, at.line, at.column,
            at.offset, gmark_tree_element_local_name(node), "the document has more than max_elements elements");
        drop_tree(tree);
        return GVEC_ERR_LIMIT;
      }
    }
    else if (kind == GMARK_TREE_KIND_ENTITY_REFERENCE) {
      GMARK_Tree_Location at;
      memset(&at, 0, sizeof(at));
      gmark_tree_node_location(node, &at);
      if (gvec_diag_add(diagnostics, GVEC_DIAG_WARNING, GVEC_DIAG_ENTITY_SKIPPED, 0, at.line, at.column, at.offset,
              gvec_svg_parent_element(node), "an external entity was kept unresolved; nothing was fetched") ==
          GVEC_ERR_OOM) {
        drop_tree(tree);
        return GVEC_ERR_OOM;
      }
    }
  }
  /* An unread external subset or parameter entity is DTD knowledge not had; a
   * skipped general entity is reported above, where it is referenced. */
  bool unread_dtd = false;
  for (size_t i = 0; tree && i < gmark_tree_document_dtd_unread_resource_count(tree); i++) {
    GMARK_Tree_DTD_Unread_Resource resource;
    if (gmark_tree_document_dtd_unread_resource(tree, i, &resource) &&
        resource.kind != GMARK_TREE_DTD_RESOURCE_GENERAL_ENTITY) {
      unread_dtd = true;
    }
  }
  if (unread_dtd) {
    if (gvec_diag_add(diagnostics, GVEC_DIAG_NOTICE, GVEC_DIAG_DTD_INCOMPLETE, 0, 0, 0, 0, NULL,
            "an external DTD subset or parameter entity was not read; nothing was fetched") == GVEC_ERR_OOM) {
      drop_tree(tree);
      return GVEC_ERR_OOM;
    }
  }

  gvec_svg_fragment fragment;
  char view_box[VIEW_BOX_TEXT];
  GVEC_Result viewed = read_view(doc, root, where, limits, load_options, &fragment, view_box);
  if (viewed != GVEC_OK) {
    drop_tree(tree);
    return viewed;
  }
  svg = gvec_alloc(doc->allocator, sizeof(*svg));
  if (!svg) {
    gvec_free(doc->allocator, fragment.text);
    drop_tree(tree);
    return GVEC_ERR_OOM;
  }
  memset(svg, 0, sizeof(*svg));
  svg->root_line = location.line;
  svg->root_column = location.column;
  svg->root_offset = location.offset;
  /* D-B: the typed document is built from the tree here, and the tree is freed. */
  gvec_svg_build_options build;
  build.limits = limits;
  build.languages = load_options ? load_options->languages : NULL;
  build.language_count = load_options ? load_options->language_count : 0;
  if (!build.language_count) {
    build.languages = NULL;
  }
  build.extensions = load_options ? load_options->extensions : NULL;
  build.extension_count = build.extensions ? load_options->extension_count : 0;
  build.viewport_width = load_options ? load_options->viewport_width : 0;
  build.viewport_height = load_options ? load_options->viewport_height : 0;
  build.unit_width = load_options ? load_options->unit_viewport_width : 0;
  build.unit_height = load_options ? load_options->unit_viewport_height : 0;
  build.color_scheme = load_options ? load_options->color_scheme : GVEC_COLOR_SCHEME_LIGHT;
  build.rebuild = NULL;
  build.target = fragment.target;
  build.view = fragment.view;
  build.view_count = fragment.view_count;
  GVEC_Result built = gvec_svg_build(root, elements, &build, doc->allocator, diagnostics, &svg->document);
  if (built == GVEC_OK && build.target) {
    size_t n = strlen(build.target);
    char * copy = gvec_arena_strndup(&svg->document->arena, build.target, n);
    built = copy ? GVEC_OK : GVEC_ERR_OOM;
    svg->document->target = copy;
  }
  if (built == GVEC_OK && build.view_count) {
    gvec_svg_override * kept = gvec_arena_array(&svg->document->arena, build.view_count, sizeof *kept, 8);
    built = kept ? GVEC_OK : GVEC_ERR_OOM;
    for (size_t i = 0; built == GVEC_OK && i < build.view_count; i++) {
      kept[i] = fragment.view[i];
      kept[i].value = gvec_arena_strndup(&svg->document->arena, fragment.view[i].value, fragment.view[i].length);
      built = kept[i].value ? GVEC_OK : GVEC_ERR_OOM;
    }
    svg->document->view = kept;
    svg->document->view_count = build.view_count;
  }
  if (built == GVEC_OK && load_options && load_options->parameter_count) {
    GVEC_Link_Parameter * kept = gvec_arena_array(&svg->document->arena, load_options->parameter_count, sizeof *kept, 8);
    built = kept ? GVEC_OK : GVEC_ERR_OOM;
    for (size_t i = 0; built == GVEC_OK && i < load_options->parameter_count; i++) {
      const GVEC_Link_Parameter * given = &load_options->parameters[i];
      kept[i].name = gvec_arena_strndup(&svg->document->arena, given->name, strlen(given->name));
      kept[i].value = gvec_arena_strndup(&svg->document->arena, given->value, strlen(given->value));
      built = kept[i].name && kept[i].value ? GVEC_OK : GVEC_ERR_OOM;
    }
    svg->document->parameters = kept;
    svg->document->parameter_count = built == GVEC_OK ? load_options->parameter_count : 0;
  }
  build.target = svg->document ? svg->document->target : NULL;
  build.view = svg->document ? svg->document->view : NULL;
  gvec_free(doc->allocator, fragment.text);
  if (built == GVEC_OK) {
    svg->document->image = load_options && load_options->image;
    svg->document->fills_viewport = load_options && load_options->fills_viewport;
    svg->document->has_view_matrix = fragment.has_matrix;
    memcpy(svg->document->view_matrix, fragment.matrix, sizeof fragment.matrix);
    svg->document->has_time = fragment.has_time;
    svg->document->time_begin = fragment.begin;
    svg->document->time_end = fragment.end;
  }
  if (built == GVEC_OK && (svg->document->has_animation || svg->document->has_foreign_object || (!tree && load_options && (load_options->host_style || load_options->host_root_style)))) {
    /* A lowering at a time builds the document again from the markup with the animated values in it (design A4); a foreignObject's content is
     * its markup's (design F1). A borrowed tree is the caller's: it is indexed and not owned. */
    built = gvec_svg_keep_markup(svg->document, tree, root, elements, &build);
    if (built == GVEC_OK) {
      tree = NULL;
    }
  }
  if (built == GVEC_OK && !tree && load_options) {
    svg->document->host_style = load_options->host_style;
    svg->document->host_user = load_options->host_user;
    svg->document->host_root_style = load_options->host_root_style;
  }
  if (tree) {
    drop_tree(tree);
  }
  if (built == GVEC_OK) {
    built = gvec_svg_resolve(svg->document, limits, diagnostics);
  }
  if (built == GVEC_OK) {
    built = gvec_svg_conditional(svg->document, &build);
  }
  if (built != GVEC_OK) {
    gvec_svg_document_free(svg->document);
    gvec_free(doc->allocator, svg);
    return built;
  }
  doc->priv = svg;
  return GVEC_OK;
}

GVEC_Result gvec_svg_load_tree(GVEC_Doc * doc, const void * svg, const GVEC_Limits * limits, const GVEC_Load_Options * load_options,
    GVEC_Diagnostics * diagnostics) {
  GMARK_Tree_Node * root = (GMARK_Tree_Node *) svg;
  GMARK_Tree_Location location;
  memset(&location, 0, sizeof(location));
  gmark_tree_node_location(root, &location);
  if (gmark_tree_node_kind(root) != GMARK_TREE_KIND_ELEMENT || !gmark_tree_element_is(root, GMARK_TREE_NS_SVG, "svg")) {
    gvec_diag_add(diagnostics, GVEC_DIAG_ERROR, GVEC_DIAG_NOT_SVG, 0, location.line, location.column, location.offset,
        gmark_tree_node_kind(root) == GMARK_TREE_KIND_ELEMENT ? gmark_tree_element_local_name(root) : NULL,
        "the element is not svg in the SVG namespace");
    return GVEC_ERR_FORMAT;
  }
  return gvec_svg_finish(doc, NULL, root, &location, limits, load_options, diagnostics);
}

void gvec_svg_free(GVEC_Doc * doc) {
  gvec_svg_doc * svg = doc->priv;
  if (svg) {
    gvec_svg_document_free(svg->document);
  }
  gvec_free(doc->allocator, svg);
  doc->priv = NULL;
}
