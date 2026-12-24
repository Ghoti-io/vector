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
 * @file
 *
 * The text dump: what the lowering made of the text of an SVG document, as a canonical text that two lowerings can be compared by.
 *
 *   text_dump --out DIR --root DIR --fonts DIR [--fonts DIR]... [--alias NAME=FAMILY]... [--resvg] FIXTURE.svg...
 *
 * Each fixture is lowered into a list with the fonts of the `--fonts` directories (the aliases name the generic families), and
 * DIR/ID.txt is written, ID being the fixture's path under `--root` without `.svg`. `--resvg` lowers as the conformance runner does
 * (the flags of the reference renderer, the viewport of the reference image beside the fixture).
 *
 * The dump has four kinds of lines, each a kind, an index and `key=value` fields:
 *
 *   diag      every diagnostic the lowering reported (a refusal is one)
 *   line      a wrapped text's lines: the characters on each, its stretch, its baseline
 *   glyph     each glyph the layout placed, in the element's space, before runs are made of them: the character it is of, its place,
 *             size, face, advance and the spacing after it
 *   piece/pg  each run or decoration line the lowering emits, with its map, and the glyphs of the run, as the scene has them
 *
 * Numbers are the shortest decimal that reads back as the same double, so a comparison is exact or by a tolerance as the reader
 * chooses; a negative zero is written 0. Nothing in it is an address or a path.
 *
 * `line`, `glyph` and the face labels come from the lowering's test probe (gvec_lw_text_probe), the one place this tool reads the
 * layout's own state; `piece` and `pg` are read from the scene's resources, which are the lowering's output.
 *
 * It is test code: it links the library's static archive and reads its internal headers, as the unit tests do.
 */

#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ghoti.io/font/discover.h>
#include <ghoti.io/font/name.h>
#include <ghoti.io/shape-scene/shape-scene.h>
#include <ghoti.io/vector/vector.h>

#include "../../src/codec/svg/lower/lower_internal.h"
#include "../../src/codec/svg/lower/lower_text_types.h"

//-----------------------------------------------------------------------------
// A growing string
//-----------------------------------------------------------------------------

typedef struct sb {
  char * data;
  size_t length, capacity;
  int failed;
} sb;

static void sb_put(sb * s, const char * text, size_t n) {
  if (s->failed) {
    return;
  }
  if (s->length + n + 1 > s->capacity) {
    size_t capacity = s->capacity ? s->capacity : 4096;
    while (capacity < s->length + n + 1) {
      capacity *= 2;
    }
    char * grown = realloc(s->data, capacity);
    if (!grown) {
      s->failed = 1;
      return;
    }
    s->data = grown;
    s->capacity = capacity;
  }
  memcpy(s->data + s->length, text, n);
  s->length += n;
  s->data[s->length] = 0;
}

static void sb_printf(sb * s, const char * format, ...) {
  char buffer[2048];
  va_list args;
  va_start(args, format);
  int n = vsnprintf(buffer, sizeof buffer, format, args);
  va_end(args);
  if (n < 0 || (size_t) n >= sizeof buffer) {
    s->failed = 1; /* a line is never this long; a failure is reported, not truncated */
    return;
  }
  sb_put(s, buffer, (size_t) n);
}

/** The shortest decimal that reads back as `v`: 15, 16 and then 17 significant digits. A negative zero is a zero. */
static void sb_number(sb * s, double v) {
  char buffer[64];
  if (v != v) {
    sb_put(s, "nan", 3);
    return;
  }
  if (v == INFINITY || v == -INFINITY) {
    sb_put(s, v > 0 ? "inf" : "-inf", v > 0 ? 3 : 4);
    return;
  }
  if (v == 0) {
    sb_put(s, "0", 1);
    return;
  }
  for (int digits = 15; digits <= 17; digits++) {
    snprintf(buffer, sizeof buffer, "%.*g", digits, v);
    if (strtod(buffer, NULL) == v || digits == 17) {
      break;
    }
  }
  sb_put(s, buffer, strlen(buffer));
}

static void sb_field(sb * s, const char * key, double v) {
  sb_printf(s, " %s=", key);
  sb_number(s, v);
}

