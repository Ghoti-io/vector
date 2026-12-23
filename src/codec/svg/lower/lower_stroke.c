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
 * @file lower_stroke.c
 *
 * Paints and strokes: the paint of a fill or a stroke with its opacity, the stroke style the `stroke-*` properties make, and
 * `paint-order`. A stroke is an item of the shape waist; nothing is outlined, dashed or joined here, so the geometry stays the
 * shape family's.
 */

#include <ghoti.io/vector/macros.h>

#include <string.h>

#include <ghoti.io/shape-geometry/along.h>
#include <ghoti.io/math/basic.h>
#include <ghoti.io/shape-scene/glyph.h>
#include <ghoti.io/shape-scene/resource.h>
#include <ghoti.io/shape-scene/stroke.h>

#include "../style/svg_used.h"
#include "lower_internal.h"

GVEC_Result gvec_lw_author_length(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, double * length, bool * given) {
  bool none = true;
  *length = 0;
  GVEC_Result r = gvec_svg_used_length(ctx->style, inst, GVEC_SVG_PROP_PATH_LENGTH, length, &none);
  *given = r == GVEC_OK && !none && *length >= 0;
  return r == GVEC_ERR_UNSUPPORTED ? GVEC_OK : r;
}

GVEC_Result gvec_lw_paint_fallback(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GVEC_Svg_Paint * paint, double opacity,
    const char * message, GSHSCENE_Paint * out, gvec_lw_paint_decision * decision) {
  const GVEC_Svg_Element * e = paint->server;
  if (paint->has_fallback) {
    GVEC_Svg_Paint fallback;
    memset(&fallback, 0, sizeof fallback);
    fallback.kind = paint->fallback_kind;
    fallback.color = paint->fallback_color;
    return gvec_lw_paint_of(ctx, inst, &fallback, opacity, out, decision);
  }
  *decision = GVEC_LW_PAINT_NONE;
  return gvec_diag_add(
      ctx->diagnostics, GVEC_DIAG_NOTICE, GVEC_DIAG_RENDERING_DISABLED, 0, e->node.line, e->node.column, e->node.offset, e->name, message);
}

