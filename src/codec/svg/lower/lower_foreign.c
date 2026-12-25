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
 * @file lower_foreign.c
 *
 * The content of a `foreignObject` (design F1 to F5): the caller's callback draws it, and this file places its picture.
 */

#include <ghoti.io/vector/macros.h>

#include <math.h>
#include <string.h>

#include <ghoti.io/cutil/safemath.h>

#include "../style/svg_style.h"
#include "../svg_internal.h"
#include "lower_internal.h"

static bool same_map(const GSHGEOM_Map * a, const GSHGEOM_Map * b) {
  return memcmp(a->m, b->m, sizeof a->m) == 0 && memcmp(a->t, b->t, sizeof a->t) == 0;
}

/* One of the four geometry properties of the element in user units; `auto` is 0. */
static GVEC_Result geometry(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, GVEC_Svg_Property property, double * out, bool * usable) {
  GVEC_Svg_Style_Value v;
  GVEC_Result r = gvec_lw_read_property(ctx, inst, property, GVEC_LOWER_STYLE, &v, usable);
  if (r != GVEC_OK || !*usable) {
    return r;
  }
  *out = v.kind == GVEC_SVG_STYLE_LENGTH && !v.length_auto ? v.number : 0;
  return GVEC_OK;
}

static GVEC_Result remember(gvec_lw_ctx * ctx, const gvec_lw_foreign * entry, const gvec_lw_foreign ** out) {
  if (ctx->foreign_count == ctx->foreign_capacity) {
    size_t capacity = ctx->foreign_capacity ? ctx->foreign_capacity * 2 : 8, bytes;
    if (!gcu_safe_mul_size(capacity, sizeof *ctx->foreign, &bytes)) {
      return GVEC_ERR_OOM;
    }
    void * fresh = gvec_realloc(ctx->allocator, ctx->foreign, bytes);
    if (!fresh) {
      return GVEC_ERR_OOM;
    }
    ctx->foreign = fresh;
    ctx->foreign_capacity = capacity;
  }
  gvec_lw_foreign * kept = gvec_arena_alloc(&ctx->arena, sizeof *kept, 8);
  if (!kept) {
    return GVEC_ERR_OOM;
  }
  *kept = *entry;
  ctx->foreign[ctx->foreign_count++] = kept;
  *out = kept;
  return GVEC_OK;
}


