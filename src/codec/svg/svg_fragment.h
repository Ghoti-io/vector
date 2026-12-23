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
 * @file svg_fragment.h
 *
 * SVG fragment identifiers (SVG 2, 16.3, "Linking into SVG content"; Media Fragments URI 1.0 for the spatial and temporal ones).
 */

#ifndef GHOTI_IO_GVEC_SVG_FRAGMENT_H
#define GHOTI_IO_GVEC_SVG_FRAGMENT_H

#include <ghoti.io/vector/macros.h>
#include <ghoti.io/vector/namespace.h>
#include <ghoti.io/vector/lower.h>
#include <ghoti.io/vector/svg_value.h>

#include "svg_doc.h"

#ifdef __cplusplus
extern "C" {
#endif

/** What a fragment asks of the document. The strings are of `text`, or of the document's tree. */
typedef struct gvec_svg_fragment {
  char * text;                 ///< The fragment's parts, percent-decoded; the caller's to free with the allocator it gave.
  const char * target;         ///< The id of the element it names, whether there is one or not; NULL when it names none.
  gvec_svg_override view[2];   ///< The root attributes it gives: `viewBox` and `preserveAspectRatio`.
  size_t view_count;
  bool has_matrix;             ///< `svgView(transform(...))`.
  double matrix[6];            ///< It, as `matrix(a, b, c, d, e, f)`: applied to the content, inside the viewBox's map.
  bool has_time;               ///< A valid `t=`: the last one.
  double begin;                ///< Seconds.
  double end;                  ///< Seconds; HUGE_VAL for none.
  bool has_space;              ///< A valid `xywh=` is in it, which gvec_svg_fragment_space() reads: it needs the document's size.
} gvec_svg_fragment;

/**
 * Read a fragment. One that is no correctly formed SVG fragment identifier asks for nothing.
 *
 * @param root The root element (a GMARK_Tree_Node) its ids are looked up below.
 * @param fragment The fragment as the URL has it, percent-encoded, without its `#`. What follows a `:~:` is not part of it.
 * @return GVEC_OK or GVEC_ERR_OOM. After an error `out->text` is NULL.
 */
GVEC_INTERNAL_API GVEC_Result gvec_svg_fragment_read(const void * root, const char * fragment, const GVEC_Allocator * allocator,
    gvec_svg_fragment * out);

/**
 * The viewBox the last valid `xywh=` gives a document of the natural size `size`; false for none. A selection that begins outside
 * the document is not valid, and one that reaches past its edge ends there; percentages are of its size, a side it does not have by the
 * default sizing algorithm in 300 by 150.
 */
GVEC_INTERNAL_API bool gvec_svg_fragment_space(const gvec_svg_fragment * fragment, const GVEC_Natural_Size * size, GVEC_Svg_View_Box * out);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GVEC_SVG_FRAGMENT_H