GVEC_Result gvec_lw_paint_of(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GVEC_Svg_Paint * paint, double opacity,
    GSHSCENE_Paint * out, gvec_lw_paint_decision * decision) {
  const GVEC_Svg_Element * element = gvec_svg_instance_element(inst);
  *decision = GVEC_LW_PAINT_REFUSED;
  switch (paint->kind) {
  case GVEC_SVG_PAINT_NONE:
    *decision = GVEC_LW_PAINT_NONE;
    return GVEC_OK;
  case GVEC_SVG_PAINT_COLOR: {
    memset(out, 0, sizeof *out);
    double alpha = paint->color.color.rgba[3] * opacity;
    if (paint->color.kind == GVEC_SVG_COLOR_FOREGROUND) {
      out->kind = GSHSCENE_PAINT_FOREGROUND;
      out->rgba[3] = alpha;
    }
    else {
      out->kind = GSHSCENE_PAINT_SOLID;
      out->rgba[0] = paint->color.color.rgba[0];
      out->rgba[1] = paint->color.color.rgba[1];
      out->rgba[2] = paint->color.color.rgba[2];
      out->rgba[3] = alpha;
      out->space = paint->color.color.space;
    }
    *decision = alpha > 0 ? GVEC_LW_PAINT_DRAW : GVEC_LW_PAINT_NONE;
    return GVEC_OK;
  }
  case GVEC_SVG_PAINT_SERVER: {
    if (gvec_svg_element_kind(paint->server) == GVEC_SVG_KIND_PATTERN) {
      return gvec_lw_pattern_paint(ctx, inst, paint, opacity, out, decision);
    }
    return gvec_lw_gradient_paint(ctx, inst, paint, opacity, out, decision);
  }
  case GVEC_SVG_PAINT_CONTEXT_FILL:
  case GVEC_SVG_PAINT_CONTEXT_STROKE:
    if (!ctx->context.set) {
      /* Outside a marker, a `use` or a pattern's tile there is no context element: the paint is none (SVG 2, 13.5). */
      *decision = GVEC_LW_PAINT_NONE;
      return gvec_diag_add(ctx->diagnostics, GVEC_DIAG_NOTICE, GVEC_DIAG_STYLE_INVALID, 0, element->node.line, element->node.column,
          element->node.offset, element->name, "context-fill or context-stroke with no context element is none");
    }
    /* The paint of the element the marker (or `use`) is drawn for. It was resolved when that was entered, but an element that
     * is not itself inside a context has a context paint of its own that names nothing, and following it would not end. The
     * opacity is the content's own. */
    const gvec_lw_context_piece * piece = paint->kind == GVEC_SVG_PAINT_CONTEXT_FILL ? &ctx->context.fill : &ctx->context.stroke;
    const GVEC_Svg_Paint * named = &piece->paint;
    if (named->kind == GVEC_SVG_PAINT_CONTEXT_FILL || named->kind == GVEC_SVG_PAINT_CONTEXT_STROKE) {
      return gvec_lw_refuse(ctx, element, GVEC_LOWER_CONTEXT_PAINT, "the context element's own paint is a context paint that names nothing");
    }
    if (named->kind == GVEC_SVG_PAINT_SERVER) {
      /* A gradient is placed in the box of the context element, which is not the element that is being drawn, and in its user space:
       * the element's own map within the picture is undone, and the picture's map to the context element's space is. */
      GSHGEOM_Map own_back, into;
      if (!piece->inst) {
        return gvec_lw_refuse(ctx, element, GVEC_LOWER_CONTEXT_PAINT, "a context paint that names a gradient or a pattern is not lowered here yet");
      }
      if (!gvec_lw_invert(&ctx->item_local, &own_back) || !gvec_lw_compose(&own_back, &piece->back, &into)) {
        return gvec_lw_refuse(ctx, element, GVEC_LOWER_LIMIT, "the gradient's map is past the range the waist can carry");
      }
      if (gvec_svg_element_kind(named->server) == GVEC_SVG_KIND_PATTERN) {
        return gvec_lw_pattern_paint_in(ctx, piece->inst, named, opacity, &into, piece->box_set ? &piece->box : NULL, out, decision);
      }
      return gvec_lw_gradient_paint_in(ctx, piece->inst, named, opacity, &into, piece->box_set ? &piece->box : NULL, out, decision);
    }
    if (named->kind == GVEC_SVG_PAINT_COLOR && named->color.is_current) {
      /* The paint is taken as the keyword it is, so the color is that of the element that is painted (web-platform-tests, paint-context-003). */
      GVEC_Svg_Style_Value own;
      bool usable;
      GVEC_Result r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_COLOR, GVEC_LOWER_UNSUPPORTED_COLOR_SPACE, &own, &usable);
      if (r != GVEC_OK || !usable) {
        return r;
      }
      GVEC_Svg_Paint mine = *named;
      mine.color = own.color;
      return gvec_lw_paint_of(ctx, inst, &mine, opacity, out, decision);
    }
    return gvec_lw_paint_of(ctx, inst, named, opacity, out, decision);
  default:
    return gvec_lw_refuse(ctx, element, GVEC_LOWER_CONTEXT_PAINT, "this paint is not lowered");
  }
}

/* A keyword property's value, as one of `count` words; false when it is none of them. */
static bool keyword_index(const GVEC_Svg_Style_Value * v, const char * const * words, size_t count, size_t * out) {
  for (size_t i = 0; i < count; i++) {
    if (gvec_lw_keyword_is(v, words[i])) {
      *out = i;
      return true;
    }
  }
  return false;
}

/* Whether a `vector-effect` value is the one that matters here: `none`, `non-scaling-stroke`, or something else (refused). */
typedef enum effect { EFFECT_NONE = 0, EFFECT_NON_SCALING_STROKE, EFFECT_OTHER } effect;

static effect effect_of(const GVEC_Svg_Style_Value * v) {
  if (gvec_lw_keyword_is(v, "none")) {
    return EFFECT_NONE;
  }
  if (gvec_lw_keyword_is(v, "non-scaling-stroke")) {
    return EFFECT_NON_SCALING_STROKE;
  }
  return EFFECT_OTHER;
}

GVEC_Result gvec_lw_stroke_plain(gvec_lw_ctx * ctx, const GVEC_Svg_Element * element, double width, const GSHSCENE_Resource ** out) {
  GSHSCENE_Stroke_Style style;
  gshscene_stroke_style_init(&style);
  style.width = width;
  style.degenerate = GSHSCENE_STROKE_DEGENERATE_DRAW;
  GSHSCENE_Result g = gshscene_store_intern_stroke_style(ctx->store, &style, out);
  if (g == GSHSCENE_ERR_OOM) {
    return GVEC_ERR_OOM;
  }
  if (g != GSHSCENE_OK) {
    return gvec_lw_refuse(ctx, element, GVEC_LOWER_LIMIT, "a stroke width is past the range the waist can carry");
  }
  return gvec_lw_hold(ctx, *out);
}