GVEC_Result gvec_lw_foreign_get(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * scene_map, const gvec_lw_foreign ** out) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  const GVEC_Svg_Instance * use = inst->use;
    for (size_t i = 0; i < ctx->foreign_count; i++) {
    const gvec_lw_foreign * f = ctx->foreign[i];
    if (f->element == e && f->use == use && same_map(&f->map, scene_map)) {
      *out = f;
      return GVEC_OK;
    }
  }
  gvec_lw_foreign entry;
  memset(&entry, 0, sizeof entry);
  entry.element = e;
  entry.use = use;
  entry.map = *scene_map;
  entry.state = GVEC_LW_FOREIGN_NOTHING;
  double x, y, w, h;
  bool usable;
  GVEC_Result r = geometry(ctx, inst, GVEC_SVG_PROP_X, &x, &usable);
  if (r == GVEC_OK && usable) {
    r = geometry(ctx, inst, GVEC_SVG_PROP_Y, &y, &usable);
  }
  if (r == GVEC_OK && usable) {
    r = geometry(ctx, inst, GVEC_SVG_PROP_WIDTH, &w, &usable);
  }
  if (r == GVEC_OK && usable) {
    r = geometry(ctx, inst, GVEC_SVG_PROP_HEIGHT, &h, &usable);
  }
  if (r != GVEC_OK) {
    return r;
  }
  if (!usable) {
    entry.state = GVEC_LW_FOREIGN_REFUSED; /* reported where it was read */
    return remember(ctx, &entry, out);
  }
  if (x - x != 0 || y - y != 0 || w - w != 0 || h - h != 0) {
    entry.state = GVEC_LW_FOREIGN_REFUSED;
    r = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the foreignObject's rectangle is past the range the waist can carry");
    return r != GVEC_OK ? r : remember(ctx, &entry, out);
  }
  /* SVG 2, 13.? (foreignObject): a width or height of zero disables rendering, a negative one is an error that renders nothing. */
  if (!(w > 0) || !(h > 0)) {
    return remember(ctx, &entry, out);
  }
  const GVEC_Lower_Options * options = ctx->options;
  if (!options || !options->foreign) {
    entry.state = GVEC_LW_FOREIGN_REFUSED;
    r = gvec_lw_refuse(ctx, e, GVEC_LOWER_FOREIGN_OBJECT, "the content of a foreignObject is drawn by the caller's callback, and none was given");
    return r != GVEC_OK ? r : remember(ctx, &entry, out);
  }
  GVEC_Foreign_Request q;
  memset(&q, 0, sizeof q);
  q.element = e;
  r = gvec_svg_instance_style(ctx->style, inst, &q.style);
  if (r != GVEC_OK) {
    return r;
  }
  q.markup = gvec_svg_element_markup(ctx->document, e);
  q.x = x;
  q.y = y;
  q.width = w;
  q.height = h;
  q.map = *scene_map;
  q.store = ctx->store;
  GVEC_Foreign_Result a;
  memset(&a, 0, sizeof a);
  a.x = x;
  a.y = y;
  a.width = w;
  a.height = h;
  r = options->foreign(options->foreign_user, &q, &a);
  if (r != GVEC_OK) {
    if (a.picture) {
      gshscene_resource_release(a.picture);
    }
    return r;
  }
  const GSHSCENE_Resource * picture = a.picture;
  if (a.x - a.x != 0 || a.y - a.y != 0 || a.width - a.width != 0 || a.height - a.height != 0 || a.width < 0 || a.height < 0 ||
      (picture && gshscene_resource_kind(picture) != GSHSCENE_RESOURCE_PICTURE)) {
    if (picture) {
      gshscene_resource_release(picture);
    }
    entry.state = GVEC_LW_FOREIGN_REFUSED;
    r = gvec_lw_refuse(ctx, e, GVEC_LOWER_FOREIGN_OBJECT, "the callback's answer is not a finite rectangle and a picture of the store");
    return r != GVEC_OK ? r : remember(ctx, &entry, out);
  }
  if (picture) {
    r = gvec_lw_hold(ctx, picture); /* the context owns the reference from here, and releases it when the lowering ends */
    if (r != GVEC_OK) {
      return r;
    }
  }
  uint32_t clamped = (a.x != x ? GVEC_FOREIGN_CLAMP_X : 0u) | (a.y != y ? GVEC_FOREIGN_CLAMP_Y : 0u) | (a.width != w ? GVEC_FOREIGN_CLAMP_WIDTH : 0u) |
                     (a.height != h ? GVEC_FOREIGN_CLAMP_HEIGHT : 0u);
  if (clamped) {
    r = gvec_diag_add(ctx->diagnostics, GVEC_DIAG_WARNING, GVEC_DIAG_FOREIGN_OBJECT_CLAMPED, clamped, e->node.line, e->node.column, e->node.offset, e->name,
        "a foreignObject is drawn at another rectangle than its attributes say: its content's layout clamped it");
    if (r != GVEC_OK) {
      return r;
    }
  }
  entry.x = a.x;
  entry.y = a.y;
  entry.width = a.width;
  entry.height = a.height;
  entry.picture = picture;
  entry.picture_items = picture ? gshscene_list_count(gshscene_resource_picture(picture)) : 0;
  entry.state = (entry.width > 0 && entry.height > 0) ? GVEC_LW_FOREIGN_READY : GVEC_LW_FOREIGN_NOTHING;
  return remember(ctx, &entry, out);
}

