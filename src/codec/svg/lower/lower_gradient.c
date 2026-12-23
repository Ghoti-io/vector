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
 * @file lower_gradient.c
 *
 * `linearGradient` and `radialGradient` as the shape waist's gradient resource (H1 to H8): the units, the transform, the spread,
 * the stops and what a reference chain inherits. Nothing is sampled or rasterized here; the resource says where the colors are
 * and a sink draws them.
 */

#include <ghoti.io/vector/macros.h>

#include <string.h>

#include <ghoti.io/math/basic.h>
#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-scene/paint.h>

#include "../animate/anim_internal.h"
#include "../svg_internal.h"
#include "../style/svg_used.h"
#include "lower_internal.h"

/* A reference chain is followed for this many gradients and no further: a loop repeats elements, so cutting it anywhere uses what
 * the chain has already given. */
#define CHAIN_LIMIT 32

/* What of a paint server does not depend on the element that uses it: its stops, transform, units and spread. */
typedef struct gradient_cache {
  struct gradient_cache * next;
  const GVEC_Svg_Element * server;
  bool usable;                       ///< False when a property of a stop or of the gradient was refused (already reported).
  bool bounding_box;                 ///< `gradientUnits` is `objectBoundingBox`.
  uint32_t extend;
  GSHGEOM_Map transform;             ///< `gradientTransform`.
  bool singular;                     ///< The transform has no inverse: the paint server is not rendered.
  bool linear_rgb;                   ///< `color-interpolation` is `linearRGB`.
  GSHSCENE_Gradient_Stop * stops;
  size_t stop_count;
} gradient_cache;

static bool is_gradient(const GVEC_Svg_Element * e) {
  GVEC_Svg_Kind kind = e ? gvec_svg_element_kind(e) : GVEC_SVG_KIND_COUNT;
  return (kind == GVEC_SVG_KIND_LINEAR_GRADIENT || kind == GVEC_SVG_KIND_RADIAL_GRADIENT) && gvec_svg_in_place(e);
}

/* A negative `r` or `fr` is an error (SVG 2, 13.2.3), and an attribute in error is as one that is not there. */
static bool negative_radius(const char * name, const GVEC_Svg_Attribute * attribute) {
  GVEC_Svg_Length length;
  return (strcmp(name, "r") == 0 || strcmp(name, "fr") == 0) && gvec_svg_attribute_class(attribute) == GVEC_SVG_ATTR_TYPED &&
      gvec_svg_attribute_length(attribute, &length) && length.value < 0;
}

/* The gradient of the chain that has the attribute `name`, or NULL: the first one, the start included. A name only one kind has is read
 * from gradients of that kind (SVG 2, 13.2.2: the geometry of a `linearGradient` is not that of a `radialGradient` that names it). */
static const GVEC_Svg_Element * chain_element(const GVEC_Svg_Element * start, const char * name, bool same_kind) {
  GVEC_Svg_Kind kind = gvec_svg_element_kind(start);
  const GVEC_Svg_Element * e = start;
  for (int hops = 0; e && hops < CHAIN_LIMIT && is_gradient(e); hops++, e = gvec_svg_element_href_target_uncut(e)) {
    if (same_kind && gvec_svg_element_kind(e) != kind) {
      continue;
    }
    const GVEC_Svg_Attribute * attribute = gvec_svg_element_find_attribute(e, name);
    if (attribute && gvec_svg_attribute_class(attribute) != GVEC_SVG_ATTR_RAW && !negative_radius(name, attribute)) {
      return e;
    }
  }
  return NULL;
}

/* The first attribute `name` that a gradient of the chain has, or NULL. */
static const GVEC_Svg_Attribute * chain_attribute(const GVEC_Svg_Element * start, const char * name, bool same_kind) {
  const GVEC_Svg_Element * e = chain_element(start, name, same_kind);
  return e ? gvec_svg_element_find_attribute(e, name) : NULL;
}

