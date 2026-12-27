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
 * @file lower_basic_shape.c
 *
 * `clip-path` written as a basic shape (H11): `circle()`, `ellipse()`, `inset()` (to which the style engine computes `rect()` and `xywh()`), `polygon()`, `path()` and `shape()`, with a reference box. The
 * value is read as text (the style layer keeps a basic shape as written), resolved against the reference box of the element in its
 * own space, and made an exact primitive or path of the waist: a circle is an ellipse, `inset()` a rounded rectangle whose corners
 * are scaled as CSS Backgrounds says when they would overlap, and `polygon()`, `path()` and `shape()` paths (a `shape()` is written as the path data it stands for). The result is one clip region
 * in the element's space; what this cannot read is told apart as invalid (the property is then as if not specified, CSS) or valid
 * and refused (an `em` length that needs the font, a stroke the stroker cannot expand).
 *
 * The reference boxes: `fill-box` is the bounds of the element's geometry; `stroke-box` those bounds taken through the waist's stroke
 * grown to the outline the stroker makes of it when the element has a stroke (joins and caps included, exact to 1/1024 of a unit); `view-box` the nearest viewport, which must start at the origin. `border-box` and `margin-box`
 * are `stroke-box`, `content-box` and `padding-box` are `fill-box` (SVG 2), and `border-box` is the default. An element with no
 * geometry of its own (a group) has no box to name and is refused.
 */

#include <ghoti.io/vector/macros.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>
#include <ghoti.io/shape-geometry/along.h>
#include <ghoti.io/shape-geometry/map.h>
#include <ghoti.io/shape-geometry/path.h>
#include <ghoti.io/shape-scene/primitive.h>
#include <ghoti.io/shape-scene/stroke.h>

#include "../svg_grammar.h"
#include "../style/svg_used.h"
#include "lower_internal.h"

typedef struct box {
  double x, y, w, h;
} box;

typedef struct cur {
  const char * p;
  const char * end;
} cur;

static void ws(cur * c) {
  while (c->p < c->end && gvec_svg_is_wsp((unsigned char) *c->p)) {
    c->p++;
  }
}

static bool eat(cur * c, char ch) {
  ws(c);
  if (c->p < c->end && *c->p == ch) {
    c->p++;
    return true;
  }
  return false;
}

static bool at_end(cur * c) {
  ws(c);
  return c->p == c->end;
}

