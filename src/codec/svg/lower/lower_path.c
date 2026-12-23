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
 * @file lower_path.c
 *
 * The geometry of `path`, `polygon` and `polyline` as a model path (P7), made once for both emitters and interned in the store.
 * An arc is handed to the geometry library in endpoint form, as the document holds it: the library owns the radius correction and
 * the degenerate cases, and nothing here computes a centre, an angle or a conic.
 */

#include <ghoti.io/vector/macros.h>

#include <string.h>

#include <ghoti.io/shape-geometry/arc.h>
#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-geometry/shapes.h>
#include <ghoti.io/shape-scene/primitive.h>
#include <ghoti.io/shape-scene/resource.h>

#include "../style/svg_used.h"
#include "lower_internal.h"

static GVEC_Result translate(GSHGEOM_Result r, gvec_lw_geometry * kind) {
  if (r == GSHGEOM_OK) {
    return GVEC_OK;
  }
  if (r == GSHGEOM_ERR_OOM) {
    return GVEC_ERR_OOM;
  }
  /* A coordinate past the waist's range or a count past its limit: the element is refused. */
  *kind = GVEC_LW_GEOMETRY_LIMIT;
  return GVEC_OK;
}

/* Whether a number is finite: a relative path whose sums pass the largest double has no point to put in a path. */
static bool finite(double v) {
  return v - v == 0;
}

static GSHGEOM_Point point(double x, double y) {
  GSHGEOM_Point p;
  p.x = x;
  p.y = y;
  p.z = 0;
  return p;
}

/* Intern a finished path and hold the resource. */
static GVEC_Result finish(gvec_lw_ctx * ctx, GSHGEOM_Path * path, gvec_lw_geometry * kind, const GSHSCENE_Resource ** out) {
  const GSHSCENE_Resource * resource = NULL;
  GSHSCENE_Result r = gshscene_store_intern_path(ctx->store, path, &resource);
  gshgeom_path_destroy(path);
  if (r == GSHSCENE_ERR_OOM) {
    return GVEC_ERR_OOM;
  }
  if (r != GSHSCENE_OK) {
    *kind = GVEC_LW_GEOMETRY_LIMIT;
    return GVEC_OK;
  }
  GVEC_Result held = gvec_lw_hold(ctx, resource);
  if (held != GVEC_OK) {
    return held;
  }
  *out = resource;
  *kind = GVEC_LW_GEOMETRY_PATH;
  return GVEC_OK;
}