static void sb_list(sb * s, const char * key, const double * v, size_t n) {
  sb_printf(s, " %s=", key);
  for (size_t i = 0; i < n; i++) {
    if (i) {
      sb_put(s, ",", 1);
    }
    sb_number(s, v[i]);
  }
}

/** A string for a quoted field: a quote or a line end in it becomes an apostrophe or a space, so the line stays one line. */
static void sb_quoted(sb * s, const char * key, const char * text) {
  sb_printf(s, " %s=\"", key);
  for (; text && *text; text++) {
    char c = *text == '"' ? '\'' : (*text == '\n' || *text == '\r' || *text == '\t') ? ' ' : *text;
    sb_put(s, &c, 1);
  }
  sb_put(s, "\"", 1);
}

//-----------------------------------------------------------------------------
// What a layout is collected into
//-----------------------------------------------------------------------------

#define FACES_MAX 64u

typedef struct face_label {
  const GFNT_Face * face;
  size_t coord_count;
  GFNT_F2Dot14 coords[32];
  uint64_t hash; ///< The hash of the scene's face resource: what a run's `face` is read by.
  char name[160];
} face_label;

typedef struct layout_record {
  const GVEC_Svg_Element * text;
  sb lines, glyphs, pieces;
  size_t line_count, glyph_count, piece_count, char_count, face_first;
  int has_glyphs, has_pieces;
} layout_record;

typedef struct collector {
  const GVEC_Fonts * fonts;
  GSHSCENE_Store * store;
  layout_record * layouts;
  size_t layout_count, layout_capacity;
  face_label faces[FACES_MAX];
  size_t face_count;
  int failed;
} collector;

static layout_record * open_layout(collector * c, const GVEC_Svg_Element * text, int for_glyphs) {
  if (c->layout_count) {
    layout_record * last = &c->layouts[c->layout_count - 1];
    /* `lines` comes before `glyphs` of the same layout: the record `lines` opened takes the glyphs. */
    if (for_glyphs && last->text == text && !last->has_glyphs && !last->has_pieces) {
      return last;
    }
  }
  if (c->layout_count == c->layout_capacity) {
    size_t capacity = c->layout_capacity ? c->layout_capacity * 2 : 8;
    layout_record * grown = realloc(c->layouts, capacity * sizeof *grown);
    if (!grown) {
      c->failed = 1;
      return NULL;
    }
    c->layouts = grown;
    c->layout_capacity = capacity;
  }
  layout_record * r = &c->layouts[c->layout_count++];
  memset(r, 0, sizeof *r);
  r->text = text;
  return r;
}

static void sb_free(sb * s) {
  free(s->data);
  memset(s, 0, sizeof *s);
}

static const char * face_name(const GFNT_Face * face, char * out, size_t capacity) {
  char * family = NULL;
  char * style = NULL;
  if (gfnt_face_name(face, GFNT_NAME_FAMILY, GFNT_LANGUAGE_ANY, NULL, &family, NULL, NULL) != GFNT_OK) {
    family = NULL;
  }
  if (gfnt_face_name(face, GFNT_NAME_SUBFAMILY, GFNT_LANGUAGE_ANY, NULL, &style, NULL, NULL) != GFNT_OK) {
    style = NULL;
  }
  snprintf(out, capacity, "%s/%s", family ? family : "?", style ? style : "?");
  gfnt_name_free(NULL, family);
  gfnt_name_free(NULL, style);
  return out;
}

