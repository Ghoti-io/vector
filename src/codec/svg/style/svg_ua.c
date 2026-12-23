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
 * @file svg_ua.c
 *
 * The user agent style sheet of SVG 2 (6.8), as declarations the cascade takes for an element of a given kind.
 *
 * The engine has no selectors yet, and the sheet's selectors are all of the kind of the element, its parent and its place in a clone, which
 * the instance knows: so each element is given the declarations of the rules that match it, at the user agent origin, in the order of the
 * sheet, one declaration to a list (so that the bound on the declarations of a `style` attribute, which the engine applies to every list,
 * never refuses the sheet's own).
 *
 *     svg:not(:root), image, marker, pattern, symbol,
 *     foreignObject                                           { overflow: hidden }
 *
 * The last selector is not in SVG 2 6.8: the sheet there leaves a foreignObject's overflow visible, and Chromium and Firefox both clip its content to
 * its rectangle (probed with a block larger than the rectangle). The browsers are what the document is drawn as, so the rule is here.
 *     *:not(svg), *:not(foreignObject) > svg                  { transform-origin: 0 0 }
 *     *[xml|space=preserve]                                   { white-space-collapse: preserve-spaces }
 *     desc, title, metadata, script, style, symbol            { display: none !important }
 *     :host(use) > symbol                                     { display: inline !important }
 *     :link, :visited                                         { cursor: pointer }
 *
 * SVG 2 has `defs`, `clipPath`, `mask`, `marker`, `pattern` and the gradients in the last `none` rule but one. They are not here: they draw nothing by
 * what they are, and their own `display` is read, because one that says `none` turns the element off (design.md H1).
 *
 * The root `svg` keeps the initial `transform-origin`, the center, as the sheet says. `:link` is an `a` with an `href`.
 */

#include <ghoti.io/vector/macros.h>

#include <string.h>

#include "svg_style.h"

size_t gvec_svg_ua_declarations(const GVEC_Svg_Document * document, const GVEC_Svg_Instance * instance, const char * out[GVEC_SVG_UA_MAX]) {
  const GVEC_Svg_Element * e = instance->element;
  const GVEC_Svg_Element * parent = gvec_svg_element_parent(e);
  size_t n = 0;
  bool svg = e->kind == GVEC_SVG_KIND_SVG;
  if ((svg && parent) || e->kind == GVEC_SVG_KIND_IMAGE || e->kind == GVEC_SVG_KIND_MARKER || e->kind == GVEC_SVG_KIND_PATTERN ||
      e->kind == GVEC_SVG_KIND_SYMBOL || e->kind == GVEC_SVG_KIND_FOREIGN_OBJECT) {
    out[n++] = "overflow:hidden";
  }
  if (!parent && !instance->use) {
    /* `:root { color: env(color, CanvasText); accent-color: env(accent-color, AccentColorText) }` (CSS Linked Parameters 1, 3.1), each for the document
     * that is given one: with none it is the property's initial value. */
    size_t count = 0;
    const GVEC_Link_Parameter * p = gvec_svg_parameters(document, &count);
    for (size_t i = 0; i < 2; i++) {
      static const char * const names[2] = {"color", "accent-color"}, * const declarations[2] = {"color:env(color)", "accent-color:env(accent-color)"};
      for (size_t j = 0; j < count; j++) {
        if (strcmp(p[j].name, names[i]) == 0) {
          out[n++] = declarations[i];
          break;
        }
      }
    }
  }
  if (!svg || (parent && parent->kind != GVEC_SVG_KIND_FOREIGN_OBJECT)) {
    out[n++] = "transform-origin:0 0";
  }
  const GVEC_Svg_Attribute * space = gvec_svg_element_find_attribute(e, "xml:space");
  if (space) {
    size_t length = 0;
    const char * raw = gvec_svg_attribute_raw(space, &length);
    if (length == 8 && memcmp(raw, "preserve", 8) == 0) {
      out[n++] = "white-space-collapse:preserve-spaces";
    }
    else if (length == 7 && memcmp(raw, "default", 7) == 0) {
      out[n++] = "white-space-collapse:collapse";
    }
  }
  switch (e->kind) {
  case GVEC_SVG_KIND_DESC:
  case GVEC_SVG_KIND_TITLE:
  case GVEC_SVG_KIND_METADATA:
  case GVEC_SVG_KIND_SCRIPT:
  case GVEC_SVG_KIND_STYLE:
    out[n++] = "display:none!important";
    break;
  case GVEC_SVG_KIND_SYMBOL:
    /* The shadow tree of a use holds the symbol it instantiates, and that one is drawn, unless its own `display` says otherwise: SVG 2 has the
     * declaration be important, and both pinned browsers do not draw a symbol of `display="none"`. */
    out[n++] = instance->use && instance->parent == instance->use ? "display:inline" : "display:none!important";
    break;
  case GVEC_SVG_KIND_A:
    if (gvec_svg_element_find_attribute(e, "href") || gvec_svg_element_find_attribute(e, "xlink:href")) {
      out[n++] = "cursor:pointer";
    }
    break;
  default:
    break;
  }
  return n;
}
