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
 * @file lower_internal.h
 *
 * The lowering of an SVG document (P1 to P10): one walk that builds a drawing tree, and two emitters that record the tree
 * as a list or as an edit.
 *
 * The walk owns every decision: which element is drawn, which is refused and why, the maps, the paints and the paths. An
 * emitter owns only how a node of the tree reaches its form, so a decision cannot be made twice, once per form.
 */

#ifndef GHOTI_IO_GVEC_SVG_LOWER_INTERNAL_H
#define GHOTI_IO_GVEC_SVG_LOWER_INTERNAL_H

#include <ghoti.io/vector/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ghoti.io/shape-geometry/map.h>
#include <ghoti.io/shape-scene/edit.h>
#include <ghoti.io/shape-scene/list.h>
#include <ghoti.io/shape-scene/resource.h>

#include <ghoti.io/vector/lower.h>
#include <ghoti.io/vector/style.h>
#include <ghoti.io/vector/svg.h>

#include "../../../core/core_internal.h"
#include <ghoti.io/font/face.h>

#include "../svg_arena.h"
#include "../svg_doc.h"
#include "../svg_resource.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The domain of every key this library gives a node: the ASCII of "GVECSVG1". */
#define GVEC_LOWER_KEY_DOMAIN UINT64_C(0x4756454353564731)

/** What a node of the drawing tree is. */
typedef enum gvec_lw_kind {
  GVEC_LW_FILL = 0, ///< A path filled under a map with a paint.
  GVEC_LW_STROKE,   ///< A centerline stroked under a map with a style and a paint.
  GVEC_LW_GROUP,    ///< An opacity group.
  GVEC_LW_CLIP,     ///< The content, clipped to a path.
  GVEC_LW_USE       ///< An instance of a picture: its children are the picture's content.
} gvec_lw_kind;

/** The roles a node has for an element; part of the node's key. */
typedef enum gvec_lw_role {
  GVEC_LW_ROLE_SHAPE = 0,
  GVEC_LW_ROLE_OPACITY,
  GVEC_LW_ROLE_CLIP,
  GVEC_LW_ROLE_CONTAINER, ///< The hidden group that holds a picture's content in an edit.
  GVEC_LW_ROLE_INSTANCE,
  GVEC_LW_ROLE_DRAWING,   ///< The group all the drawing is under.
  GVEC_LW_ROLE_STROKE,    ///< The stroke of a shape (its fill is the SHAPE role).
  GVEC_LW_ROLE_CLIP_PATH, ///< The clip a `clip-path` makes around an element's content.
  GVEC_LW_ROLE_MASK,      ///< The group a `mask` makes around an element's content.
  GVEC_LW_ROLE_MASK_REGION, ///< The clip to a mask's region, in the mask's picture.
  GVEC_LW_ROLE_MASK_CONTAINER, ///< The hidden group that holds a mask's picture.
  GVEC_LW_ROLE_FILTER, ///< The group a `filter` makes around an element's content.
  GVEC_LW_ROLE_FILTER_IMAGE, ///< The hidden group that holds the picture of an element an feImage draws (lower_filter.c).
  GVEC_LW_ROLE_BACKGROUND,  ///< The fill of the viewport with the root's `background-color`.
  GVEC_LW_ROLE_MASK_LAYER,  ///< A layer of a `mask` list (its clip, and the group that composites it).
  GVEC_LW_ROLE_MASK_TILE,   ///< One tile of a mask image.
  GVEC_LW_ROLE_MASK_IMAGE,  ///< The instance a tile of a `filter()` image is, and what is in its picture: the hidden group that holds it, the clip to the tile, the filter.
  GVEC_LW_ROLE_MASK_IMAGE_CONTAINER,
  GVEC_LW_ROLE_MASK_IMAGE_CLIP,
  GVEC_LW_ROLE_MASK_IMAGE_FILTER
} gvec_lw_role;

typedef struct gvec_lw_node gvec_lw_node;

/** One node of the drawing tree. */
struct gvec_lw_node {
  gvec_lw_kind kind;
  gvec_lw_node * first;
  gvec_lw_node * last;
  gvec_lw_node * next;
  uint64_t key;                      ///< The value of the node's GSHSCENE_Key (the domain is GVEC_LOWER_KEY_DOMAIN).
  uint64_t container_key;            ///< USE: the key of the hidden container the instance's target is.
  uint32_t site;                     ///< The site (element and chain) of the node, for the trace.
  uint32_t container_site;           ///< USE: the site of the container.
  GSHGEOM_Map map;                   ///< FILL, STROKE: the item's map. CLIP: the clip's map. USE: the instance's map. GROUP: the identity.
  const GSHSCENE_Resource * resource; ///< FILL, STROKE, CLIP: the path (held by the context).
  const GSHSCENE_Resource * style;   ///< STROKE: the stroke style (held by the context).
  const GSHSCENE_Resource * text;    ///< FILL, STROKE of a glyph run: its characters (GSHSCENE_Run_Text, held by the context), or NULL.
  GSHGEOM_Fill_Rule rule;
  GSHSCENE_Paint paint;
  bool crisp;                        ///< FILL, STROKE: the item asks for no antialiasing (`shape-rendering` crispEdges or optimizeSpeed).
  double opacity;                    ///< GROUP.
  const GSHSCENE_Resource * mask;    ///< GROUP: the soft mask (held by the context), or NULL.
  const GSHSCENE_Resource * filter;  ///< GROUP: the filter (held by the context), or NULL.
  bool backdrop;                     ///< GROUP: the filter is applied to what is behind the group (`backdrop-filter`).
  uint32_t composite;                ///< GROUP: a GSHSCENE_Composite (`mix-blend-mode`); 0 is source-over.
  bool isolate;                      ///< GROUP: `isolation: isolate`; the group names the space it blends in, since the waist drops a group that is all defaults.
  bool content;                      ///< Something is drawn by this node or below it.
  size_t items;                      ///< The items this node and its subtree are in the list the node is in.
  size_t inner_items;                ///< USE: the items of the picture's list.
  size_t weight;                     ///< The items once every instance is replaced by its picture's items (saturating).
  size_t occurrences;                ///< The nodes of a retained scene counted once for each time they are drawn (saturating).
  size_t nodes;                      ///< The nodes of a retained scene that this node and its subtree are.
};

/** The provenance of a node: for the trace. */
typedef struct gvec_lw_site {
  const GVEC_Svg_Element * element;
  uint64_t key;
  uint32_t use_depth;
} gvec_lw_site;

/** The items of one list as a trace records them: the site of each, and the table of the picture an instance item draws. */
typedef struct gvec_lw_table {
  uint32_t * site;
  uint32_t * child; ///< For an instance item the index of its picture's table plus one; else 0.
  size_t count;
  size_t capacity;
} gvec_lw_table;

#define GVEC_LW_NO_SITE UINT32_MAX

/** Masks whose pictures may be inside one another (a mask's children masked, a mask that is masked). */
#define GVEC_LW_MASK_NESTING 8
#define GVEC_LW_FILTER_NESTING 4 ///< The most filters one inside another through the elements their feImages draw (lower_filter.c).

/** Patterns whose tiles may be inside one another. */
#define GVEC_LW_PATTERN_NESTING 8

/** The structural limits of the scene the drawing is checked against, so that both emitters are given a tree that fits. */
typedef struct gvec_lw_caps {
  size_t node_depth;    ///< Levels of nodes in a version, an instance's target counting as its child.
  size_t open;          ///< Clips and groups open at once in one list.
  size_t picture_depth; ///< Pictures nested in pictures.
  size_t list_items;    ///< Items in one list.
  size_t expansion;     ///< Items of a list with every instance replaced by its picture's, and occurrences of the nodes of a version.
  size_t nodes;         ///< Nodes in a version.
  size_t marker_instances; ///< Marker instances in one lowering.
} gvec_lw_caps;

/** The options of a lowering checked (lower_entry.c): GVEC_ERR_INVALID for a reserved byte, a flag or a foreground that is not valid. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_check_options(const GVEC_Lower_Options * options);

/** One of the paints a context gives: the paint, and where it is when it is a gradient or a pattern, which is placed in the box and the user space of the
 *  element it was given on (SVG 2, 13.5), however many markers and `use`s it was handed through. */
typedef struct gvec_lw_context_piece {
  GVEC_Svg_Paint paint;
  const GVEC_Svg_Instance * inst; ///< The element, or NULL when it is not known.
  bool box_set;                   ///< `box` is the box (a `use` has no geometry of its own); otherwise it is that of the shape `inst`.
  bool carried;                   ///< While a context is made: it was taken from the context outside.
  GSHGEOM_Bounds box;
  GSHGEOM_Map back;               ///< The element's user space to the picture the walk is in.
} gvec_lw_context_piece;

