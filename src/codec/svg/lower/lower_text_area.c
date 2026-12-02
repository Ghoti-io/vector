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
 * @file lower_text_area.c
 *
 * The shape a text flows into (CSS Shapes 2's `shape-inside`, `shape-subtract`, `shape-padding` and `shape-margin`, which SVG 2's text wrapping names): what is
 * this library's is the reading of it. The references are resolved (an element of the document that is a shape, or a basic shape), the shapes flattened to
 * polygons under the element's own transform, the quarter turn of vertical text applied, and the padding and margin read; the polygons are then handed to the paragraph
 * layout (`glayinline_shape_create`), which cuts the shape across each line box (the cross-section, the fill rules, the padding and the margin as a disc moved
 * along the box) and fills it with text. This file holds no cross-section of its own.
 *
 * The polygons are in the frame the text is laid out in: the shapes of vertical text are turned a quarter (and mirrored for `vertical-lr`), so that the line boxes
 * of the layout, which are horizontal in the frame, are the columns of the page, and the layout's own block axis (the way the columns go) is the frame's y.
 */

#include <ghoti.io/vector/macros.h>

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <ghoti.io/math/basic.h>
#include <ghoti.io/shape-geometry/flatten.h>
#include <ghoti.io/shape-geometry/map.h>
#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-scene/resource.h>

#include "../svg_grammar.h"
#include "lower_internal.h"
#include "lower_text_types.h"

#define AREA_POINTS_MAX ((size_t) 1 << 16) ///< How many vertices the shapes of one text have between them (the paragraph layout's own budget is the same).
#define PRECISION 16.0                     ///< The flattener works in 1/64 of a unit: the shapes are scaled up by this first, so that its steps are 1/1024.

/** One region of the area: polygons as the paragraph layout takes them (x, y pairs, each contour closed, `ends` the end of each in points). */
typedef struct tregion {
  double * points;
  size_t point_count;
  size_t * ends;
  size_t contour_count;
  bool even_odd;
} tregion;

struct tarea {
  tregion inside;
  tregion * subtract;
  size_t subtract_count;
  double padding, margin;
  GLAYINLINE_Shape * shape; ///< NULL when the shape has no inside: nothing flows into it.
};

//-----------------------------------------------------------------------------
// Loading the shapes
//-----------------------------------------------------------------------------

/* The polygons of `path` in the frame of the text: the path under `user` (the element's own transform, when it has one) and then moved by (ox, oy). */
static GVEC_Result region_of_path(tctx * t, const GSHGEOM_Path * path, const GSHGEOM_Map * user, double ox, double oy, bool even_odd, size_t * budget, tregion * out) {
  GSHGEOM_Map shift, scale, moved, whole;
  if (gshgeom_map_translate(2, ox, oy, 0, &shift) != GSHGEOM_OK || gshgeom_map_scale(2, PRECISION, PRECISION, 1, &scale) != GSHGEOM_OK) {
    return gvec_lw_refuse(t->lw, gvec_svg_instance_element(t->styles[0].inst), GVEC_LOWER_LIMIT, "a shape of a wrapped text is past the range the waist can carry");
  }
  if (user) {
    if (!gvec_lw_compose(&shift, user, &moved) || !gvec_lw_compose(&scale, &moved, &whole)) {
      return gvec_lw_refuse(t->lw, gvec_svg_instance_element(t->styles[0].inst), GVEC_LOWER_LIMIT, "a shape of a wrapped text is past the range the waist can carry");
    }
  }
  else if (!gvec_lw_compose(&scale, &shift, &whole)) {
    return gvec_lw_refuse(t->lw, gvec_svg_instance_element(t->styles[0].inst), GVEC_LOWER_LIMIT, "a shape of a wrapped text is past the range the waist can carry");
  }
  GSHGEOM_Flat_Path * flat = NULL;
  GSHGEOM_Result fr = gshgeom_path_flatten(path, &whole, NULL, NULL, &flat);
  if (fr != GSHGEOM_OK) {
    return fr == GSHGEOM_ERR_OOM ? GVEC_ERR_OOM : gvec_lw_refuse(t->lw, gvec_svg_instance_element(t->styles[0].inst), GVEC_LOWER_LIMIT, "a shape of a wrapped text has more points than the lowering keeps");
  }
  const size_t subpaths = gshgeom_flat_path_subpath_count(flat);
  const size_t points = gshgeom_flat_path_point_count(flat);
  const GSHGEOM_Device_Point * pts = gshgeom_flat_path_points(flat);
  GVEC_Result r = GVEC_OK;
  if (points > *budget) {
    gshgeom_flat_path_destroy(flat);
    return gvec_lw_refuse(t->lw, gvec_svg_instance_element(t->styles[0].inst), GVEC_LOWER_LIMIT, "the shapes of a wrapped text have more points than the lowering keeps");
  }
  *budget -= points;
  out->even_odd = even_odd;
  out->ends = gvec_arena_array(&t->lw->arena, subpaths ? subpaths : 1, sizeof *out->ends, sizeof *out->ends);
  out->points = gvec_arena_array(&t->lw->arena, points * 2 + 2, sizeof *out->points, sizeof *out->points);
  if (!out->ends || !out->points) {
    r = GVEC_ERR_OOM;
  }
  for (size_t s = 0; r == GVEC_OK && s < subpaths; s++) {
    GSHGEOM_Flat_Subpath sub;
    if (gshgeom_flat_path_subpath(flat, s, &sub) != GSHGEOM_OK || sub.count < 3) {
      continue; /* a line or a point has no inside */
    }
    double * at = out->points + 2 * out->point_count;
    for (size_t k = 0; k < sub.count; k++) {
      const double x = (double) pts[sub.first + k].x / (64.0 * PRECISION);
      const double y = (double) pts[sub.first + k].y / (64.0 * PRECISION);
      /* The frame of the layout: vertical text is turned a quarter, so that the page's columns are the layout's lines; `vertical-lr` is mirrored along them. */
      double fx = x, fy = y;
      if (t->vertical) {
        fx = y;
        fy = -x;
      }
      if (t->vertical_lr) {
        fy = -fy;
      }
      at[2 * k] = fx;
      at[2 * k + 1] = fy;
    }
    out->point_count += sub.count;
    out->ends[out->contour_count++] = out->point_count;
  }
  gshgeom_flat_path_destroy(flat);
  return r;
}