/* The element a length of the chain's attribute is in the style of: the one that has it (the start when none does). */
static const GVEC_Svg_Element * chain_owner(const GVEC_Svg_Element * start, const char * name, bool same_kind) {
  const GVEC_Svg_Element * e = chain_element(start, name, same_kind);
  return e ? e : start;
}

/* The instance of an element of the document: the chain from the root, so that a property inherits as it does in the tree. */
GVEC_Result gvec_lw_instance_of(gvec_lw_ctx * ctx, const GVEC_Svg_Element * e, const GVEC_Svg_Instance ** out) {
  ctx = gvec_lw_ctx_of(ctx, e); /* an element of another document is made through that document's context */
  const GVEC_Svg_Element * parent = gvec_svg_element_parent(e);
  if (!parent) {
    *out = gvec_svg_instance_root(ctx->style);
    return GVEC_OK;
  }
  const GVEC_Svg_Instance * above;
  GVEC_Result r = gvec_lw_instance_of(ctx, parent, &above);
  if (r != GVEC_OK) {
    return r;
  }
  r = gvec_svg_instance_child(ctx->style, above, e, out);
  if (r == GVEC_OK && e == ctx->viewport_element) {
    gvec_svg_instance_set_viewport(*out, ctx->viewport_width, ctx->viewport_height);
  }
  return r;
}

static double clamp01(double v) {
  return v < 0 ? 0 : v > 1 ? 1 : v;
}

/* One stop's paint: its color with `stop-opacity`, in the waist's terms. */
static GVEC_Result stop_paint(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, GSHSCENE_Paint * out, bool * usable) {
  GVEC_Svg_Style_Value color, opacity;
  GVEC_Result r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_STOP_COLOR, GVEC_LOWER_UNSUPPORTED_COLOR_SPACE, &color, usable);
  if (r != GVEC_OK || !*usable) {
    return r;
  }
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_STOP_OPACITY, GVEC_LOWER_STYLE, &opacity, usable);
  if (r != GVEC_OK || !*usable) {
    return r;
  }
  double factor = opacity.kind == GVEC_SVG_STYLE_NUMBER ? clamp01(opacity.number) : 1;
  memset(out, 0, sizeof *out);
  const GVEC_Svg_Color * c = color.kind == GVEC_SVG_STYLE_COLOR ? &color.color : color.kind == GVEC_SVG_STYLE_PAINT ? &color.paint.color : NULL;
  if (!c) {
    *usable = false;
    return gvec_lw_refuse(ctx, gvec_svg_instance_element(inst), GVEC_LOWER_STYLE, "a stop color that is not a color is not lowered");
  }
  if (c->kind == GVEC_SVG_COLOR_FOREGROUND) {
    out->kind = GSHSCENE_PAINT_FOREGROUND;
    out->rgba[3] = c->color.rgba[3] * factor;
  }
  else {
    out->kind = GSHSCENE_PAINT_SOLID;
    out->rgba[0] = c->color.rgba[0];
    out->rgba[1] = c->color.rgba[1];
    out->rgba[2] = c->color.rgba[2];
    out->rgba[3] = c->color.rgba[3] * factor;
    out->space = c->color.space;
  }
  return GVEC_OK;
}