typedef struct gvec_lw_context {
  bool set;                       ///< The walk is inside a marker or a `use`.
  gvec_lw_context_piece fill, stroke;
} gvec_lw_context;

/** The state of one lowering. */
typedef struct gvec_lw_ctx {
  const GVEC_Doc * doc;
  const GVEC_Svg_Document * document;
  bool animation_live;                ///< The animation is applied (not refused past max_animation_intervals).
  GVEC_Svg_Document * animated;       ///< The document at the time of a lowering with GVEC_LOWER_ANIMATED (owned; `document` is it), or NULL.
  const GVEC_Allocator * allocator;
  GVEC_Diagnostics * diagnostics;
  const GVEC_Lower_Options * options;
  GVEC_Svg_Style_Context * style;
  GSHSCENE_Store * store;
  const GSHSCENE_Allocator * scene_allocator;
  const GSHSCENE_Limits * scene_limits;
  gvec_arena arena;                  ///< The nodes.
  gvec_lw_site * sites;
  size_t site_count, site_capacity;
  const GSHSCENE_Resource ** held;   ///< Resources the context holds a reference to, released when it ends.
  size_t held_count, held_capacity;
  uint32_t * refused;                ///< For each element, a bit for each reason it has been refused for.
  size_t depth;
  size_t max_depth;
  uint64_t chain;                    ///< Hash of the `use` elements the walk is inside.
  uint32_t use_depth;
  gvec_lw_caps caps;
  size_t levels;                     ///< The level of the node the walk is adding children to (the root is 1).
  size_t open;                       ///< Clips and groups open in the list being built.
  size_t picture_depth;              ///< Pictures the walk is inside.
  const GVEC_Svg_Element ** use_stack;
  size_t use_stack_count, use_stack_capacity;
  size_t marker_instances;           ///< Marker instances made so far, nested ones included.
  gvec_lw_context context;           ///< What context-fill and context-stroke name.
  bool box_stroke;                   ///< A group's box takes in the strokes of its shapes (the size of a document that gives none).
  bool mask_unloaded;                ///< A mask or background image of the lists being made could not be used.
  bool box_of_transform;             ///< The box is a `transform-box`: a stroke that does not scale adds nothing to it.
  bool paint_pre_set;                ///< While the paint of one piece of text is resolved: `paint_pre` takes the paint's space to the piece's own (the inverse of the piece's turn), so that the paint stays where the text's element puts it.
  GSHGEOM_Map paint_pre;
  bool paint_box_set;                ///< While the paint of text is resolved: `paint_box` is the box a paint server is placed in (the text's, whatever span is painted).
  GSHGEOM_Bounds paint_box;
  GSHGEOM_Map item_local;            ///< The map of the shape being drawn within the picture.
  GSHGEOM_Map to_host;               ///< The list being made to the host space, which is that of the outermost `svg`'s own box (SVG 2, 8.12).
  bool item_crisp;                   ///< The shape being drawn has `shape-rendering` crispEdges or optimizeSpeed.
  bool tracing;
  /* An effect lowered for a box of CSS layout that is not an element of the document (lower_effect.c): `subject` stands in for it, and the bounding
   * box of the element it is asked of is `subject_box` (the box's border box), in the box's own space. */
  const GVEC_Svg_Instance * subject;
  GSHGEOM_Bounds subject_box;
  double subject_viewport_width, subject_viewport_height; ///< An effect of a box that is no SVG element: what its userSpaceOnUse percentages are of.
  /* The element being lowered and its parent's map, which a measure made for its box (a clip, mask or filter in the units of the box) uses to
   * give a foreignObject inside the box the map it will be drawn under (lower_foreign.c). */
  const GVEC_Svg_Instance * base_busy;  ///< The element whose own transform is being read for a box base: not read again under it.
  const GVEC_Svg_Instance * frame_inst;
  GSHGEOM_Map frame_map;
  GSHGEOM_Map box_base;      ///< While a box is measured: the map of the measured element's space to the drawing's, or `box_base_known` is false.
  bool box_base_known;
  struct gvec_lw_foreign ** foreign; ///< The answers (in the arena), asked-for order.
  size_t foreign_count, foreign_capacity;
  gvec_lw_table * tables;
  size_t table_count, table_capacity;
  struct gradient_cache * gradients; ///< What of each paint server does not depend on the element that uses it (lower_gradient.c).
  const GVEC_Svg_Element * mask_stack[GVEC_LW_MASK_NESTING];   ///< The masks whose picture the walk is inside (lower_mask.c).
  size_t mask_depth;
  const GVEC_Svg_Instance * transform_moved; ///< The instance whose `transform` its filter's instance carries (a rotated or skewed element is filtered in a picture of its own: lower_filter.c).
  const GVEC_Svg_Instance * opacity_moved; ///< The instance whose `opacity` its filter group carries (the opacity applies to the filtered result: lower_filter.c).
  const GVEC_Svg_Element * filter_active[GVEC_LW_FILTER_NESTING]; ///< The filters being built, outermost first: an feImage of an element lowers that element under them (lower_filter.c).
  size_t filter_active_count;
  bool filter_source_tainted; ///< Whether the filter step before this one of the element's list gave a tainted result.
  bool filter_cycle;                 ///< A filter on the stack was met again while lowering an feImage's element: the feImage draws nothing.
  const GVEC_Svg_Instance * filter_owner; ///< The instance whose filter group the walk is filling (lw_element): what it draws is what the filter takes as its input.
  bool filter_rendered;              ///< The element of `filter_owner` is rendered, whatever it paints: its filtered group is drawn though nothing is inside (lower_walk.c).
  const GVEC_Svg_Instance * blend_moved; ///< The instance whose `mix-blend-mode` its mask group carries (the blend is the outermost of the stack: lower_walk.c).
  const GVEC_Svg_Element * pattern_stack[GVEC_LW_PATTERN_NESTING]; ///< The patterns whose tile the walk is inside (lower_pattern.c).
  size_t pattern_depth;
  void * font_faces;                 ///< What each `@font-face` rule that text asked for came to (lower_fonts.c): an array of `font_face_count` entries.
  size_t font_face_count, font_face_capacity;
  bool page_fonts;                   ///< The document is of the page `options->page_font` answers for: inline in it, and no image of its own.
  void * page_faces;                 ///< The page's faces met, with the scene fonts made of them, which go with the lowering (lower_fonts.c): `page_face_count` entries.
  size_t page_face_count, page_face_capacity;
  void * images;                     ///< What each element that names an image came to (lower_image.c): an array of `image_count` entries.
  size_t image_count, image_capacity;
  uint64_t image_decoded;            ///< The bytes of decoded samples of the images decoded so far (`max_image_decoded_bytes`).
  gvec_lw_node root;                 ///< The root of the tree: only its children are drawn.
  struct gvec_lw_ctx * parent;       ///< A lowering of an SVG image's document: the lowering of the document that names it (the sites are its).
  const GVEC_Svg_Element * parent_element; ///< The `image` element of `parent` that the document is the image of: every node below it is placed at that element.
  struct gvec_lw_ctx ** nested;      ///< The contexts of the SVG images drawn so far, whose nodes are in the tree and are freed with it.
  size_t nested_count, nested_capacity;
  GVEC_Doc ** svg_docs;              ///< The SVG documents the images named, loaded once for each element and held until the lowering ends.
  size_t svg_doc_count, svg_doc_capacity;
  uint32_t image_nesting;            ///< SVG images this document is the image of, one inside another.
  uint64_t source_hash;              ///< When this document is an image: the hash of its bytes (0 for the document being lowered).
  gvec_res_state res_own;            ///< The resolver's state: made by the lowering of the document that is lowered (the outermost context).
  gvec_res_state * res;              ///< The state in use: `res_own` of the outermost context, shared by every context it makes.
  const char * base;                 ///< What this document's references are resolved against (the options' `base_uri`, or the url the document was loaded from); NULL for none.
  size_t res_depth;                  ///< Documents between this one and the one being lowered (0 for it).
  const GVEC_Doc * external_doc;     ///< A context made for the elements of a document a `use` names: the document (its `use` references closing a cycle are found by it).
  const GVEC_Svg_Element * external_use; ///< ... and the `use` of the document that names it.
} gvec_lw_ctx;

/** The tag of the element of site `site` (GVEC_Lower_Options::tag); 0 for none. */
static inline uint32_t gvec_lw_tag(const gvec_lw_ctx * ctx, uint32_t site) {
  return ctx->options && ctx->options->tag && site != GVEC_LW_NO_SITE ? ctx->options->tag(ctx->options->tag_user, ctx->sites[site].element) : 0;
}

