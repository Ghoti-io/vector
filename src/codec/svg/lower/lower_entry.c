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
 * @file lower_entry.c
 *
 * The two entry points of the SVG codec's lowering (L11): the walk, then one emitter.
 */

#include <ghoti.io/vector/macros.h>

#include <string.h>

#include "../svg_internal.h"
#include "../style/svg_used.h"
#include "lower_internal.h"

GVEC_Result gvec_lw_check_options(const GVEC_Lower_Options * options) {
  if (!options) {
    return GVEC_OK;
  }
  for (size_t i = 0; i < sizeof options->_reserved; i++) {
    if (options->_reserved[i] != 0) {
      return GVEC_ERR_INVALID;
    }
  }
  if (options->flags & ~(GVEC_LOWER_AT_POSITION | GVEC_LOWER_SET_FOREGROUND | GVEC_LOWER_MARKER_CLOSED_ENDS_OPEN |
                              GVEC_LOWER_GRADIENT_NO_STOPS_USES_FALLBACK | GVEC_LOWER_ANIMATED)) {
    return GVEC_ERR_INVALID;
  }
  if ((options->flags & GVEC_LOWER_SET_FOREGROUND) && gshscene_color_check(&options->foreground) != GSHSCENE_OK) {
    return GVEC_ERR_INVALID;
  }
  return GVEC_OK;
}

GVEC_Result gvec_svg_lower_edit(const GVEC_Doc * doc, const GVEC_Lower_Options * options, GSHSCENE_Edit * edit,
    GVEC_Diagnostics * diagnostics) {
  GVEC_Result r = gvec_lw_check_options(options);
  if (r != GVEC_OK) {
    return r;
  }
  GSHSCENE_Store * store = gshscene_edit_store(edit);
  if (!store) {
    return GVEC_ERR_INVALID;
  }
  gvec_lw_ctx ctx;
  r = gvec_lw_begin(&ctx, doc, options, store, diagnostics);
  if (r != GVEC_OK) {
    return r;
  }
  if (options && (options->flags & GVEC_LOWER_SET_FOREGROUND) &&
      gshscene_edit_set_foreground(edit, &options->foreground) != GSHSCENE_OK) {
    gvec_lw_end(&ctx);
    return GVEC_ERR_INTERNAL;
  }
  r = gvec_lw_walk(&ctx);
  if (r == GVEC_OK) {
    r = gvec_lw_emit_edit(&ctx, edit);
  }
  if (r == GVEC_OK) {
    r = gvec_lw_trace_fill(&ctx);
  }
  gvec_lw_end(&ctx);
  return r;
}

GVEC_Result gvec_svg_lower_list(const GVEC_Doc * doc, const GVEC_Lower_Options * options, GSHSCENE_List * list,
    GVEC_Diagnostics * diagnostics) {
  GVEC_Result r = gvec_lw_check_options(options);
  if (r != GVEC_OK) {
    return r;
  }
  if (!options || !options->store || gshscene_list_is_closed(list)) {
    return GVEC_ERR_INVALID;
  }
  gvec_lw_ctx ctx;
  r = gvec_lw_begin(&ctx, doc, options, options->store, diagnostics);
  if (r != GVEC_OK) {
    return r;
  }
  if ((options->flags & GVEC_LOWER_SET_FOREGROUND) && gshscene_list_set_foreground(list, &options->foreground) != GSHSCENE_OK) {
    gvec_lw_end(&ctx);
    return GVEC_ERR_INVALID;
  }
  r = gvec_lw_walk(&ctx);
  if (r == GVEC_OK) {
    r = gvec_lw_emit_list(&ctx, list);
  }
  if (r == GVEC_OK) {
    r = gvec_lw_trace_fill(&ctx);
  }
  gvec_lw_end(&ctx);
  return r;
}