/* The region a reference of `shape-inside` or `shape-subtract` names: an element of this document that is a shape, or a basic shape. `*kind`: 0 a region, 1 nothing
 * (a value that is not one: it is as if not given), 2 a region with no area. */
static GVEC_Result region_of_item(tctx * t, const GVEC_Svg_Instance * inst, const GVEC_Svg_Style_Reference * item, size_t * budget, tregion * out, int * kind) {
  gvec_lw_ctx * ctx = t->lw;
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  *kind = 1;
  memset(out, 0, sizeof *out);
  if (!item->text) {
    return GVEC_OK;
  }
  if (item->is_url) {
    const GVEC_Svg_Element * target = item->target;
    if (!target || item->cut) {
      return GVEC_OK; /* a reference to nothing is no shape */
    }
    const GVEC_Svg_Instance * target_inst = NULL;
    GVEC_Result r = gvec_lw_instance_of(ctx, target, &target_inst);
    if (r != GVEC_OK) {
      return r;
    }
    gvec_lw_geometry geometry;
    const GSHSCENE_Resource * resource = NULL;
    const GVEC_Svg_Kind kind_of = gvec_svg_element_kind(target);
    if (kind_of == GVEC_SVG_KIND_RECT || kind_of == GVEC_SVG_KIND_CIRCLE || kind_of == GVEC_SVG_KIND_ELLIPSE) {
      bool usable = true;
      r = gvec_lw_primitive_of(ctx, target_inst, &geometry, &resource, &usable);
      if (r == GVEC_OK && !usable) {
        t->refused = true;
        return GVEC_OK; /* the shape was refused (and reported) */
      }
    }
    else if (kind_of == GVEC_SVG_KIND_PATH || kind_of == GVEC_SVG_KIND_POLYGON) {
      r = gvec_lw_path_of(ctx, target, NULL, false, &geometry, &resource);
    }
    else {
      return GVEC_OK; /* what is not a shape is no area */
    }
    if (r != GVEC_OK) {
      return r;
    }
    if (geometry == GVEC_LW_GEOMETRY_LIMIT) {
      return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the shape a wrapped text flows into is past what the waist can carry");
    }
    if (geometry == GVEC_LW_GEOMETRY_EMPTY || !resource) {
      *kind = 2;
      return GVEC_OK;
    }
    /* The shape is under its own transform (the text's is not part of it: the shape's space is the text's). */
    GVEC_Svg_Style_Value tv;
    bool usable = false;
    r = gvec_lw_read_property(ctx, target_inst, GVEC_SVG_PROP_TRANSFORM, GVEC_LOWER_STYLE, &tv, &usable);
    if (r != GVEC_OK || !usable) {
      t->refused = true;
      return r;
    }
    GSHGEOM_Map own = tv.transform.map;
    if (tv.transform.depends_on_box) {
      bool known;
      r = gvec_lw_box_transform(ctx, target_inst, &tv.transform, &own, &known);
      if (r != GVEC_OK) {
        return r;
      }
      if (!known) {
        t->refused = true;
        return gvec_lw_refuse(ctx, e, GVEC_LOWER_TRANSFORM_BOX, "a wrapped text flows into a shape whose transform has percentages of a bounding box that the lowering cannot make");
      }
    }
    GVEC_Svg_Style_Value rule;
    r = gvec_lw_read_property(ctx, target_inst, GVEC_SVG_PROP_FILL_RULE, GVEC_LOWER_STYLE, &rule, &usable);
    if (r != GVEC_OK || !usable) {
      t->refused = true;
      return r;
    }
    r = region_of_path(t, gshscene_resource_path(resource), &own, 0, 0, gvec_lw_keyword_is(&rule, "evenodd"), budget, out);
    *kind = r == GVEC_OK ? 0 : 1;
    return r;
  }
  /* A basic shape, against the nearest viewport unless it names a box of its own (the text has no box before it is laid out). */
  const char * text = item->text;
  if (strstr(text, "-box") == NULL) {
    const size_t length = strlen(text);
    char * boxed = gvec_arena_array(&ctx->arena, length + 10, 1, 1);
    if (!boxed) {
      return GVEC_ERR_OOM;
    }
    memcpy(boxed, text, length);
    memcpy(boxed + length, " view-box", 10);
    text = boxed;
  }
  gvec_lw_shape shape;
  GVEC_Result r = gvec_lw_basic_shape(ctx, inst, text, &shape);
  if (r != GVEC_OK) {
    return r;
  }
  switch (shape.kind) {
  case GVEC_LW_SHAPE_PATH:
    r = region_of_path(t, gshscene_resource_path(shape.path), NULL, shape.ox, shape.oy, shape.rule == GSHGEOM_FILL_EVEN_ODD, budget, out);
    *kind = r == GVEC_OK ? 0 : 1;
    return r;
  case GVEC_LW_SHAPE_ALL:
    *kind = 2;
    return GVEC_OK;
  case GVEC_LW_SHAPE_REFUSED:
    t->refused = true;
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_TEXT, shape.why ? shape.why : "a shape of a wrapped text that this does not read");
  case GVEC_LW_SHAPE_ERROR:
    t->refused = true;
    return GVEC_OK; /* reported */
  default:
    return GVEC_OK; /* not a shape: as if it were not given */
  }
}