/** The key of a node (AD-9): the element's key, the chain of `use` elements above it and the node's role. */
GVEC_INTERNAL_API uint64_t gvec_lw_key(uint64_t element_key, uint64_t chain, gvec_lw_role role);

/** Start a lowering of `doc`: the context, with the style context made. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_begin(gvec_lw_ctx * ctx, const GVEC_Doc * doc, const GVEC_Lower_Options * options,
    GSHSCENE_Store * store, GVEC_Diagnostics * diagnostics);

/**
 * As gvec_lw_begin(), for a document that was loaded through the resolver while lowering `parent` (NULL for the outermost document): the
 * resolver's state is `parent`'s, `base` is the url the document was loaded from, and the document is one level deeper.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_begin_in(gvec_lw_ctx * ctx, const GVEC_Doc * doc, const GVEC_Lower_Options * options,
    GSHSCENE_Store * store, GVEC_Diagnostics * diagnostics, gvec_lw_ctx * parent, const char * base, bool animate);

/** Free the context: the tree, the sites, the held resources and the style context. */
GVEC_INTERNAL_API void gvec_lw_end(gvec_lw_ctx * ctx);

/** The outermost `svg`'s used width and height. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_root_size(gvec_lw_ctx * ctx, double * width, double * height);

/** Walk the document, building the tree under `ctx->root`. Refusals are diagnostics; the result is an error only for OOM. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_walk(gvec_lw_ctx * ctx);

/** Report that an element is not drawn (once for each element and reason). */
GVEC_INTERNAL_API GVEC_Result gvec_lw_refuse(
    gvec_lw_ctx * ctx, const GVEC_Svg_Element * element, GVEC_Lower_Reason reason, const char * message);

/** A new node in the context's arena (zeroed, the identity map, opacity 1); NULL when out of memory. */
GVEC_INTERNAL_API gvec_lw_node * gvec_lw_new_node(gvec_lw_ctx * ctx, gvec_lw_kind kind);

/** Make a site for an element at the context's chain; GVEC_LW_NO_SITE when out of memory. */
GVEC_INTERNAL_API uint32_t gvec_lw_new_site(gvec_lw_ctx * ctx, const GVEC_Svg_Element * element, uint64_t key);

/** Take over a reference to a resource; it is released when the context ends. On failure the reference is released. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_hold(gvec_lw_ctx * ctx, const GSHSCENE_Resource * resource);

/**
 * Link `child` last under `parent`, unless the tree would no longer fit the scene's limits, in which case the element of `child`
 * is refused (GVEC_LOWER_LIMIT) and `child` is not linked.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_append(gvec_lw_ctx * ctx, gvec_lw_node * parent, gvec_lw_node * child);

/** Link `first` then `second` last under `parent`, both or (when they would not fit the scene's limits) neither, refusing the element. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_append_pair(gvec_lw_ctx * ctx, gvec_lw_node * parent, gvec_lw_node * first, gvec_lw_node * second);

/** Link all of `nodes` last under `parent`, or (when they would not fit the scene's limits) none of them, refusing the element of the first. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_append_all(gvec_lw_ctx * ctx, gvec_lw_node * parent, gvec_lw_node * const * nodes, size_t count);

/** `outer . inner`, normalised so that no entry is negative zero (see lower_emit.c); false when an entry leaves the waist's range. */
GVEC_INTERNAL_API bool gvec_lw_compose(const GSHGEOM_Map * outer, const GSHGEOM_Map * inner, GSHGEOM_Map * out);

/** The normal form of a map (composed with the identity). */
GVEC_INTERNAL_API bool gvec_lw_normal(const GSHGEOM_Map * map, GSHGEOM_Map * out);

//-----------------------------------------------------------------------------
// Reading values and paint (lower_walk.c, lower_paint.c, lower_stroke.c)
//-----------------------------------------------------------------------------

/* `display: contents` of the instance (css-display-3, "Unboxing"): the element has no box of its own. `svg` that is not the root, `g`,
 * `a`, `switch`, `use`, `tspan` and `textPath` hoist what they hold; any other element that draws is not displayed. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_contents(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, bool * contents);

/** Whether a keyword value is `word` (ASCII case-insensitively; `word` is lower case). */
GVEC_INTERNAL_API bool gvec_lw_keyword_is(const GVEC_Svg_Style_Value * v, const char * word);

/**
 * Read a property. A value the style layer could not use refuses the element (`unusable` is its reason); any other failure
 * (except running out of memory) is a limit.
 *
 * @param usable Receives whether the value can be used.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_read_property(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, GVEC_Svg_Property property,
    GVEC_Lower_Reason unusable, GVEC_Svg_Style_Value * v, bool * usable);

/** What a paint of a fill or a stroke amounts to. */
typedef enum gvec_lw_paint_decision {
  GVEC_LW_PAINT_NONE = 0, ///< Nothing is drawn (`none`, or no alpha).
  GVEC_LW_PAINT_DRAW,     ///< `*out` is the paint.
  GVEC_LW_PAINT_REFUSED   ///< The element is refused (already reported).
} gvec_lw_paint_decision;

/** The paint of `paint` for the element of `inst` with its alpha multiplied by `opacity` (AD-23); a pattern or a context paint of a pattern refuses the element. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_paint_of(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GVEC_Svg_Paint * paint,
    double opacity, GSHSCENE_Paint * out, gvec_lw_paint_decision * decision);

/**
 * What is painted where the paint server of `paint` cannot be: the paint after the `url()`, when the document gave one, else nothing, `message`
 * being the notice that says why.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_paint_fallback(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GVEC_Svg_Paint * paint, double opacity,
    const char * message, GSHSCENE_Paint * out, gvec_lw_paint_decision * decision);

/**
 * A `pattern` paint for the element of `inst` (lower_pattern.c): the pattern resource, its tile a picture of the pattern's content
 * made while the element is walked. A pattern that is not rendered (no size, a transform with no inverse, a box of no area, a pattern
 * that paints its own content with itself) is `NONE` with a notice; one with no content is `NONE`.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_pattern_paint(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GVEC_Svg_Paint * paint,
    double opacity, GSHSCENE_Paint * out, gvec_lw_paint_decision * decision);

/** As gvec_lw_pattern_paint(), for the box of `inst` (or `given`) but a pattern space that `into` takes to the space the paint is used in. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_pattern_paint_in(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GVEC_Svg_Paint * paint, double opacity,
    const GSHGEOM_Map * into, const GSHGEOM_Bounds * given, GSHSCENE_Paint * out, gvec_lw_paint_decision * decision);

/**
 * The children of `holder` as a picture of the store (a list of its own, closed and interned): the tile of a pattern. `*out` is a
 * reference the caller releases, or NULL when a limit of the scene was reached (the element of the node that failed is refused).
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_emit_picture(gvec_lw_ctx * ctx, const gvec_lw_node * holder, const GSHSCENE_Resource ** out);

/**
 * A `linearGradient` or `radialGradient` paint for the element of `inst` (lower_gradient.c): the gradient resource, with the
 * bounding box of the element's fill geometry when the units are `objectBoundingBox`. A gradient that is not rendered (a box of
 * no area, a transform with no inverse, a negative radius) is `NONE` with a notice; one of no stops is `NONE`, of one stop or of
 * no extent a solid paint.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_gradient_paint(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GVEC_Svg_Paint * paint,
    double opacity, GSHSCENE_Paint * out, gvec_lw_paint_decision * decision);

/** As gvec_lw_gradient_paint(), for the box of `inst` but a gradient space that `into` takes to the space the paint is used in. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_gradient_paint_in(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GVEC_Svg_Paint * paint,
    double opacity, const GSHGEOM_Map * into, const GSHGEOM_Bounds * box, GSHSCENE_Paint * out, gvec_lw_paint_decision * decision);

/**
 * The bounding box (SVG 2, 8.10) of what the element of `inst` draws, in the space inside its own `transform` and the space it
 * is in: the fill box of a shape, or the union of those of the shapes in a `g` or `a`, each moved by its transform. What `display`
 * removes is left out; `visibility` and `opacity` do not remove a shape. `*known` is false when it holds what this does not box.
 * `box->empty` is set when nothing in it has area.
 */