/* The factor of a map that keeps every shape (a scale that is the same both ways, turned, moved or mirrored); 0 for any other map. */
static double similar(const GSHGEOM_Map * map) {
  const double a = map->m[0][0], b = map->m[0][1], c = map->m[1][0], d = map->m[1][1];
  const double s = gmath_sqrt(a * a + c * c);
  const double off = 1e-12 * s;
  const bool same = (gmath_fabs(a - d) <= off && gmath_fabs(b + c) <= off) || (gmath_fabs(a + d) <= off && gmath_fabs(b - c) <= off);
  return same && s > 0 && s - s == 0 ? s : 0;
}

/* The length of the path `resource` is, in the space `map` leads to (NULL: its own); -1 when it cannot be measured. */
static double path_length(const GSHSCENE_Resource * resource, const GSHGEOM_Map * map) {
  const GSHGEOM_Path * path = resource ? gshscene_resource_path(resource) : NULL;
  GSHGEOM_Path * moved = NULL;
  if (path && map && gvec_lw_map_path(path, map, &moved) != GSHGEOM_OK) {
    return -1;
  }
  GSHGEOM_Measured * measured = NULL;
  double length = -1;
  if (path && gshgeom_measured_create(NULL, NULL, moved ? moved : path, 0, &measured) == GSHGEOM_OK) {
    length = gshgeom_measured_length(measured);
    gshgeom_measured_destroy(measured);
  }
  gshgeom_path_destroy(moved);
  return length;
}

GVEC_Result gvec_lw_stroke_path(gvec_lw_ctx * ctx, const GVEC_Svg_Element * element, const gvec_lw_stroke * stroke, const GSHSCENE_Resource * path,
    const GSHSCENE_Resource ** out) {
  *out = path;
  if (!stroke->host) {
    return GVEC_OK;
  }
  const GSHGEOM_Path * from = gshscene_resource_path(path);
  GSHGEOM_Path * outlines = NULL;
  GSHGEOM_Path * moved = NULL;
  GSHSCENE_Result s = GSHSCENE_OK;
  if (!from) {
    s = gshscene_glyph_run_centerline(path, NULL, NULL, &outlines, NULL);
    from = outlines;
  }
  GSHGEOM_Result g = s == GSHSCENE_OK ? gvec_lw_map_path(from, &stroke->to_host, &moved) : GSHGEOM_OK;
  gshgeom_path_destroy(outlines);
  if (s == GSHSCENE_OK && g == GSHGEOM_OK) {
    s = gshscene_store_intern_path(ctx->store, moved, out);
  }
  gshgeom_path_destroy(moved);
  if (s == GSHSCENE_ERR_OOM || g == GSHGEOM_ERR_OOM) {
    return GVEC_ERR_OOM;
  }
  if (s != GSHSCENE_OK || g != GSHGEOM_OK) {
    *out = NULL;
    return gvec_lw_refuse(ctx, element, GVEC_LOWER_LIMIT, "a stroke that does not scale is of a path past the range the waist can carry");
  }
  return gvec_lw_hold(ctx, *out);
}