/** The label of a face at a location, made on its first use: its readable name, and the hash a run of it carries in the scene. */
static size_t label_of(collector * c, const GFNT_Face * face, const GFNT_F2Dot14 * coords, size_t coord_count) {
  for (size_t i = 0; i < c->face_count; i++) {
    const face_label * l = &c->faces[i];
    if (l->face == face && l->coord_count == coord_count && (coord_count == 0 || memcmp(l->coords, coords, coord_count * sizeof coords[0]) == 0)) {
      return i;
    }
  }
  if (c->face_count == FACES_MAX || coord_count > sizeof c->faces[0].coords / sizeof c->faces[0].coords[0]) {
    c->failed = 1;
    return 0;
  }
  face_label * l = &c->faces[c->face_count];
  memset(l, 0, sizeof *l);
  l->face = face;
  l->coord_count = coord_count;
  if (coord_count) {
    memcpy(l->coords, coords, coord_count * sizeof coords[0]);
  }
  face_name(face, l->name, sizeof l->name);
  GFNT_Variation variation = {coords, coord_count, 0};
  const GSHSCENE_Resource * resource = NULL;
  /* What the lowering asks with, as far as this reads it: a document alone has no fonts of a page. */
  GVEC_Lower_Options options;
  gvec_lw_ctx ctx;
  memset(&options, 0, sizeof options);
  memset(&ctx, 0, sizeof ctx);
  options.fonts = c->fonts;
  ctx.options = &options;
  ctx.store = c->store;
  if (gvec_lw_scene_face(&ctx, face, coord_count ? &variation : NULL, &resource) != GVEC_OK) {
    c->failed = 1;
    return 0;
  }
  l->hash = gshscene_resource_hash(resource);
  gshscene_resource_release(resource);
  return c->face_count++;
}

//-----------------------------------------------------------------------------
// The probe
//-----------------------------------------------------------------------------

static collector g_collect;

static void probe_lines(void * user, const GVEC_Svg_Element * text, const tctx * t, const gvec_lw_text_probe_line * lines, size_t count) {
  (void) t;
  collector * c = user;
  layout_record * r = open_layout(c, text, 0);
  if (!r) {
    return;
  }
  for (size_t i = 0; i < count; i++) {
    sb_printf(&r->lines, "line %zu from=%zu to=%zu dropped=%zu", i, lines[i].from, lines[i].to, lines[i].dropped);
    sb_field(&r->lines, "left", lines[i].left);
    sb_field(&r->lines, "width", lines[i].width);
    sb_field(&r->lines, "baseline", lines[i].baseline);
    sb_printf(&r->lines, " last=%d\n", lines[i].last ? 1 : 0);
  }
  r->line_count = count;
}

static void probe_glyphs(void * user, const GVEC_Svg_Element * text, const tctx * t, const tglyph * glyphs, size_t count) {
  collector * c = user;
  layout_record * r = open_layout(c, text, 1);
  if (!r) {
    return;
  }
  r->has_glyphs = 1;
  r->glyph_count = count;
  r->char_count = t->count;
  r->face_first = c->face_count;
  for (size_t i = 0; i < count; i++) {
    const tglyph * g = &glyphs[i];
    size_t face = g->face ? label_of(c, g->face, g->coords, g->coord_count) : 0;
    sb_printf(&r->glyphs, "glyph %zu", i);
    if (g->ch < t->count) {
      sb_printf(&r->glyphs, " ch=%zu cp=U+%04X", g->ch, (unsigned) t->chars[g->ch].cp);
    }
    else {
      sb_printf(&r->glyphs, " ch=%zu cp=-", g->ch);
    }
    sb_printf(&r->glyphs, " id=%u", (unsigned) g->id);
    sb_field(&r->glyphs, "x", g->x);
    sb_field(&r->glyphs, "y", g->y);
    sb_field(&r->glyphs, "size", g->size);
    if (g->face) {
      sb_printf(&r->glyphs, " face=F%zu", face);
    }
    else {
      sb_printf(&r->glyphs, " face=-");
    }
    sb_field(&r->glyphs, "adv", g->advance);
    sb_field(&r->glyphs, "trail", g->trail);
    sb_field(&r->glyphs, "base", g->base);
    sb_field(&r->glyphs, "rotate", g->rotate);
    sb_field(&r->glyphs, "squeeze", g->squeeze);
    const double cell[4] = {g->cell_x0, g->cell_x1, g->cell_y0, g->cell_y1};
    sb_list(&r->glyphs, "cell", cell, 4);
    sb_printf(&r->glyphs, " mark=%d", g->mark);
    if (g->mark == 2) {
      sb_printf(&r->glyphs, " mark_shape=%d mark_open=%d", g->mark_shape, g->mark_open ? 1 : 0);
    }
    sb_printf(&r->glyphs, " flags=");
    const char * sep = "";
    const struct {
      int on;
      const char * name;
    } flags[] = {{g->hidden, "hidden"}, {g->sideways, "sideways"}, {g->on_path, "on_path"}, {g->placed, "placed"}, {g->combined, "combined"},
        {g->combine_first, "combine_first"}, {g->group != 0, "textlength"}};
    for (size_t f = 0; f < sizeof flags / sizeof flags[0]; f++) {
      if (flags[f].on) {
        sb_printf(&r->glyphs, "%s%s", sep, flags[f].name);
        sep = "|";
      }
    }
    if (!*sep) {
      sb_put(&r->glyphs, "-", 1);
    }
    sb_put(&r->glyphs, "\n", 1);
  }
}

