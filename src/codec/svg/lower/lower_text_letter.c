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
 * @file lower_text_letter.c
 *
 * Where the first-letter text of a `text` is in the characters of its content (CSS Pseudo-Elements 4, "Finding the First Letter"): what its `::first-letter` is
 * a box around. `lower_text.c` reads the content one text node at a time and asks about each until the letter is found or can be no more.
 */

#include <ghoti.io/vector/macros.h>

#include <ghoti.io/unicode/break.h>
#include <ghoti.io/unicode/char.h>
#include <ghoti.io/unicode/enums.h>
#include <ghoti.io/unicode/utf.h>

#include "lower_text_types.h"

/* The typographic character unit (a grapheme cluster) at byte `at`: where it ends, and its first code point, which classes it; 0 for what is no UTF-8. */
static size_t unit_at(const char * s, size_t length, size_t at, uint32_t * cp) {
  bool valid = true;
  size_t end = at + guni_utf8_decode(s + at, length - at, cp, &valid);
  while (valid && end < length && !guni_break_at(NULL, s, length, end)) {
    uint32_t more;
    end += guni_utf8_decode(s + end, length - end, &more, &valid);
  }
  return valid ? end : 0;
}

/* A typographic space of the pattern: Zs, but not U+3000 IDEOGRAPHIC SPACE. */
static bool typographic_space(uint32_t cp) {
  return cp != 0x3000 && (guni_general_category_mask(cp) & GUNI_GC_MASK(GUNI_GC_SPACE_SEPARATOR)) != 0;
}

/* Where the text that begins with the letter that ends at `at` ends: the punctuation after it belongs to it, but for opening punctuation and dashes, with the
 * typographic spaces between, but for the word separators. */
static size_t following(const char * s, size_t length, size_t at) {
  size_t end = at;
  while (at < length) {
    uint32_t cp;
    const size_t next = unit_at(s, length, at, &cp);
    const uint32_t mask = next ? guni_general_category_mask(cp) : 0;
    if ((mask & GUNI_GC_MASK_P) && !(mask & (GUNI_GC_MASK(GUNI_GC_OPEN_PUNCTUATION) | GUNI_GC_MASK(GUNI_GC_DASH_PUNCTUATION)))) {
      end = next;
    }
    else if (!next || !typographic_space(cp) || cp == 0x20 || cp == 0xA0) {
      break;
    }
    at = next;
  }
  return end;
}

/* A white space character of the content as `white-space` has it: whether it collapses, or is a kept tab or line feed; the others are spaces. */
static bool control(uint32_t cp) {
  return cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f';
}

static bool collapses(uint32_t cp, int preserve) {
  return (control(cp) || cp == ' ') && (preserve == 0 || (preserve == 3 && cp != '\n' && cp != '\r'));
}

gvec_lw_first_text gvec_lw_text_first_letter(const char * s, size_t length, int preserve, bool punctuation, bool dutch, size_t * start, size_t * end) {
  size_t at = 0, next = 0;
  uint32_t cp = 0;
  *start = *end = 0;
  /* The white space before the letter. The pattern has it after punctuation only; Chromium and Firefox both take it in where it is kept. */
  while (!punctuation && at < length) {
    next = unit_at(s, length, at, &cp);
    if (!next || !(control(cp) || (guni_general_category_mask(cp) & GUNI_GC_MASK(GUNI_GC_SPACE_SEPARATOR)))) {
      break;
    }
    if ((cp == '\n' || cp == '\r') && preserve >= 2) {
      return GVEC_LW_FIRST_NONE; /* the line ends without a letter */
    }
    if (cp == 0x3000 || (collapses(cp, preserve) && *start == at)) {
      *start = next;
    }
    at = next;
  }
  for (;;) {
    if (at >= length) {
      return punctuation ? GVEC_LW_FIRST_PUNCTUATION : GVEC_LW_FIRST_BLANK;
    }
    if (!(next = unit_at(s, length, at, &cp))) {
      return GVEC_LW_FIRST_NONE;
    }
    const uint32_t mask = guni_general_category_mask(cp);
    if (mask & GUNI_GC_MASK_P) {
      punctuation = true;
    }
    else if (mask & (GUNI_GC_MASK_L | GUNI_GC_MASK_N | GUNI_GC_MASK_S)) {
      break;
    }
    else if (!punctuation || !(typographic_space(cp) || (control(cp) && (preserve == 1 || collapses(cp, preserve))))) {
      return GVEC_LW_FIRST_NONE;
    }
    at = next;
  }
  at = next;
  /* "IJ" and "ij" of Dutch are one letter, with the acute accent that stresses it too. */
  if (dutch && at < length && (cp == 'i' || cp == 'I' || cp == 0xED || cp == 0xCD)) {
    uint32_t j = 0;
    next = unit_at(s, length, at, &j);
    if (next && j == (cp == 'i' || cp == 0xED ? (uint32_t) 'j' : (uint32_t) 'J')) {
      at = next;
    }
  }
  *end = following(s, length, at);
  return GVEC_LW_FIRST_LETTER;
}