/* The stops of the first gradient of the chain that has any (SVG 2, 13.2.3), offsets clamped to [0, 1] and never below the one before. */
static GVEC_Result chain_stops(gvec_lw_ctx * ctx, const GVEC_Svg_Element * start, gradient_cache * cache) {
  const GVEC_Svg_Element * source = NULL;
  const GVEC_Svg_Element * e = start;
  for (int hops = 0; e && hops < CHAIN_LIMIT && is_gradient(e) && !source; hops++, e = gvec_svg_element_href_target_uncut(e)) {
    for (const GVEC_Svg_Element * c = gvec_svg_element_first_child(e); c; c = gvec_svg_element_next_sibling(c)) {
      if (gvec_svg_element_kind(c) == GVEC_SVG_KIND_STOP) {
        source = e;
        break;
      }
    }
  }
  cache->stops = NULL;
  cache->stop_count = 0;
  if (!source) {
    return GVEC_OK;
  }
  size_t count = 0;
  for (const GVEC_Svg_Element * c = gvec_svg_element_first_child(source); c; c = gvec_svg_element_next_sibling(c)) {
    count += gvec_svg_element_kind(c) == GVEC_SVG_KIND_STOP;
  }
  size_t limit = ctx->document->limits.max_gradient_stops;
  if (count > limit) {
    cache->usable = false;
    return gvec_lw_refuse(ctx, start, GVEC_LOWER_LIMIT, "the gradient has more stops than the waist allows");
  }
  GSHSCENE_Gradient_Stop * stops = gvec_arena_alloc(&ctx->arena, count * sizeof *stops, sizeof(double));
  if (!stops) {
    return GVEC_ERR_OOM;
  }
  double previous = 0;
  size_t n = 0;
  for (const GVEC_Svg_Element * c = gvec_svg_element_first_child(source); c; c = gvec_svg_element_next_sibling(c)) {
    if (gvec_svg_element_kind(c) != GVEC_SVG_KIND_STOP) {
      continue;
    }
    const GVEC_Svg_Instance * inst;
    GVEC_Result r = gvec_lw_instance_of(ctx, c, &inst);
    if (r != GVEC_OK) {
      return r;
    }
    bool usable;
    r = stop_paint(ctx, inst, &stops[n].color, &usable);
    if (r != GVEC_OK || !usable) {
      cache->usable = false;
      return r;
    }
    double offset = 0;
    const GVEC_Svg_Attribute * attribute = gvec_svg_element_find_attribute(c, "offset");
    if (attribute && gvec_svg_attribute_class(attribute) == GVEC_SVG_ATTR_TYPED) {
      gvec_svg_attribute_number(attribute, &offset);
    }
    offset = clamp01(offset);
    if (offset < previous) {
      offset = previous;
    }
    previous = offset;
    stops[n].offset = offset;
    n++;
  }
  cache->stops = stops;
  cache->stop_count = n;
  return GVEC_OK;
}