static void map_fields(sb * s, const char * key, const GSHGEOM_Map * map) {
  /* The map's image of the origin and of the two unit vectors: its matrix and its shift, however the map is held. */
  GSHGEOM_Point origin = {0, 0, 0}, ex = {1, 0, 0}, ey = {0, 1, 0}, o, x, y;
  if (gshgeom_map_apply_point(map, origin, &o) != GSHGEOM_OK || gshgeom_map_apply_point(map, ex, &x) != GSHGEOM_OK ||
      gshgeom_map_apply_point(map, ey, &y) != GSHGEOM_OK) {
    sb_printf(s, " %s=unmappable", key);
    return;
  }
  const double m[6] = {x.x - o.x, x.y - o.y, y.x - o.x, y.y - o.y, o.x, o.y};
  sb_list(s, key, m, 6);
}

static void probe_pieces(void * user, const GVEC_Svg_Element * text, const gvec_lw_text * out) {
  (void) text;
  collector * c = user;
  if (!c->layout_count) {
    c->failed = 1;
    return;
  }
  layout_record * r = &c->layouts[c->layout_count - 1];
  r->has_pieces = 1;
  r->piece_count = out->count;
  for (size_t i = 0; i < out->count; i++) {
    const gvec_lw_text_piece * p = &out->pieces[i];
    const GVEC_Svg_Element * owner = p->inst ? gvec_svg_instance_element(p->inst) : NULL;
    GSHSCENE_Glyph_Run run;
    const int is_run = p->run && gshscene_resource_glyph_run(p->run, &run) == GSHSCENE_OK;
    const char * kind = p->decoration ? "decoration" : p->image ? "image" : is_run ? "run" : "path";
    sb_printf(&r->pieces, "piece %zu kind=%s owner=%s#%u", i, kind, owner && owner->name ? owner->name : "-", owner ? (unsigned) owner->order : 0u);
    map_fields(&r->pieces, "map", &p->map);
    sb_field(&r->pieces, "embolden", p->embolden);
    sb_printf(&r->pieces, " own_color=%d", p->has_color ? 1 : 0);
    if (p->box.empty) {
      sb_printf(&r->pieces, " box=-");
    }
    else {
      const double box[4] = {p->box.min.x, p->box.min.y, p->box.max.x, p->box.max.y};
      sb_list(&r->pieces, "box", box, 4);
    }
    if (is_run) {
      size_t label = SIZE_MAX;
      const uint64_t hash = gshscene_resource_hash(run.face);
      for (size_t f = 0; f < c->face_count; f++) {
        if (c->faces[f].hash == hash) {
          label = f;
          break;
        }
      }
      if (label == SIZE_MAX) {
        sb_printf(&r->pieces, " face=?%016llx", (unsigned long long) hash);
      }
      else {
        sb_printf(&r->pieces, " face=F%zu", label);
      }
      sb_field(&r->pieces, "size", run.size);
      sb_printf(&r->pieces, " glyphs=%zu\n", run.glyph_count);
      for (size_t g = 0; g < run.glyph_count; g++) {
        sb_printf(&r->pieces, "pg %zu.%zu id=%u", i, g, (unsigned) run.glyphs[g].id);
        sb_field(&r->pieces, "x", run.glyphs[g].x);
        sb_field(&r->pieces, "y", run.glyphs[g].y);
        sb_put(&r->pieces, "\n", 1);
      }
    }
    else {
      sb_put(&r->pieces, "\n", 1);
    }
  }
}