GVEC_Result gvec_lw_foreign_leaf_box(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * map, GSHGEOM_Bounds * box, bool * ok) {
  *ok = false;
  GSHGEOM_Map scene = *map;
  if (ctx->box_base_known && !gvec_lw_compose(&ctx->box_base, map, &scene)) {
    return GVEC_OK;
  }
  const gvec_lw_foreign * f;
  GVEC_Result r = gvec_lw_foreign_get(ctx, inst, &scene, &f);
  if (r != GVEC_OK) {
    return r;
  }
  if (f->state == GVEC_LW_FOREIGN_REFUSED) {
    return GVEC_OK;
  }
  *ok = true;
  if (f->state == GVEC_LW_FOREIGN_NOTHING) {
    return GVEC_OK;
  }
  GSHGEOM_Bounds mapped;
  memset(&mapped, 0, sizeof mapped);
  mapped.empty = 1;
  for (int c = 0; c < 4; c++) {
    GSHGEOM_Point in, at;
    memset(&in, 0, sizeof in);
    in.x = (c & 1) ? f->x + f->width : f->x;
    in.y = (c & 2) ? f->y + f->height : f->y;
    if (gshgeom_map_apply_point(map, in, &at) != GSHGEOM_OK) {
      *ok = false;
      return GVEC_OK;
    }
    if (mapped.empty) {
      mapped.empty = 0;
      mapped.min = mapped.max = at;
    }
    else {
      mapped.min.x = at.x < mapped.min.x ? at.x : mapped.min.x;
      mapped.min.y = at.y < mapped.min.y ? at.y : mapped.min.y;
      mapped.max.x = at.x > mapped.max.x ? at.x : mapped.max.x;
      mapped.max.y = at.y > mapped.max.y ? at.y : mapped.max.y;
    }
  }
  if (box->empty) {
    *box = mapped;
  }
  else {
    box->min.x = mapped.min.x < box->min.x ? mapped.min.x : box->min.x;
    box->min.y = mapped.min.y < box->min.y ? mapped.min.y : box->min.y;
    box->max.x = mapped.max.x > box->max.x ? mapped.max.x : box->max.x;
    box->max.y = mapped.max.y > box->max.y ? mapped.max.y : box->max.y;
  }
  return GVEC_OK;
}