/** The box of the drawing under the outermost `svg`, strokes included, in its user space; *known false when it holds what is not boxed. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_content_box(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * root, GSHGEOM_Bounds * box, bool * known);
/** The bounding box of the element of `inst` in its own user space (inside its `transform`), as a clip or a mask in the units of the box takes it. */
/**
 * The viewport of an `svg` or a `symbol` instance: its place `x`, `y`, its size `w`, `h` and `inner`, the map of its content to the space of
 * the element (the translation to the viewport, then the viewBox's map, a symbol's reference point in it). `*state` is 0 when it is made, 1 when
 * the viewport or the viewBox has no size (the element draws nothing), 2 when a number is past the range the waist carries (`*why` says which) and
 * 3 when a property of it cannot be read (the style layer has said so). What the box of such an element is, and what is drawn, both start here.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_viewport_inner(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, double * x, double * y, double * w, double * h,
    GSHGEOM_Map * inner, int * state, const char ** why);

GVEC_INTERNAL_API GVEC_Result gvec_lw_inner_box(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, GSHGEOM_Bounds * box, bool * known);
/**
 * The map of a `transform` whose percentages are of a bounding box (`transform-box` other than `view-box`): the box is that of what the element
 * of `inst` draws, in its own space (the fill box, or the stroke box for `stroke-box` and `border-box`), and the percentages and the origin are
 * resolved against it.  `*known` is false when the element holds what this does not box (text and the like) or the map is past the waist's range.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_box_transform(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GVEC_Svg_Transform * transform,
    GSHGEOM_Map * out, bool * known);
GVEC_INTERNAL_API GVEC_Result gvec_lw_element_box(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, GSHGEOM_Bounds * box, bool * known);

/** Apply the document's style sheets, and report the first one that is not applied (the walk does it before it draws). */
GVEC_INTERNAL_API GVEC_Result gvec_lw_sheets(gvec_lw_ctx * ctx);

/** What the callback of a `foreignObject` said of one instance (lower_foreign.c). */
typedef enum gvec_lw_foreign_state {
  GVEC_LW_FOREIGN_NOTHING = 0, ///< It draws nothing (a size of 0, or a negative one, which is an error that draws nothing; no picture).
  GVEC_LW_FOREIGN_READY,       ///< `x`, `y`, `width` and `height` are the rectangle, `picture` the content (NULL: empty).
  GVEC_LW_FOREIGN_REFUSED      ///< Refused (already reported): no callback, or a picture that is not one.
} gvec_lw_foreign_state;

typedef struct gvec_lw_foreign {
  const GVEC_Svg_Element * element;   ///< With `use` and `map`, what an answer was asked under.
  const GVEC_Svg_Instance * use;      ///< The `use` instance the element is drawn in (NULL for the document's own).
  GSHGEOM_Map map;
  gvec_lw_foreign_state state;
  double x, y, width, height;
  const GSHSCENE_Resource * picture; ///< Held by the context.
  size_t picture_items;
} gvec_lw_foreign;

/**
 * The answer for a `foreignObject` instance: the callback is called the first time, and the answer kept for the rest of the lowering, so that what a
 * clip, mask or filter measures is what is drawn. `scene_map` is the instance's composed map. @p out is valid until the lowering ends.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_foreign_get(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * scene_map, const gvec_lw_foreign ** out);

/** The `foreignObject` of @p inst in a box measured under @p map (the instance's own transform in it): the rectangle's box merged into @p box; *ok false when it is not known. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_foreign_leaf_box(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * map, GSHGEOM_Bounds * box, bool * ok);

/** The USE node that draws the foreignObject's picture at its rectangle, clipped to it unless `overflow` says otherwise (lower_foreign.c); NULL when nothing is drawn. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_foreign_node(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * local, gvec_lw_node ** out);

/** Free what the callback's answers hold (the context's end). */
GVEC_INTERNAL_API void gvec_lw_foreign_free(gvec_lw_ctx * ctx);

/** Whether `inst` stands in for a box of CSS layout (`ctx->subject`); then `*box` is that box. */
GVEC_INTERNAL_API bool gvec_lw_subject_box(const gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, GSHGEOM_Bounds * box);

/** The inverse of a 2D map; false when it has none (or the result is not finite). */
GVEC_INTERNAL_API bool gvec_lw_invert(const GSHGEOM_Map * map, GSHGEOM_Map * out);

/** What the stroke of an element amounts to. */
typedef struct gvec_lw_stroke {
  gvec_lw_paint_decision decision;
  const GSHSCENE_Resource * style; ///< DRAW: the stroke style (held by the context).
  GSHSCENE_Paint paint;            ///< DRAW.
  GSHGEOM_Map map;                 ///< DRAW: the map of the item, which is not the shape's own with `host`.
  bool host;                       ///< The path stroked is the shape's taken to the host space (gvec_lw_stroke_path()).
  GSHGEOM_Map to_host;             ///< With `host`: the way there.
} gvec_lw_stroke;

/**
 * Read the stroke properties of an instance and make the style and the paint; refuses the element whole when it cannot. `map` is the map of what is
 * stroked in the list (or in the space a box of it is asked in), from which a stroke that does not scale is made.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_stroke_of(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * map, gvec_lw_stroke * out);

/** What the item of a stroke strokes for `path` (a path or a glyph run): `path`, or its outline in the host space. NULL when it is refused. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_stroke_path(gvec_lw_ctx * ctx, const GVEC_Svg_Element * element, const gvec_lw_stroke * stroke,
    const GSHSCENE_Resource * path, const GSHSCENE_Resource ** out);

/** A new path: `in` under `map`, an arc staying an arc. */
GVEC_INTERNAL_API GSHGEOM_Result gvec_lw_map_path(const GSHGEOM_Path * in, const GSHGEOM_Map * map, GSHGEOM_Path ** out);

/** A solid stroke style of this width with the default miter join and butt cap (held by the context): what synthetic bold strokes a glyph run with. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_stroke_plain(gvec_lw_ctx * ctx, const GVEC_Svg_Element * element, double width, const GSHSCENE_Resource ** out);

/** The box of the stroke of an element's centerline in the space `map` leads to: `*box` holds the fill box there and is grown by the stroker's
 * outline. `*ok` is false when the stroke cannot be boxed. No stroke leaves the box as it is. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_stroke_bounds(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHSCENE_Resource * centerline,
    const GSHGEOM_Map * map, GSHGEOM_Bounds * box, bool * ok);

/** The instance of an element of the document, made through its ancestors so that a property inherits as it does in the tree. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_instance_of(gvec_lw_ctx * ctx, const GVEC_Svg_Element * element, const GVEC_Svg_Instance ** out);

/** What `clip-path` makes of an element. */
typedef enum gvec_lw_clip_state {
  GVEC_LW_CLIP_NONE = 0, ///< The element is not clipped: draw it as it is.
  GVEC_LW_CLIP_NODE,     ///< `out` holds the clip nodes, outermost first: draw the element under the last.
  GVEC_LW_CLIP_ALL,      ///< The clip holds nothing, so nothing of the element is seen.
  GVEC_LW_CLIP_REFUSED   ///< The element is refused (already reported).
} gvec_lw_clip_state;

/**
 * A face of the fonts for `codepoint`, in the style given (`weight` 1 to 1000, `italic` 0 normal, 1 italic, 2 oblique, `width` in percent):
 * the first family of the list that has a face that maps it, else any face of the set that does. `*found` is false when none does.
 * The face is owned by the fonts and is open for their life.
 */
GVEC_INTERNAL_API GVEC_Result gvec_fonts_face(const GVEC_Fonts * fonts, const char * const * families, size_t family_count, double weight,
    int italic, double width, uint32_t codepoint, GFNT_Tag language, const GFNT_Face ** out, bool * found);

/** A font-relative unit (`ex`, `ch`, `cap`, `ic`, `lh` and their root forms) of @p at, as the CSS px of one unit, from the faces its text is set in. */
GVEC_INTERNAL_API GVEC_Result gvec_fonts_relative_unit(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * at, GVEC_Svg_Unit unit, double * px);

struct gvec_svg_font_hooks;
/** The hooks that answer a style's font-relative units (`ex`, `ch`, `cap`, `ic`, a `normal` line height) from the faces the text of @p ctx is set in. */
GVEC_INTERNAL_API void gvec_fonts_style_hooks(gvec_lw_ctx * ctx, struct gvec_svg_font_hooks * hooks);

/** The fonts a text asks for: its families, and the style matching goes by. */
typedef struct gvec_lw_font_ask {
  const char * const * families;
  const bool * named;       ///< For each family, whether it is a name and not a generic family's keyword.
  size_t family_count;
  double weight;
  int italic;               ///< 0 normal, 1 italic, 2 oblique.
  double oblique;           ///< The angle of an oblique, in degrees.
  bool italic_not_oblique;  ///< An oblique face is no substitute for an italic one (`font-synthesis-style: oblique-only`).
  double width;             ///< In percent.
  GFNT_Tag language;
} gvec_lw_font_ask;

/** Whether an unquoted family name is a generic family's keyword (CSS Fonts 4, 2.1.1). */
GVEC_INTERNAL_API bool gvec_lw_family_generic(const char * name);