GLAYINLINE_Shape * gvec_lw_text_area_shape(const tarea * area) {
  return area ? area->shape : NULL;
}

void gvec_lw_text_area_free(tarea * area) {
  if (area) {
    glayinline_shape_free(area->shape);
    area->shape = NULL;
  }
}

/* The region the paragraph layout takes for one of ours. */
static GLAYINLINE_ShapeRegion layout_region(const tregion * region) {
  GLAYINLINE_ShapeRegion r;
  r.points = region->points;
  r.point_count = region->point_count;
  r.contour_ends = region->ends;
  r.contour_count = region->contour_count;
  r.even_odd = region->even_odd;
  return r;
}

GVEC_Result gvec_lw_text_area_make(tctx * t, const GVEC_Svg_Instance * inst, tarea ** out) {
  gvec_lw_ctx * ctx = t->lw;
  *out = NULL;
  GVEC_Svg_Style_Value v;
  bool ok;
  GVEC_Result r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_SHAPE_INSIDE, GVEC_LOWER_STYLE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  /* `auto` and `none` are no shape; the others are the reference of one (one only: the text flows into a single shape). */
  const GVEC_Svg_Style_Reference * inside_item = NULL;
  for (size_t i = 0; i < v.reference_count; i++) {
    const char * text = v.references[i].text;
    if (!text || strcmp(text, "auto") == 0 || strcmp(text, "none") == 0) {
      continue;
    }
    if (inside_item) {
      t->refused = true;
      return gvec_lw_refuse(ctx, gvec_svg_instance_element(inst), GVEC_LOWER_TEXT, "a shape-inside of more than one shape (the text would flow from one into the next)");
    }
    inside_item = &v.references[i];
  }
  if (!inside_item) {
    return GVEC_OK;
  }
  if (!inside_item->is_url && (strstr(inside_item->text, "(") == NULL)) {
    t->refused = true;
    return gvec_lw_refuse(ctx, gvec_svg_instance_element(inst), GVEC_LOWER_TEXT, "a shape-inside of a value this does not read (outside-shape, an image, display)");
  }
  tarea * area = gvec_arena_array(&ctx->arena, 1, sizeof *area, sizeof(void *));
  if (!area) {
    return GVEC_ERR_OOM;
  }
  memset(area, 0, sizeof *area);
  size_t budget = AREA_POINTS_MAX;
  int kind;
  r = region_of_item(t, inst, inside_item, &budget, &area->inside, &kind);
  if (r != GVEC_OK || t->refused) {
    return r;
  }
  if (kind == 1) {
    return GVEC_OK; /* a reference to nothing, or to what is not a shape: as if not given (CSS: the property is invalid at computed-value time) */
  }
  /* `shape-subtract`: the shapes the text does not go into. The paragraph layout has no count of them of its own, only the points between all the shapes. */
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_SHAPE_SUBTRACT, GVEC_LOWER_STYLE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  area->subtract = gvec_arena_array(&ctx->arena, v.reference_count + 1, sizeof *area->subtract, sizeof(void *));
  if (!area->subtract) {
    return GVEC_ERR_OOM;
  }
  for (size_t i = 0; i < v.reference_count; i++) {
    const char * text = v.references[i].text;
    if (!text || strcmp(text, "none") == 0) {
      continue;
    }
    int sub_kind;
    r = region_of_item(t, inst, &v.references[i], &budget, &area->subtract[area->subtract_count], &sub_kind);
    if (r != GVEC_OK || t->refused) {
      return r;
    }
    if (sub_kind == 0) {
      area->subtract_count++;
    }
  }
  /* `shape-padding` and `shape-margin`: lengths (a percentage is of the viewport's width). */
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_SHAPE_PADDING, GVEC_LOWER_STYLE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  if (!gvec_lw_text_spacing_of(inst, &v, t->styles[0].size, false, &area->padding) || !(area->padding > 0)) {
    area->padding = 0;
  }
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_SHAPE_MARGIN, GVEC_LOWER_STYLE, &v, &ok);
  if (r != GVEC_OK || !ok) {
    t->refused = true;
    return r;
  }
  if (!gvec_lw_text_spacing_of(inst, &v, t->styles[0].size, false, &area->margin) || !(area->margin > 0)) {
    area->margin = 0;
  }
  *out = area;
  if (area->inside.contour_count == 0) {
    return GVEC_OK; /* a shape with no area (nothing of it has an inside): the text has no room, and is not drawn */
  }
  GLAYINLINE_ShapeRegion inside = layout_region(&area->inside);
  GLAYINLINE_ShapeRegion * subtract = gvec_arena_array(&ctx->arena, area->subtract_count + 1, sizeof *subtract, sizeof(void *));
  if (!subtract) {
    return GVEC_ERR_OOM;
  }
  for (size_t s = 0; s < area->subtract_count; s++) {
    subtract[s] = layout_region(&area->subtract[s]);
  }
  GLAYINLINE_ShapeOptions options;
  memset(&options, 0, sizeof options);
  options.inside = &inside;
  options.subtract = subtract;
  options.subtract_count = area->subtract_count;
  options.padding = area->padding;
  options.margin = area->margin;
  options.allocator = ctx->arena.allocator;
  GLAYINLINE_Error error;
  glayinline_error_clear(&error);
  const GLAYINLINE_Result lr = glayinline_shape_create(&options, &area->shape, &error);
  if (lr != GLAYINLINE_OK) {
    area->shape = NULL;
    if (error.result == GLAYINLINE_ERR_OOM) {
      return GVEC_ERR_OOM;
    }
    t->refused = true;
    return error.result == GLAYINLINE_ERR_LIMIT
        ? gvec_lw_refuse(ctx, gvec_svg_instance_element(inst), GVEC_LOWER_LIMIT, "the shapes of a wrapped text have more points than the paragraph layout keeps, or are larger than it can hold")
        : gvec_lw_refuse(ctx, gvec_svg_instance_element(inst), GVEC_LOWER_TEXT, "the paragraph layout does not take the shape a wrapped text flows into");
  }
  return GVEC_OK;
}