//-----------------------------------------------------------------------------
// One fixture
//-----------------------------------------------------------------------------

static int g_failed;

static void fail(const char * name, const char * what) {
  fprintf(stderr, "text_dump: %s: %s\n", name, what);
  g_failed = 1;
}

static int make_directories(const char * path) {
  char buffer[4096];
  snprintf(buffer, sizeof buffer, "%s", path);
  for (char * p = buffer + 1; *p; p++) {
    if (*p == '/') {
      *p = 0;
      if (mkdir(buffer, 0777) != 0 && access(buffer, 0) != 0) {
        return 0;
      }
      *p = '/';
    }
  }
  return 1;
}

/** The size of a PNG beside the fixture (name.png), as the conformance runner takes the viewport; false when there is none. */
static int reference_size(const char * svg, double * w, double * h) {
  char path[4096];
  snprintf(path, sizeof path, "%s", svg);
  size_t n = strlen(path);
  if (n < 4) {
    return 0;
  }
  memcpy(path + n - 4, ".png", 5);
  FILE * f = fopen(path, "rb");
  if (!f) {
    return 0;
  }
  unsigned char head[24];
  size_t got = fread(head, 1, sizeof head, f);
  fclose(f);
  if (got != sizeof head || memcmp(head, "\x89PNG\r\n\x1a\n", 8) != 0) {
    return 0;
  }
  *w = (double) ((uint32_t) head[16] << 24 | (uint32_t) head[17] << 16 | (uint32_t) head[18] << 8 | head[19]);
  *h = (double) ((uint32_t) head[20] << 24 | (uint32_t) head[21] << 16 | (uint32_t) head[22] << 8 | head[23]);
  return 1;
}

typedef struct config {
  const char * out;
  const char * root;
  const char * set;
  int resvg;
  GVEC_Fonts * fonts;
} config;