/**
 * The face for a character of a span, as the document's own `@font-face` rules, the page's fonts and the caller's give it: for each family of the span, in order, a
 * face the document defines (the best by style, weight and width of those whose `unicode-range` has the character), the page's (GVEC_Page_Font_Fn) and the family of
 * the caller's fonts, and then the fonts' own fallback. `*found` is false when no face has the character. A face the document gives is loaded once, from a `data:`
 * URI or the resolver, and is kept by `ctx->options->fonts` as long as they are. `*rank` (NULL: not wanted) orders the faces of one list, the least the most
 * preferred, and `*page` (likewise) is the page's answer when the face is the page's, else all zero.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_font_face(gvec_lw_ctx * ctx, const gvec_lw_font_ask * ask, uint32_t codepoint, const GFNT_Face ** out, bool * found,
    size_t * rank, GVEC_Page_Font * page);

/** The face resource of `face` in the context's store, with a reference the caller releases. The scene font is made on first use, and kept by the fonts, or for a face of the page by the lowering. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_scene_face(gvec_lw_ctx * ctx, const GFNT_Face * face, const GFNT_Variation * variation, const GSHSCENE_Resource ** out);

/** Free what the lowering kept of the page's faces. */
GVEC_INTERNAL_API void gvec_lw_page_faces_free(gvec_lw_ctx * ctx);

/** The glyph runs of a `text` element, each in the element's own user space (the glyphs carry their absolute positions, y down). */
typedef struct gvec_lw_text_piece {
  const GSHSCENE_Resource * run;      ///< A glyph run (held by the context): the glyphs of one span in one face.
  const GVEC_Svg_Instance * inst;     ///< The span it is of: its fill is the run's paint.
  bool has_color;                     ///< A decoration with a `text-decoration-color` of its own, or an emphasis mark: `color` is its paint, and it is not stroked.
  GVEC_Svg_Color color;
  bool decoration;                    ///< A line of a text decoration (a rectangle's path, not a glyph run): `inst` is the element that declared it.
  const GSHSCENE_Resource * image;    ///< A glyph of colour pixels (a `CBDT` strike), not an outline: the image (held by the context), drawn as an image paint under `image_map`; `run` is NULL.
  double image_width, image_height;   ///< The image's size in pixels.
  GSHGEOM_Map image_map;              ///< The image's pixels to the element's space: the strike's scale, and the glyph's place by the bearings of the bitmap.
  GSHGEOM_Map map;                    ///< The map of the run in the element's space: the identity, or the stretch of a textLength that scales the glyphs.
  GSHGEOM_Bounds box;                 ///< The cells of the glyphs of the run, as the text's box takes them (empty for a decoration): what a filter on the span is placed in.
  const GSHSCENE_Resource * text;     ///< The characters of `run`'s glyphs (held by the context), or NULL: not known. It changes no pixel.
  const GSHSCENE_Resource * no_text;  ///< A text of no characters for the glyphs of `run`, for the draws after the first; NULL with `text`.
  double embolden;                    ///< Synthetic bold: the outline of the run grows by half of this on each side (a stroke of this width in the fill's paint); 0 for none.
} gvec_lw_text_piece;

typedef struct gvec_lw_text {
  gvec_lw_text_piece * pieces; ///< The runs, in the order they are drawn; empty when nothing is drawn.
  size_t count;
  GSHGEOM_Bounds box;          ///< The glyphs' cells, in the element's space: what a gradient or a pattern in the units of the box is placed in.
} gvec_lw_text;

/**
 * Shape the character data of the `text` element of `inst` with the fonts of the options (lower_text.c). `*usable` is false when the
 * element was refused (and reported). Nothing is drawn for a text with no characters: `count` is 0.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_text_layout(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, gvec_lw_text * out, bool * usable);

/**
 * The box of the glyph cells of the span @p span (a `tspan`, a `textPath`, or any element inside a `text`), in the space of its `text`:
 * the union of the boxes of the runs of the span and of the spans inside it. `*ok` is false when the text cannot be laid out.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_text_span_box(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * span, GSHGEOM_Bounds * box, bool * ok);

/** True when @p inst is @p ancestor or is inside it (the instances' own parents, compared by element). */
GVEC_INTERNAL_API bool gvec_lw_instance_within(const GVEC_Svg_Instance * inst, const GVEC_Svg_Instance * ancestor);

/** What `mask` makes of an element. */
/** What lowering the `filter` of an element found (lower_filter.c). */
typedef enum gvec_lw_filter_state {
  GVEC_LW_FILTER_NONE = 0, ///< The element has no filter: draw it as it is.
  GVEC_LW_FILTER_NODE,     ///< `out` is a group with the filter: draw the element under it.
  GVEC_LW_FILTER_ALL,      ///< The filter is in error or has no region: the element is not rendered.
  GVEC_LW_FILTER_REFUSED   ///< The element is refused (already reported).
} gvec_lw_filter_state;

/** The most steps a filter list is nested into: a `url()`, or a run of filter functions, each one group. */
#define GVEC_LW_FILTER_LIST_MAX 8

/** What a `filter` makes around the content of an element: the groups, outermost first (each filters what is inside it), and, for a
 *  rotated or skewed element, the instance in the list's space that holds them in a picture of the element's own. */
typedef struct gvec_lw_filter_set {
  gvec_lw_node * outer; /**< NULL, or the instance that carries the element's transform; the groups are then in its picture. */
  gvec_lw_node * groups[GVEC_LW_FILTER_LIST_MAX];
  size_t count;
} gvec_lw_filter_set;

/**
 * The filter a `backdrop-filter` of @p inst applies to what is behind it, under @p local; NULL for none. Functions of a pixel by itself only; anything
 * else is refused by name.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_backdrop_filter(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * local,
    const GSHSCENE_Resource ** out);

/**
 * The filter of the image function `filter()` for an image drawn @p width by @p height at the origin: its @p count functions, whose lengths are not scaled with
 * the image, in the region that is the image. An empty list has no resource. A `url()` is refused by name.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_filter_of_image(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const char * const * functions, size_t count,
    double width, double height, gvec_lw_filter_state * state, const GSHSCENE_Resource ** out);

/** The groups a `filter` makes around the content of the element of @p inst, whose parent frame is @p frame. */
/**
 * The filter of a `text-shadow` (its computed value: comma-separated shadows, each a color and two or three lengths): each shadow's glyph alpha blurred, offset and colored, merged
 * from the last up to the first, and the text over them (lower_filter.c). *ok is false, and nothing is refused, for a value that is not read.
 */
/** Whether the picture of this `mask` element is being made (lower_mask.c): a layer that names it is a loop. */
GVEC_INTERNAL_API bool gvec_lw_mask_is_open(const gvec_lw_ctx * ctx, const GVEC_Svg_Element * mask);

GVEC_INTERNAL_API GVEC_Result gvec_lw_text_shadow_filter(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, const GSHGEOM_Map * local, const char * value, bool * ok, const GSHSCENE_Resource ** out);

GVEC_INTERNAL_API GVEC_Result gvec_lw_filter_begin(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame,
    gvec_lw_filter_state * state, gvec_lw_filter_set * set);

/**
 * The resource of the `filter` element @p filter for a box that is not an element (lower_effect.c): as gvec_lw_filter_begin() makes it for the element
 * @p subject. @p local is the map of the box's space to the list's; `*own_space` is set, and the filter made in the box's own space, when that map
 * rotates or skews (the filter is then applied to a picture of the box, which is under the map).
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_filter_of_element(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * subject, const GSHGEOM_Map * local,
    const GVEC_Svg_Element * filter, gvec_lw_filter_state * state, const GSHSCENE_Resource ** out, bool * own_space);

typedef enum gvec_lw_mask_state {
  GVEC_LW_MASK_NONE = 0, ///< The element is not masked: draw it as it is.
  GVEC_LW_MASK_NODE,     ///< `out` is a group with the soft mask: draw the element under it.
  GVEC_LW_MASK_ALL,      ///< The mask cannot be placed (a box of no area, a region of no size): the element is not rendered.
  GVEC_LW_MASK_REFUSED   ///< The element is refused (already reported).
} gvec_lw_mask_state;

/** Whether the computed text of `mask` is exactly one `url()` of an element (a `mask` element of this document or another: the lowering of one, as it always was), not a list or an image. */
GVEC_INTERNAL_API bool gvec_lw_mask_is_element_reference(const char * text);