static bool is_letter(char ch) {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

/* A word of letters and hyphens, lowercased into `buf`; false (nothing consumed) when the next thing is not one. */
static bool word(cur * c, char * buf, size_t size) {
  ws(c);
  const char * q = c->p;
  size_t n = 0;
  while (q < c->end && (is_letter(*q) || *q == '-')) {
    if (n + 1 >= size) {
      return false;
    }
    buf[n++] = (char) ((*q >= 'A' && *q <= 'Z') ? *q + 32 : *q);
    q++;
  }
  if (n == 0 || !is_letter(buf[0])) {
    return false;
  }
  buf[n] = 0;
  c->p = q;
  return true;
}

/* Whether the next thing is a word (not consumed). */
static bool next_is_word(cur * c) {
  ws(c);
  return c->p < c->end && is_letter(*c->p);
}

typedef enum lp_status { LP_OK, LP_NO, LP_REFUSE } lp_status;

/* One length-percentage with no function around it; a percentage is of `basis`. */
static lp_status lp_term(cur * c, double basis, double * out) {
  ws(c);
  const char * q = c->p;
  while (q < c->end && !gvec_svg_is_wsp((unsigned char) *q) && *q != ',' && *q != '/' && *q != ')' && *q != '(') {
    q++;
  }
  if (q == c->p) {
    return LP_NO;
  }
  GVEC_Svg_Length length;
  gvec_svg_parse_error err;
  if (gvec_svg_parse_length(c->p, (size_t) (q - c->p), &length, &err) != GVEC_SVG_PARSE_OK) {
    return LP_NO;
  }
  if (length.unit == GVEC_SVG_UNIT_NONE && length.value != 0) {
    return LP_NO; /* A bare number is a length only when it is zero. */
  }
  if (length.unit == GVEC_SVG_UNIT_PERCENT) {
    *out = length.value * basis / 100.0;
  }
  else if (!gvec_lw_absolute_length(&length, out)) {
    return LP_REFUSE;
  }
  c->p = q;
  return LP_OK;
}

/* A length-percentage; a percentage is of `basis`. The CSS engine writes a position such as `right 10px` as `calc(100% - 10px)`, so
 * `calc()` of lengths and percentages joined by `+` and `-` is read too. LP_NO leaves the cursor; LP_REFUSE is a valid length this
 * does not resolve. */
static lp_status lp(cur * c, double basis, double * out) {
  ws(c);
  static const char calc[] = "calc(";
  if ((size_t) (c->end - c->p) < sizeof calc - 1 || strncmp(c->p, calc, sizeof calc - 1)) {
    return lp_term(c, basis, out);
  }
  cur save = *c;
  c->p += sizeof calc - 1;
  double sum;
  lp_status s = lp_term(c, basis, &sum);
  while (s == LP_OK) {
    ws(c);
    if (c->p < c->end && *c->p == ')') {
      c->p++;
      *out = sum;
      return LP_OK;
    }
    if (c->p >= c->end || (*c->p != '+' && *c->p != '-')) {
      s = LP_NO;
      break;
    }
    char op = *c->p++;
    double term;
    s = lp_term(c, basis, &term);
    if (s == LP_OK) {
      sum = op == '+' ? sum + term : sum - term;
    }
  }
  if (s != LP_REFUSE) {
    *c = save;
  }
  return s;
}

bool gvec_lw_calc_length(const char * s, size_t n, double basis, double * out) {
  cur c;
  memset(&c, 0, sizeof c);
  c.p = s;
  c.end = s + n;
  ws(&c);
  if ((size_t) (c.end - c.p) < 5 || strncmp(c.p, "calc(", 5) != 0 || lp(&c, basis, out) != LP_OK) {
    return false;
  }
  return at_end(&c);
}

typedef enum parse_status { PARSE_OK, PARSE_INVALID, PARSE_REFUSED } parse_status;

/* `<position>`: one to four values, as CSS Values gives them; the result is the point in user space. */
static parse_status position(cur * c, const box * b, double * px, double * py) {
  double x = b->x + b->w / 2, y = b->y + b->h / 2;
  double v1, v2;
  /* Without a keyword first: a length-percentage for x, then a length-percentage or a vertical keyword for y. */
  cur save = *c;
  lp_status s1 = lp(c, b->w, &v1);
  if (s1 == LP_REFUSE) {
    return PARSE_REFUSED;
  }
  if (s1 == LP_OK) {
    x = b->x + v1;
    lp_status s2 = lp(c, b->h, &v2);
    if (s2 == LP_REFUSE) {
      return PARSE_REFUSED;
    }
    if (s2 == LP_OK) {
      y = b->y + v2;
    }
    else if (next_is_word(c)) {
      cur before = *c;
      char w[16];
      if (!word(c, w, sizeof w)) {
        return PARSE_INVALID;
      }
      if (!strcmp(w, "top")) {
        y = b->y;
      }
      else if (!strcmp(w, "bottom")) {
        y = b->y + b->h;
      }
      else if (strcmp(w, "center")) {
        *c = before; /* Not a keyword of the position: what follows it. */
      }
    }
    *px = x;
    *py = y;
    return PARSE_OK;
  }
  *c = save;
  /* Keywords, each with an optional offset: `left 10px top 20px`, `right`, `top`, `center`. */
  bool have_x = false, have_y = false;
  int centers = 0, groups = 0;
  while (groups < 2 && next_is_word(c)) {
    char w[16];
    cur before = *c;
    if (!word(c, w, sizeof w)) {
      return PARSE_INVALID;
    }
    bool left = !strcmp(w, "left"), right = !strcmp(w, "right"), top = !strcmp(w, "top"), bottom = !strcmp(w, "bottom");
    if (!strcmp(w, "center")) {
      centers++;
      groups++;
      continue;
    }
    if (!left && !right && !top && !bottom) {
      *c = before; /* Not a keyword of the position: what follows it. */
      break;
    }
    bool horizontal = left || right;
    double offset = 0;
    lp_status so = lp(c, horizontal ? b->w : b->h, &offset);
    if (so == LP_REFUSE) {
      return PARSE_REFUSED;
    }
    if (so != LP_OK) {
      offset = 0;
    }
    if (horizontal) {
      if (have_x) {
        return PARSE_INVALID;
      }
      x = left ? b->x + offset : b->x + b->w - offset;
      have_x = true;
    }
    else {
      if (have_y) {
        return PARSE_INVALID;
      }
      y = top ? b->y + offset : b->y + b->h - offset;
      have_y = true;
    }
    groups++;
  }
  if (groups == 0 || centers + (have_x ? 1 : 0) + (have_y ? 1 : 0) > 2) {
    return PARSE_INVALID;
  }
  *px = x;
  *py = y;
  return PARSE_OK;
}

typedef enum side_mode { SIDE_NONE, SIDE_CLOSEST, SIDE_FARTHEST } side_mode;

static double min2(double a, double b) {
  return a < b ? a : b;
}

static double max2(double a, double b) {
  return a > b ? a : b;
}

static double abs1(double a) {
  return a < 0 ? -a : a;
}

typedef struct shape {
  GSHSCENE_Primitive primitive;
  bool is_primitive;
  bool empty;                      ///< The region has no area: nothing gets through.
  const GVEC_Svg_Path_Segment * segments;
  size_t segment_count;
  double * points;
  size_t point_count;
  GSHGEOM_Fill_Rule rule;
  double ox, oy;                   ///< Where a `path()` is placed: the reference box's origin.
} shape;

static parse_status circle(cur * c, const box * b, shape * out) {
  double basis = gmath_sqrt((b->w * b->w + b->h * b->h) / 2.0);
  side_mode mode = SIDE_CLOSEST;
  double radius = 0;
  if (next_is_word(c)) {
    cur save = *c;
    char w[16];
    if (!word(c, w, sizeof w)) {
      return PARSE_INVALID;
    }
    if (!strcmp(w, "closest-side")) {
      mode = SIDE_CLOSEST;
    }
    else if (!strcmp(w, "farthest-side")) {
      mode = SIDE_FARTHEST;
    }
    else {
      *c = save; /* `at`, or something invalid that the end test catches. */
    }
  }
  else if (!at_end(c)) {
    lp_status s = lp(c, basis, &radius);
    if (s == LP_REFUSE) {
      return PARSE_REFUSED;
    }
    if (s == LP_OK) {
      if (radius < 0) {
        return PARSE_INVALID;
      }
      mode = SIDE_NONE;
    }
  }
  double cx = b->x + b->w / 2, cy = b->y + b->h / 2;
  if (next_is_word(c)) {
    cur save = *c;
    char w[16];
    if (word(c, w, sizeof w) && !strcmp(w, "at")) {
      parse_status p = position(c, b, &cx, &cy);
      if (p != PARSE_OK) {
        return p;
      }
    }
    else {
      *c = save;
      return PARSE_INVALID;
    }
  }
  if (!at_end(c)) {
    return PARSE_INVALID;
  }
  if (mode != SIDE_NONE) {
    double l = abs1(cx - b->x), r = abs1(b->x + b->w - cx), t = abs1(cy - b->y), bt = abs1(b->y + b->h - cy);
    radius = mode == SIDE_CLOSEST ? min2(min2(l, r), min2(t, bt)) : max2(max2(l, r), max2(t, bt));
  }
  if (!(radius > 0)) {
    out->empty = true;
    return PARSE_OK;
  }
  memset(&out->primitive, 0, sizeof out->primitive);
  out->primitive.kind = GSHSCENE_PRIMITIVE_ELLIPSE;
  out->primitive.cx = cx;
  out->primitive.cy = cy;
  out->primitive.rx = radius;
  out->primitive.ry = radius;
  out->is_primitive = true;
  return PARSE_OK;
}

/* One radius of ellipse(): a length-percentage or a side keyword; `*present` is false when the next thing is neither. */
static parse_status radius_of(cur * c, double basis, side_mode * mode, double * r, bool * present) {
  *present = false;
  if (next_is_word(c)) {
    cur save = *c;
    char w[16];
    if (!word(c, w, sizeof w)) {
      return PARSE_INVALID;
    }
    if (!strcmp(w, "closest-side") || !strcmp(w, "farthest-side")) {
      *mode = !strcmp(w, "closest-side") ? SIDE_CLOSEST : SIDE_FARTHEST;
      *present = true;
      return PARSE_OK;
    }
    *c = save;
    return PARSE_OK;
  }
  if (at_end(c)) {
    return PARSE_OK;
  }
  lp_status s = lp(c, basis, r);
  if (s == LP_REFUSE) {
    return PARSE_REFUSED;
  }
  if (s == LP_OK) {
    if (*r < 0) {
      return PARSE_INVALID;
    }
    *mode = SIDE_NONE;
    *present = true;
  }
  return PARSE_OK;
}

static parse_status ellipse(cur * c, const box * b, shape * out) {
  side_mode mx = SIDE_CLOSEST, my = SIDE_CLOSEST;
  double rx = 0, ry = 0;
  bool px, py;
  parse_status ps = radius_of(c, b->w, &mx, &rx, &px);
  if (ps != PARSE_OK) {
    return ps;
  }
  if (px) {
    ps = radius_of(c, b->h, &my, &ry, &py);
    if (ps != PARSE_OK) {
      return ps;
    }
    if (!py) {
      return PARSE_INVALID; /* One radius is not a form of ellipse(). */
    }
  }
  double cx = b->x + b->w / 2, cy = b->y + b->h / 2;
  if (next_is_word(c)) {
    char w[16];
    if (!word(c, w, sizeof w) || strcmp(w, "at")) {
      return PARSE_INVALID;
    }
    ps = position(c, b, &cx, &cy);
    if (ps != PARSE_OK) {
      return ps;
    }
  }
  if (!at_end(c)) {
    return PARSE_INVALID;
  }
  double l = abs1(cx - b->x), r = abs1(b->x + b->w - cx), t = abs1(cy - b->y), bt = abs1(b->y + b->h - cy);
  if (mx == SIDE_CLOSEST) {
    rx = min2(l, r);
  }
  else if (mx == SIDE_FARTHEST) {
    rx = max2(l, r);
  }
  if (my == SIDE_CLOSEST) {
    ry = min2(t, bt);
  }
  else if (my == SIDE_FARTHEST) {
    ry = max2(t, bt);
  }
  if (!(rx > 0) || !(ry > 0)) {
    out->empty = true;
    return PARSE_OK;
  }
  memset(&out->primitive, 0, sizeof out->primitive);
  out->primitive.kind = GSHSCENE_PRIMITIVE_ELLIPSE;
  out->primitive.cx = cx;
  out->primitive.cy = cy;
  out->primitive.rx = rx;
  out->primitive.ry = ry;
  out->is_primitive = true;
  return PARSE_OK;
}

/* One to four length-percentages of the shorthand forms of CSS (top, right, bottom, left; or the corners): returns the count. */
static parse_status shorthand(cur * c, double basis_a, double basis_b, double v[4], int * count, bool nonneg) {
  *count = 0;
  while (*count < 4) {
    /* The first and third values are along the first basis, the second and fourth along the second. */
    double basis = (*count % 2 == 0) ? basis_a : basis_b;
    cur save = *c;
    lp_status s = lp(c, basis, &v[*count]);
    if (s == LP_REFUSE) {
      return PARSE_REFUSED;
    }
    if (s != LP_OK) {
      *c = save;
      break;
    }
    if (nonneg && v[*count] < 0) {
      return PARSE_INVALID;
    }
    (*count)++;
  }
  return *count == 0 ? PARSE_INVALID : PARSE_OK;
}

static void expand4(const double in[4], int count, double out[4]) {
  switch (count) {
  case 1:
    out[0] = out[1] = out[2] = out[3] = in[0];
    break;
  case 2:
    out[0] = out[2] = in[0];
    out[1] = out[3] = in[1];
    break;
  case 3:
    out[0] = in[0];
    out[1] = out[3] = in[1];
    out[2] = in[2];
    break;
  default:
    memcpy(out, in, 4 * sizeof(double));
    break;
  }
}

/* The rectangle x, y, w, h of the reference box `b`, with the corner radii after an optional `round` (`inset()`; the style engine computes `rect()` and `xywh()` to it). */
static parse_status rounded_rect(cur * c, const box * b, double x, double y, double w, double h, shape * out) {
  double hr[4] = {0, 0, 0, 0}, vr[4] = {0, 0, 0, 0};
  if (next_is_word(c)) {
    char kw[16];
    parse_status s;
    if (!word(c, kw, sizeof kw) || strcmp(kw, "round")) {
      return PARSE_INVALID;
    }
    double h_raw[4], v_raw[4];
    int hc, vc;
    /* Corner radii: top-left, top-right, bottom-right, bottom-left; the first set is horizontal, the second (after `/`) vertical. */
    cur radii = *c;
    s = shorthand(c, b->w, b->w, h_raw, &hc, true);
    if (s != PARSE_OK) {
      return s;
    }
    if (eat(c, '/')) {
      s = shorthand(c, b->h, b->h, v_raw, &vc, true);
    }
    else {
      /* Without `/` each corner is circular, and a percentage is of the height for the vertical radius: read the values again. */
      cur end = *c;
      s = shorthand(&radii, b->h, b->h, v_raw, &vc, true);
      *c = end;
    }
    if (s != PARSE_OK) {
      return s;
    }
    expand4(h_raw, hc, hr);
    expand4(v_raw, vc, vr);
  }
  if (!at_end(c)) {
    return PARSE_INVALID;
  }
  if (!at_end(c)) {
    return PARSE_INVALID;
  }
  if (!(w > 0) || !(h > 0)) {
    out->empty = true;
    return PARSE_OK;
  }
  /* CSS Backgrounds 5.5: when two radii on one side add up to more than the side, all of them are scaled by one factor. */
  double f = 1;
  double top = hr[0] + hr[1], bottom = hr[3] + hr[2], left = vr[0] + vr[3], right = vr[1] + vr[2];
  if (top > w) {
    f = min2(f, w / top);
  }
  if (bottom > w) {
    f = min2(f, w / bottom);
  }
  if (left > h) {
    f = min2(f, h / left);
  }
  if (right > h) {
    f = min2(f, h / right);
  }
  memset(&out->primitive, 0, sizeof out->primitive);
  out->primitive.x = x;
  out->primitive.y = y;
  out->primitive.w = w;
  out->primitive.h = h;
  bool round_any = false;
  for (int i = 0; i < 4; i++) {
    out->primitive.r[i].rx = hr[i] * f;
    out->primitive.r[i].ry = vr[i] * f;
    round_any = round_any || (hr[i] > 0 && vr[i] > 0);
  }
  out->primitive.kind = round_any ? GSHSCENE_PRIMITIVE_ROUNDED_RECT : GSHSCENE_PRIMITIVE_RECT;
  out->is_primitive = true;
  return PARSE_OK;
}

static parse_status inset(cur * c, const box * b, shape * out) {
  double raw[4], sides[4];
  int count;
  /* top, right, bottom, left: the first and third are heights, the second and fourth widths. */
  const cur start = *c;
  parse_status s = shorthand(c, b->h, b->w, raw, &count, false);
  if (s != PARSE_OK) {
    return s;
  }
  expand4(raw, count, sides);
  if (count == 1) {
    /* One value is all four sides, and the left and the right take a percentage of the width, not of the height the first value was read against. */
    cur again = start;
    double across;
    if (lp(&again, b->w, &across) != LP_OK) {
      return PARSE_INVALID;
    }
    sides[1] = sides[3] = across;
  }
  return rounded_rect(c, b, b->x + sides[3], b->y + sides[0], b->w - sides[3] - sides[1], b->h - sides[0] - sides[2], out);
}

static bool fill_rule_word(cur * c, GSHGEOM_Fill_Rule * rule) {
  cur save = *c;
  char w[16];
  if (next_is_word(c) && word(c, w, sizeof w)) {
    if (!strcmp(w, "nonzero") || !strcmp(w, "evenodd")) {
      if (eat(c, ',')) {
        *rule = !strcmp(w, "evenodd") ? GSHGEOM_FILL_EVEN_ODD : GSHGEOM_FILL_NONZERO;
        return true;
      }
    }
  }
  *c = save;
  return false;
}

static parse_status polygon(gvec_lw_ctx * ctx, cur * c, const box * b, shape * out) {
  out->rule = GSHGEOM_FILL_NONZERO;
  fill_rule_word(c, &out->rule);
  size_t capacity = 8, n = 0;
  double * pts = gvec_arena_array(&ctx->arena, capacity * 2, sizeof(double), sizeof(double));
  if (!pts) {
    return PARSE_REFUSED;
  }
  for (;;) {
    double x, y;
    lp_status sx = lp(c, b->w, &x);
    if (sx == LP_REFUSE) {
      return PARSE_REFUSED;
    }
    lp_status sy = sx == LP_OK ? lp(c, b->h, &y) : LP_NO;
    if (sy == LP_REFUSE) {
      return PARSE_REFUSED;
    }
    if (sx != LP_OK || sy != LP_OK) {
      return PARSE_INVALID;
    }
    if (n == capacity) {
      double * bigger = gvec_arena_array(&ctx->arena, capacity * 4, sizeof(double), sizeof(double));
      if (!bigger) {
        return PARSE_REFUSED;
      }
      memcpy(bigger, pts, n * 2 * sizeof(double));
      pts = bigger;
      capacity *= 2;
    }
    pts[2 * n] = b->x + x;
    pts[2 * n + 1] = b->y + y;
    n++;
    if (eat(c, ',')) {
      continue;
    }
    break;
  }
  if (!at_end(c)) {
    return PARSE_INVALID;
  }
  out->points = pts;
  out->point_count = n;
  return PARSE_OK;
}

static parse_status path_from_text(gvec_lw_ctx * ctx, const char * start, size_t n, const box * b, shape * out);

static parse_status path_function(gvec_lw_ctx * ctx, cur * c, const box * b, shape * out) {
  out->rule = GSHGEOM_FILL_NONZERO;
  fill_rule_word(c, &out->rule);
  ws(c);
  if (c->p >= c->end || (*c->p != '"' && *c->p != '\'')) {
    return PARSE_INVALID;
  }
  char quote = *c->p++;
  const char * start = c->p;
  while (c->p < c->end && *c->p != quote) {
    c->p += *c->p == '\\' && c->end - c->p > 1 ? 2 : 1;
  }
  if (c->p >= c->end) {
    return PARSE_INVALID;
  }
  size_t n = (size_t) (c->p - start);
  c->p++;
  if (!at_end(c)) {
    return PARSE_INVALID;
  }
  if (!gvec_svg_css_string(&ctx->arena, start, n, &start, &n)) {
    return PARSE_REFUSED;
  }
  return path_from_text(ctx, start, n, b, out);
}

/* Path data `text` (`n` bytes), its coordinates from the reference box's top left corner, as the shape's segments. */
static parse_status path_from_text(gvec_lw_ctx * ctx, const char * start, size_t n, const box * b, shape * out) {
  gvec_svg_parse_context pc;
  memset(&pc, 0, sizeof pc);
  pc.arena = &ctx->arena;
  pc.allocator = ctx->allocator;
  pc.max_list_items = ctx->document->limits.max_list_items;
  pc.max_path_segments = ctx->document->limits.max_path_segments;
  gvec_svg_path parsed;
  gvec_svg_parse_error err;
  gvec_svg_parse_status st = gvec_svg_parse_path(start, n, &pc, &parsed, &err);
  if (st == GVEC_SVG_PARSE_OOM) {
    return PARSE_REFUSED;
  }
  if (st == GVEC_SVG_PARSE_INVALID || parsed.segment_count == 0) {
    return PARSE_INVALID;
  }
  out->segments = parsed.segments;
  out->segment_count = parsed.segment_count;
  out->ox = b->x;
  out->oy = b->y;
  return PARSE_OK;
}

/* The text of the number `v`, appended to `*w` (which has room), with a space before it. */
static void put_number(char ** w, double v) {
  char text[GVEC_SVG_NUMBER_TEXT];
  const size_t n = gvec_svg_format_number(text, v, 9);
  *(*w)++ = ' ';
  memcpy(*w, text, n + 1);
  *w += n;
}

/* `to` or `by`: true for `by` (relative). */
static bool to_or_by(cur * c, bool * by, parse_status * bad) {
  char w[8];
  *bad = PARSE_OK;
  if (!word(c, w, sizeof w) || (strcmp(w, "to") && strcmp(w, "by"))) {
    *bad = PARSE_INVALID;
    return false;
  }
  *by = !strcmp(w, "by");
  return true;
}

/* A coordinate pair, the x along the box's width and the y along its height, appended as path data. */
static parse_status pair(cur * c, const box * b, char ** w) {
  double x, y;
  lp_status s = lp(c, b->w, &x);
  if (s == LP_OK) {
    s = lp(c, b->h, &y);
  }
  if (s == LP_REFUSE) {
    return PARSE_REFUSED;
  }
  if (s != LP_OK) {
    return PARSE_INVALID;
  }
  put_number(w, x);
  put_number(w, y);
  return PARSE_OK;
}

/* An angle for `rotate`, in degrees. */
static parse_status angle_deg(cur * c, double * out) {
  ws(c);
  const char * q = c->p;
  while (q < c->end && !gvec_svg_is_wsp((unsigned char) *q) && *q != ',' && *q != ')') {
    q++;
  }
  GVEC_Svg_Length angle;
  gvec_svg_parse_error err;
  if (q == c->p || gvec_svg_parse_angle(c->p, (size_t) (q - c->p), &angle, &err) != GVEC_SVG_PARSE_OK) {
    return PARSE_INVALID;
  }
  *out = gvec_svg_angle_degrees(&angle);
  c->p = q;
  return PARSE_OK;
}

/* `shape([<fill-rule>] from <pair>, <command>, ...)` (CSS Shapes 2): written as the path data it stands for, with the coordinates from the
 * reference box's top left corner. A `by` is a relative command, and a curve's control points are relative to the start of the command. */
static parse_status shape_function(gvec_lw_ctx * ctx, cur * c, const box * b, shape * out) {
  out->rule = GSHGEOM_FILL_NONZERO;
  char word_buf[16];
  cur save = *c;
  if (next_is_word(c) && word(c, word_buf, sizeof word_buf)) {
    if (!strcmp(word_buf, "nonzero") || !strcmp(word_buf, "evenodd")) {
      out->rule = !strcmp(word_buf, "evenodd") ? GSHGEOM_FILL_EVEN_ODD : GSHGEOM_FILL_NONZERO;
    }
    else {
      *c = save;
    }
  }
  if (!word(c, word_buf, sizeof word_buf) || strcmp(word_buf, "from")) {
    return PARSE_INVALID;
  }
  size_t room = (size_t) (c->end - c->p) * 40 + 64;
  char * text = gvec_arena_alloc(&ctx->arena, room, 1);
  if (!text) {
    return PARSE_REFUSED;
  }
  char * w = text;
  *w++ = 'M';
  parse_status st = pair(c, b, &w);
  if (st != PARSE_OK) {
    return st;
  }
  while (!at_end(c)) {
    if (!eat(c, ',')) {
      return PARSE_INVALID;
    }
    char cmd[8];
    if (!word(c, cmd, sizeof cmd)) {
      return PARSE_INVALID;
    }
    bool by = false;
    if (!strcmp(cmd, "close")) {
      *w++ = 'Z';
      continue;
    }
    if (!to_or_by(c, &by, &st)) {
      return st;
    }
    if (!strcmp(cmd, "move") || !strcmp(cmd, "line")) {
      *w++ = !strcmp(cmd, "move") ? (by ? 'm' : 'M') : (by ? 'l' : 'L');
      st = pair(c, b, &w);
    }
    else if (!strcmp(cmd, "hline") || !strcmp(cmd, "vline")) {
      const bool horizontal = !strcmp(cmd, "hline");
      double v;
      /* The keywords of an axis (`left`, `right`, `center`, `x-start`...) are positions the style engine has already made percentages of the box, so a
       * word here is not a length and is refused with the rest. */
      lp_status ls = lp(c, horizontal ? b->w : b->h, &v);
      if (ls == LP_REFUSE) {
        return PARSE_REFUSED;
      }
      if (ls != LP_OK) {
        return PARSE_INVALID;
      }
      *w++ = horizontal ? (by ? 'h' : 'H') : (by ? 'v' : 'V');
      put_number(&w, v);
      st = PARSE_OK;
    }
    else if (!strcmp(cmd, "curve")) {
      char * mark = w;
      *w++ = by ? 'c' : 'C'; /* rewritten to a quadratic when there is one control point */
      char * coords = w;
      st = pair(c, b, &w); /* the end point: moved after the controls below */
      if (st != PARSE_OK) {
        return st;
      }
      char * end_text = gvec_arena_alloc(&ctx->arena, (size_t) (w - coords) + 1, 1);
      if (!end_text) {
        return PARSE_REFUSED;
      }
      memcpy(end_text, coords, (size_t) (w - coords));
      end_text[w - coords] = 0;
      w = coords;
      if (!word(c, word_buf, sizeof word_buf) || strcmp(word_buf, "with")) {
        return PARSE_INVALID;
      }
      st = pair(c, b, &w);
      if (st != PARSE_OK) {
        return st;
      }
      if (eat(c, '/')) {
        st = pair(c, b, &w);
        if (st != PARSE_OK) {
          return st;
        }
      }
      else {
        *mark = by ? 'q' : 'Q';
      }
      w += sprintf(w, "%s", end_text);
      st = PARSE_OK;
    }
    else if (!strcmp(cmd, "smooth")) {
      char * mark = w;
      *w++ = by ? 't' : 'T';
      char * coords = w;
      st = pair(c, b, &w);
      if (st != PARSE_OK) {
        return st;
      }
      cur look = *c;
      if (next_is_word(&look) && word(&look, word_buf, sizeof word_buf) && !strcmp(word_buf, "with")) {
        *c = look;
        char * end_text = gvec_arena_alloc(&ctx->arena, (size_t) (w - coords) + 1, 1);
        if (!end_text) {
          return PARSE_REFUSED;
        }
        memcpy(end_text, coords, (size_t) (w - coords));
        end_text[w - coords] = 0;
        w = coords;
        *mark = by ? 's' : 'S';
        st = pair(c, b, &w);
        if (st != PARSE_OK) {
          return st;
        }
        w += sprintf(w, "%s", end_text);
      }
      st = PARSE_OK;
    }
    else if (!strcmp(cmd, "arc")) {
      char * coords = w + 1;
      *w++ = by ? 'a' : 'A';
      char * pair_start = w;
      st = pair(c, b, &w);
      if (st != PARSE_OK) {
        return st;
      }
      (void) coords;
      char * end_text = gvec_arena_alloc(&ctx->arena, (size_t) (w - pair_start) + 1, 1);
      if (!end_text) {
        return PARSE_REFUSED;
      }
      memcpy(end_text, pair_start, (size_t) (w - pair_start));
      end_text[w - pair_start] = 0;
      w = pair_start;
      if (!word(c, word_buf, sizeof word_buf) || strcmp(word_buf, "of")) {
        return PARSE_INVALID;
      }
      const double diagonal = sqrt((b->w * b->w + b->h * b->h) / 2);
      double rx, ry;
      lp_status ls = lp(c, diagonal, &rx);
      if (ls == LP_REFUSE) {
        return PARSE_REFUSED;
      }
      if (ls != LP_OK || rx < 0) {
        return PARSE_INVALID;
      }
      cur before = *c;
      ls = lp(c, diagonal, &ry);
      if (ls == LP_REFUSE) {
        return PARSE_REFUSED;
      }
      if (ls != LP_OK) {
        *c = before;
        ry = rx;
      }
      else if (ry < 0) {
        return PARSE_INVALID;
      }
      int sweep = 0, large = 0;
      double rotate = 0;
      while (!at_end(c) && next_is_word(c)) {
        cur here = *c;
        word(c, word_buf, sizeof word_buf);
        if (!strcmp(word_buf, "cw")) {
          sweep = 1;
        }
        else if (!strcmp(word_buf, "ccw")) {
          sweep = 0;
        }
        else if (!strcmp(word_buf, "large")) {
          large = 1;
        }
        else if (!strcmp(word_buf, "small")) {
          large = 0;
        }
        else if (!strcmp(word_buf, "rotate")) {
          st = angle_deg(c, &rotate);
          if (st != PARSE_OK) {
            return st;
          }
        }
        else {
          *c = here;
          return PARSE_INVALID;
        }
      }
      put_number(&w, rx);
      put_number(&w, ry);
      put_number(&w, rotate);
      w += sprintf(w, " %d %d", large, sweep);
      w += sprintf(w, "%s", end_text);
      st = PARSE_OK;
    }
    else {
      return PARSE_INVALID;
    }
    if (st != PARSE_OK) {
      return st;
    }
  }
  *w = 0;
  return path_from_text(ctx, text, (size_t) (w - text), b, out);
}

//-----------------------------------------------------------------------------
// The reference box
//-----------------------------------------------------------------------------

typedef enum box_kind { BOX_FILL, BOX_STROKE, BOX_VIEW } box_kind;

static bool is_geometry(GVEC_Svg_Kind kind) {
  return kind == GVEC_SVG_KIND_PATH || kind == GVEC_SVG_KIND_POLYGON || kind == GVEC_SVG_KIND_POLYLINE || kind == GVEC_SVG_KIND_LINE ||
      kind == GVEC_SVG_KIND_RECT || kind == GVEC_SVG_KIND_CIRCLE || kind == GVEC_SVG_KIND_ELLIPSE;
}

typedef enum box_status { BOX_OK, BOX_NONE, BOX_REFUSED, BOX_ERROR } box_status;

static box_status reference_box(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, box_kind kind, box * out, GVEC_Result * result) {
  const GVEC_Svg_Element * e = gvec_svg_instance_element(inst);
  *result = GVEC_OK;
  if (kind == BOX_VIEW) {
    /* The box is at the origin of the coordinate system the `viewBox` makes, whatever its own `min-x` and `min-y`, and of its width and height (CSS
     * Masking 1, `view-box`). */
    double w, h;
    gvec_svg_instance_viewport(inst, &w, &h);
    out->x = out->y = 0;
    out->w = w;
    out->h = h;
    return BOX_OK;
  }
  if (!is_geometry(gvec_svg_element_kind(e))) {
    /* A group, a `use`, a nested `svg`, a `switch`, a `text`, an image (its viewport; it is never stroked): the box of what it draws, with the strokes when the keyword says the stroke box. */
    GSHGEOM_Bounds inner;
    bool known;
    inner.empty = 1;
    const bool saved = ctx->box_stroke;
    ctx->box_stroke = kind == BOX_STROKE;
    *result = gvec_lw_inner_box(ctx, inst, &inner, &known);
    ctx->box_stroke = saved;
    if (*result != GVEC_OK) {
      return BOX_ERROR;
    }
    if (!known) {
      return BOX_REFUSED; /* it holds what is not measured (a foreignObject) */
    }
    if (inner.empty) {
      return BOX_NONE;
    }
    out->x = inner.min.x;
    out->y = inner.min.y;
    out->w = inner.max.x - inner.min.x;
    out->h = inner.max.y - inner.min.y;
    return BOX_OK;
  }
  gvec_lw_geometry geometry;
  const GSHSCENE_Resource * resource = NULL;
  bool usable;
  GVEC_Result r = gvec_lw_centerline_of(ctx, inst, &geometry, &resource, &usable);
  if (r != GVEC_OK || !usable) {
    *result = r;
    return r != GVEC_OK ? BOX_ERROR : BOX_NONE;
  }
  GSHGEOM_Bounds bounds;
  if (geometry == GVEC_LW_GEOMETRY_LIMIT) {
    return BOX_REFUSED;
  }
  if (geometry != GVEC_LW_GEOMETRY_PATH || gshgeom_path_bounds(gshscene_resource_path(resource), &bounds) != GSHGEOM_OK || bounds.empty) {
    return BOX_NONE; /* The element draws nothing, so what clips it does not matter. */
  }
  if (kind == BOX_STROKE) {
    gvec_lw_stroke stroke;
    GSHGEOM_Map own;
    if (gshgeom_map_identity(2, &own) != GSHGEOM_OK) {
      *result = GVEC_ERR_INTERNAL;
      return BOX_ERROR;
    }
    r = gvec_lw_stroke_of(ctx, inst, &own, &stroke); /* whether there is one: gvec_lw_stroke_bounds() reads it where the shape is */
    if (r != GVEC_OK) {
      *result = r;
      return BOX_ERROR;
    }
    if (stroke.decision == GVEC_LW_PAINT_REFUSED) {
      return BOX_ERROR; /* Refused already, and reported. */
    }
    if (stroke.decision == GVEC_LW_PAINT_DRAW) {
      /* The stroke's box is the bounds of the stroker's outline: the geometry's box widened by half the width on every side for a
       * rectangle, a circle and an ellipse, and past that where a join (a miter at a sharp angle) or a cap (a square one on a slanted line)
       * reaches. */
      GSHGEOM_Map identity;
      bool stroked;
      if (gshgeom_map_identity(2, &identity) != GSHGEOM_OK) {
        *result = GVEC_ERR_INTERNAL;
        return BOX_ERROR;
      }
      r = gvec_lw_stroke_bounds(ctx, inst, resource, &identity, &bounds, &stroked);
      if (r != GVEC_OK) {
        *result = r;
        return BOX_ERROR;
      }
      if (!stroked) {
        return BOX_REFUSED;
      }
    }
  }
  out->x = bounds.min.x;
  out->y = bounds.min.y;
  out->w = bounds.max.x - bounds.min.x;
  out->h = bounds.max.y - bounds.min.y;
  return BOX_OK;
}

//-----------------------------------------------------------------------------
// Entry
//-----------------------------------------------------------------------------

static bool box_word(const char * w, size_t n, box_kind * kind) {
  struct {
    const char * name;
    box_kind kind;
  } const words[] = {{"fill-box", BOX_FILL}, {"content-box", BOX_FILL}, {"padding-box", BOX_FILL}, {"stroke-box", BOX_STROKE},
      {"border-box", BOX_STROKE}, {"margin-box", BOX_STROKE}, {"view-box", BOX_VIEW}};
  for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
    if (strlen(words[i].name) == n && !strncmp(words[i].name, w, n)) {
      *kind = words[i].kind;
      return true;
    }
  }
  return false;
}