GVEC_Result gvec_lw_stroke_of(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * map, gvec_lw_stroke * out) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  GVEC_Svg_Style_Value v, w;
  bool usable;
  GVEC_Result r;
  memset(out, 0, sizeof *out);
  out->decision = GVEC_LW_PAINT_REFUSED;
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_STROKE, GVEC_LOWER_UNSUPPORTED_COLOR_SPACE, &v, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  if (v.paint.kind == GVEC_SVG_PAINT_NONE) {
    out->decision = GVEC_LW_PAINT_NONE;
    return GVEC_OK;
  }
  GVEC_Svg_Paint paint = v.paint;
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_STROKE_OPACITY, GVEC_LOWER_STYLE, &w, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  double opacity = w.kind == GVEC_SVG_STYLE_NUMBER ? w.number : 1;
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_STROKE_WIDTH, GVEC_LOWER_STYLE, &w, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  double width = w.kind == GVEC_SVG_STYLE_LENGTH ? w.number : 1;
  /* A stroke that cannot be seen draws nothing, exactly, whatever else it says. */
  if (!(width > 0) || !(opacity > 0)) {
    out->decision = GVEC_LW_PAINT_NONE;
    return GVEC_OK;
  }
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_VECTOR_EFFECT, GVEC_LOWER_STYLE, &w, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  const effect fx = effect_of(&w);
  if (fx == EFFECT_OTHER) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_VECTOR_EFFECT, "this vector-effect is not part of the static rendering model");
  }
  out->map = *map;
  double unscale = 1; /* a length of the host space in the space of the item */
  if (fx == EFFECT_NON_SCALING_STROKE) {
    /* The stroke is made in the host coordinate space, the space of the outermost `svg`'s own box (SVG 2, 8.12), so a transform or a zoom of the
     * document's embedding scales it as it scales the rest. Where the way there keeps shapes, a width that undoes the scale is that stroke;
     * where it does not, the path itself is taken there. */
    GSHGEOM_Map full;
    if (!gvec_lw_compose(&ctx->to_host, map, &full)) {
      return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "a stroke that does not scale is placed past the range the waist can carry");
    }
    const double scale = similar(&full);
    if (scale > 0) {
      unscale = 1 / scale;
    }
    else {
      if (!gvec_lw_invert(&ctx->to_host, &out->map)) {
        out->decision = GVEC_LW_PAINT_NONE; /* what the picture is drawn under has no area */
        return GVEC_OK;
      }
      out->host = true;
      out->to_host = full;
    }
  }
  width *= unscale;
  const bool pre_set = ctx->paint_pre_set;
  const GSHGEOM_Map pre = ctx->paint_pre;
  if (out->host) {
    if (!pre_set) {
      ctx->paint_pre = out->to_host;
    }
    else if (!gvec_lw_compose(&out->to_host, &pre, &ctx->paint_pre)) {
      return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the paint of a stroke that does not scale is past the range the waist can carry");
    }
    ctx->paint_pre_set = true;
  }
  r = gvec_lw_paint_of(ctx, inst, &paint, opacity, &out->paint, &out->decision);
  ctx->paint_pre_set = pre_set;
  ctx->paint_pre = pre;
  if (r != GVEC_OK || out->decision != GVEC_LW_PAINT_DRAW) {
    return r;
  }
  out->decision = GVEC_LW_PAINT_REFUSED;

  GSHSCENE_Stroke_Style style;
  gshscene_stroke_style_init(&style);
  style.width = width;
  static const char * const caps[] = {"butt", "round", "square"};
  static const char * const joins[] = {"miter", "round", "bevel", "miter-clip", "arcs"};
  size_t index;
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_STROKE_LINECAP, GVEC_LOWER_STYLE, &w, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  if (!keyword_index(&w, caps, 3, &index)) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_STYLE, "stroke-linecap has a value that cannot be drawn");
  }
  style.cap = (uint32_t) index;
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_STROKE_LINEJOIN, GVEC_LOWER_STYLE, &w, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  if (!keyword_index(&w, joins, 5, &index)) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_STYLE, "stroke-linejoin has a value that cannot be drawn");
  }
  style.join = (uint32_t) index;
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_STROKE_MITERLIMIT, GVEC_LOWER_STYLE, &w, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  if (w.kind == GVEC_SVG_STYLE_NUMBER) {
    /* A value below 1 is an error in SVG 2 (13.5.6) and the engine drops it, so none arrives here; a limit past the waist's
     * bound is clamped to it, as the edge a join of that sharpness cannot be told from a bevel. */
    style.miter_limit = w.number > GSHSCENE_STROKE_MITER_LIMIT_MAX ? GSHSCENE_STROKE_MITER_LIMIT_MAX : w.number;
  }
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_STROKE_DASHARRAY, GVEC_LOWER_STYLE, &w, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  if (w.kind == GVEC_SVG_STYLE_NUMBER_LIST && w.number_count > 0) {
    style.dashes = w.numbers;
    style.dash_count = w.number_count;
    GVEC_Svg_Style_Value o;
    r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_STROKE_DASHOFFSET, GVEC_LOWER_STYLE, &o, &usable);
    if (r != GVEC_OK || !usable) {
      return r;
    }
    style.dash_offset = o.kind == GVEC_SVG_STYLE_LENGTH ? o.number : 0;
    /* `path-length`, or its attribute `pathLength` (SVG 2, 9.6), says the path is that long: the dashes and their offset are lengths along it, so each is scaled by the path's own
     * length over that one (a stroke of `pathLength="1"` with a dash of 0.5 is half dashes). One of zero scales by infinity: what is not
     * zero is then longer than the path. */
    double wanted;
    bool declared;
    r = gvec_lw_author_length(ctx, inst, &wanted, &declared);
    if (r != GVEC_OK) {
      return r;
    }
    double scale = unscale;
    bool endless = false;
    double length = -1;
    if (declared) {
      gvec_lw_geometry geometry;
      const GSHSCENE_Resource * centerline = NULL;
      r = gvec_lw_centerline_of(ctx, inst, &geometry, &centerline, &usable);
      if (r != GVEC_OK) {
        return r;
      }
      length = usable ? path_length(centerline, out->host ? &out->to_host : NULL) : -1;
      if (length >= 0) {
        endless = wanted == 0;
        scale = endless ? 0 : length / wanted;
      }
    }
    if (endless) {
      bool any = false;
      for (size_t i = 0; i < style.dash_count; i++) {
        any = any || style.dashes[i] > 0;
      }
      if (any && !(style.dashes[0] > 0) && style.dash_offset != 0) {
        out->decision = GVEC_LW_PAINT_NONE; /* somewhere in the gap that never ends */
        return GVEC_OK;
      }
      if (any && !(style.dashes[0] > 0)) {
        /* A dash of no length, which its cap may draw, and then the gap. */
        double * once = gvec_arena_array(&ctx->arena, 2, sizeof *once, sizeof(double));
        if (!once) {
          return GVEC_ERR_OOM;
        }
        once[0] = 0;
        once[1] = 2 * length + 1;
        style.dashes = once;
        style.dash_count = 2;
      }
      else {
        style.dashes = NULL;
        style.dash_count = 0;
        style.dash_offset = 0;
      }
    }
    else if (scale != 1) {
      double * scaled = gvec_arena_array(&ctx->arena, style.dash_count, sizeof *scaled, sizeof(double));
      if (!scaled) {
        return GVEC_ERR_OOM;
      }
      for (size_t i = 0; i < style.dash_count; i++) {
        scaled[i] = style.dashes[i] * scale;
      }
      style.dashes = scaled;
      style.dash_offset *= scale;
    }
  }
  /* SVG 2 draws a subpath of no length with a round or square cap as the cap (13.5.4); the waist's default is that. */
  style.degenerate = GSHSCENE_STROKE_DEGENERATE_DRAW;

  const GSHSCENE_Resource * resource = NULL;
  GSHSCENE_Result g = gshscene_store_intern_stroke_style(ctx->store, &style, &resource);
  if (g == GSHSCENE_ERR_OOM) {
    return GVEC_ERR_OOM;
  }
  if (g != GSHSCENE_OK) {
    /* A width, a dash or an offset outside the waist's band, or more dashes than it holds. */
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "a stroke width, dash or dash offset is past the range the waist can carry");
  }
  r = gvec_lw_hold(ctx, resource);
  if (r != GVEC_OK) {
    return r;
  }
  out->style = resource;
  out->decision = GVEC_LW_PAINT_DRAW;
  return GVEC_OK;
}

