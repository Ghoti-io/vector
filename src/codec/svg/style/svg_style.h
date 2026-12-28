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
 * @file svg_style.h
 *
 * The style layer's parts: the registry of properties, the context and its instances, and the used values.
 */

#ifndef GHOTI_IO_GVEC_SVG_STYLE_H
#define GHOTI_IO_GVEC_SVG_STYLE_H

#include <ghoti.io/vector/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ghoti.io/markup/css.h>

#include <ghoti.io/vector/style.h>

#include "../../../core/core_internal.h"
#include "../svg_arena.h"
#include "../svg_doc.h"
#include "../svg_resource.h"
#include "svg_prop_tables.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The registry of `markup` with this library's registrations and overrides, and the property ids this layer reads. */
typedef struct gvec_svg_registry {
  GMARK_CSS_Registry * registry;
  GMARK_CSS_Property_Id id[GVEC_SVG_PROP_COUNT];    ///< The registry's property for each SVG property, aliases followed.
  GMARK_CSS_Property_Id reads[GVEC_SVG_PROP_COUNT]; ///< The property whose computed value is read.
  GMARK_CSS_Property_Id color_scheme;               ///< `color-scheme`, which decides the used scheme of the system colors.
  GMARK_CSS_Presentation_Row * rows;                ///< The presentation attributes: SVG 2's table of `markup` and this library's additions.
  GMARK_CSS_Presentation_Table table;
  size_t row_count;
  const GVEC_Allocator * allocator;
} gvec_svg_registry;

/**
 * Build the registry: the generated layer, the properties the CR has and the pin lacks, and the overrides; then check that
 * every generated row exists and every registered one does not (the pin changed under this library: GVEC_ERR_INTERNAL).
 */
GVEC_INTERNAL_API GVEC_Result gvec_svg_registry_new(const GVEC_Allocator * allocator, gvec_svg_registry * out);

GVEC_INTERNAL_API void gvec_svg_registry_free(gvec_svg_registry * registry);

/** The things reported once for an element, whichever instance of it is drawn. */
typedef enum gvec_svg_once {
  GVEC_ONCE_STYLE = 0,   ///< The declarations dropped from its style.
  GVEC_ONCE_COLOR,       ///< A colour it uses that the waist cannot carry.
  GVEC_ONCE_REFERENCE,   ///< A reference of a property it uses that names nothing.
  GVEC_ONCE_CYCLE,       ///< It is on a cycle through the references of properties.
  GVEC_ONCE_ANIMATION,   ///< A value an animation of one of its properties gives is not a value of the property.
  GVEC_ONCE_COUNT
} gvec_svg_once;

/**
 * What a style context needs of `markup` that depends on nothing in the document but the environment: the registry of properties, the
 * compute context made over it (the initial value of every property is computed once, here) and the element interface. Making it costs
 * milliseconds, so engines made with the default allocator are kept, by environment, and shared between documents and threads (they are
 * immutable once made); an engine made with another allocator belongs to its context.
 */
typedef struct gvec_svg_engine {
  gvec_svg_registry reg;
  GMARK_CSS_Compute_Context * compute;
  GMARK_CSS_Element_Interface table;
  GMARK_CSS_Environment env;
  /* What names the environment: the key of the cache. */
  double viewport_width, viewport_height;
  GVEC_Color_Scheme color_scheme;
  size_t max_custom_expansion;
  /* An engine that is not in the cache: who answers its environment (gvec_svg_engine_make_private()). */
  void * font_user;
  bool (*metric)(void * user, const GMARK_CSS_Font_Query * query, GMARK_CSS_Font_Metric metric, double * px);
  bool (*line_height)(void * user, const GMARK_CSS_Font_Query * query, double * px);
  const GVEC_Link_Parameter * parameters; ///< The document's, whose memory they are in.
  size_t parameter_count;
  const GVEC_Allocator * allocator;
  bool shared;                     ///< In the cache (and owned by it while it is there).
  size_t references;               ///< Contexts using it, plus one while it is in the cache. Guarded by the cache's lock when `shared`.
  struct gvec_svg_engine * next;   ///< The cache's list.
} gvec_svg_engine;

/** What answers the font-relative units a style needs a font for (`ex`, `ch`, `cap`, `ic`, a `normal` line height): the caller's fonts. */
typedef struct gvec_svg_font_hooks {
  void * user;
  bool (*metric)(void * user, const GMARK_CSS_Font_Query * query, GMARK_CSS_Font_Metric metric, double * px);
  bool (*line_height)(void * user, const GMARK_CSS_Font_Query * query, double * px);
  struct gvec_svg_engine * reuse; ///< A private engine already made for these fonts (a nested lowering shares its parent's), or NULL.
} gvec_svg_font_hooks;