static GVEC_Result refused(const char * why, gvec_lw_shape * out) {
  out->kind = GVEC_LW_SHAPE_REFUSED;
  out->why = why;
  return GVEC_OK;
}

GVEC_Result gvec_lw_basic_shape(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const char * text, gvec_lw_shape * out) {
  memset(out, 0, sizeof *out);
  out->kind = GVEC_LW_SHAPE_INVALID;
  cur c = {text, text + strlen(text)};
  box_kind bk = BOX_STROKE;
  bool have_box = false;
  const char * fn = NULL;
  size_t fn_length = 0;
  const char * args = NULL;
  size_t args_length = 0;
  /* The value is a shape function and a box keyword in either order. */
  while (!at_end(&c)) {
    const char * start = c.p;
    while (c.p < c.end && (is_letter(*c.p) || *c.p == '-')) {
      c.p++;
    }
    size_t n = (size_t) (c.p - start);
    if (n == 0) {
      return GVEC_OK; /* Not a shape: invalid, so as if not specified. */
    }
    if (c.p < c.end && *c.p == '(') {
      if (fn) {
        return GVEC_OK;
      }
      fn = start;
      fn_length = n;
      c.p++;
      args = c.p;
      char quote = 0;
      int depth = 0; /* `calc()` inside the arguments has parentheses of its own. */
      while (c.p < c.end && (quote || depth > 0 || *c.p != ')')) {
        if (quote) {
          quote = *c.p == quote ? 0 : quote;
        }
        else if (*c.p == '"' || *c.p == '\'') {
          quote = *c.p;
        }
        else if (*c.p == '(') {
          depth++;
        }
        else if (*c.p == ')') {
          depth--;
        }
        c.p++;
      }
      if (c.p >= c.end) {
        return GVEC_OK;
      }
      args_length = (size_t) (c.p - args);
      c.p++;
    }
    else {
      box_kind k;
      if (have_box || !box_word(start, n, &k)) {
        return GVEC_OK;
      }
      bk = k;
      have_box = true;
    }
  }
  if (!fn) {
    return GVEC_OK;
  }
  enum { F_CIRCLE, F_ELLIPSE, F_INSET, F_POLYGON, F_PATH, F_SHAPE } which;
  if (fn_length == 6 && !strncmp(fn, "circle", 6)) {
    which = F_CIRCLE;
  }
  else if (fn_length == 7 && !strncmp(fn, "ellipse", 7)) {
    which = F_ELLIPSE;
  }
  else if (fn_length == 5 && !strncmp(fn, "inset", 5)) {
    which = F_INSET;
  }
  else if (fn_length == 7 && !strncmp(fn, "polygon", 7)) {
    which = F_POLYGON;
  }
  else if (fn_length == 4 && !strncmp(fn, "path", 4)) {
    which = F_PATH;
  }
  else if (fn_length == 5 && !strncmp(fn, "shape", 5)) {
    which = F_SHAPE;
  }
  else {
    return GVEC_OK;
  }
  box ref;
  GVEC_Result result;
  box_status bs = reference_box(ctx, inst, bk, &ref, &result);
  if (bs == BOX_ERROR) {
    out->kind = GVEC_LW_SHAPE_ERROR;
    return result;
  }
  if (bs == BOX_REFUSED) {
    return refused("the reference box of a clip-path shape is not one this lowering has for the element", out);
  }
  if (bs == BOX_NONE) {
    out->kind = GVEC_LW_SHAPE_NONE;
    return GVEC_OK;
  }
  shape s;
  memset(&s, 0, sizeof s);
  s.rule = GSHGEOM_FILL_NONZERO;
  cur a = {args, args + args_length};
  parse_status ps;
  switch (which) {
  case F_CIRCLE:
    ps = circle(&a, &ref, &s);
    break;
  case F_ELLIPSE:
    ps = ellipse(&a, &ref, &s);
    break;
  case F_INSET:
    ps = inset(&a, &ref, &s);
    break;
  case F_SHAPE:
    ps = shape_function(ctx, &a, &ref, &s);
    break;
  case F_POLYGON:
    ps = polygon(ctx, &a, &ref, &s);
    break;
  default:
    ps = path_function(ctx, &a, &ref, &s);
    break;
  }
  if (ps == PARSE_REFUSED) {
    return refused("a length of a clip-path shape needs the font or the window, or the value is not read", out);
  }
  if (ps == PARSE_INVALID) {
    return GVEC_OK;
  }
  if (s.empty) {
    out->kind = GVEC_LW_SHAPE_ALL;
    return GVEC_OK;
  }
  gvec_lw_geometry geometry = GVEC_LW_GEOMETRY_LIMIT;
  const GSHSCENE_Resource * resource = NULL;
  if (s.is_primitive) {
    GSHSCENE_Result g = gshscene_store_intern_primitive(ctx->store, &s.primitive, &resource);
    if (g == GSHSCENE_ERR_OOM) {
      return GVEC_ERR_OOM;
    }
    if (g == GSHSCENE_OK) {
      GVEC_Result held = gvec_lw_hold(ctx, resource);
      if (held != GVEC_OK) {
        return held;
      }
      geometry = GVEC_LW_GEOMETRY_PATH;
    }
  }
  else if (s.segments) {
    GVEC_Result r = gvec_lw_segments_path(ctx, s.segments, s.segment_count, &geometry, &resource);
    if (r != GVEC_OK) {
      return r;
    }
  }
  else {
    GVEC_Result r = gvec_lw_points_path(ctx, s.points, 2 * s.point_count, &geometry, &resource);
    if (r != GVEC_OK) {
      return r;
    }
  }
  if (geometry == GVEC_LW_GEOMETRY_LIMIT) {
    return refused("the clip-path shape is past the range the waist can carry", out);
  }
  if (geometry != GVEC_LW_GEOMETRY_PATH) {
    out->kind = GVEC_LW_SHAPE_ALL; /* No area: nothing gets through. */
    return GVEC_OK;
  }
  out->kind = GVEC_LW_SHAPE_PATH;
  out->path = resource;
  out->rule = s.rule;
  out->ox = s.ox;
  out->oy = s.oy;
  return GVEC_OK;
}