GVEC_Result gvec_lw_paint_order(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, gvec_lw_part order[3], bool * usable) {
  GVEC_Svg_Style_Value v;
  order[0] = GVEC_LW_PART_FILL;
  order[1] = GVEC_LW_PART_STROKE;
  order[2] = GVEC_LW_PART_MARKERS;
  GVEC_Result r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_PAINT_ORDER, GVEC_LOWER_STYLE, &v, usable);
  if (r != GVEC_OK || !*usable || v.kind != GVEC_SVG_STYLE_KEYWORD || !v.keyword) {
    return r;
  }
  /* `normal`, or the keywords listed in order, the ones left out following in the order fill, stroke, markers (SVG 2, 13.6). */
  static const char * const words[3] = {"fill", "stroke", "markers"};
  bool seen[3] = {false, false, false};
  size_t count = 0;
  const char * p = v.keyword;
  while (*p) {
    while (*p == ' ') {
      p++;
    }
    const char * start = p;
    while (*p && *p != ' ') {
      p++;
    }
    size_t n = (size_t) (p - start);
    for (int i = 0; i < 3; i++) {
      if (!seen[i] && n == strlen(words[i]) && strncmp(start, words[i], n) == 0) {
        seen[i] = true;
        order[count++] = (gvec_lw_part) i;
      }
    }
  }
  for (int i = 0; i < 3; i++) {
    if (!seen[i] && count < 3) {
      order[count++] = (gvec_lw_part) i;
    }
  }
  return GVEC_OK;
}