/**
 * The mask resource of the `mask` element `mask` for `masked`, in the space `local` (lower_mask.c). `*state` is NODE when `*out` is set. `forced_mode` is
 * GSHSCENE_MASK_ALPHA or GSHSCENE_MASK_LUMINANCE when a layer of the `mask` property names its `mask-mode`, and 0 for the element's own `mask-type`.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_mask_of_element(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * masked, const GSHGEOM_Map * local, const GVEC_Svg_Element * mask,
    uint32_t forced_mode, gvec_lw_mask_state * state, const GSHSCENE_Resource ** out);

/**
 * The mask of the `mask` property of `masked` when it is a list of layers or names an image or a gradient (lower_mask_layers.c): the layers drawn in one
 * picture, composited, in the space `local`. `*state` is NODE when `*out` is set, NONE when no layer is there, ALL when they cover nothing.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_mask_layers(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * masked, const GSHGEOM_Map * local, gvec_lw_mask_state * state, const GSHSCENE_Resource ** out);

/** The waist's operator for a word of `mix-blend-mode` or `background-blend-mode` (lower_walk.c): 0, source-over, for `normal` and what is none. */
GVEC_INTERNAL_API uint32_t gvec_lw_blend_operator(const char * name, size_t length);

/**
 * The isolated group the root's `background-color` and `background-image` layers are drawn in when a layer blends (`background-blend-mode`), to be
 * attached when it is filled; NULL when none does (lower_mask_layers.c).
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_background_group(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * root, gvec_lw_node ** group);

/** The `background-image` layers of the root element, positioned in `box` and clipped to it, attached to `parent` (lower_mask_layers.c). */
GVEC_INTERNAL_API GVEC_Result gvec_lw_background_layers(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * root, const GSHGEOM_Bounds * box, gvec_lw_node * parent);

/**
 * The soft mask of an element's `mask` (lower_mask.c): a group of the waist that names the mask, to draw the element under. The mask's
 * picture is the content of the `mask` element in the element's own space (`frame`, the element's transform included) clipped to the
 * mask's region, read as luminance or as alpha through `mask-type` and `color-interpolation`; a `mask` on the mask element, or on its
 * children, is a mask of its own.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_mask_begin(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame,
    gvec_lw_mask_state * state, gvec_lw_node ** out);

/**
 * The clips of the `clipPath` @p clip_path for a box that is not an element (lower_effect.c): as gvec_lw_clip_begin() makes the clips of the element
 * @p subject, whose bounding box is the box. @p local is the map of the box's space to the list's.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_clip_of_element(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * subject, const GSHGEOM_Map * local,
    const GVEC_Svg_Element * clip_path, gvec_lw_clip_state * state, gvec_lw_node ** out, size_t * count);

/** The most clip nodes one element's `clip-path` makes: a clip that is clipped is a nested clip, to this depth. */
#define GVEC_LW_CLIP_MAX 8

/**
 * The clips of an element's `clip-path` (lower_clip.c): a `clipPath` of one shape becomes one clip node whose path is the shape's
 * and whose map takes the clipPath's and the shape's transforms and `clipPathUnits` into account, in the element's own space; a
 * clip that is itself clipped, on the clipPath or on its shape, is a nested clip, whose region is the intersection. The walk draws
 * the element under the last node and attaches the nodes inwards when anything was drawn. Several shapes, a basic shape and a
 * `use` child are refused until they are lowered; a reference to nothing is no clip.
 *
 * @param out Room for GVEC_LW_CLIP_MAX nodes.
 * @param count The nodes made, when the state is GVEC_LW_CLIP_NODE.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_clip_begin(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame,
    gvec_lw_clip_state * state, gvec_lw_node ** out, size_t * count);

/** What an element draws, for `paint-order`. */
typedef enum gvec_lw_part { GVEC_LW_PART_FILL = 0, GVEC_LW_PART_STROKE, GVEC_LW_PART_MARKERS } gvec_lw_part;

/** The order an element draws its fill, its stroke and its markers in (`paint-order`, SVG 2, 13.6). */
GVEC_INTERNAL_API GVEC_Result gvec_lw_paint_order(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, gvec_lw_part order[3], bool * usable);

//-----------------------------------------------------------------------------
// Walking (lower_walk.c), for the markers
//-----------------------------------------------------------------------------

/** Enter a clip or an opacity group: one level deeper and one more open, unless the scene's limits would not hold what is inside (then refused, `*entered` false). */
GVEC_INTERNAL_API GVEC_Result gvec_lw_wrap_enter(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, bool * entered);

/** Leave what gvec_lw_wrap_enter() entered. */
GVEC_INTERNAL_API void gvec_lw_wrap_leave(gvec_lw_ctx * ctx);

/** Link `node` under `parent` if it draws anything. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_attach(gvec_lw_ctx * ctx, gvec_lw_node * parent, gvec_lw_node * node);

/** Lower the element of `inst` as the walk lowers any element: its wrappers, then what it draws, under `parent`. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_element(
    gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent);

/** Walk the children of `inst` in `frame`, recording what they draw under `parent`. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_children(
    gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * frame, gvec_lw_node * parent);

/** A `calc()` of absolute lengths and percentages of `basis` joined by `+` and `-`; false for anything else. */
GVEC_INTERNAL_API bool gvec_lw_calc_length(const char * s, size_t n, double basis, double * out);

/** A length in user units when its unit is absolute (none, px, in, cm, mm, Q, pt, pc); false for a unit that needs the cascade or a basis. */
GVEC_INTERNAL_API bool gvec_lw_absolute_length(const GVEC_Svg_Length * length, double * out);

/**
 * A length attribute of `owner` in user units, for every unit but a percentage (whose basis is the caller's): the absolute ones, the
 * font-relative ones (`em` is the computed `font-size` of the owner, `ex` and `ch` half of it as the style layer's environment has them,
 * `rem` the root's) and the window's (`vw`, `vh`, `vmin`, `vmax` of the viewport of the load options, as the cascade has them for a property).
 *
 * @param usable Receives false, and `*out` is unset, for a percentage and for a unit the lowering does not know.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_unit_length(gvec_lw_ctx * ctx, const GVEC_Svg_Element * owner, const GVEC_Svg_Length * length,
    double * out, bool * usable);

//-----------------------------------------------------------------------------
// Viewports (lower_viewport.c)
//-----------------------------------------------------------------------------

/**
 * The map from a viewBox to a viewport of `width` by `height` at the origin (SVG 2, 8.2): `preserveAspectRatio` decides how the
 * box is scaled and aligned. Every entry is correctly rounded from the exact value except where the exact value lies within
 * 2^-100 (relative) of a rounding boundary.
 *
 * @return false when an input is not finite, a size is not positive, or a result leaves the waist's range.
 */
GVEC_INTERNAL_API bool gvec_lw_viewbox_map(const GVEC_Svg_View_Box * box, const GVEC_Svg_Preserve_Aspect_Ratio * par, double width,
    double height, GSHGEOM_Map * out);

//-----------------------------------------------------------------------------
// Paths (lower_path.c)
//-----------------------------------------------------------------------------

/** What converting an element's geometry gave. */
typedef enum gvec_lw_geometry {
  GVEC_LW_GEOMETRY_EMPTY = 0, ///< Nothing to fill.
  GVEC_LW_GEOMETRY_PATH,      ///< `*out_resource` is a path (the context holds it).
  GVEC_LW_GEOMETRY_LIMIT      ///< A coordinate or a count the waist cannot carry: refuse the element.
} gvec_lw_geometry;

/**
 * The path of a `path`, `polygon`, `polyline` or `line` element, interned in the store.
 *
 * @param inst The instance of the element, whose `d` property (SVG 2 makes it a property, a string of path data that overrides the attribute) is read; NULL
 *   for an element that is only referred to (a `textPath`'s path), which is read by its attribute.
 * @param for_stroke The path is a centerline: a `polyline` stays open, a `line` is a path, and a subpath of no length is kept
 *   (a cap draws it). Else the path is what a fill covers, and a path with no extent is empty.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_path_of(gvec_lw_ctx * ctx, const GVEC_Svg_Element * element, const GVEC_Svg_Instance * inst, bool for_stroke,
    gvec_lw_geometry * out_kind, const GSHSCENE_Resource ** out_resource);

/**
 * The named primitive of a `rect`, `circle` or `ellipse` instance, interned in the store with its tag. `*usable` is false when a
 * property had no usable value (the element was refused); a shape that is not rendered (a zero size) is `EMPTY`.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_primitive_of(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, gvec_lw_geometry * out_kind,
    const GSHSCENE_Resource ** out_resource, bool * usable);

/** The centerline from (`x1`, `y1`) to (`x2`, `y2`), interned in the store. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_line_path(gvec_lw_ctx * ctx, double x1, double y1, double x2, double y2,
    gvec_lw_geometry * out_kind, const GSHSCENE_Resource ** out_resource);

/** The path of absolute path segments (a `path()` shape of a clip), interned in the store. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_segments_path(gvec_lw_ctx * ctx, const GVEC_Svg_Path_Segment * segments, size_t count,
    gvec_lw_geometry * out_kind, const GSHSCENE_Resource ** out_resource);

/** The closed polygon of `count` numbers (x, y pairs), interned in the store. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_points_path(gvec_lw_ctx * ctx, const double * numbers, size_t count, gvec_lw_geometry * out_kind,
    const GSHSCENE_Resource ** out_resource);

/** The closed polygons of `numbers` (x, y pairs), `counts[c]` points in polygon `c`, as one path interned in the store: a polygon wound the other way
 * is a hole under the nonzero rule. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_contours_path(gvec_lw_ctx * ctx, const double * numbers, const size_t * counts, size_t contour_count,
    gvec_lw_geometry * out_kind, const GSHSCENE_Resource ** out_resource);

/** What `clip-path` written as a basic shape comes to. */
typedef enum gvec_lw_shape_kind {
  GVEC_LW_SHAPE_INVALID, ///< Not a shape this reads: the property is as if not specified.
  GVEC_LW_SHAPE_NONE,    ///< A shape for an element that draws nothing: no clip is needed.
  GVEC_LW_SHAPE_ALL,     ///< A shape with no area: nothing gets through.
  GVEC_LW_SHAPE_PATH,    ///< The region `path`, filled by `rule`, in the element's space moved by (`ox`, `oy`).
  GVEC_LW_SHAPE_REFUSED, ///< Valid, and not lowered (`why`).
  GVEC_LW_SHAPE_ERROR    ///< The call's own result says why (out of memory, or an element already refused).
} gvec_lw_shape_kind;