static gradient_cache * cache_of(gvec_lw_ctx * ctx, const GVEC_Svg_Element * server, GVEC_Result * result) {
  *result = GVEC_OK;
  for (gradient_cache * c = ctx->gradients; c; c = c->next) {
    if (c->server == server) {
      return c;
    }
  }
  gradient_cache * c = gvec_arena_alloc(&ctx->arena, sizeof *c, sizeof(double));
  if (!c) {
    *result = GVEC_ERR_OOM;
    return NULL;
  }
  memset(c, 0, sizeof *c);
  c->server = server;
  c->usable = true;
  c->bounding_box = true;
  c->extend = GSHSCENE_EXTEND_PAD;
  if (gshgeom_map_identity(2, &c->transform) != GSHGEOM_OK) {
    *result = GVEC_ERR_INTERNAL;
    return NULL;
  }
  c->next = ctx->gradients;
  ctx->gradients = c;
  const GVEC_Svg_Attribute * attribute = chain_attribute(server, "gradientUnits", false);
  size_t index;
  const char * word;
  if (attribute && gvec_svg_attribute_class(attribute) == GVEC_SVG_ATTR_TYPED && gvec_svg_attribute_keyword(attribute, &index, &word)) {
    c->bounding_box = index == 1;
  }
  attribute = chain_attribute(server, "spreadMethod", false);
  if (attribute && gvec_svg_attribute_class(attribute) == GVEC_SVG_ATTR_TYPED && gvec_svg_attribute_keyword(attribute, &index, &word)) {
    c->extend = index == 1 ? GSHSCENE_EXTEND_REFLECT : index == 2 ? GSHSCENE_EXTEND_REPEAT : GSHSCENE_EXTEND_PAD;
  }
  /* The transform: the one of the first gradient of the chain that gives one, read as the transform of that element. */
  const GVEC_Svg_Element * e = server;
  for (int hops = 0; e && hops < CHAIN_LIMIT && is_gradient(e); hops++, e = gvec_svg_element_href_target_uncut(e)) {
    if (!gvec_svg_element_find_attribute(e, "gradientTransform") && !gvec_anim_animates(ctx->document, e, "gradientTransform")) {
      continue;
    }
    const GVEC_Svg_Instance * inst;
    GVEC_Result r = gvec_lw_instance_of(ctx, e, &inst);
    if (r != GVEC_OK) {
      *result = r;
      return NULL;
    }
    GVEC_Svg_Style_Value v;
    bool usable;
    r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_TRANSFORM, GVEC_LOWER_STYLE, &v, &usable);
    if (r != GVEC_OK || !usable) {
      c->usable = false;
      *result = r;
      return c;
    }
    if (v.transform.depends_on_box) {
      c->usable = false;
      *result = gvec_lw_refuse(ctx, server, GVEC_LOWER_TRANSFORM_BOX, "a gradient transform of a bounding box is not lowered yet");
      return c;
    }
    if (v.transform.op_count == 0) {
      continue; /* an attribute that gives no transform (empty, or one that is not valid) leaves the question to the next gradient */
    }
    c->transform = v.transform.map;
    break;
  }
  double det = c->transform.m[0][0] * c->transform.m[1][1] - c->transform.m[0][1] * c->transform.m[1][0];
  c->singular = !(det != 0) || det - det != 0;
  const GVEC_Svg_Instance * inst;
  GVEC_Result r = gvec_lw_instance_of(ctx, server, &inst);
  if (r != GVEC_OK) {
    *result = r;
    return NULL;
  }
  GVEC_Svg_Style_Value v;
  bool usable;
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_COLOR_INTERPOLATION, GVEC_LOWER_STYLE, &v, &usable);
  if (r != GVEC_OK || !usable) {
    c->usable = false;
    *result = r;
    return c;
  }
  c->linear_rgb = gvec_lw_keyword_is(&v, "linearrgb") || gvec_lw_keyword_is(&v, "linearRGB");
  *result = chain_stops(ctx, server, c);
  return c;
}

/* A coordinate of the gradient: a fraction of the box, or user units. `fallback` is the default, in percent. */
static bool coordinate(gvec_lw_ctx * ctx, const GVEC_Svg_Element * owner, const GVEC_Svg_Attribute * attribute, double fallback, bool bounding_box,
    double basis, double * out, GVEC_Result * error) {
  GVEC_Svg_Length length = {fallback, GVEC_SVG_UNIT_PERCENT};
  if (attribute && gvec_svg_attribute_class(attribute) == GVEC_SVG_ATTR_TYPED) {
    gvec_svg_attribute_length(attribute, &length);
  }
  if (length.unit == GVEC_SVG_UNIT_PERCENT) {
    *out = bounding_box ? length.value / 100.0 : length.value * basis / 100.0;
    return true;
  }
  bool usable;
  *error = gvec_lw_unit_length(ctx, owner, &length, out, &usable);
  return *error == GVEC_OK && usable;
}

/* A paint of the stop of the last offset: what a gradient with nothing to interpolate over is. */
static void solid_of(const GSHSCENE_Gradient_Stop * stop, double opacity, GSHSCENE_Paint * out, gvec_lw_paint_decision * decision) {
  *out = stop->color;
  out->rgba[3] *= opacity;
  *decision = out->rgba[3] > 0 ? GVEC_LW_PAINT_DRAW : GVEC_LW_PAINT_NONE;
}