static GVEC_Result path_segments(gvec_lw_ctx * ctx, const GVEC_Svg_Path_Segment * segments, size_t count, bool for_stroke,
    gvec_lw_geometry * kind, const GSHSCENE_Resource ** out) {
  /* What is drawn: a segment with length. One move, or a move and a close, fills nothing (SVG 2, 9.3.4). */
  bool drawn = false;
  for (size_t i = 0; i < count; i++) {
    const GVEC_Svg_Path_Segment * s = &segments[i];
    if (s->kind == GVEC_SVG_SEGMENT_ARC && (!finite(s->rx) || !finite(s->ry) || !finite(s->rotation))) {
      *kind = GVEC_LW_GEOMETRY_LIMIT;
      return GVEC_OK;
    }
    if (!finite(s->x0) || !finite(s->y0) || !finite(s->x1) || !finite(s->y1) || !finite(s->x2) || !finite(s->y2) || !finite(s->x) ||
        !finite(s->y)) {
      *kind = GVEC_LW_GEOMETRY_LIMIT;
      return GVEC_OK;
    }
    if (for_stroke && s->kind != GVEC_SVG_SEGMENT_MOVE) {
      /* A stroke draws a subpath of no length (its cap does), so any segment after a move is drawn. */
      drawn = true;
    }
    switch (s->kind) {
    case GVEC_SVG_SEGMENT_LINE:
    case GVEC_SVG_SEGMENT_ARC: /* An arc to its own start adds nothing (SVG 2, 9.5.1). */
      drawn = drawn || s->x != s->x0 || s->y != s->y0;
      break;
    case GVEC_SVG_SEGMENT_QUAD:
      drawn = drawn || s->x != s->x0 || s->y != s->y0 || s->x1 != s->x0 || s->y1 != s->y0;
      break;
    case GVEC_SVG_SEGMENT_CUBIC:
      drawn = drawn || s->x != s->x0 || s->y != s->y0 || s->x1 != s->x0 || s->y1 != s->y0 || s->x2 != s->x0 || s->y2 != s->y0;
      break;
    default:
      break;
    }
  }
  if (!drawn) {
    *kind = GVEC_LW_GEOMETRY_EMPTY;
    return GVEC_OK;
  }
  GSHGEOM_Path * path = NULL;
  GVEC_Result r = translate(gshgeom_path_create(NULL, NULL, 2, &path), kind);
  if (r != GVEC_OK || *kind == GVEC_LW_GEOMETRY_LIMIT) {
    return r;
  }
  for (size_t i = 0; i < count; i++) {
    const GVEC_Svg_Path_Segment * s = &segments[i];
    GSHGEOM_Result g = GSHGEOM_OK;
    switch (s->kind) {
    case GVEC_SVG_SEGMENT_MOVE:
      g = gshgeom_path_move_to(path, point(s->x, s->y));
      break;
    case GVEC_SVG_SEGMENT_LINE:
      g = gshgeom_path_line_to(path, point(s->x, s->y));
      break;
    case GVEC_SVG_SEGMENT_QUAD:
      g = gshgeom_path_quadratic_to(path, point(s->x1, s->y1), point(s->x, s->y));
      break;
    case GVEC_SVG_SEGMENT_CUBIC:
      g = gshgeom_path_cubic_to(path, point(s->x1, s->y1), point(s->x2, s->y2), point(s->x, s->y));
      break;
    case GVEC_SVG_SEGMENT_ARC:
      g = gshgeom_path_arc_endpoint_to(path, point(s->x, s->y), s->rx, s->ry, s->rotation, GSHGEOM_ANGLE_DEGREES, s->large_arc,
          s->sweep, NULL);
      if (g == GSHGEOM_ERR_INVALID) {
        /* The flags are 0 or 1 by the grammar, so a refused arc has a radius or an end the waist's range cannot hold. */
        g = GSHGEOM_ERR_LIMIT;
      }
      break;
    case GVEC_SVG_SEGMENT_CLOSE:
      /* A close right after a close closes nothing, and is a vertex all the same, as in both pinned browsers: a marker stands on it, and a move
       * to where it is is that vertex. A fill has no use for one. */
      if (i == 0 || segments[i - 1].kind != GVEC_SVG_SEGMENT_CLOSE) {
        g = gshgeom_path_close(path);
      }
      else if (for_stroke) {
        g = gshgeom_path_move_to(path, point(s->x, s->y));
      }
      break;
    default:
      g = GSHGEOM_ERR_INVALID;
      break;
    }
    if (g != GSHGEOM_OK) {
      gshgeom_path_destroy(path);
      if (g == GSHGEOM_ERR_INVALID) {
        return GVEC_ERR_INTERNAL;
      }
      return translate(g, kind);
    }
  }
  return finish(ctx, path, kind, out);
}