static void dump_fixture(const config * cfg, const char * path) {
  char id[1024];
  {
    const size_t root_length = strlen(cfg->root);
    const char * rel = strncmp(path, cfg->root, root_length) == 0 ? path + root_length : path;
    while (*rel == '/') {
      rel++;
    }
    snprintf(id, sizeof id, "%s", rel);
    size_t n = strlen(id);
    if (n > 4 && strcmp(id + n - 4, ".svg") == 0) {
      id[n - 4] = 0;
    }
  }
  sb out;
  memset(&out, 0, sizeof out);
  sb_printf(&out, "text-diff 1\ncase %s\nset %s\n", id, cfg->set);
  GVEC_Stream * stream = NULL;
  GVEC_Doc * doc = NULL;
  GVEC_Diagnostics diagnostics, load_diagnostics;
  GSHSCENE_Store * store = NULL;
  GSHSCENE_List * list = NULL;
  gvec_diagnostics_init(&diagnostics, NULL);
  gvec_diagnostics_init(&load_diagnostics, NULL);
  memset(&g_collect, 0, sizeof g_collect);
  g_collect.fonts = cfg->fonts;
  gvec_lw_text_probe probe = {&g_collect, probe_lines, probe_glyphs, probe_pieces};
  if (gvec_stream_create_file(path, &stream) != GVEC_OK) {
    fail(id, "unreadable");
    goto done;
  }
  GVEC_Load_Options load;
  memset(&load, 0, sizeof load);
  double vw, vh;
  if (cfg->resvg && reference_size(path, &vw, &vh)) {
    load.viewport_width = vw;
    load.viewport_height = vh;
  }
  GVEC_Result r = gvec_doc_load(stream, cfg->resvg ? &load : NULL, &load_diagnostics, &doc);
  if (r != GVEC_OK) {
    sb_printf(&out, "load failed code=%d\n", (int) r);
    sb_printf(&out, "diagnostics 0 dropped=0\ntexts 0\n");
    goto write;
  }
  sb_printf(&out, "load ok\n");
  if (gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK || gshscene_list_create(NULL, NULL, store, &list) != GSHSCENE_OK) {
    fail(id, "scene allocation");
    goto done;
  }
  g_collect.store = store;
  GVEC_Lower_Options options;
  memset(&options, 0, sizeof options);
  options.store = store;
  options.fonts = cfg->fonts;
  char base[4096];
  snprintf(base, sizeof base, "%s", path);
  char * slash = strrchr(base, '/');
  if (slash) {
    *slash = 0;
  }
  options.image_base = base;
  options.image_root = cfg->root;
  if (cfg->resvg) {
    options.flags = GVEC_LOWER_MARKER_CLOSED_ENDS_OPEN | GVEC_LOWER_GRADIENT_NO_STOPS_USES_FALLBACK;
  }
  gvec_lw_text_probe_set(&probe);
  r = gvec_doc_lower_list(doc, &options, list, &diagnostics);
  gvec_lw_text_probe_set(NULL);
  if (r != GVEC_OK) {
    sb_printf(&out, "lower failed code=%d\n", (int) r);
  }
  else {
    sb_printf(&out, "lower ok\n");
  }
  sb_printf(&out, "diagnostics %zu dropped=%zu\n", diagnostics.count, diagnostics.dropped);
  for (size_t i = 0; i < diagnostics.count; i++) {
    const GVEC_Diagnostic * d = &diagnostics.items[i];
    sb_printf(&out, "diag %zu severity=%d code=%d detail=%u line=%zu column=%zu element=%s", i, (int) d->severity, (int) d->code, (unsigned) d->detail,
        d->line, d->column, d->element ? d->element : "-");
    sb_quoted(&out, "message", d->message);
    sb_put(&out, "\n", 1);
  }
  /* The texts, in the order they were first laid out; a text laid out again (a filter on a span asks for its box) must come out the same, or the
   * second layout is a record of its own. */
  size_t shown = 0;
  sb texts;
  memset(&texts, 0, sizeof texts);
  for (size_t i = 0; i < g_collect.layout_count; i++) {
    layout_record * a = &g_collect.layouts[i];
    size_t again = 0;
    int repeat = 0;
    for (size_t j = 0; j < i; j++) {
      layout_record * b = &g_collect.layouts[j];
      if (b->text == a->text) {
        again++;
        if (b->lines.length == a->lines.length && b->glyphs.length == a->glyphs.length && b->pieces.length == a->pieces.length &&
            (!a->lines.length || memcmp(b->lines.data, a->lines.data, a->lines.length) == 0) &&
            (!a->glyphs.length || memcmp(b->glyphs.data, a->glyphs.data, a->glyphs.length) == 0) &&
            (!a->pieces.length || memcmp(b->pieces.data, a->pieces.data, a->pieces.length) == 0)) {
          repeat = 1;
        }
      }
    }
    if (repeat) {
      continue;
    }
    shown++;
    sb_printf(&texts, "text %zu element=%s#%u layout=%zu characters=%zu lines=%zu glyphs=%zu pieces=%s\n", shown - 1,
        a->text && a->text->name ? a->text->name : "-", a->text ? (unsigned) a->text->order : 0u, again, a->char_count, a->line_count, a->glyph_count,
        a->has_pieces ? "yes" : "none");
    /* Every layout of a text lists the faces it names, so the labels of one are read in the context of the others: they are global to the fixture. */
    if (a->lines.length) {
      sb_put(&texts, a->lines.data, a->lines.length);
    }
    if (a->glyphs.length) {
      sb_put(&texts, a->glyphs.data, a->glyphs.length);
    }
    if (a->pieces.length) {
      sb_put(&texts, a->pieces.data, a->pieces.length);
    }
  }
  sb_printf(&out, "faces %zu\n", g_collect.face_count);
  for (size_t f = 0; f < g_collect.face_count; f++) {
    sb_printf(&out, "face F%zu", f);
    sb_quoted(&out, "name", g_collect.faces[f].name);
    sb_printf(&out, " coords=");
    if (g_collect.faces[f].coord_count == 0) {
      sb_put(&out, "-", 1);
    }
    for (size_t k = 0; k < g_collect.faces[f].coord_count; k++) {
      sb_printf(&out, "%s%d", k ? "," : "", (int) g_collect.faces[f].coords[k]);
    }
    sb_put(&out, "\n", 1);
  }
  sb_printf(&out, "texts %zu\n", shown);
  if (texts.length) {
    sb_put(&out, texts.data, texts.length);
  }
  sb_free(&texts);
write:
  if (out.failed || g_collect.failed) {
    fail(id, "the dump could not be built (memory, or more faces than the dump labels)");
    goto done;
  }
  {
    char file[4096];
    snprintf(file, sizeof file, "%s/%s.txt", cfg->out, id);
    if (!make_directories(file)) {
      fail(id, "cannot make the output directory");
      goto done;
    }
    FILE * f = fopen(file, "wb");
    if (!f || fwrite(out.data, 1, out.length, f) != out.length || fclose(f) != 0) {
      fail(id, "cannot write the dump");
    }
  }
done:
  for (size_t i = 0; i < g_collect.layout_count; i++) {
    sb_free(&g_collect.layouts[i].lines);
    sb_free(&g_collect.layouts[i].glyphs);
    sb_free(&g_collect.layouts[i].pieces);
  }
  free(g_collect.layouts);
  sb_free(&out);
  gshscene_list_destroy(list);
  gshscene_store_destroy(store);
  gvec_doc_free(doc);
  gvec_stream_destroy(stream);
  gvec_diagnostics_destroy(&diagnostics);
  gvec_diagnostics_destroy(&load_diagnostics);
}