/** The link parameters of a document (GVEC_Load_Options::parameters); NULL for none. */
GVEC_INTERNAL_API const GVEC_Link_Parameter * gvec_svg_parameters(const GVEC_Svg_Document * document, size_t * count);

/** An engine that is the caller's alone, its font units answered by @p hooks (NULL: none) and its environment variables by the link parameters of
 *  @p document, which outlives it: not in the cache, which holds engines that know no fonts and no document. */
GVEC_INTERNAL_API GVEC_Result gvec_svg_engine_make_private(const GVEC_Allocator * allocator, double viewport_width, double viewport_height,
    GVEC_Color_Scheme scheme, size_t max_custom_expansion, const gvec_svg_font_hooks * hooks, const GVEC_Svg_Document * document,
    gvec_svg_engine ** out);

/** gvec_svg_style_context_new() with @p hooks (NULL: none, the context shares the cached engine). */
GVEC_INTERNAL_API GVEC_Result gvec_svg_style_context_new_with_fonts(const GVEC_Svg_Document * document, GVEC_Diagnostics * diagnostics,
    const GVEC_Allocator * allocator, const gvec_svg_font_hooks * hooks, GVEC_Svg_Style_Context ** out_context);

/** Draw the context's document as it is at `time_ms` of document time (design A1): CSS Animations sampled there, and the animations of
 *  properties of an animated document (anim_doc.c) applied. Call before any style is computed. */
GVEC_INTERNAL_API void gvec_svg_style_set_time(GVEC_Svg_Style_Context * context, double time_ms);

/** The options' animation for a style computation of the context, or NULL when the context is static (svg_anim_style.c). */
GVEC_INTERNAL_API const GMARK_CSS_Style_Animation * gvec_svg_style_animation(GVEC_Svg_Style_Context * context);

/**
 * The size of an element whose `width` and `height` are attributes and not properties (a nested `svg`, a `symbol`, a `use`: SVG 2, 6.6), as the
 * declaration that puts the attribute above whatever a style says: `name:value!important`, `auto` for an attribute that is absent or not a length.
 * *out is NULL while an animation of the attribute applies, which then gives the value.
 */
GVEC_INTERNAL_API GVEC_Result gvec_svg_size_declaration(GVEC_Svg_Style_Context * context, const GVEC_Svg_Element * e, const char * name, const char ** out);

/** Free what the animation of a context holds. */
GVEC_INTERNAL_API void gvec_svg_style_animation_free(GVEC_Svg_Style_Context * context);

/** The engine for an environment: from the cache when `allocator` is the default and one was made, else made now. */
GVEC_INTERNAL_API GVEC_Result gvec_svg_engine_acquire(const GVEC_Allocator * allocator, double viewport_width, double viewport_height,
    GVEC_Color_Scheme scheme, size_t max_custom_expansion, gvec_svg_engine ** out);

/** Give up a reference; the last one frees an engine that is not in the cache. */
GVEC_INTERNAL_API void gvec_svg_engine_release(gvec_svg_engine * engine);

/** What finds the element a `url()` names in another document (the lowering's resolver): `reference` is the url as written (`other.svg#id`); *element is
 * NULL when there is none. GVEC_OK or GVEC_ERR_OOM. */
typedef GVEC_Result (*gvec_svg_external_fn)(void * user, const char * reference, const GVEC_Svg_Element ** element);

/** Set what finds the elements of other documents for a context (NULL for none: such a reference names nothing). */
GVEC_INTERNAL_API void gvec_svg_style_set_external(GVEC_Svg_Style_Context * context, gvec_svg_external_fn fn, void * user);