typedef struct gvec_lw_basic_shape {
  gvec_lw_shape_kind kind;
  const GSHSCENE_Resource * path;
  GSHGEOM_Fill_Rule rule;
  double ox, oy;
  const char * why;
} gvec_lw_shape;

/** Read the text of a `clip-path` that is a basic shape, with its reference box, against the element `inst`. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_basic_shape(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const char * text, gvec_lw_shape * out);

/**
 * The offset transform of an element whose `offset-path` is not `none` (Motion Path 1), in its own user space: the anchor point put on the path and
 * the element turned about it, as `a b c d e f`. `r*` is the reference box of `transform-box` (for `offset-anchor`), (`ax`, `ay`) the transform
 * origin's point, which `offset-anchor: auto` is, and `b*` the size of the element's own box (for `ray()`'s `contain`). `*known` is false for a
 * path this does not read.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_offset_map(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, double rx, double ry, double rw, double rh, double ax,
    double ay, double bw, double bh, double out[6], bool * known);

/** The path of the rectangle `x`, `y`, `width`, `height` as four lines (a viewport's clip); interned in the store. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_rect_path(
    gvec_lw_ctx * ctx, double x, double y, double width, double height, gvec_lw_geometry * out_kind, const GSHSCENE_Resource ** out_resource);

/** The centerline of a `path`, `polygon`, `polyline` or `line` instance (a stroke's and a marker's); `*usable` is false when the element was refused. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_centerline_of(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, gvec_lw_geometry * geometry,
    const GSHSCENE_Resource ** path, bool * usable);

//-----------------------------------------------------------------------------
// Markers (lower_marker.c)
//-----------------------------------------------------------------------------

/** The marker instances of a shape: one node for each, in vertex order. */
typedef struct gvec_lw_marker_set {
  gvec_lw_node ** nodes;
  size_t count;
  bool refused; ///< The element was refused (reported): draw none of it.
} gvec_lw_marker_set;

/**
 * The markers of a `path`, `line`, `polyline` or `polygon`: a start marker at the first vertex of the path, an end marker at the
 * last and a mid marker at each other, each a picture of the marker's content under the map of the vertex, its direction, its scale
 * and its reference point. The nodes are not linked anywhere.
 *
 * @param local The element's map (the frame composed with its `transform`).
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_markers(
    gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * local, gvec_lw_marker_set * out);

/** The paint of `property` (fill or stroke) of `inst` as a context paint names it: its own, or, inside a marker or a use, the one it takes from there. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_context_paint(
    gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, GVEC_Svg_Property property, gvec_lw_context_piece * out, bool * usable);
/** Move a paint taken from the context outside into the picture that `map` places in the one the walk is in. */
GVEC_INTERNAL_API void gvec_lw_context_carry(gvec_lw_context_piece * piece, const GSHGEOM_Map * map);

//-----------------------------------------------------------------------------
// Images (lower_image.c, lower_image_file.c)
//-----------------------------------------------------------------------------

/** What an element that names an image came to. */
typedef enum gvec_lw_image_state {
  GVEC_LW_IMAGE_READY = 0, ///< `gvec_lw_image` is the image.
  GVEC_LW_IMAGE_NOTHING,   ///< The image cannot be used and draws nothing (reported as GVEC_DIAG_IMAGE_UNUSABLE).
  GVEC_LW_IMAGE_REFUSED    ///< The element is refused (reported).
} gvec_lw_image_state;

/**
 * A decoded image: the waist's resource (held by the context) and its size, which is its intrinsic size in user units (one per pixel).
 * The sides are whole numbers kept as doubles, converted once through a signed 32-bit integer (an unsigned one converts through a 64-bit
 * one on a 32-bit x86 target, which is an x87 instruction).
 */
typedef struct gvec_lw_image {
  const GSHSCENE_Resource * resource; ///< The raster, or NULL for an SVG document.
  GVEC_Doc * svg;                    ///< The SVG document (held by the context), or NULL for a raster.
  const char * uri;                  ///< An SVG document that came from the resolver: its resolved url (the resolver state's), which its own references are resolved against; else NULL.
  uint64_t source_hash;              ///< An SVG document: the hash of its bytes, which the context that lowers it keeps (an image of the same bytes inside it is a recursion).
  double width, height;              ///< The intrinsic size: a raster's pixels, a document's used size (or, with a viewBox and no size, the viewBox's); after gvec_lw_image_fit(), a document's size where it is drawn.
  double aspect_width, aspect_height; ///< An SVG document: its viewBox's size, else its natural size when it has both; 0 for none, when it takes any shape.
  const unsigned char * bytes;       ///< An SVG document: its bytes (the context's or the resolver state's), which are loaded again at the size it is drawn at.
  size_t size;
  const char * fragment;             ///< An SVG document: the fragment of its URL, or NULL.
  const GVEC_Link_Parameter * parameters; ///< An SVG document: the link parameters its element and its URL pass it (the context's).
  size_t parameter_count;
  bool fitted;                       ///< gvec_lw_image_fit() has been called.
  bool no_size;                      ///< An SVG document with no width, height, ratio or `viewBox`: `width` and `height` are the default ones.
} gvec_lw_image;

/**
 * An image that is an SVG document: an instance of a picture holding the document in its own size (clipped to it), under `local` composed with
 * `placed`, lowered by a context of its own whose nodes and sites are this lowering's.  `*out` is NULL when the document draws nothing.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_svg_image_node(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, const GSHGEOM_Map * local,
    const gvec_lw_image * image, const GSHGEOM_Map * placed, gvec_lw_node ** out);


/**
 * Load `bytes` as an SVG document under the limits of the document being lowered, laid out in the given viewport (0 for the default). `*out` is NULL
 * and `*problem` says why when the bytes are not an SVG document the library reads (GVEC_ERR_LIMIT: past a limit); only GVEC_ERR_OOM is returned.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_load_document(gvec_lw_ctx * ctx, const unsigned char * bytes, size_t size, double viewport_width,
    double viewport_height, GVEC_Doc ** out, GVEC_Result * problem);

/**
 * The element a `use` of another document names (lower_external.c): the resource asked of the resolver, its document loaded once for the
 * lowering, the element found by its id. `*ready` is false when nothing is drawn (the reason is reported: a refusal for a policy, a limit or a
 * cycle, a warning for a document or an element that is not there). Otherwise `*nested` is a context made for the document (owned by `ctx`) and
 * `*target` its element; call gvec_lw_external_sync() once `ctx`'s state is that of the walk of the referent.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_external_target(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const char * reference,
    gvec_lw_ctx ** nested, const GVEC_Svg_Element ** target, bool * ready);

/** Give `nested` the state of `ctx` for the walk of what a `use` instantiates: the keys' chain, the levels and the depths, the context paints. */
/**
 * The element of another document that a property's `url()` names (a clip, a mask, a filter, a paint server, a marker): the document is asked of the
 * resolver once and kept, and its elements are read through a context of its own (gvec_lw_ctx_of). `*target` is NULL when the resolver does not give
 * it or it has no such element, which the property then reads as naming nothing. It is what a style context calls (gvec_svg_style_set_external).
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_external_property(void * user, const char * reference, const GVEC_Svg_Element ** target);

/** The context of the document that holds `e`: `ctx` for an element of its own document, else the one kept for the document it is in. */
GVEC_INTERNAL_API gvec_lw_ctx * gvec_lw_ctx_of(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e);