int main(int argc, char ** argv) {
  config cfg;
  memset(&cfg, 0, sizeof cfg);
  cfg.root = ".";
  cfg.set = "cases";
  const char * dirs[16];
  size_t dir_count = 0;
  GFNT_FontAlias aliases[16];
  size_t alias_count = 0;
  int first = 1;
  for (; first < argc && strncmp(argv[first], "--", 2) == 0; first++) {
    const char * a = argv[first];
    if (strcmp(a, "--resvg") == 0) {
      cfg.resvg = 1;
    }
    else if (first + 1 < argc && strcmp(a, "--out") == 0) {
      cfg.out = argv[++first];
    }
    else if (first + 1 < argc && strcmp(a, "--root") == 0) {
      cfg.root = argv[++first];
    }
    else if (first + 1 < argc && strcmp(a, "--set") == 0) {
      cfg.set = argv[++first];
    }
    else if (first + 1 < argc && strcmp(a, "--fonts") == 0 && dir_count < 16) {
      dirs[dir_count++] = argv[++first];
    }
    else if (first + 1 < argc && strcmp(a, "--alias") == 0 && alias_count < 16) {
      char * spec = strdup(argv[++first]);
      char * eq = spec ? strchr(spec, '=') : NULL;
      if (!eq) {
        fprintf(stderr, "text_dump: --alias wants NAME=FAMILY\n");
        return 2;
      }
      *eq = 0;
      aliases[alias_count].name = spec;
      aliases[alias_count].target = eq + 1;
      alias_count++;
    }
    else {
      break;
    }
  }
  if (!cfg.out || first >= argc || dir_count == 0) {
    fprintf(stderr, "usage: text_dump --out DIR [--root DIR] [--set NAME] --fonts DIR... [--alias NAME=FAMILY]... [--resvg] FIXTURE.svg...\n");
    return 2;
  }
  GFNT_FontSet * set = NULL;
  GFNT_Result scanned = gfnt_fontset_scan(dirs, dir_count, aliases, alias_count, NULL, &set, NULL);
  if (scanned != GFNT_OK || gvec_fonts_new(set, NULL, &cfg.fonts) != GVEC_OK) {
    /* A dump whose text silently draws nothing would still compare equal to a reference made the same way. */
    fprintf(stderr, "text_dump: the fonts could not be scanned (%d)\n", (int) scanned);
    return 1;
  }
  for (int i = first; i < argc; i++) {
    dump_fixture(&cfg, argv[i]);
  }
  gvec_fonts_free(cfg.fonts);
  gfnt_fontset_free(set);
  return g_failed ? 1 : 0;
}