//-----------------------------------------------------------------------------
// offset-path (Motion Path 1): where an element is put on its path
//-----------------------------------------------------------------------------

/* The computed value of `property` as text; NULL when it has none. */
static GVEC_Result offset_text(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, GVEC_Svg_Property property, const char ** out, bool * usable) {
  GVEC_Svg_Style_Value v;
  GVEC_Result r = gvec_lw_read_property(ctx, inst, property, GVEC_LOWER_STYLE, &v, usable);
  *out = r == GVEC_OK && *usable && v.kind == GVEC_SVG_STYLE_KEYWORD ? v.keyword : NULL;
  return r;
}

/* The distance from (x, y) along (dx, dy) to where the ray leaves the box; zero from outside it. */
static double offset_ray_sides(const box * b, double x, double y, double dx, double dy) {
  if (!(x >= b->x && x <= b->x + b->w && y >= b->y && y <= b->y + b->h)) {
    return 0;
  }
  double best = 1e30;
  if (dx > 0) {
    best = min2(best, (b->x + b->w - x) / dx);
  }
  if (dx < 0) {
    best = min2(best, (b->x - x) / dx);
  }
  if (dy > 0) {
    best = min2(best, (b->y + b->h - y) / dy);
  }
  if (dy < 0) {
    best = min2(best, (b->y - y) / dy);
  }
  return best;
}