/** An instance (see style.h). */
struct GVEC_Svg_Instance {
  gvec_svg_handle handle;                 ///< What the element interface is handed for this instance (its `element` is `element`).
  const GVEC_Svg_Element * element;
  const GVEC_Svg_Instance * parent;       ///< The inheritance parent; NULL for the root of inheritance.
  const GVEC_Svg_Instance * use;          ///< The nearest enclosing `use` instance: the clone context; NULL in the document's own.
  GVEC_Svg_Style_Context * owner;         ///< The context of the document the element is in: what styles it (an element of another document has its own).
  double viewport_width, viewport_height; ///< The basis of percentages for this element's own properties.
  double override_width, override_height; ///< The `width` and `height` a `use` gives the `svg` or `symbol` it instantiates, where `has_override_*`.
  bool has_override_width, has_override_height;
  GMARK_CSS_Computed_Style * style;       ///< Memoised: owned by the context.
  size_t style_slot;                      ///< One more than the index of `style` in the context's list, while it has one.
  uint32_t depth;                         ///< Inheritance ancestors above this instance.
  GVEC_Pseudo pseudo;                     ///< What the instance is of: `element` itself, or a pseudo-element of the `text` that `origin` is of.
  /**
   * Of a pseudo-element: the instance of its originating element. Of an element with no pseudo-element: NULL, or, where this is the element as it is on the first
   * line of a text whose `::first-line` has a style, its ordinary instance (`parent` is then the parent as it is on that line).
   */
  const GVEC_Svg_Instance * origin;
  bool style_failed;                      ///< A computation that failed is not repeated.
  GVEC_Result style_result;
};

/** A style context (see style.h). */
struct GVEC_Svg_Style_Context {
  const GVEC_Svg_Document * document;
  const GVEC_Allocator * allocator;
  GVEC_Diagnostics * diagnostics;
  GVEC_Limits limits;
  gvec_arena arena;                 ///< Instances, strings and the arrays the values point into.
  gvec_svg_engine * engine;
  GMARK_CSS_Style_Options style_options;
  const GMARK_Tree_Node ** clone_parents; ///< The last list given to GVEC_Load_Options::host_style.
  size_t clone_parent_capacity;
  double viewport_width, viewport_height;
  GVEC_Color_Scheme color_scheme;
  size_t instances;                 ///< Made so far, for the bound.
  uint8_t * once[GVEC_ONCE_COUNT];  ///< One bit for each element of the document and each kind of thing reported once for it.
  gvec_svg_shadow ** shadows;       ///< By element order, the shadow tree of the `use`s of the element; NULL until a `use` is made in a document with rules.
  const GVEC_Svg_Instance ** document_instances; ///< Made by gvec_svg_document_instances().
  uint32_t * component;             ///< After gvec_svg_style_resolve_references(): for each element, the number of the reference cycle it is on (from 1), else 0.
  bool references_resolved;
  GMARK_CSS_Computed_Style * host_root; ///< The style of the host document's root element (GVEC_Load_Options::host_style of NULL); NULL where there is none or before it is asked.
  bool host_root_asked;
  uint32_t * marker_cut;            ///< Pairs (marker, marker) of element orders: the second is cut from the content of the first (svg_refs.c); NULL when there are none.
  size_t marker_cut_count;          ///< Pairs.
  GMARK_CSS_Rule_Index * rules;     ///< The rules of the document's `style` elements, frozen; NULL when it has none or before gvec_svg_style_sheets().
  GMARK_CSS_Conditions * conditions; ///< What `@media`, `@supports` and `@container` of those rules are answered by: the engine's environment, a screen of the viewport's size.
  GMARK_CSS_Selector_Match_Context * match; ///< The match context of `rules` over the document's tree.
  const GMARK_CSS_Selector_List * pseudos[GVEC_PSEUDO_COUNT]; ///< The pseudo-element each names, for the rules; NULL until one is asked for.
  GMARK_CSS_Atrule_Set * atrules;   ///< The at-rules of the same sheets (`@font-feature-values`), in cascade order; frozen at the first find. NULL when there are no sheets.
  bool atrules_frozen;
  struct gvec_svg_profile * profiles; ///< The `@color-profile`s a color has named, each had once (svg_profile.c).
  size_t profile_count, profile_capacity;
  bool sheets_ready;                ///< gvec_svg_style_sheets() ran, or is running.
  bool sheets_loading;              ///< It is running: the rules it reads are not all there, and a font the condition of one asks for is not looked for in them.
  GVEC_Result sheets_result;        ///< What it returned.
  const GVEC_Svg_Element * sheet_refused; ///< The first `style` element whose sheet could not be applied (an `@import`, a conditional rule), else NULL.
  const char * sheet_refused_why;   ///< Static: why.
  gvec_res_state * res;             ///< The resolver's state of the lowering (an `@import` is asked of it); NULL when there is none: an `@import` is then not fetched.
  gvec_svg_external_fn external_find; ///< Asked for an element of another document (`url(other.svg#id)`), or NULL: such a reference then names nothing here.
  void * external_user;
  const char * base;                ///< What an `@import` of this document's `style` elements is resolved against; NULL for none.
  size_t res_depth;                 ///< The depth of the document (0 for the one being lowered): an import is one deeper.
  GMARK_CSS_Computed_Style ** styles; ///< Every style made, to free.
  size_t style_count, style_capacity;
  /* A lowering at a time (design A1, A4, A9): the time of the CSS Animations, and the effects of the SMIL animations of properties. */
  bool animated;
  double animation_time_ms;
  GMARK_CSS_Style_Animation animation;  ///< Handed to every style computation while `animated`.
  gvec_arena animation_scratch;          ///< What one call of the effects callback hands back (valid until the next).
  GMARK_CSS_Script_Effect * animation_effects;
  size_t animation_effect_capacity;
};