static GVEC_Result polygon_points(gvec_lw_ctx * ctx, const double * numbers, size_t count, bool closed, bool for_stroke,
    gvec_lw_geometry * kind, const GSHSCENE_Resource ** out) {
  size_t points = count / 2; /* An odd trailing number is an error that ends the list (SVG 2, 9.8.1): the points before it are kept. */
  if (points < 2) {
    *kind = GVEC_LW_GEOMETRY_EMPTY;
    return GVEC_OK;
  }
  for (size_t i = 0; i < 2 * points; i++) {
    if (!finite(numbers[i])) {
      *kind = GVEC_LW_GEOMETRY_LIMIT;
      return GVEC_OK;
    }
  }
  bool distinct = for_stroke; /* A stroke draws the caps of points that coincide. */
  for (size_t i = 1; i < points && !distinct; i++) {
    distinct = numbers[2 * i] != numbers[0] || numbers[2 * i + 1] != numbers[1];
  }
  if (!distinct) {
    *kind = GVEC_LW_GEOMETRY_EMPTY;
    return GVEC_OK;
  }
  GSHGEOM_Path * path = NULL;
  GVEC_Result r = translate(gshgeom_path_create(NULL, NULL, 2, &path), kind);
  if (r != GVEC_OK || *kind == GVEC_LW_GEOMETRY_LIMIT) {
    return r;
  }
  GSHGEOM_Result g = gshgeom_path_move_to(path, point(numbers[0], numbers[1]));
  for (size_t i = 1; i < points && g == GSHGEOM_OK; i++) {
    g = gshgeom_path_line_to(path, point(numbers[2 * i], numbers[2 * i + 1]));
  }
  if (g == GSHGEOM_OK && closed) {
    g = gshgeom_path_close(path);
  }
  if (g != GSHGEOM_OK) {
    gshgeom_path_destroy(path);
    return g == GSHGEOM_ERR_INVALID ? GVEC_ERR_INTERNAL : translate(g, kind);
  }
  return finish(ctx, path, kind, out);
}

GVEC_Result gvec_lw_segments_path(gvec_lw_ctx * ctx, const GVEC_Svg_Path_Segment * segments, size_t count, gvec_lw_geometry * out_kind,
    const GSHSCENE_Resource ** out_resource) {
  *out_kind = GVEC_LW_GEOMETRY_EMPTY;
  *out_resource = NULL;
  return path_segments(ctx, segments, count, false, out_kind, out_resource);
}

GVEC_Result gvec_lw_points_path(gvec_lw_ctx * ctx, const double * numbers, size_t count, gvec_lw_geometry * out_kind,
    const GSHSCENE_Resource ** out_resource) {
  *out_kind = GVEC_LW_GEOMETRY_EMPTY;
  *out_resource = NULL;
  return polygon_points(ctx, numbers, count, true, false, out_kind, out_resource);
}

GVEC_Result gvec_lw_contours_path(gvec_lw_ctx * ctx, const double * numbers, const size_t * counts, size_t contour_count, gvec_lw_geometry * out_kind,
    const GSHSCENE_Resource ** out_resource) {
  *out_kind = GVEC_LW_GEOMETRY_EMPTY;
  *out_resource = NULL;
  size_t total = 0;
  for (size_t c = 0; c < contour_count; c++) {
    total += counts[c];
  }
  for (size_t i = 0; i < 2 * total; i++) {
    if (!finite(numbers[i])) {
      *out_kind = GVEC_LW_GEOMETRY_LIMIT;
      return GVEC_OK;
    }
  }
  GSHGEOM_Path * path = NULL;
  GVEC_Result r = translate(gshgeom_path_create(NULL, NULL, 2, &path), out_kind);
  if (r != GVEC_OK || *out_kind == GVEC_LW_GEOMETRY_LIMIT) {
    return r;
  }
  GSHGEOM_Result g = GSHGEOM_OK;
  const double * at = numbers;
  for (size_t c = 0; c < contour_count && g == GSHGEOM_OK; c++) {
    if (counts[c] < 3) {
      at += 2 * counts[c];
      continue;
    }
    g = gshgeom_path_move_to(path, point(at[0], at[1]));
    for (size_t i = 1; i < counts[c] && g == GSHGEOM_OK; i++) {
      g = gshgeom_path_line_to(path, point(at[2 * i], at[2 * i + 1]));
    }
    if (g == GSHGEOM_OK) {
      g = gshgeom_path_close(path);
    }
    at += 2 * counts[c];
  }
  if (g != GSHGEOM_OK) {
    gshgeom_path_destroy(path);
    return g == GSHGEOM_ERR_INVALID ? GVEC_ERR_INTERNAL : translate(g, out_kind);
  }
  return finish(ctx, path, out_kind, out_resource);
}