/* A sine or cosine, with the rounding of a quarter turn taken off: a quarter turn is exact. */
static double offset_unit(double v) {
  return abs1(v) < 1e-12 ? 0 : v;
}

typedef struct offset_ray {
  double x, y, dx, dy, length;
  bool contain;
} offset_ray;

/* `ray(<angle> && <ray-size>? && contain? && [at <position>]?)` in the box `b`, from the offset starting position when it has one. */
static parse_status offset_ray_read(cur * c, const box * b, bool has_start, double sx, double sy, offset_ray * out) {
  double bearing = 0;
  char size[24] = "closest-side";
  bool has_at = false;
  memset(out, 0, sizeof *out);
  while (!at_end(c)) {
    if (next_is_word(c)) {
      char w[24];
      if (!word(c, w, sizeof w)) {
        return PARSE_INVALID;
      }
      if (!strcmp(w, "contain")) {
        out->contain = true;
      }
      else if (!strcmp(w, "at")) {
        parse_status p = position(c, b, &out->x, &out->y);
        if (p != PARSE_OK) {
          return p;
        }
        has_at = true;
      }
      else {
        memcpy(size, w, sizeof size);
      }
    }
    else if (angle_deg(c, &bearing) != PARSE_OK) {
      return PARSE_INVALID;
    }
  }
  if (!has_at) {
    out->x = has_start ? sx : b->x + b->w / 2;
    out->y = has_start ? sy : b->y + b->h / 2;
  }
  const double turn = bearing * 3.14159265358979323846 / 180.0;
  out->dx = offset_unit(gmath_sin(turn));
  out->dy = -offset_unit(gmath_cos(turn));
  const double l = abs1(out->x - b->x), r = abs1(b->x + b->w - out->x), t = abs1(out->y - b->y), u = abs1(b->y + b->h - out->y);
  if (!strcmp(size, "closest-side")) {
    out->length = min2(min2(l, r), min2(t, u));
  }
  else if (!strcmp(size, "farthest-side")) {
    out->length = max2(max2(l, r), max2(t, u));
  }
  else if (!strcmp(size, "closest-corner")) {
    out->length = gmath_hypot(min2(l, r), min2(t, u));
  }
  else if (!strcmp(size, "farthest-corner")) {
    out->length = gmath_hypot(max2(l, r), max2(t, u));
  }
  else if (!strcmp(size, "sides")) {
    out->length = offset_ray_sides(b, out->x, out->y, out->dx, out->dy);
  }
  else {
    return PARSE_INVALID;
  }
  return PARSE_OK;
}