/** The context that owns an instance: the document of its element is that context's, whatever context the caller holds (a clip, a mask, a filter or a paint server
 * of another document is read through the context of that document). */
static inline GVEC_Svg_Style_Context * gvec_svg_owner(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance) {
  return instance && instance->owner ? instance->owner : context;
}

/** The element of an instance handle given back by the engine's callbacks. */
GVEC_INTERNAL_API void gvec_svg_element_interface(GMARK_CSS_Element_Interface * table, void * user);

/** The environment of the engine for a context (viewport, color scheme, the font metrics of a document with no fonts). */
GVEC_INTERNAL_API void gvec_svg_environment(GMARK_CSS_Environment * env, double width, double height, GVEC_Color_Scheme scheme, void * user);

/**
 * An instance of every element of the document in its own context, in document order: made once, in memory the context owns.
 * (The instance of an element is made from its parent's, which came earlier.)
 */
GVEC_INTERNAL_API GVEC_Result gvec_svg_document_instances(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * const ** out);

/** Whether this is the first time `kind` is reported for `element` (and remember it). */
GVEC_INTERNAL_API bool gvec_svg_once_first(GVEC_Svg_Style_Context * context, gvec_svg_once kind, const GVEC_Svg_Element * element);

/** A diagnostic of the style layer, located at the attribute when there is one, else at the element. */
/** The `@font-feature-values` of the family `family` (a name as written), merged in cascade order over the document's sheets; NULL when it has none. */
GVEC_INTERNAL_API const GMARK_CSS_Feature_Values * gvec_svg_style_feature_values(GVEC_Svg_Style_Context * context, const char * family, size_t length);

/** The `@color-profile` of this name in the document's sheets (the last wins), or NULL. */
GVEC_INTERNAL_API const GMARK_CSS_Color_Profile * gvec_svg_style_color_profile(GVEC_Svg_Style_Context * context, const char * name, size_t length);

typedef struct gvec_svg_profile gvec_svg_profile;

/**
 * A color in the space of a `@color-profile` (a `color(--name ...)`, or `device-cmyk()` when the document names a profile for it), as linear Rec. 2020 in
 * `rgb`. The profile is asked of the resolver the first time. GVEC_ERR_UNSUPPORTED with `*why` when it cannot be had or used; GVEC_ERR_OOM.
 */
/** The `@font-face` rules of the document that define a family (the name as written), in cascade order, at most `capacity` of them; the return is how many there are. */
GVEC_INTERNAL_API size_t gvec_svg_style_font_faces(GVEC_Svg_Style_Context * context, const char * family, size_t length, const GMARK_CSS_Font_Face ** out, size_t capacity);

GVEC_INTERNAL_API GVEC_Result gvec_svg_style_profile_color(GVEC_Svg_Style_Context * context, const char * name, size_t length, const double * channels,
    size_t count, double rgb[3], const char ** why);

/** Free the profiles a context holds. */
GVEC_INTERNAL_API void gvec_svg_style_profiles_free(GVEC_Svg_Style_Context * context);

GVEC_INTERNAL_API GVEC_Result gvec_svg_style_diag(GVEC_Svg_Style_Context * context, GVEC_Diag_Severity severity, GVEC_Diag_Code code,
    uint32_t detail, const GVEC_Svg_Element * element, const GVEC_Svg_Attribute * attribute, const char * message);

