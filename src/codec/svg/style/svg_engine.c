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
 * @file svg_engine.c
 *
 * The engines of style (see svg_style.h) and the cache of them.
 *
 * Making an engine builds the registry of properties (the pin's grammars of every property are compiled when one is overridden) and
 * computes the initial value of every property: milliseconds, about forty times what loading an icon costs. It depends on nothing in the
 * document but the environment (the viewport, the color scheme, the bound of `var()` expansion), so an engine made with the default
 * allocator is kept, by environment, and shared by every context made for the same environment on any thread. An engine is immutable
 * once made (the registry compiles a grammar the first time a property is read, under its own lock).
 *
 * The cache holds at most eight environments. A document with another allocator makes an engine of its own through that allocator and
 * frees it with the context, so that nothing is allocated behind an allocator's back.
 */

#include <ghoti.io/vector/macros.h>

#include <string.h>

#include <ghoti.io/cutil/mutex.h>
#include <ghoti.io/cutil/once.h>

#include "svg_style.h"

#define CACHE_CAPACITY 8

static GCU_Once g_once = GCU_ONCE_INIT;
static GCU_MUTEX_T g_mutex;
static bool g_ready;
static gvec_svg_engine * g_head;
static size_t g_count;

static void init_cache(void) {
  g_ready = GCU_MUTEX_CREATE(g_mutex) == 0;
}

/* What an environment asks, answered by the engine it is of: the caller's fonts and the document's link parameters. */

static bool font_metric(void * user, const GMARK_CSS_Font_Query * query, GMARK_CSS_Font_Metric metric, double * px) {
  const gvec_svg_engine * engine = user;
  return engine->metric(engine->font_user, query, metric, px);
}

static bool normal_line_height(void * user, const GMARK_CSS_Font_Query * query, double * px) {
  const gvec_svg_engine * engine = user;
  return engine->line_height(engine->font_user, query, px);
}

static bool env_variable(void * user, const GMARK_CSS_String * name, const uint32_t * indices, size_t index_count, GMARK_CSS_String * out) {
  const gvec_svg_engine * engine = user;
  (void) indices;
  for (size_t i = index_count ? 0 : engine->parameter_count; i-- > 0;) {
    const GVEC_Link_Parameter * p = &engine->parameters[i];
    if (strlen(p->name) == name->length && memcmp(p->name, name->data, name->length) == 0) {
      out->data = p->value;
      out->length = strlen(p->value);
      return true;
    }
  }
  return false;
}

const GVEC_Link_Parameter * gvec_svg_parameters(const GVEC_Svg_Document * document, size_t * count) {
  const GVEC_Svg_Document * base = document->base ? document->base : document;
  *count = base->parameter_count;
  return base->parameter_count ? base->parameters : NULL;
}

static GVEC_Result build(const GVEC_Allocator * allocator, double w, double h, GVEC_Color_Scheme scheme, size_t expansion,
    const gvec_svg_font_hooks * hooks, const GVEC_Svg_Document * document, gvec_svg_engine ** out) {
  gvec_svg_engine * engine = gvec_alloc(allocator, sizeof *engine);
  if (!engine) {
    return GVEC_ERR_OOM;
  }
  memset(engine, 0, sizeof *engine);
  engine->allocator = allocator;
  engine->viewport_width = w;
  engine->viewport_height = h;
  engine->color_scheme = scheme;
  engine->max_custom_expansion = expansion;
  engine->references = 1;
  GVEC_Result r = gvec_svg_registry_new(allocator, &engine->reg);
  if (r != GVEC_OK) {
    gvec_free(allocator, engine);
    return r;
  }
  /* The callbacks ignore their `user`: an engine is shared, and knows nothing of any document. */
  gvec_svg_element_interface(&engine->table, NULL);
  gvec_svg_environment(&engine->env, w, h, scheme, NULL);
  engine->env.user = engine;
  if (hooks) {
    engine->font_user = hooks->user;
    engine->metric = hooks->metric;
    engine->line_height = hooks->line_height;
    engine->env.font_metric = hooks->metric ? font_metric : NULL;
    engine->env.normal_line_height = hooks->line_height ? normal_line_height : NULL;
  }
  engine->parameters = document ? gvec_svg_parameters(document, &engine->parameter_count) : NULL;
  if (engine->parameters) {
    engine->env.env_variable = env_variable;
  }
  GMARK_CSS_Compute_Options options = gmark_css_compute_options_default();
  options.allocator = allocator;
  options.elements = &engine->table;
  options.substitute.max_substituted_tokens = expansion;
  GMARK_CSS_Compute_Result result;
  GMARK_CSS_Status status = gmark_css_compute_context_new(engine->reg.registry, &engine->env, &options, &engine->compute, &result);
  if (status != GMARK_CSS_OK) {
    gvec_svg_registry_free(&engine->reg);
    gvec_free(allocator, engine);
    return status == GMARK_CSS_E_OOM ? GVEC_ERR_OOM : GVEC_ERR_INTERNAL;
  }
  *out = engine;
  return GVEC_OK;
}

static void destroy(gvec_svg_engine * engine) {
  gmark_css_compute_context_free(engine->compute);
  gvec_svg_registry_free(&engine->reg);
  gvec_free(engine->allocator, engine);
}

/* The cached engine for an environment; the caller holds the lock. */
static gvec_svg_engine * find(double w, double h, GVEC_Color_Scheme scheme, size_t expansion) {
  for (gvec_svg_engine * e = g_head; e; e = e->next) {
    if (e->viewport_width == w && e->viewport_height == h && e->color_scheme == scheme && e->max_custom_expansion == expansion) {
      return e;
    }
  }
  return NULL;
}

static bool is_default(const GVEC_Allocator * allocator) {
  return allocator == NULL || allocator == gvec_allocator_default();
}

GVEC_Result gvec_svg_engine_acquire(const GVEC_Allocator * allocator, double w, double h, GVEC_Color_Scheme scheme, size_t expansion,
    gvec_svg_engine ** out) {
  if (!is_default(allocator)) {
    return build(allocator, w, h, scheme, expansion, NULL, NULL, out);
  }
  gcu_once(&g_once, init_cache);
  if (!g_ready) {
    return build(NULL, w, h, scheme, expansion, NULL, NULL, out);
  }
  GCU_MUTEX_LOCK(g_mutex);
  gvec_svg_engine * found = find(w, h, scheme, expansion);
  if (found) {
    found->references++;
    GCU_MUTEX_UNLOCK(g_mutex);
    *out = found;
    return GVEC_OK;
  }
  GCU_MUTEX_UNLOCK(g_mutex);
  /* Built outside the lock: another thread may build the same one, and one of them is then dropped below. */
  gvec_svg_engine * made = NULL;
  GVEC_Result r = build(NULL, w, h, scheme, expansion, NULL, NULL, &made);
  if (r != GVEC_OK) {
    return r;
  }
  GCU_MUTEX_LOCK(g_mutex);
  found = find(w, h, scheme, expansion);
  if (found) {
    found->references++;
    GCU_MUTEX_UNLOCK(g_mutex);
    destroy(made);
    *out = found;
    return GVEC_OK;
  }
  /* Make room: the oldest engine nobody uses goes. When all are in use, the new one is the caller's alone. */
  if (g_count >= CACHE_CAPACITY) {
    gvec_svg_engine **link = &g_head, **victim = NULL;
    for (; *link; link = &(*link)->next) {
      if ((*link)->references == 1) {
        victim = link;
      }
    }
    if (victim) {
      gvec_svg_engine * gone = *victim;
      *victim = gone->next;
      g_count--;
      GCU_MUTEX_UNLOCK(g_mutex);
      destroy(gone);
      GCU_MUTEX_LOCK(g_mutex);
    }
  }
  if (g_count < CACHE_CAPACITY) {
    made->shared = true;
    made->references = 2; /* the cache's and the caller's */
    made->next = g_head;
    g_head = made;
    g_count++;
  }
  GCU_MUTEX_UNLOCK(g_mutex);
  *out = made;
  return GVEC_OK;
}

GVEC_Result gvec_svg_engine_make_private(const GVEC_Allocator * allocator, double w, double h, GVEC_Color_Scheme scheme, size_t expansion,
    const gvec_svg_font_hooks * hooks, const GVEC_Svg_Document * document, gvec_svg_engine ** out) {
  size_t count = 0;
  /* An image is embedded with link parameters of its own, or with none. */
  const bool same = !document->image || hooks == NULL || hooks->reuse == NULL || hooks->reuse->parameters == gvec_svg_parameters(document, &count);
  if (hooks && hooks->reuse && !hooks->reuse->shared && same) {
    /* The same lowering's, on one thread: its nested documents ask the same fonts, and their instances are read through the parent's engine. */
    hooks->reuse->references++;
    *out = hooks->reuse;
    return GVEC_OK;
  }
  return build(is_default(allocator) ? NULL : allocator, w, h, scheme, expansion, hooks, document, out);
}

void gvec_svg_engine_release(gvec_svg_engine * engine) {
  if (!engine) {
    return;
  }
  if (!engine->shared) {
    if (--engine->references == 0) {
      destroy(engine);
    }
    return;
  }
  GCU_MUTEX_LOCK(g_mutex);
  engine->references--;
  bool last = engine->references == 0;
  GCU_MUTEX_UNLOCK(g_mutex);
  if (last) {
    destroy(engine);
  }
}

void gvec_svg_style_cache_clear(void) {
  gcu_once(&g_once, init_cache);
  if (!g_ready) {
    return;
  }
  GCU_MUTEX_LOCK(g_mutex);
  gvec_svg_engine * list = g_head;
  g_head = NULL;
  g_count = 0;
  GCU_MUTEX_UNLOCK(g_mutex);
  while (list) {
    gvec_svg_engine * next = list->next;
    gvec_svg_engine_release(list); /* the cache's reference; a context still using it keeps it alive */
    list = next;
  }
}