/* The name of the function `value` holds, or NULL. */
static bool offset_has_function(const char * value, const char * name) {
  const char * at = strstr(value, name);
  return at && (at == value || at[-1] == ' ') && at[strlen(name)] == '(';
}

/*
 * The equivalent path of an `offset-path` that is no ray (Motion Path 1, 2.3), in the view box: a basic shape, the shape a `url()` names, or for a
 * `<coord-box>` alone the box's own rectangle. `*known` is false for what this does not read; a NULL `*path` with it true is the path of a URL that
 * names no shape, `m 0 0`.
 */
static GVEC_Result offset_geometry(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, const char * value, bool has_start, double sx, double sy,
    const GSHSCENE_Resource ** path, double * ox, double * oy, bool * known) {
  *path = NULL;
  *ox = *oy = 0;
  *known = false;
  const char * url = strstr(value, "url(");
  if (url) {
    const char * hash = url + 4;
    hash += *hash == '"' || *hash == '\'';
    if (*hash != '#') {
      return GVEC_OK; /* A shape of another document. */
    }
    hash++;
    size_t n = strcspn(hash, "\"')");
    char * id = gvec_realloc(ctx->allocator, NULL, n + 1);
    if (!id) {
      return GVEC_ERR_OOM;
    }
    memcpy(id, hash, n);
    id[n] = 0;
    const GVEC_Svg_Element * target = gvec_svg_find_by_id(ctx->document, id);
    gvec_free(ctx->allocator, id);
    *known = true;
    if (!target || !is_geometry(gvec_svg_element_kind(target))) {
      return GVEC_OK;
    }
    const GVEC_Svg_Instance * at;
    GVEC_Result r = gvec_lw_instance_of(ctx, target, &at);
    gvec_lw_geometry geometry = GVEC_LW_GEOMETRY_LIMIT;
    bool usable = false;
    if (r == GVEC_OK) {
      r = gvec_lw_centerline_of(ctx, at, &geometry, path, &usable);
    }
    if (r != GVEC_OK || !usable || geometry != GVEC_LW_GEOMETRY_PATH) {
      *path = NULL;
    }
    return r;
  }
  const bool round = offset_has_function(value, "circle") || offset_has_function(value, "ellipse");
  const bool shaped = round || offset_has_function(value, "inset") || offset_has_function(value, "polygon") || offset_has_function(value, "path") ||
      offset_has_function(value, "shape");
  if (!shaped && strchr(value, '(')) {
    return GVEC_OK;
  }
  /* The function alone, with the view box for its reference box: every `<coord-box>` of an SVG element is the view box. */
  const size_t length = strlen(value);
  char * text = gvec_realloc(ctx->allocator, NULL, length + 160);
  if (!text) {
    return GVEC_ERR_OOM;
  }
  if (!shaped) {
    strcpy(text, "inset(0) view-box");
  }
  else {
    const char * close = strrchr(value, ')');
    const size_t upto = (size_t) (close - value);
    const char * from = value;
    while (*from && *from != '(') {
      from++;
    }
    while (from > value && from[-1] != ' ') {
      from--;
    }
    int n = snprintf(text, length + 160, "%.*s", (int) (upto - (size_t) (from - value)), from);
    /* A circle or an ellipse with no centre of its own is centred on the offset starting position (Motion Path 1, 2.3). */
    if (round && has_start && !strstr(text, " at ") && !strstr(text, "(at ")) {
      char x[GVEC_SVG_NUMBER_TEXT], y[GVEC_SVG_NUMBER_TEXT];
      gvec_svg_format_number(x, sx, 9);
      gvec_svg_format_number(y, sy, 9);
      n += snprintf(text + n, length + 160 - (size_t) n, " at %spx %spx", x, y);
    }
    snprintf(text + n, length + 160 - (size_t) n, ") view-box");
  }
  gvec_lw_shape shape;
  GVEC_Result r = gvec_lw_basic_shape(ctx, inst, text, &shape);
  gvec_free(ctx->allocator, text);
  if (r != GVEC_OK) {
    return r;
  }
  if (shape.kind != GVEC_LW_SHAPE_PATH) {
    return GVEC_OK;
  }
  *path = shape.path;
  *ox = shape.ox;
  *oy = shape.oy;
  *known = true;
  return GVEC_OK;
}

