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
 * @file lower_effect.c
 *
 * The effects of a box of CSS layout (gvec_effects_lower() in lower.h): the filter, clip path or mask element a `filter`, `clip-path` or
 * `mask-image` of an HTML box names, lowered with the box standing in for the element it is applied to. The element's own code makes the
 * resource; this file gives it a subject (an instance of the referenced element, whose bounding box is the box the caller measured) and
 * hands the result back with a reference for the caller.
 */

#include <ghoti.io/vector/macros.h>

#include <math.h>
#include <string.h>

#include "../style/svg_used.h"
#include "../svg_internal.h"
#include "lower_internal.h"

/** Whether @p v is neither infinite nor a NaN. Not isfinite(): the Windows C library's macro type-checks a float branch for a double. */
static inline bool is_finite(double v) {
  return v - v == 0.0;
}

struct GVEC_Effects {
  gvec_lw_ctx ctx;
  GVEC_Lower_Options options; ///< A copy: the caller's record need not outlive the call that made the session.
};

GVEC_Result gvec_effects_create(const GVEC_Doc * doc, const GVEC_Lower_Options * options, GVEC_Diagnostics * diagnostics, GVEC_Effects ** out_effects) {
  if (!doc || !options || !out_effects) {
    return GVEC_ERR_INVALID;
  }
  *out_effects = NULL;
  GVEC_Result r = gvec_lw_check_options(options);
  if (r != GVEC_OK) {
    return r;
  }
  if (!options->store || !gvec_svg_document(doc)) {
    return GVEC_ERR_INVALID;
  }
  GVEC_Effects * effects = gvec_alloc(doc->allocator, sizeof *effects);
  if (!effects) {
    return GVEC_ERR_OOM;
  }
  memset(effects, 0, sizeof *effects);
  effects->options = *options;
  effects->options.flags &= ~(uint32_t) (GVEC_LOWER_ANIMATED | GVEC_LOWER_AT_POSITION);
  effects->options.parent = 0;
  effects->options.trace = NULL;
  r = gvec_lw_begin(&effects->ctx, doc, &effects->options, options->store, diagnostics);
  if (r == GVEC_OK) {
    r = gvec_lw_sheets(&effects->ctx);
  }
  if (r != GVEC_OK) {
    if (effects->ctx.style) {
      gvec_lw_end(&effects->ctx);
    }
    gvec_free(doc->allocator, effects);
    return r;
  }
  *out_effects = effects;
  return GVEC_OK;
}

void gvec_effects_free(GVEC_Effects * effects) {
  if (!effects) {
    return;
  }
  const GVEC_Allocator * allocator = effects->ctx.allocator;
  gvec_lw_end(&effects->ctx);
  gvec_free(allocator, effects);
}

void gvec_effect_release(GVEC_Effect * effect) {
  if (!effect) {
    return;
  }
  if (effect->filter) {
    gshscene_resource_release(effect->filter);
  }
  if (effect->mask) {
    gshscene_resource_release(effect->mask);
  }
  for (size_t i = 0; i < effect->clip_count && i < GVEC_EFFECT_CLIP_MAX; i++) {
    if (effect->clips[i].resource) {
      gshscene_resource_release(effect->clips[i].resource);
    }
  }
  memset(effect, 0, sizeof *effect);
}