GVEC_Result gvec_lw_line_path(gvec_lw_ctx * ctx, double x1, double y1, double x2, double y2, gvec_lw_geometry * out_kind,
    const GSHSCENE_Resource ** out_resource) {
  *out_kind = GVEC_LW_GEOMETRY_EMPTY;
  *out_resource = NULL;
  if (!finite(x1) || !finite(y1) || !finite(x2) || !finite(y2)) {
    *out_kind = GVEC_LW_GEOMETRY_LIMIT;
    return GVEC_OK;
  }
  GSHGEOM_Path * path = NULL;
  GVEC_Result r = translate(gshgeom_path_create(NULL, NULL, 2, &path), out_kind);
  if (r != GVEC_OK || *out_kind == GVEC_LW_GEOMETRY_LIMIT) {
    return r;
  }
  GSHGEOM_Result g = gshgeom_path_move_to(path, point(x1, y1));
  if (g == GSHGEOM_OK) {
    g = gshgeom_path_line_to(path, point(x2, y2));
  }
  if (g != GSHGEOM_OK) {
    gshgeom_path_destroy(path);
    return g == GSHGEOM_ERR_INVALID ? GVEC_ERR_INTERNAL : translate(g, out_kind);
  }
  return finish(ctx, path, out_kind, out_resource);
}

/* The path data the `d` property gives an instance when it is not the attribute's own: the computed string, parsed. False when the attribute is what
 * is drawn (the property says the same, or is `none` only because nothing declares it). A `none` a style sheet or a `style` attribute declares is
 * no path data (SVG 2, 9.3): the element draws nothing, whatever its attribute says. */
static GVEC_Result path_from_property(gvec_lw_ctx * ctx, const GVEC_Svg_Element * element, const GVEC_Svg_Instance * inst, gvec_svg_path * out, bool * from_property) {
  *from_property = false;
  GVEC_Svg_Style_Value v;
  bool usable = false;
  GVEC_Result r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_D, GVEC_LOWER_STYLE, &v, &usable);
  if (r != GVEC_OK || !usable || !v.keyword) {
    return r;
  }
  const char * text = v.keyword;
  size_t n = strlen(text);
  if (n > 6 && memcmp(text, "path(", 5) == 0 && text[n - 1] == ')') {
    text += 5; /* `path("...")`: the form the browsers take; SVG 2 wrote a bare string */
    n -= 6;
  }
  if (n < 2 || (text[0] != '"' && text[0] != '\'') || text[n - 1] != text[0]) {
    /* `none`: declared, it beats the attribute as a path would; otherwise it is the initial value and the attribute stands. */
    GVEC_Svg_Style_Specified spec;
    r = gvec_svg_get_specified(ctx->style, inst, GVEC_SVG_PROP_D, &spec);
    if (r != GVEC_OK) {
      return r == GVEC_ERR_OOM ? r : GVEC_OK;
    }
    if (spec.source == GVEC_SVG_STYLE_FROM_STYLE_SHEET || spec.source == GVEC_SVG_STYLE_FROM_STYLE_ATTRIBUTE) {
      memset(out, 0, sizeof *out);
      *from_property = true;
    }
    return GVEC_OK;
  }
  if (!gvec_svg_css_string(&ctx->arena, text + 1, n - 2, &text, &n)) {
    return GVEC_ERR_OOM;
  }
  const GVEC_Svg_Attribute * d = gvec_svg_element_find_attribute(element, "d");
  size_t attribute_length = 0;
  const char * attribute = d ? gvec_svg_attribute_raw(d, &attribute_length) : NULL;
  if (attribute && attribute_length == n && memcmp(attribute, text, n) == 0) {
    return GVEC_OK; /* The attribute's own data: parsed already, once. */
  }
  gvec_svg_parse_context pc;
  memset(&pc, 0, sizeof pc);
  pc.arena = &ctx->arena;
  pc.allocator = ctx->allocator;
  pc.max_list_items = ctx->document->limits.max_list_items;
  pc.max_path_segments = ctx->document->limits.max_path_segments;
  gvec_svg_parse_error err;
  gvec_svg_parse_status st = gvec_svg_parse_path(text, n, &pc, out, &err);
  if (st == GVEC_SVG_PARSE_OOM) {
    return GVEC_ERR_OOM;
  }
  *from_property = st != GVEC_SVG_PARSE_INVALID;
  if (!*from_property) {
    memset(out, 0, sizeof *out); /* Data that cannot be read draws nothing, as it does in the attribute. */
    *from_property = true;
  }
  return GVEC_OK;
}