GVEC_Result gvec_lw_foreign_node(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const GSHGEOM_Map * local, gvec_lw_node ** out) {
  *out = NULL;
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  const gvec_lw_foreign * f;
  GVEC_Result r = gvec_lw_foreign_get(ctx, inst, local, &f);
  if (r != GVEC_OK || f->state != GVEC_LW_FOREIGN_READY) {
    return r;
  }
  /* `backdrop-filter` is drawn here and not by the callback: the picture it returns has nothing behind it. An empty content still has one. */
  const GSHSCENE_Resource * backdrop = NULL;
  r = gvec_lw_backdrop_filter(ctx, inst, local, &backdrop);
  if (r != GVEC_OK || (!f->picture && !backdrop)) {
    return r;
  }
  GVEC_Svg_Style_Value overflow;
  bool usable;
  r = gvec_lw_read_property(ctx, inst, GVEC_SVG_PROP_OVERFLOW, GVEC_LOWER_STYLE, &overflow, &usable);
  if (r != GVEC_OK || !usable) {
    return r;
  }
  const bool clips = !(gvec_lw_keyword_is(&overflow, "visible") || gvec_lw_keyword_is(&overflow, "auto"));
  if (ctx->levels + 4 > ctx->caps.node_depth || ctx->picture_depth + 1 > ctx->caps.picture_depth || ctx->open + 1 > ctx->caps.open) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the foreignObject's picture nests deeper than the scene's limits allow");
  }
  GSHGEOM_Map shift, at;
  if (gshgeom_map_translate(2, f->x, f->y, 0, &shift) != GSHGEOM_OK || !gvec_lw_compose(local, &shift, &at)) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the foreignObject is placed past the range the waist can carry");
  }
  gvec_lw_node * use = gvec_lw_new_node(ctx, f->picture ? GVEC_LW_USE : GVEC_LW_GROUP);
  if (!use) {
    return GVEC_ERR_OOM;
  }
  use->map = at;
  use->opacity = 1; /* (a group that holds nothing stands where no picture is) */
  use->resource = f->picture;
  use->key = gvec_lw_key(e->key, ctx->chain, GVEC_LW_ROLE_INSTANCE);
  use->container_key = gvec_lw_key(e->key, ctx->chain, GVEC_LW_ROLE_CONTAINER);
  use->site = gvec_lw_new_site(ctx, e, use->key);
  use->container_site = gvec_lw_new_site(ctx, e, use->container_key);
  if (use->site == GVEC_LW_NO_SITE || use->container_site == GVEC_LW_NO_SITE) {
    return GVEC_ERR_OOM;
  }
  /* The picture's items are in the instance's list, and its nodes in a scene's. */
  if (f->picture) {
    use->weight += f->picture_items;
    use->nodes += f->picture_items;
    use->occurrences += f->picture_items;
    use->inner_items = f->picture_items;
  }
  use->content = true;
  if (!clips) {
    if (backdrop) {
      r = gvec_lw_refuse(ctx, e, GVEC_LOWER_FILTER, "a backdrop-filter on a foreignObject with visible overflow is not lowered");
    }
    *out = use;
    return r;
  }
  gvec_lw_geometry g;
  const GSHSCENE_Resource * rect = NULL;
  r = gvec_lw_rect_path(ctx, f->x, f->y, f->width, f->height, &g, &rect);
  if (r != GVEC_OK) {
    return r;
  }
  if (g != GVEC_LW_GEOMETRY_PATH) {
    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the foreignObject's rectangle is past the range the waist can carry");
  }
  gvec_lw_node * clip = gvec_lw_new_node(ctx, GVEC_LW_CLIP);
  if (!clip) {
    return GVEC_ERR_OOM;
  }
  clip->map = *local;
  clip->resource = rect;
  clip->rule = GSHGEOM_FILL_NONZERO;
  clip->key = gvec_lw_key(e->key, ctx->chain, GVEC_LW_ROLE_CLIP);
  clip->site = gvec_lw_new_site(ctx, e, clip->key);
  if (clip->site == GVEC_LW_NO_SITE) {
    return GVEC_ERR_OOM;
  }
  if (backdrop) {
    /* The box's clip bounds the backdrop, and the content is drawn over it inside the same group. */
    gvec_lw_node * behind = gvec_lw_new_node(ctx, GVEC_LW_GROUP);
    if (!behind) {
      return GVEC_ERR_OOM;
    }
    behind->opacity = 1;
    behind->filter = backdrop;
    behind->backdrop = true;
    behind->isolate = true;
    behind->content = true; /* it draws with nothing in it */
    behind->key = gvec_lw_key(e->key, ctx->chain, GVEC_LW_ROLE_FILTER);
    behind->site = gvec_lw_new_site(ctx, e, behind->key);
    if (behind->site == GVEC_LW_NO_SITE) {
      return GVEC_ERR_OOM;
    }
    if (f->picture) {
      r = gvec_lw_append(ctx, behind, use);
    }
    use = behind;
  }
  if (r == GVEC_OK) {
    r = gvec_lw_append(ctx, clip, use);
  }
  if (r != GVEC_OK) {
    return r;
  }
  *out = clip;
  return GVEC_OK;
}

void gvec_lw_foreign_free(gvec_lw_ctx * ctx) {
  gvec_free(ctx->allocator, ctx->foreign);
  ctx->foreign = NULL;
  ctx->foreign_count = ctx->foreign_capacity = 0;
}
