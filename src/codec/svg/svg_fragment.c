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
 * @file svg_fragment.c
 *
 * Reading an SVG fragment identifier (SVG 2, 16.3.2):
 *
 *     BareName *( "&" timesegment )
 *     SVGViewSpec *( "&" timesegment )
 *     spacesegment *( "&" timesegment )
 *     timesegment *( "&" spacesegment )
 *
 * The parts are separated at the `&` before their percent-escapes are decoded (Media Fragments 1.0, 5.1.1), and whitespace is permitted only
 * inside the values of an `svgView(...)`. A fragment that is the id of an element names that element whatever else it looks like, as HTML's
 * "find the indicated part of the document" does. The media fragments follow Media Fragments 1.0, 5.1.2 and 6: a pair whose name is
 * not a dimension's is ignored, one that is not valid is ignored, and the last valid one of a dimension is used.
 */

#include <ghoti.io/vector/macros.h>

#include <math.h>
#include <string.h>

#include <ghoti.io/markup/tree.h>
#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>

#include "../../core/core_internal.h"
#include "svg_fragment.h"
#include "svg_grammar.h"

#define PI 3.14159265358979323846

static int hex_of(char c) {
  return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* Decode the percent-escapes of `n` bytes into `out` (which may be `s`), terminated. False when one is not an escape, which is then kept as
 * written, or decodes to a NUL. */
static bool decode(const char * s, size_t n, char * out, size_t * length) {
  bool good = true;
  size_t o = 0;
  for (size_t i = 0; i < n; i++) {
    if (s[i] == '%') {
      const int h = i + 2 < n ? hex_of(s[i + 1]) : -1, l = i + 2 < n ? hex_of(s[i + 2]) : -1;
      if (h >= 0 && l >= 0 && (h || l)) {
        out[o++] = (char) (h * 16 + l);
        i += 2;
        continue;
      }
      good = false;
    }
    out[o++] = s[i];
  }
  out[o] = 0;
  *length = o;
  return good;
}

static const GMARK_Tree_Node * element_of_id(const GMARK_Tree_Node * root, const char * id, size_t length) {
  for (const GMARK_Tree_Node * node = root; length && node; node = gmark_tree_node_next_in_order(root, node, false)) {
    GMARK_Tree_Attribute a;
    if (gmark_tree_node_kind(node) == GMARK_TREE_KIND_ELEMENT && gmark_tree_element_get_attribute(node, NULL, "id", &a) &&
        a.value_length == length && memcmp(a.value, id, length) == 0) {
      return node;
    }
  }
  return NULL;
}

static bool space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

//-----------------------------------------------------------------------------
// Media fragments
//-----------------------------------------------------------------------------

/* `1*DIGIT`, at `*at`. */
static bool digits(const char ** at, double * out) {
  const char * s = *at;
  double v = 0;
  for (; *s >= '0' && *s <= '9'; s++) {
    v = v < 1e15 ? v * 10 + (*s - '0') : v;
  }
  if (s == *at) {
    return false;
  }
  *at = s;
  *out = v;
  return true;
}

typedef struct space_segment {
  bool percent;
  double v[4];
} space_segment;

/* The value of an `xywh`; false when it is not valid whatever the document is (Media Fragments 1.0, 4.2.2 and 6.2.3). */
static bool read_space(const char * s, space_segment * out) {
  out->percent = strncmp(s, "percent:", 8) == 0;
  s += out->percent || strncmp(s, "pixel:", 6) == 0 ? (out->percent ? 8 : 6) : 0;
  for (int i = 0; i < 4; i++) {
    if ((i && *s++ != ',') || !digits(&s, &out->v[i])) {
      return false;
    }
  }
  return !*s && out->v[2] > 0 && out->v[3] > 0 &&
      (!out->percent || (out->v[0] + out->v[2] <= 100 && out->v[1] + out->v[3] <= 100));
}

/* A normal play time: seconds, `mm:ss` or `hh:mm:ss`, each with a fraction. */
static bool read_npt(const char ** at, double * out) {
  double part[3] = {0, 0, 0}, scale = 0.1;
  int n = 0;
  size_t width[3];
  const char * s = *at;
  for (;;) {
    const char * from = s;
    if (!digits(&s, &part[n])) {
      return false;
    }
    width[n++] = (size_t) (s - from);
    if (*s != ':' || n == 3) {
      break;
    }
    s++;
  }
  if (n > 1 && (width[n - 1] != 2 || width[n - 2] != (n == 3 ? 2 : width[0]) || (n == 2 && width[0] != 2) || part[n - 1] >= 60 || part[n - 2] >= 60)) {
    return false;
  }
  *out = n == 1 ? part[0] : n == 2 ? part[0] * 60 + part[1] : part[0] * 3600 + part[1] * 60 + part[2];
  if (*s == '.') {
    for (s++; *s >= '0' && *s <= '9'; s++, scale /= 10) {
      *out += (*s - '0') * scale;
    }
  }
  *at = s;
  return true;
}

/* The value of a `t` (Media Fragments 1.0, 4.2.1): `npt:`? begin? ("," end)?, the end after the begin. */
static bool read_time(const char * s, double * begin, double * end) {
  s += strncmp(s, "npt:", 4) == 0 ? 4 : 0;
  *begin = 0;
  *end = HUGE_VAL;
  if (*s != ',' && !read_npt(&s, begin)) {
    return false;
  }
  if (*s == ',') {
    s++;
    if (!read_npt(&s, end)) {
      return false;
    }
  }
  return !*s && *begin < *end;
}

//-----------------------------------------------------------------------------
// svgView()
//-----------------------------------------------------------------------------

/* The next function `name(...)` of `*at`: its name and what is between its parentheses, which may nest. */
static bool next_function(const char ** at, const char * end, const char ** name, size_t * name_length, const char ** inside, size_t * inside_length) {
  const char * s = *at;
  int depth = 1;
  *name = s;
  while (s < end && ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z'))) {
    s++;
  }
  *name_length = (size_t) (s - *name);
  if (!*name_length || s == end || *s != '(') {
    return false;
  }
  *inside = ++s;
  for (; s < end; s++) {
    depth += *s == '(' ? 1 : *s == ')' ? -1 : 0;
    if (!depth) {
      *inside_length = (size_t) (s - *inside);
      *at = s + 1;
      return true;
    }
  }
  return false;
}

static bool named(const char * name, size_t length, const char * want) {
  return strlen(want) == length && memcmp(name, want, length) == 0;
}

static void multiply(double m[6], const double by[6]) {
  const double r[6] = {m[0] * by[0] + m[2] * by[1], m[1] * by[0] + m[3] * by[1], m[0] * by[2] + m[2] * by[3], m[1] * by[2] + m[3] * by[3],
      m[0] * by[4] + m[2] * by[5] + m[4], m[1] * by[4] + m[3] * by[5] + m[5]};
  memcpy(m, r, sizeof r);
}

/* The arguments of a transform function: numbers separated by commas or whitespace, an angle's in any angle unit and a translation's in `px`. */
static bool arguments(const char * s, size_t n, bool angles, bool lengths, double out[6], int * count) {
  size_t i = 0;
  *count = 0;
  for (;;) {
    size_t from;
    GVEC_Svg_Length v;
    gvec_svg_parse_error err;
    while (i < n && space(s[i])) {
      i++;
    }
    if (*count && i < n && s[i] == ',') {
      for (i++; i < n && space(s[i]); i++) {
      }
      if (i == n) {
        return false;
      }
    }
    if (i == n) {
      return *count > 0;
    }
    from = i;
    while (i < n && !space(s[i]) && s[i] != ',') {
      i++;
    }
    if (*count == 6) {
      return false;
    }
    if (angles && !*count) {
      if (gvec_svg_parse_angle(s + from, i - from, &v, &err) != GVEC_SVG_PARSE_OK) {
        return false;
      }
      out[(*count)++] = gvec_svg_angle_degrees(&v);
      continue;
    }
    if (gvec_svg_parse_length(s + from, i - from, &v, &err) != GVEC_SVG_PARSE_OK ||
        (v.unit != GVEC_SVG_UNIT_NONE && !(lengths && v.unit == GVEC_SVG_UNIT_PX))) {
      return false;
    }
    out[(*count)++] = v.value;
  }
}

/* TransformParams: the functions of SVG's `transform`, two-dimensional and with no `transform-origin`. */
static bool read_transform(const char * s, size_t n, double out[6]) {
  const char * end = s + n;
  bool any = false;
  static const double identity[6] = {1, 0, 0, 1, 0, 0};
  memcpy(out, identity, sizeof identity);
  for (;;) {
    const char *name, *inside;
    size_t name_length, inside_length;
    double a[6];
    int count;
    while (s < end && space(*s)) {
      s++;
    }
    if (any && s < end && *s == ',') {
      for (s++; s < end && space(*s); s++) {
      }
      if (s == end) {
        return false;
      }
    }
    if (s == end) {
      return any;
    }
    if (!next_function(&s, end, &name, &name_length, &inside, &inside_length)) {
      return false;
    }
    const bool rotate = named(name, name_length, "rotate"), skew_x = named(name, name_length, "skewX"), skew_y = named(name, name_length, "skewY");
    const bool translate = named(name, name_length, "translate");
    if (!arguments(inside, inside_length, rotate || skew_x || skew_y, translate || rotate, a, &count)) {
      return false;
    }
    if (named(name, name_length, "matrix") && count == 6) {
      multiply(out, a);
    }
    else if (translate && count <= 2) {
      const double m[6] = {1, 0, 0, 1, a[0], count == 2 ? a[1] : 0};
      multiply(out, m);
    }
    else if (named(name, name_length, "scale") && count <= 2) {
      const double m[6] = {a[0], 0, 0, count == 2 ? a[1] : a[0], 0, 0};
      multiply(out, m);
    }
    else if (rotate && (count == 1 || count == 3)) {
      const double c = gmath_cos(a[0] * (PI / 180.0)), v = gmath_sin(a[0] * (PI / 180.0));
      const double x = count == 3 ? a[1] : 0, y = count == 3 ? a[2] : 0;
      const double m[6] = {c, v, -v, c, x - c * x + v * y, y - v * x - c * y};
      multiply(out, m);
    }
    else if ((skew_x || skew_y) && count == 1) {
      const double t = gmath_tan(a[0] * (PI / 180.0));
      const double m[6] = {1, skew_y ? t : 0, skew_x ? t : 0, 1, 0, 0};
      multiply(out, m);
    }
    else {
      return false;
    }
    any = true;
    for (int i = 0; i < 6; i++) {
      if (!(gmath_fabs(out[i]) <= 1e30)) {
        return false;
      }
    }
  }
}

static bool valid_view_box(const char * s, size_t n) {
  GVEC_Svg_View_Box box;
  gvec_svg_parse_error err;
  return gvec_svg_parse_view_box(s, n, &box, &err) == GVEC_SVG_PARSE_OK;
}

static bool valid_par(const char * s, size_t n) {
  GVEC_Svg_Preserve_Aspect_Ratio par;
  gvec_svg_parse_error err;
  return gvec_svg_parse_par(s, n, &par, &err) == GVEC_SVG_PARSE_OK;
}

static void give(gvec_svg_fragment * out, const char * name, const char * value, size_t length) {
  gvec_svg_override * o = &out->view[out->view_count++];
  memset(o, 0, sizeof *o);
  o->name = name;
  o->value = value;
  o->length = length;
}

/* SVGViewSpec: each attribute at most once, separated by one `;`. One value that its grammar does not take makes the whole malformed. */
static bool read_view(const char * s, gvec_svg_fragment * out) {
  const char * end = s + strlen(s);
  bool box = false, par = false, transform = false;
  if (end - s < 9 || end[-1] != ')') {
    return false;
  }
  s += 8;
  end--;
  for (;;) {
    const char *name, *inside;
    size_t name_length, inside_length;
    if (!next_function(&s, end, &name, &name_length, &inside, &inside_length)) {
      return false;
    }
    if (named(name, name_length, "viewBox") && !box && valid_view_box(inside, inside_length)) {
      box = true;
      give(out, "viewBox", inside, inside_length);
    }
    else if (named(name, name_length, "preserveAspectRatio") && !par && valid_par(inside, inside_length)) {
      par = true;
      give(out, "preserveAspectRatio", inside, inside_length);
    }
    else if (named(name, name_length, "transform") && !transform && read_transform(inside, inside_length, out->matrix)) {
      transform = out->has_matrix = true;
    }
    else {
      return false;
    }
    if (s == end) {
      return true;
    }
    if (*s++ != ';') {
      return false;
    }
  }
}

/* The attributes a `view` element gives: one its grammar does not take is as if it were not there. */
static void view_of_element(const GMARK_Tree_Node * view, gvec_svg_fragment * out) {
  GMARK_Tree_Attribute a;
  if (gmark_tree_element_get_attribute(view, NULL, "viewBox", &a) && valid_view_box(a.value, a.value_length)) {
    give(out, "viewBox", a.value, a.value_length);
  }
  if (gmark_tree_element_get_attribute(view, NULL, "preserveAspectRatio", &a) && valid_par(a.value, a.value_length)) {
    give(out, "preserveAspectRatio", a.value, a.value_length);
  }
}

//-----------------------------------------------------------------------------
// The whole
//-----------------------------------------------------------------------------

/* A part `name=value` of a media fragment: the value when the decoded part has this name. */
static const char * value_of(const char * part, const char * name) {
  const size_t n = strlen(name);
  return strncmp(part, name, n) == 0 && part[n] == '=' ? part + n + 1 : NULL;
}

/* A media fragment's pairs, each as `name=value` decoded and terminated, an empty string after the last; false when a part has no `=` (it is then
 * a name after the first part, which no production has). Pairs with an escape that is not one are left out (Media Fragments 1.0, 5.1.1). */
static bool read_pairs(const char * s, const char * end, char * out) {
  while (s < end) {
    const char * stop = memchr(s, '&', (size_t) (end - s));
    stop = stop ? stop : end;
    const char * equals = memchr(s, '=', (size_t) (stop - s));
    if (!equals && stop > s) {
      return false;
    }
    if (equals) {
      size_t name, value;
      const bool good = decode(s, (size_t) (equals - s), out, &name) && !strchr(out, '=');
      out[name] = '=';
      if (decode(equals + 1, (size_t) (stop - equals - 1), out + name + 1, &value) && good) {
        out += name + 1 + value + 1;
      }
    }
    s = stop + 1;
  }
  *out = 0;
  return true;
}

/* Read the pairs' dimensions. `others` receives whether there is a pair that is no valid `t`. */
static void read_dimensions(gvec_svg_fragment * out, bool * others) {
  *others = false;
  for (const char * part = out->text; *part; part += strlen(part) + 1) {
    const char * t = value_of(part, "t");
    const char * xywh = value_of(part, "xywh");
    double begin, end;
    space_segment segment;
    if (t && read_time(t, &begin, &end)) {
      out->has_time = true;
      out->begin = begin;
      out->end = end;
      continue;
    }
    *others = true;
    out->has_space = out->has_space || (xywh && read_space(xywh, &segment));
  }
}

/* `out->text` holds the pairs, and after them the decoded name or `svgView(...)`. */
GVEC_Result gvec_svg_fragment_read(const void * root, const char * fragment, const GVEC_Allocator * allocator, gvec_svg_fragment * out) {
  const char * directive = strstr(fragment, ":~:");
  const size_t n = directive ? (size_t) (directive - fragment) : strlen(fragment);
  size_t length;
  bool others;
  memset(out, 0, sizeof *out);
  if (!n) {
    return GVEC_OK;
  }
  if (n > (SIZE_MAX - 8) / 2 || !(out->text = gvec_alloc(allocator, 2 * n + 8))) {
    return GVEC_ERR_OOM;
  }
  out->text[0] = 0;
  char * name = out->text + n + 4;
  const GMARK_Tree_Node * found = element_of_id(root, fragment, n);
  memcpy(name, fragment, n);
  name[n] = 0;
  if (!found) {
    decode(fragment, n, name, &length);
    found = element_of_id(root, name, length);
  }
  if (!found) {
    const char * end = fragment + n;
    const char * and = memchr(fragment, '&', n);
    const size_t first = and ? (size_t) (and - fragment) : n;
    if (memchr(fragment, '=', first)) {
      if (read_pairs(fragment, end, out->text)) {
        read_dimensions(out, &others);
      }
      else {
        out->text[0] = 0;
      }
      return GVEC_OK;
    }
    /* A name or an `svgView()`: only time segments may follow. */
    if (and && read_pairs(and + 1, end, out->text)) {
      read_dimensions(out, &others);
    }
    else {
      others = and != NULL;
    }
    out->has_space = false;
    decode(fragment, first, name, &length);
    if (others) {
      out->has_time = false;
      return GVEC_OK;
    }
    if (strncmp(name, "svgView(", 8) == 0) {
      if (!read_view(name, out)) {
        out->view_count = 0;
        out->has_matrix = out->has_time = false;
      }
      return GVEC_OK;
    }
    found = element_of_id(root, name, length);
  }
  out->target = name;
  if (found && gmark_tree_element_is(found, GMARK_TREE_NS_SVG, "view")) {
    view_of_element(found, out);
  }
  return GVEC_OK;
}

bool gvec_svg_fragment_space(const gvec_svg_fragment * fragment, const GVEC_Natural_Size * size, GVEC_Svg_View_Box * out) {
  bool found = false, has_w = size->has_width, has_h = size->has_height;
  double w = has_w ? size->width : 300, h = has_h ? size->height : 150;
  if (size->has_ratio && size->ratio > 0) {
    if (has_w && !has_h) {
      h = w / size->ratio;
      has_h = true;
    }
    else if (has_h && !has_w) {
      w = h * size->ratio;
      has_w = true;
    }
    else if (!has_w) {
      w = 150 * size->ratio < 300 ? 150 * size->ratio : 300;
      h = w / size->ratio;
    }
  }
  for (const char * part = fragment->text; fragment->has_space && *part; part += strlen(part) + 1) {
    const char * xywh = value_of(part, "xywh");
    space_segment s;
    if (!xywh || !read_space(xywh, &s)) {
      continue;
    }
    if (s.percent) {
      s.v[0] *= w / 100;
      s.v[2] *= w / 100;
      s.v[1] *= h / 100;
      s.v[3] *= h / 100;
    }
    else {
      if ((has_w && s.v[0] >= w) || (has_h && s.v[1] >= h)) {
        continue;
      }
      s.v[2] = has_w && s.v[0] + s.v[2] > w ? w - s.v[0] : s.v[2];
      s.v[3] = has_h && s.v[1] + s.v[3] > h ? h - s.v[1] : s.v[3];
    }
    out->x = s.v[0];
    out->y = s.v[1];
    out->width = s.v[2];
    out->height = s.v[3];
    found = true;
  }
  return found;
}