/**
 * Read the document's `style` elements (those of type `text/css` or of none, in document order, a sheet being the character data of one)
 * into one rule index and make the match context over the document's tree, the first time; every computation of a style uses them.
 * A rule or declaration a sheet drops is reported as a warning at its `style` element. An `@import` is asked of the context's resolver
 * (`res`, svg_resource.h): the sheet it returns is compiled like the one that names it, against its own url, and enters the cascade where the
 * `@import` stands. A sheet that cannot be applied at all (an `@import` that is not supplied, that has a `media`, `supports` or `scope`
 * condition, that closes a cycle or passes a limit, and `@media` and the other conditional rules, which need an evaluator this layer has
 * none of) is not applied and is named by gvec_svg_style_sheet_refused(): drawing without it would be drawing the wrong picture.
 */
GVEC_INTERNAL_API GVEC_Result gvec_svg_style_sheets(GVEC_Svg_Style_Context * context);

/** After gvec_svg_style_sheets(): the first `style` element whose sheet was not applied, or NULL; `why` receives a static reason. */
GVEC_INTERNAL_API const GVEC_Svg_Element * gvec_svg_style_sheet_refused(const GVEC_Svg_Style_Context * context, const char ** why);

/** The most declarations of the user agent style sheet that match one element. */
#define GVEC_SVG_UA_MAX 10

/**
 * The declarations of the user agent style sheet of SVG 2 that match the instance's element (svg_ua.c), in the sheet's order, each a
 * declaration list of one declaration; static strings. Returns how many.
 */
GVEC_INTERNAL_API size_t gvec_svg_ua_declarations(const GVEC_Svg_Document * document, const GVEC_Svg_Instance * instance,
    const char * out[GVEC_SVG_UA_MAX]);

/**
 * An instance of `target`, an element that `use_instance` (of `use_context`) instantiates, made and styled by `context`. They are the same
 * context for a `use` of an element of its own document (gvec_svg_instance_use()); for one of an element of another document, `context` is
 * that document's, so that its style sheets and ids decide the element's style, and the clone inherits from the use, whose computed style
 * must have been made already (by `use_context`) and is read, not recomputed. `context` must share the use context's environment.
 */
GVEC_INTERNAL_API GVEC_Result gvec_svg_instance_use_in(GVEC_Svg_Style_Context * context, GVEC_Svg_Style_Context * use_context,
    const GVEC_Svg_Instance * use_instance, const GVEC_Svg_Element * target, const GVEC_Svg_Instance ** out_instance);

/** Whether anything declares a property for a pseudo-element of the `text` that `text` is an instance of: a rule of the document's sheets or of its host's. */
GVEC_INTERNAL_API GVEC_Result gvec_svg_pseudo_declared(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * text, GVEC_Pseudo pseudo, bool * out);

/** The `::first-line` of a `text`: a box around all that is on its first line, which inherits from the text. */
GVEC_INTERNAL_API GVEC_Result gvec_svg_instance_first_line(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * text, const GVEC_Svg_Instance ** out);

/**
 * An element inside a `text`, as it is on the first line: `ordinary` is its instance off that line and `parent` its parent on it (the `::first-line`, or an
 * instance this made). It inherits as CSS Pseudo-Elements 4 says ("Inheritance and the ::first-line Pseudo-element").
 */
GVEC_INTERNAL_API GVEC_Result gvec_svg_instance_on_first_line(
    GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * ordinary, const GVEC_Svg_Instance * parent, const GVEC_Svg_Instance ** out);

/** The `::first-letter` of `text` where its text is in `box`: the text itself, its `::first-line`, or an element inside it, on that line or not. Its element is `box`'s. */
GVEC_INTERNAL_API GVEC_Result gvec_svg_instance_first_letter(
    GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * text, const GVEC_Svg_Instance * box, const GVEC_Svg_Instance ** out);

/** What the instance is of: its element, or a pseudo-element. */
GVEC_INTERNAL_API GVEC_Pseudo gvec_svg_instance_pseudo(const GVEC_Svg_Instance * instance);

/** The instance itself, or the ordinary one of an element made by gvec_svg_instance_on_first_line(): what is not inherited is the same in both. */
GVEC_INTERNAL_API const GVEC_Svg_Instance * gvec_svg_instance_ordinary(const GVEC_Svg_Instance * instance);

/** Whether the used color scheme of an element is dark: its `color-scheme` and the preference the document was loaded with. */
GVEC_INTERNAL_API bool gvec_svg_used_scheme_dark(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance);

/** The computed style of an instance, computing it and its inheritance ancestors' (iteratively) the first time. */
GVEC_INTERNAL_API GVEC_Result gvec_svg_instance_style(GVEC_Svg_Style_Context * context, const GVEC_Svg_Instance * instance,
    const GMARK_CSS_Computed_Style ** out);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GVEC_SVG_STYLE_H
