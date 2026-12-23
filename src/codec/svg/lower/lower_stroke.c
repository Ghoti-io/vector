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
#include <ghoti.io/shape-scene/resource.h>
#include <ghoti.io/shape-scene/stroke.h>

#include "lower_internal.h"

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
    if (!ctx->context_set) {
      /* Outside a marker, a `use` or a pattern's tile there is no context element: the paint is none (SVG 2, 13.5). */
      *decision = GVEC_LW_PAINT_NONE;
      return gvec_diag_add(ctx->diagnostics, GVEC_DIAG_NOTICE, GVEC_DIAG_STYLE_INVALID, 0, element->node.line, element->node.column,
          element->node.offset, element->name, "context-fill or context-stroke with no context element is none");
    }
    /* The paint of the element the marker (or `use`) is drawn for. It was resolved when that was entered, but an element that
     * is not itself inside a context has a context paint of its own that names nothing, and following it would not end. The
     * opacity is the content's own. */
    const GVEC_Svg_Paint * named = paint->kind == GVEC_SVG_PAINT_CONTEXT_FILL ? &ctx->context_fill : &ctx->context_stroke;
    if (named->kind == GVEC_SVG_PAINT_CONTEXT_FILL || named->kind == GVEC_SVG_PAINT_CONTEXT_STROKE) {
      return gvec_lw_refuse(ctx, element, GVEC_LOWER_CONTEXT_PAINT, "the context element's own paint is a context paint that names nothing");
    }
    if (named->kind == GVEC_SVG_PAINT_SERVER) {
      /* A gradient is placed in the box of the context element, which is not the element that is being drawn, and in its user space:
       * the element's own map within the picture is undone, and the picture's map to the context element's space is. */
      GSHGEOM_Map own_back, into;
      if (!ctx->context_inst) {
        return gvec_lw_refuse(ctx, element, GVEC_LOWER_CONTEXT_PAINT, "a context paint that names a gradient or a pattern is not lowered here yet");
      }
      if (!gvec_lw_invert(&ctx->item_local, &own_back) || !gvec_lw_compose(&own_back, &ctx->context_back, &into)) {
        return gvec_lw_refuse(ctx, element, GVEC_LOWER_LIMIT, "the gradient's map is past the range the waist can carry");
      }
      if (gvec_svg_element_kind(named->server) == GVEC_SVG_KIND_PATTERN) {
        return gvec_lw_pattern_paint_in(ctx, ctx->context_inst, named, opacity, &into, ctx->context_box_set ? &ctx->context_box : NULL, out, decision);
      }
      return gvec_lw_gradient_paint_in(ctx, ctx->context_inst, named, opacity, &into, ctx->context_box_set ? &ctx->context_box : NULL, out, decision);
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

GVEC_Result gvec_lw_stroke_of(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, gvec_lw_stroke * out) {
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
  r = gvec_lw_paint_of(ctx, inst, &paint, opacity, &out->paint, &out->decision);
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
    /* `pathLength` (SVG 2, 9.9) says the path is that long: the dashes and their offset are lengths along it, so each is scaled by the path's own
     * length over that one (a stroke of `pathLength="1"` with a dash of 0.5 is half dashes). */
    const GVEC_Svg_Attribute * declared = gvec_svg_element_find_attribute(e, "pathLength");
    double wanted;
    if (declared && gvec_svg_attribute_number(declared, &wanted) && wanted > 0) {
      gvec_lw_geometry geometry;
      const GSHSCENE_Resource * centerline = NULL;
      r = gvec_lw_centerline_of(ctx, inst, &geometry, &centerline, &usable);
      if (r != GVEC_OK) {
        return r;
      }
      const GSHGEOM_Path * measured_path = centerline ? gshscene_resource_path(centerline) : NULL;
      GSHGEOM_Measured * measured = NULL;
      if (usable && measured_path && gshgeom_measured_create(NULL, NULL, measured_path, 0, &measured) == GSHGEOM_OK) {
        double scale = gshgeom_measured_length(measured) / wanted;
        gshgeom_measured_destroy(measured);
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
  }
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_VECTOR_EFFECT, GVEC_LOWER_STYLE, &w, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  effect fx = effect_of(&w);
  if (fx == EFFECT_OTHER) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_VECTOR_EFFECT, "this vector-effect is not part of the static rendering model");
  }
  if (fx == EFFECT_NON_SCALING_STROKE) {
    style.width_space = GSHSCENE_STROKE_WIDTH_DEVICE;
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