GVEC_Result gvec_lw_path_of(gvec_lw_ctx * ctx, const GVEC_Svg_Element * element, const GVEC_Svg_Instance * inst, bool for_stroke,
    gvec_lw_geometry * out_kind, const GSHSCENE_Resource ** out_resource) {
  *out_kind = GVEC_LW_GEOMETRY_EMPTY;
  *out_resource = NULL;
  switch (gvec_svg_element_kind(element)) {
  case GVEC_SVG_KIND_PATH: {
    if (inst) {
      gvec_svg_path given;
      bool from_property = false;
      GVEC_Result pr = path_from_property(ctx, element, inst, &given, &from_property);
      if (pr != GVEC_OK) {
        return pr;
      }
      if (from_property) {
        return given.segment_count ? path_segments(ctx, given.segments, given.segment_count, for_stroke, out_kind, out_resource) : GVEC_OK;
      }
    }
    const GVEC_Svg_Attribute * d = gvec_svg_element_find_attribute(element, "d");
    const GVEC_Svg_Path_Command * commands;
    const GVEC_Svg_Path_Segment * segments;
    size_t command_count, segment_count;
    if (!d || !gvec_svg_attribute_path(d, &commands, &command_count, &segments, &segment_count)) {
      return GVEC_OK;
    }
    return path_segments(ctx, segments, segment_count, for_stroke, out_kind, out_resource);
  }
  case GVEC_SVG_KIND_POLYGON:
  case GVEC_SVG_KIND_POLYLINE: {
    const GVEC_Svg_Attribute * points = gvec_svg_element_find_attribute(element, "points");
    const double * numbers;
    size_t count;
    if (!points || !gvec_svg_attribute_numbers(points, &numbers, &count)) {
      return GVEC_OK;
    }
    /* A polyline fills as its closed polygon (it is implicitly closed); it is stroked open. */
    bool closed = gvec_svg_element_kind(element) == GVEC_SVG_KIND_POLYGON || !for_stroke;
    return polygon_points(ctx, numbers, count, closed, for_stroke, out_kind, out_resource);
  }
  default:
    return GVEC_OK;
  }
}

GVEC_Result gvec_lw_rect_path(gvec_lw_ctx * ctx, double x, double y, double width, double height, gvec_lw_geometry * out_kind,
    const GSHSCENE_Resource ** out_resource) {
  *out_kind = GVEC_LW_GEOMETRY_EMPTY;
  *out_resource = NULL;
  /* The corners are x + width and y + height: one rounding each, which is the nearest the waist can hold to the box. */
  double x1 = x + width, y1 = y + height;
  if (!finite(x) || !finite(y) || !finite(x1) || !finite(y1)) {
    *out_kind = GVEC_LW_GEOMETRY_LIMIT;
    return GVEC_OK;
  }
  GSHGEOM_Path * path = NULL;
  GVEC_Result r = translate(gshgeom_path_create(NULL, NULL, 2, &path), out_kind);
  if (r != GVEC_OK || *out_kind == GVEC_LW_GEOMETRY_LIMIT) {
    return r;
  }
  GSHGEOM_Result g = gshgeom_path_move_to(path, point(x, y));
  if (g == GSHGEOM_OK) {
    g = gshgeom_path_line_to(path, point(x1, y));
  }
  if (g == GSHGEOM_OK) {
    g = gshgeom_path_line_to(path, point(x1, y1));
  }
  if (g == GSHGEOM_OK) {
    g = gshgeom_path_line_to(path, point(x, y1));
  }
  if (g == GSHGEOM_OK) {
    g = gshgeom_path_close(path);
  }
  if (g != GSHGEOM_OK) {
    gshgeom_path_destroy(path);
    return g == GSHGEOM_ERR_INVALID ? GVEC_ERR_INTERNAL : translate(g, out_kind);
  }
  return finish(ctx, path, out_kind, out_resource);
}