/* The average color of the ramp from 0 to 1, of premultiplied components, in the space of the first stop. */
static GSHSCENE_Gradient_Stop average(const GSHSCENE_Gradient_Stop * stops, size_t count) {
  GSHSCENE_Gradient_Stop mean = stops[0];
  double sum[4] = {0, 0, 0, 0};
  for (size_t i = 0; i <= count; i++) {
    const GSHSCENE_Gradient_Stop * a = &stops[i ? i - 1 : 0];
    const GSHSCENE_Gradient_Stop * b = &stops[i < count ? i : count - 1];
    const double from = i ? a->offset : 0, to = i < count ? b->offset : 1;
    for (int k = 0; k < 4; k++) {
      const double x = k < 3 ? a->color.rgba[k] * a->color.rgba[3] : a->color.rgba[3];
      const double y = k < 3 ? b->color.rgba[k] * b->color.rgba[3] : b->color.rgba[3];
      sum[k] += (to - from) * (x + y) / 2;
    }
  }
  for (int k = 0; k < 3; k++) {
    mean.color.rgba[k] = sum[3] > 0 ? sum[k] / sum[3] : 0;
  }
  mean.color.rgba[3] = sum[3];
  return mean;
}

GVEC_Result gvec_lw_gradient_paint(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GVEC_Svg_Paint * paint, double opacity,
    GSHSCENE_Paint * out, gvec_lw_paint_decision * decision) {
  return gvec_lw_gradient_paint_in(ctx, inst, paint, opacity, NULL, ctx->paint_box_set ? &ctx->paint_box : NULL, out, decision);
}