/* What one request leaves in the context is the request's: the nodes, the sites, the refusals already reported and the resources held. */
static void forget(gvec_lw_ctx * ctx) {
  for (size_t i = 0; i < ctx->held_count; i++) {
    gshscene_resource_release(ctx->held[i]);
  }
  ctx->held_count = 0;
  ctx->foreign_count = 0;
  ctx->viewport_element = NULL;
  ctx->frame_inst = NULL;
  ctx->site_count = 0;
  size_t count = gvec_svg_element_count(ctx->document);
  if (ctx->refused) {
    memset(ctx->refused, 0, count * sizeof *ctx->refused);
  }
  for (size_t i = 0; i < ctx->table_count; i++) {
    gvec_free(ctx->allocator, ctx->tables[i].site);
    gvec_free(ctx->allocator, ctx->tables[i].child);
  }
  gvec_free(ctx->allocator, ctx->tables);
  ctx->tables = NULL;
  ctx->table_count = 0;
  ctx->table_capacity = 0;
  gvec_arena_destroy(&ctx->arena);
  gvec_arena_init(&ctx->arena, ctx->allocator);
  ctx->subject = NULL;
  ctx->chain = 0;
  ctx->levels = 2;
  ctx->open = 0;
  ctx->picture_depth = 0;
  ctx->mask_depth = 0;
}

static GVEC_Result retain(gvec_lw_ctx * ctx, const GSHSCENE_Resource * resource, const GSHSCENE_Resource ** out) {
  (void) ctx;
  *out = gshscene_resource_retain(resource);
  return *out ? GVEC_OK : GVEC_ERR_INTERNAL;
}

static GVEC_Result lower_one(gvec_lw_ctx * ctx, const GVEC_Effect_Request * q, GVEC_Effect * out) {
  const GVEC_Svg_Element * target = gvec_svg_find_by_id(ctx->document, q->id);
  static const GVEC_Svg_Kind wanted[] = {GVEC_SVG_KIND_UNKNOWN, GVEC_SVG_KIND_FILTER, GVEC_SVG_KIND_CLIP_PATH, GVEC_SVG_KIND_MASK};
  bool available = false;
  GVEC_Result r = target ? gvec_svg_available(ctx->style, target, &available) : GVEC_OK;
  if (r != GVEC_OK) {
    return r;
  }
  if (!available || gvec_svg_element_kind(target) != wanted[q->kind]) {
    out->state = GVEC_EFFECT_NONE;
    return GVEC_OK;
  }
  /* The referenced element stands in for the box: its instance is the subject, so that what is reported is reported at it. */
  const GVEC_Svg_Instance * subject;
  r = gvec_lw_instance_of(ctx, target, &subject);
  if (r != GVEC_OK) {
    return r;
  }
  if ((q->kind == GVEC_EFFECT_CLIP || q->kind == GVEC_EFFECT_MASK) && q->width > 0 && q->height > 0) {
    /* The box's border box is the viewport of the userSpaceOnUse percentages of what is inside (CSS Masking 1, "clipPathUnits"):
       every instance of the referenced element made for this request takes it, and those below it from there. */
    ctx->viewport_element = target;
    ctx->viewport_width = q->width;
    ctx->viewport_height = q->height;
    gvec_svg_instance_set_viewport(subject, q->width, q->height);
  }
  ctx->subject = subject;
  ctx->subject_box.empty = 0;
  ctx->subject_box.min.x = q->x;
  ctx->subject_box.min.y = q->y;
  ctx->subject_box.min.z = 0;
  ctx->subject_box.max.x = q->x + q->width;
  ctx->subject_box.max.y = q->y + q->height;
  ctx->subject_box.max.z = 0;
  const bool given = q->viewport_width > 0 || q->viewport_height > 0;
  ctx->subject_viewport_width = given ? q->viewport_width : q->width;
  ctx->subject_viewport_height = given ? q->viewport_height : q->height;
  out->state = GVEC_EFFECT_REFUSED;
  switch (q->kind) {
  case GVEC_EFFECT_FILTER: {
    gvec_lw_filter_state state;
    const GSHSCENE_Resource * resource = NULL;
    bool own = false;
    ctx->filter_source_tainted = q->source_tainted != 0;
    r = gvec_lw_filter_of_element(ctx, subject, &q->map, target, &state, &resource, &own);
    if (r != GVEC_OK) {
      return r;
    }
    if (state == GVEC_LW_FILTER_ALL) {
      out->state = GVEC_EFFECT_HIDES;
    }
    else if (state == GVEC_LW_FILTER_NONE) {
      out->state = GVEC_EFFECT_NONE;
    }
    else if (state == GVEC_LW_FILTER_NODE) {
      r = retain(ctx, resource, &out->filter);
      out->own_space = own;
      out->tainted = ctx->filter_source_tainted;
      out->state = GVEC_EFFECT_APPLY;
    }
    return r;
  }
  case GVEC_EFFECT_MASK: {
    gvec_lw_mask_state state;
    const GSHSCENE_Resource * resource = NULL;
    r = gvec_lw_mask_of_element(ctx, subject, &q->map, target, q->mask_mode, &state, &resource);
    if (r != GVEC_OK) {
      return r;
    }
    if (state == GVEC_LW_MASK_ALL) {
      out->state = GVEC_EFFECT_HIDES;
    }
    else if (state == GVEC_LW_MASK_NONE) {
      out->state = GVEC_EFFECT_NONE;
    }
    else if (state == GVEC_LW_MASK_NODE) {
      r = retain(ctx, resource, &out->mask);
      out->state = GVEC_EFFECT_APPLY;
    }
    return r;
  }
  default: {
    gvec_lw_clip_state state;
    gvec_lw_node * nodes[GVEC_LW_CLIP_MAX];
    size_t count = 0;
    r = gvec_lw_clip_of_element(ctx, subject, &q->map, target, &state, nodes, &count);
    if (r != GVEC_OK) {
      return r;
    }
    if (state == GVEC_LW_CLIP_ALL) {
      out->state = GVEC_EFFECT_HIDES;
    }
    else if (state == GVEC_LW_CLIP_NONE) {
      out->state = GVEC_EFFECT_NONE;
    }
    else if (state == GVEC_LW_CLIP_NODE) {
      for (size_t i = 0; i < count && i < GVEC_EFFECT_CLIP_MAX; i++) {
        r = retain(ctx, nodes[i]->resource, &out->clips[i].resource);
        if (r != GVEC_OK) {
          return r;
        }
        out->clips[i].map = nodes[i]->map;
        out->clips[i].rule = nodes[i]->rule;
        out->clip_count = i + 1;
      }
      out->state = GVEC_EFFECT_APPLY;
    }
    return GVEC_OK;
  }
  }
}