GVEC_INTERNAL_API void gvec_lw_external_sync(gvec_lw_ctx * ctx, gvec_lw_ctx * nested);

/** Take back what `nested` used up that is the whole lowering's (the bytes of images decoded). */
GVEC_INTERNAL_API void gvec_lw_external_done(gvec_lw_ctx * ctx, gvec_lw_ctx * nested);

/** The most SVG images one inside another. */
#define GVEC_LW_IMAGE_NESTING_MAX 4

/**
 * The image the `href` of `element` names: read under the options' image root and the document's limits, decoded and interned. The answer
 * is kept for the element, so a `use` that draws it again decodes nothing. `inst` is what the element is drawn as, a clone of a `use` where it is one:
 * its style says what an SVG document is passed. Such an answer is not kept.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_image_load(gvec_lw_ctx * ctx, const GVEC_Svg_Element * element, const GVEC_Svg_Instance * inst, gvec_lw_image_state * state, gvec_lw_image * out);

/**
 * The image a url names, read as the `href` of an element is but not kept (a CSS `url()` of a style, which has no attribute of its own): `e` is the element
 * the problems are reported for. The decoded image is the context's to hold; a repeated use is decoded again.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_image_load_url(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, const GVEC_Svg_Instance * inst, const char * url, gvec_lw_image_state * state, gvec_lw_image * out);

/**
 * Lay out an SVG document that an element shows in `width` by `height` under `par`: its size becomes the one its viewBox (or its natural size, when it has
 * none) has there, and a document with neither takes the whole. Its own root's `preserveAspectRatio` is not read (SVG 2, "The image element"). A
 * raster is as it was.
 */
GVEC_INTERNAL_API void gvec_lw_image_fit(gvec_lw_image * image, const GVEC_Svg_Preserve_Aspect_Ratio * par, double width, double height);

/** The author's length of a path, its `path-length` (SVG 2 draft, 9.6.2); `*given` false for `none`. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_author_length(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, double * length, bool * given);

/**
 * The link parameters an element passes what it names (CSS Linked Parameters 1), the context's (none for a NULL `inst`): its `link-parameters`, then those of the directive in
 * `fragment`, which may be NULL. `*refused` says that one of them cannot be worked out: the element is refused (reported) rather than drawn without it.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_link_parameters(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const char * fragment,
    const GVEC_Link_Parameter ** out, size_t * count, bool * refused);

/** The document of an SVG image, laid out in the image's size and held by the context; NULL when there is none (reported). */
GVEC_INTERNAL_API GVEC_Result gvec_lw_image_document(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, const gvec_lw_image * image, GVEC_Doc ** out);

/** Free what the context kept of the images (not the resources: the context holds those). */
GVEC_INTERNAL_API void gvec_lw_image_cache_free(gvec_lw_ctx * ctx);

/** The size of an image whose `width` or `height` is `auto` or missing: the intrinsic size, or the given side with the image's aspect ratio (SVG 2, 5.3). */
GVEC_INTERNAL_API void gvec_lw_image_auto_size(const gvec_lw_image * image, bool has_width, double * width, bool has_height, double * height);

/**
 * The map of the image's texels to the user space of the element that draws it in the viewport `x`, `y`, `width`, `height`:
 * the `preserveAspectRatio` fit of the image into the viewport.
 *
 * @return false when the viewport has no size or the result leaves the waist's range.
 */
GVEC_INTERNAL_API bool gvec_lw_image_place(const gvec_lw_image * image, const GVEC_Svg_Preserve_Aspect_Ratio * par, double x, double y,
    double width, double height, GSHGEOM_Map * out);

/** The `image-rendering` of an element as the image paint's two filters (the magnify and the minify filter, a GSHSCENE_Image_Filter each). */
GVEC_INTERNAL_API GVEC_Result gvec_lw_image_filters(
    gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, uint32_t * magnify, uint32_t * minify, bool * usable);

/**
 * The image paint of `image` under `map` and the path a fill of it is, interned (the waist's drawn image, IP14); both held by the context.
 * `*ok` is false when the element was refused (reported).
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_image_paint(gvec_lw_ctx * ctx, const GVEC_Svg_Element * element, const gvec_lw_image * image,
    const GSHGEOM_Map * map, uint32_t magnify, uint32_t minify, GSHSCENE_Paint * paint, const GSHSCENE_Resource ** path, bool * ok);

/** What the policy made of an image reference. */
typedef enum gvec_lw_image_path_status {
  GVEC_LW_IMAGE_PATH_OK = 0, ///< `*out_path` is the path to open.
  GVEC_LW_IMAGE_PATH_NO_ROOT, ///< The options name no image root.
  GVEC_LW_IMAGE_PATH_NETWORK, ///< A scheme or a network-path reference.
  GVEC_LW_IMAGE_PATH_ABSOLUTE, ///< An absolute path.
  GVEC_LW_IMAGE_PATH_OUTSIDE, ///< The path leaves the root.
  GVEC_LW_IMAGE_PATH_INVALID, ///< A character the policy does not follow (a NUL, a control character, a backslash, a bad escape).
  GVEC_LW_IMAGE_PATH_EMPTY    ///< The reference has no path (only a query or a fragment).
} gvec_lw_image_path_status;

/**
 * The lexical half of the resource policy: where the relative `reference` leads from `base` (NULL for `root`), provided that stays inside
 * `root`. The path is allocated with `allocator`.
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_image_resolve(const GVEC_Allocator * allocator, const char * root, const char * base, const char * reference,
    gvec_lw_image_path_status * status, char ** out_path);

/** What reading a file came to. */
typedef enum gvec_lw_image_file_status {
  GVEC_LW_IMAGE_FILE_OK = 0,
  GVEC_LW_IMAGE_FILE_UNREADABLE, ///< It does not exist, is not a regular file, or could not be read.
  GVEC_LW_IMAGE_FILE_OUTSIDE,    ///< Resolved through its links it lies outside the root.
  GVEC_LW_IMAGE_FILE_TOO_BIG     ///< It has more than `max_bytes`.
} gvec_lw_image_file_status;

/** The bytes of the file at `path` (resolved by gvec_lw_image_resolve()), at most `max_bytes` of them, once it is shown to be inside `root`. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_image_read_file(const GVEC_Allocator * allocator, const char * root, const char * path, size_t max_bytes,
    gvec_lw_image_file_status * status, void ** out, size_t * size);

/** Where an `image` element draws: its viewport, how the image fits it, and the image. */
typedef struct gvec_lw_image_geometry {
  double x, y, width, height;           ///< The viewport in the element's user space (the used values: an `auto` side is worked out).
  GVEC_Svg_Preserve_Aspect_Ratio par;
  gvec_lw_image image;
  bool disabled;                        ///< NOTHING because a given width or height is zero or negative (the document's meaning: a notice, not a broken image).
} gvec_lw_image_geometry;

/**
 * The geometry of the `image` element of `inst`, reading `x`, `y`, `width`, `height` and `preserveAspectRatio` and loading its image
 * (not before a size of zero is excluded). `*state` is NOTHING for an element that draws nothing (a size of zero, an image that cannot be
 * used) and REFUSED for one refused (both reported).
 */
GVEC_INTERNAL_API GVEC_Result gvec_lw_image_geometry_of(
    gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, gvec_lw_image_state * state, gvec_lw_image_geometry * out);

/** The box of the viewport of the `image` element of `inst` in the space `map` leads to, merged into `box` (an image with nothing to draw adds nothing). `*ok` is false when it is not known. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_image_leaf_box(
    gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * map, GSHGEOM_Bounds * box, bool * ok);

//-----------------------------------------------------------------------------
// Emitters (lower_emit_list.c, lower_emit_edit.c) and the trace (lower_trace.c)
//-----------------------------------------------------------------------------

/** Record the tree in a list. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_emit_list(gvec_lw_ctx * ctx, GSHSCENE_List * list);

/** Record the tree in an edit, under the drawing's group. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_emit_edit(gvec_lw_ctx * ctx, GSHSCENE_Edit * edit);

/** Add a row to a trace table; `table` is an index into `ctx->tables`. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_table_add(gvec_lw_ctx * ctx, size_t table, uint32_t site, uint32_t child);

/** A new trace table; its index. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_table_new(gvec_lw_ctx * ctx, size_t * out_index);

/** Hand the sites and tables to the trace of the options, if there is one. */
GVEC_INTERNAL_API GVEC_Result gvec_lw_trace_fill(gvec_lw_ctx * ctx);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GVEC_SVG_LOWER_INTERNAL_H