GVEC_Result gvec_lw_gradient_paint_in(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GVEC_Svg_Paint * paint, double opacity,
    const GSHGEOM_Map * into, const GSHGEOM_Bounds * given, GSHSCENE_Paint * out, gvec_lw_paint_decision * decision) {
  const GVEC_Svg_Element * shape = gvec_svg_instance_element(inst);
  const GVEC_Svg_Element * server = paint->server;
  *decision = GVEC_LW_PAINT_REFUSED;
  GVEC_Result r;
  gradient_cache * cache = cache_of(ctx, server, &r);
  if (r != GVEC_OK || !cache || !cache->usable) {
    return r != GVEC_OK ? r : gvec_lw_refuse(ctx, shape, GVEC_LOWER_GRADIENT, "a gradient whose stops or transform cannot be used");
  }
  if (cache->singular) {
    return gvec_lw_paint_fallback(ctx, inst, paint, opacity, "a gradientTransform with no inverse disables the paint server", out, decision);
  }
  if (cache->stop_count == 0) {
    if (paint->has_fallback && ctx->options && (ctx->options->flags & GVEC_LOWER_GRADIENT_NO_STOPS_USES_FALLBACK)) {
      GVEC_Svg_Paint fallback;
      memset(&fallback, 0, sizeof fallback);
      fallback.kind = paint->fallback_kind;
      fallback.color = paint->fallback_color;
      return gvec_lw_paint_of(ctx, inst, &fallback, opacity, out, decision);
    }
    *decision = GVEC_LW_PAINT_NONE; /* No stops: the paint is none (SVG 2, 13.2.3). */
    return GVEC_OK;
  }
  if (cache->stop_count == 1) {
    solid_of(&cache->stops[0], opacity, out, decision);
    return GVEC_OK;
  }
  /* The map from gradient space to the element's local space. */
  GSHGEOM_Map map = cache->transform;
  double vw, vh;
  gvec_svg_instance_viewport(inst, &vw, &vh);
  if (cache->bounding_box) {
    GSHGEOM_Bounds box;
    if (given) {
      box = *given;
    }
    else {
      gvec_lw_geometry geometry;
      const GSHSCENE_Resource * resource = NULL;
      bool usable;
      r = gvec_lw_centerline_of(ctx, inst, &geometry, &resource, &usable);
      if (r != GVEC_OK || !usable) {
        return r;
      }
      if (geometry == GVEC_LW_GEOMETRY_LIMIT) {
        return gvec_lw_refuse(ctx, shape, GVEC_LOWER_LIMIT, "the element's geometry is past the range the waist can carry");
      }
      if (geometry != GVEC_LW_GEOMETRY_PATH || gshgeom_path_bounds(gshscene_resource_path(resource), &box) != GSHGEOM_OK) {
        box.empty = 1;
      }
    }
    if (box.empty || !(box.max.x > box.min.x) || !(box.max.y > box.min.y)) {
      return gvec_lw_paint_fallback(ctx, inst, paint, opacity, "an element with no width or no height has no bounding box for a gradient to be placed in", out, decision);
    }
    GSHGEOM_Map shift, scale, placed;
    if (gshgeom_map_translate(2, box.min.x, box.min.y, 0, &shift) != GSHGEOM_OK ||
        gshgeom_map_scale(2, box.max.x - box.min.x, box.max.y - box.min.y, 1, &scale) != GSHGEOM_OK || !gvec_lw_compose(&shift, &scale, &placed) ||
        !gvec_lw_compose(&placed, &cache->transform, &map)) {
      return gvec_lw_refuse(ctx, shape, GVEC_LOWER_LIMIT, "the gradient's map is past the range the waist can carry");
    }
  }
  if (into && !gvec_lw_compose(into, &map, &map)) {
    return gvec_lw_refuse(ctx, shape, GVEC_LOWER_LIMIT, "the gradient's map is past the range the waist can carry");
  }
  bool bb = cache->bounding_box;
  GSHSCENE_Gradient g;
  GSHSCENE_Gradient_Stop edge[3];
  memset(&g, 0, sizeof g);
  g.map = map;
  if (ctx->paint_pre_set && !gvec_lw_compose(&ctx->paint_pre, &g.map, &g.map)) {
    return gvec_lw_refuse(ctx, shape, GVEC_LOWER_LIMIT, "the gradient's map is past the range the waist can carry");
  }
  g.extend = cache->extend;
  g.stop_count = cache->stop_count;
  g.stops = cache->stops;
  if (cache->linear_rgb) {
    /* The stops stay sRGB; the ramp between them is walked in linear light (the waist converts each stop, G3). */
    g.space.primaries = GCOL_PRIMARIES_SRGB;
    g.space.transfer = GCOL_TRANSFER_LINEAR;
  }
  GVEC_Result unit_error = GVEC_OK;
  if (gvec_svg_element_kind(server) == GVEC_SVG_KIND_LINEAR_GRADIENT) {
    double x1, y1, x2, y2;
    if (!coordinate(ctx, chain_owner(server, "x1", true), chain_attribute(server, "x1", true), 0, bb, vw, &x1, &unit_error) || !coordinate(ctx, chain_owner(server, "y1", true), chain_attribute(server, "y1", true), 0, bb, vh, &y1, &unit_error) ||
        !coordinate(ctx, chain_owner(server, "x2", true), chain_attribute(server, "x2", true), 100, bb, vw, &x2, &unit_error) || !coordinate(ctx, chain_owner(server, "y2", true), chain_attribute(server, "y2", true), 0, bb, vh, &y2, &unit_error)) {
      return unit_error != GVEC_OK ? unit_error : gvec_lw_refuse(ctx, shape, GVEC_LOWER_STYLE, "a gradient length is in a unit the lowering does not know");
    }
    if (x1 == x2 && y1 == y2) {
      solid_of(&cache->stops[cache->stop_count - 1], opacity, out, decision); /* One color: the last stop's (SVG 2, 13.2.2). */
      return GVEC_OK;
    }
    g.kind = GSHSCENE_GRADIENT_LINEAR;
    g.p0[0] = x1;
    g.p0[1] = y1;
    g.p1[0] = x2;
    g.p1[1] = y2;
  }
  else {
    double cx, cy, rr, fx, fy, fr;
    double diagonal = gmath_sqrt((vw * vw + vh * vh) / 2.0);
    if (!coordinate(ctx, chain_owner(server, "cx", true), chain_attribute(server, "cx", true), 50, bb, vw, &cx, &unit_error) || !coordinate(ctx, chain_owner(server, "cy", true), chain_attribute(server, "cy", true), 50, bb, vh, &cy, &unit_error) ||
        !coordinate(ctx, chain_owner(server, "r", true), chain_attribute(server, "r", true), 50, bb, diagonal, &rr, &unit_error) || !coordinate(ctx, chain_owner(server, "fr", true), chain_attribute(server, "fr", true), 0, bb, diagonal, &fr, &unit_error)) {
      return unit_error != GVEC_OK ? unit_error : gvec_lw_refuse(ctx, shape, GVEC_LOWER_STYLE, "a gradient length is in a unit the lowering does not know");
    }
    const GVEC_Svg_Attribute * afx = chain_attribute(server, "fx", true);
    const GVEC_Svg_Attribute * afy = chain_attribute(server, "fy", true);
    if (afx) {
      if (!coordinate(ctx, chain_owner(server, "fx", true), afx, 50, bb, vw, &fx, &unit_error)) {
        return unit_error != GVEC_OK ? unit_error : gvec_lw_refuse(ctx, shape, GVEC_LOWER_STYLE, "a gradient length is in a unit the lowering does not know");
      }
    }
    else {
      fx = cx;
    }
    if (afy) {
      if (!coordinate(ctx, chain_owner(server, "fy", true), afy, 50, bb, vh, &fy, &unit_error)) {
        return unit_error != GVEC_OK ? unit_error : gvec_lw_refuse(ctx, shape, GVEC_LOWER_STYLE, "a gradient length is in a unit the lowering does not know");
      }
    }
    else {
      fy = cy;
    }
    if (rr == 0) {
      solid_of(&cache->stops[cache->stop_count - 1], opacity, out, decision); /* A radius of zero is the last stop's color. */
      return GVEC_OK;
    }
    if (rr == fr && cx == fx && cy == fy) {
      /* The start and the end circle are one. SVG 2, 13.2.3, has nothing be painted; both pinned browsers paint, and this is Chromium's reading, the
       * limit of a start circle that grows to the end circle: the first color inside and the last outside, or, repeated, the average. */
      if (cache->extend != GSHSCENE_EXTEND_PAD) {
        GSHSCENE_Gradient_Stop mean = average(cache->stops, cache->stop_count);
        solid_of(&mean, opacity, out, decision);
        return GVEC_OK;
      }
      edge[0] = edge[1] = cache->stops[0];
      edge[2] = cache->stops[cache->stop_count - 1];
      edge[0].offset = 0;
      edge[1].offset = edge[2].offset = 1;
      g.stops = edge;
      g.stop_count = 3;
      fr = 0;
    }
    g.kind = GSHSCENE_GRADIENT_RADIAL;
    g.c0[0] = fx;
    g.c0[1] = fy;
    g.r0 = fr;
    g.c1[0] = cx;
    g.c1[1] = cy;
    g.r1 = rr;
  }
  const GSHSCENE_Resource * resource = NULL;
  GSHSCENE_Result sr = gshscene_store_intern_gradient(ctx->store, &g, &resource);
  if (sr == GSHSCENE_ERR_OOM) {
    return GVEC_ERR_OOM;
  }
  if (sr != GSHSCENE_OK) {
    return gvec_lw_refuse(ctx, shape, GVEC_LOWER_LIMIT, "the gradient is past what the waist can carry");
  }
  r = gvec_lw_hold(ctx, resource);
  if (r != GVEC_OK) {
    return r;
  }
  memset(out, 0, sizeof *out);
  out->kind = GSHSCENE_PAINT_GRADIENT;
  out->resource = resource;
  out->rgba[3] = opacity;
  *decision = opacity > 0 ? GVEC_LW_PAINT_DRAW : GVEC_LW_PAINT_NONE;
  return GVEC_OK;
}