GVEC_Result gvec_effects_lower(GVEC_Effects * effects, const GVEC_Effect_Request * request, GVEC_Effect * out_effect) {
  if (!effects || !request || !out_effect) {
    return GVEC_ERR_INVALID;
  }
  memset(out_effect, 0, sizeof *out_effect);
  for (size_t i = 0; i < sizeof request->_reserved; i++) {
    if (request->_reserved[i]) {
      return GVEC_ERR_INVALID;
    }
  }
  if ((request->kind != GVEC_EFFECT_FILTER && request->kind != GVEC_EFFECT_CLIP && request->kind != GVEC_EFFECT_MASK) || !request->id ||
      !is_finite(request->x) || !is_finite(request->y) || !is_finite(request->width) || !is_finite(request->height) || request->width < 0 ||
      request->height < 0 || !is_finite(request->viewport_width) || !is_finite(request->viewport_height) || request->viewport_width < 0 ||
      request->viewport_height < 0 || (request->mask_mode != 0 && request->mask_mode != GSHSCENE_MASK_ALPHA && request->mask_mode != GSHSCENE_MASK_LUMINANCE) ||
      gshgeom_map_check(&request->map) != GSHGEOM_OK || request->map.dim != 2) {
    return GVEC_ERR_INVALID;
  }
  gvec_lw_ctx * ctx = &effects->ctx;
  GVEC_Result r = lower_one(ctx, request, out_effect);
  forget(ctx);
  if (r != GVEC_OK) {
    gvec_effect_release(out_effect);
  }
  return r;
}