GVEC_Result gvec_svg_doc_size(const GVEC_Doc * doc, double * width, double * height) {
  /* The size is a style question, so it needs the lowering's context; a store is all that context asks of a caller. */
  GSHSCENE_Store * store = NULL;
  GSHSCENE_Result sr = gshscene_store_create(NULL, NULL, &store);
  if (sr != GSHSCENE_OK) {
    return sr == GSHSCENE_ERR_OOM ? GVEC_ERR_OOM : GVEC_ERR_INTERNAL;
  }
  gvec_lw_ctx ctx;
  GVEC_Result r = gvec_lw_begin(&ctx, doc, NULL, store, NULL);
  if (r == GVEC_OK) {
    r = gvec_lw_root_size(&ctx, width, height);
    gvec_lw_end(&ctx);
  }
  gshscene_store_destroy(store);
  return r;
}

/* A width or a height that is a length, and not `auto` nor of a percentage. */
static GVEC_Result natural_side(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * root, GVEC_Svg_Property property, bool * has, double * out) {
  bool is_auto = true, percent = false;
  double v = 0;
  GVEC_Result r = gvec_svg_has_percentage(ctx->style, root, property, &percent);
  if (r == GVEC_OK && !percent) {
    r = gvec_svg_used_length(ctx->style, root, property, &v, &is_auto);
  }
  *has = r == GVEC_OK && !is_auto && v >= 0 && v <= 1e9;
  *out = *has ? v : 0;
  return r == GVEC_ERR_UNSUPPORTED ? GVEC_OK : r;
}

GVEC_Result gvec_svg_doc_natural_size(const GVEC_Doc * doc, GVEC_Natural_Size * out) {
  GSHSCENE_Store * store = NULL;
  GSHSCENE_Result sr = gshscene_store_create(NULL, NULL, &store);
  if (sr != GSHSCENE_OK) {
    return sr == GSHSCENE_ERR_OOM ? GVEC_ERR_OOM : GVEC_ERR_INTERNAL;
  }
  gvec_lw_ctx ctx;
  memset(out, 0, sizeof *out);
  GVEC_Result r = gvec_lw_begin(&ctx, doc, NULL, store, NULL);
  if (r == GVEC_OK) {
    const GVEC_Svg_Instance * root = NULL;
    r = gvec_lw_sheets(&ctx);
    if (r == GVEC_OK && !(root = gvec_svg_instance_root(ctx.style))) {
      r = GVEC_ERR_OOM;
    }
    if (r == GVEC_OK) {
      r = natural_side(&ctx, root, GVEC_SVG_PROP_WIDTH, &out->has_width, &out->width);
    }
    if (r == GVEC_OK) {
      r = natural_side(&ctx, root, GVEC_SVG_PROP_HEIGHT, &out->has_height, &out->height);
    }
    if (r == GVEC_OK) {
      GVEC_Svg_View_Box box;
      if (out->width > 0 && out->height > 0) {
        out->has_ratio = true;
        out->ratio = out->width / out->height;
      }
      else if (gvec_svg_view_box_of(gvec_svg_instance_element(root), &box) && box.width > 0 && box.height > 0) {
        out->has_ratio = true;
        out->ratio = box.width / box.height;
      }
    }
    gvec_lw_end(&ctx);
  }
  gshscene_store_destroy(store);
  return r;
}

GVEC_Result gvec_svg_doc_color_scheme(const GVEC_Doc * doc, GVEC_Color_Scheme * out) {
  GSHSCENE_Store * store = NULL;
  GSHSCENE_Result sr = gshscene_store_create(NULL, NULL, &store);
  if (sr != GSHSCENE_OK) {
    return sr == GSHSCENE_ERR_OOM ? GVEC_ERR_OOM : GVEC_ERR_INTERNAL;
  }
  gvec_lw_ctx ctx;
  GVEC_Result r = gvec_lw_begin(&ctx, doc, NULL, store, NULL);
  if (r == GVEC_OK) {
    const GVEC_Svg_Instance * root = NULL;
    r = gvec_lw_sheets(&ctx);
    if (r == GVEC_OK && !(root = gvec_svg_instance_root(ctx.style))) {
      r = GVEC_ERR_OOM;
    }
    if (r == GVEC_OK) {
      *out = gvec_svg_used_scheme_dark(ctx.style, root) ? GVEC_COLOR_SCHEME_DARK : GVEC_COLOR_SCHEME_LIGHT;
    }
    gvec_lw_end(&ctx);
  }
  gshscene_store_destroy(store);
  return r;
}