GVEC_Result gvec_lw_offset_map(gvec_lw_ctx * ctx, const GVEC_Svg_Instance * inst, double rx, double ry, double rw, double rh, double ax, double ay,
    double bw, double bh, double out[6], bool * known) {
  *known = false;
  const char *value, *distance, *rotate, *anchor, *starting;
  bool usable;
  GVEC_Result r = offset_text(ctx, inst, GVEC_SVG_PROP_OFFSET_PATH, &value, &usable);
  if (r == GVEC_OK && usable) {
    r = offset_text(ctx, inst, GVEC_SVG_PROP_OFFSET_DISTANCE, &distance, &usable);
  }
  if (r == GVEC_OK && usable) {
    r = offset_text(ctx, inst, GVEC_SVG_PROP_OFFSET_ROTATE, &rotate, &usable);
  }
  if (r == GVEC_OK && usable) {
    r = offset_text(ctx, inst, GVEC_SVG_PROP_OFFSET_ANCHOR, &anchor, &usable);
  }
  if (r == GVEC_OK && usable) {
    r = offset_text(ctx, inst, GVEC_SVG_PROP_OFFSET_POSITION, &starting, &usable);
  }
  if (r != GVEC_OK || !usable || !value || !distance || !rotate || !anchor || !starting) {
    return r;
  }
  box view = {0, 0, 0, 0};
  gvec_svg_instance_viewport(inst, &view.w, &view.h);
  const box reference = {rx, ry, rw, rh};
  if (strcmp(anchor, "auto")) {
    cur c = {anchor, anchor + strlen(anchor)};
    if (position(&c, &reference, &ax, &ay) != PARSE_OK || !at_end(&c)) {
      return GVEC_OK;
    }
  }
  bool has_start = false;
  double sx = 0, sy = 0;
  if (!strcmp(starting, "auto")) {
    has_start = true; /* The element's own place: where its anchor already is. */
    sx = ax;
    sy = ay;
  }
  else if (strcmp(starting, "normal")) {
    cur c = {starting, starting + strlen(starting)};
    if (position(&c, &view, &sx, &sy) != PARSE_OK || !at_end(&c)) {
      return GVEC_OK;
    }
    has_start = true;
  }
  /* offset-rotate: an angle, after `auto` the path's direction there. */
  bool follow = false;
  double turn = 0;
  {
    cur c = {rotate, rotate + strlen(rotate)};
    while (!at_end(&c)) {
      char w[16];
      double deg;
      if (next_is_word(&c)) {
        if (!word(&c, w, sizeof w)) {
          return GVEC_OK;
        }
        follow = follow || !strcmp(w, "auto") || !strcmp(w, "reverse");
        turn += !strcmp(w, "reverse") ? 180 : 0;
      }
      else if (angle_deg(&c, &deg) == PARSE_OK) {
        turn += deg;
      }
      else {
        return GVEC_OK;
      }
    }
  }
  double x = 0, y = 0, tx = 1, ty = 0, d = 0;
  cur dc = {distance, distance + strlen(distance)};
  if (offset_has_function(value, "ray")) {
    const char * open = strstr(value, "ray(") + 4;
    int depth = 0;
    const char * close = open;
    while (*close && (depth > 0 || *close != ')')) {
      depth += *close == '(' ? 1 : *close == ')' ? -1 : 0;
      close++;
    }
    cur c = {open, close};
    offset_ray ray;
    if (offset_ray_read(&c, &view, has_start, sx, sy, &ray) != PARSE_OK) {
      return GVEC_OK;
    }
    if (ray.contain) {
      ray.length = max2(ray.length - max2(bw, bh) / 2, 0);
    }
    if (lp(&dc, ray.length, &d) != LP_OK) {
      return GVEC_OK;
    }
    if (ray.contain) {
      d = min2(max2(d, 0), ray.length);
    }
    x = ray.x + d * ray.dx;
    y = ray.y + d * ray.dy;
    tx = ray.dx;
    ty = ray.dy;
  }
  else {
    const GSHSCENE_Resource * path = NULL;
    double ox, oy;
    bool read;
    r = offset_geometry(ctx, inst, value, has_start, sx, sy, &path, &ox, &oy, &read);
    if (r != GVEC_OK || !read) {
      return r;
    }
    if (path) {
      GSHGEOM_Measured * measured = NULL;
      GSHGEOM_Result g = gshgeom_measured_create(NULL, NULL, gshscene_resource_path(path), 0, &measured);
      if (g != GSHGEOM_OK) {
        return g == GSHGEOM_ERR_OOM ? GVEC_ERR_OOM : GVEC_OK;
      }
      const double total = gshgeom_measured_length(measured);
      const size_t parts = gshgeom_measured_subpath_count(measured);
      GSHGEOM_Measured_Subpath last;
      const bool closed = parts > 0 && gshgeom_measured_subpath(measured, parts - 1, &last) == GSHGEOM_OK && last.closed;
      if (lp(&dc, total, &d) != LP_OK) {
        gshgeom_measured_destroy(measured);
        return GVEC_OK;
      }
      if (closed && total > 0) {
        d -= total * gmath_floor(d / total);
      }
      GSHGEOM_Measured_Frame at;
      if (gshgeom_measured_at_clamped(measured, d, &at) == GSHGEOM_OK) {
        x = at.point.x + ox;
        y = at.point.y + oy;
        if (at.has_tangent) {
          tx = at.tangent.x;
          ty = at.tangent.y;
        }
      }
      gshgeom_measured_destroy(measured);
    }
  }
  const double extra = turn * 3.14159265358979323846 / 180.0;
  const double base = follow ? gmath_atan2(ty, tx) : 0;
  const double c = offset_unit(gmath_cos(base + extra)), s = offset_unit(gmath_sin(base + extra));
  out[0] = c;
  out[1] = s;
  out[2] = -s;
  out[3] = c;
  out[4] = x - (c * ax - s * ay);
  out[5] = y - (s * ax + c * ay);
  *known = true;
  return GVEC_OK;
}
