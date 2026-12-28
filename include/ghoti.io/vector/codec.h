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
 * @file codec.h
 *
 * Formats, how one is recognised, and loading a document.
 *
 * **The registry.** Each format this library reads is a codec, registered
 * before `main` runs by a constructor in the library, in a fixed order. The
 * table is never written after that, so reading it is safe from any thread.
 * Today there is one codec, `svg`.
 *
 * **Transports.** A gzip member (`.svgz`) is a transport, not a format: a load
 * that finds one inflates it, one level only, and recognises what is inside.
 *
 * **Loading.** gvec_doc_load() reads the whole input, within
 * GVEC_Limits.max_input_bytes, inflates a transport, asks each codec in turn
 * whether the bytes are its format, and hands them to the first that says
 * yes. Nothing is read from the environment, the locale or the clock, and
 * nothing is fetched: an external entity or DTD named by the file is kept as
 * a reference and reported.
 *
 * A document is one thread at a time.
 */

#ifndef GHOTI_IO_GVEC_CODEC_H
#define GHOTI_IO_GVEC_CODEC_H

#include <ghoti.io/vector/macros.h>

#include <stddef.h>
#include <stdint.h>

#include <ghoti.io/markup/tree.h>

#include <ghoti.io/vector/core.h>
#include <ghoti.io/vector/stream.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A registered format. */
typedef struct GVEC_Codec GVEC_Codec;

/** A loaded document. */
typedef struct GVEC_Doc GVEC_Doc;

/** The codec can load documents. */
#define GVEC_CAP_LOAD (1u << 0)
/** The codec can lower a document into a scene (lower.h). */
#define GVEC_CAP_LOWER (1u << 1)
/** The codec can save a document. No codec can yet. */
#define GVEC_CAP_SAVE (1u << 2)

/** The number of registered codecs. */
GVEC_API size_t gvec_codec_count(void);

/** The codec at `index` in registration order, or NULL past the end. */
GVEC_API const GVEC_Codec * gvec_codec_by_index(size_t index);

/** The codec named `name`, or NULL. */
GVEC_API const GVEC_Codec * gvec_codec_by_name(const char * name);

/** The codec's name, for example "svg"; NULL for NULL. */
GVEC_API const char * gvec_codec_name(const GVEC_Codec * codec);

/** The codec's GVEC_CAP_* bits; 0 for NULL. */
GVEC_API unsigned gvec_codec_capabilities(const GVEC_Codec * codec);

/** How the bytes reached the format. The numbers are stable. */
typedef enum GVEC_Transport {
  GVEC_TRANSPORT_NONE = 0, ///< The format's bytes as they are.
  GVEC_TRANSPORT_GZIP,     ///< One gzip file (RFC 1952), of one or more members.
  GVEC_TRANSPORT_COUNT
} GVEC_Transport;

/** What gvec_probe() found. */
typedef struct GVEC_Probe_Result {
  const char * format_name; ///< The matching codec's name, or NULL when none matched.
  unsigned confidence;      ///< 100 for a match, 0 for none.
  GVEC_Transport transport; ///< The transport the format arrived in.
  uint8_t _reserved[4];
} GVEC_Probe_Result;

/**
 * Recognise the stream's format without consuming it: the next read returns
 * the same bytes.
 *
 * @param limits The caps on input and inflation; NULL for the defaults.
 * @return GVEC_OK whether or not a format matched (read
 *   `out_result->format_name`); GVEC_ERR_LIMIT, GVEC_ERR_CORRUPT,
 *   GVEC_ERR_IO, GVEC_ERR_OOM, GVEC_ERR_INVALID.
 */
GVEC_API GVEC_Result gvec_probe(GVEC_Stream * stream, const GVEC_Limits * limits, GVEC_Probe_Result * out_result);

/** The color scheme of the user, for `light-dark()` and the system colors. The numbers are stable. */
typedef enum GVEC_Color_Scheme {
  GVEC_COLOR_SCHEME_LIGHT = 0,
  GVEC_COLOR_SCHEME_DARK,
  GVEC_COLOR_SCHEME_COUNT
} GVEC_Color_Scheme;

/** The viewport of a load that names none: CSS Images 3's default object size. */
#define GVEC_DEFAULT_VIEWPORT_WIDTH 300.0
#define GVEC_DEFAULT_VIEWPORT_HEIGHT 150.0

/** A pseudo-element of a `text`, or none. The numbers are stable. */
typedef enum GVEC_Pseudo {
  GVEC_PSEUDO_NONE = 0,     ///< The element itself.
  GVEC_PSEUDO_FIRST_LINE,   ///< `::first-line`.
  GVEC_PSEUDO_FIRST_LETTER, ///< `::first-letter`.
  GVEC_PSEUDO_COUNT         ///< Closes the enum.
} GVEC_Pseudo;

/**
 * The declarations the host document's style sheets give an element of a tree the caller holds (gvec_doc_load_tree()).
 *
 * @param user GVEC_Load_Options::host_user.
 * @param element The element of the caller's tree.
 * @param pseudo The pseudo-element of it whose declarations are asked for; a `text` alone is asked for one.
 * @param clone_parents Where the element is drawn as part of the clone a `use` makes, the elements of the caller's tree it inherits from
 *   in that clone, nearest first, ending with the outermost `use` (the one that is in no clone). Each entry inherits from the next, so
 *   the host computes the styles from the last to the first, and then `element`'s, each with the one before as its parent. Of a
 *   pseudo-element, they are those of its `text`. Valid for the call only; NULL where the count is 0.
 * @param clone_parent_count Their number; 0 for an element drawn where it is in the tree.
 * @param length Receives the length of the returned text.
 * @return A CSS declaration block (`fill: red !important; stroke: none`), which need stay valid only until the next call, or NULL for none.
 */
typedef const char * (*GVEC_Host_Style_Fn)(void * user, const GMARK_Tree_Node * element, GVEC_Pseudo pseudo,
    const GMARK_Tree_Node * const * clone_parents, size_t clone_parent_count, size_t * length);

/** A link parameter of a load. */
typedef struct GVEC_Link_Parameter {
  const char * name;  ///< A dashed identifier (`--x`), compared with case; `color`; or `accent-color`.
  const char * value; ///< Its value as CSS text, which may be empty: a caller that knows its type gives the value it computed to.
} GVEC_Link_Parameter;

/** What a load may use. Zero-fill it, or set only what you need. */
typedef struct GVEC_Load_Options {
  const GVEC_Limits * limits; ///< NULL for the defaults.
  const GVEC_Allocator * allocator; ///< For the document; NULL for the default.
  /**
   * The languages `systemLanguage` is matched against, BCP 47 tags in preference order (D8: nothing is read from
   * the environment). NULL, or a count of zero, selects the default, `{"en"}`.
   */
  const char * const * languages;
  size_t language_count;       ///< How many entries `languages` has.
  /**
   * The language extensions `requiredExtensions` is matched against: the URLs of what the caller draws in a `foreignObject` that this
   * library does not (`http://www.w3.org/1998/Math/MathML`). An element whose list names only these is rendered. NULL, or a count of
   * zero, supports none.
   */
  const char * const * extensions;
  size_t extension_count;      ///< How many entries `extensions` has.
  /**
   * The size of the viewport the outermost `svg` is laid out in and `vw`, `vh`, `vmin` and `vmax` are relative to, in
   * CSS pixels (D8: nothing is read from the environment). Zero selects the default, 300 by 150 (CSS Images 3's default
   * object size). Each is finite and at most 1e9; otherwise the load is GVEC_ERR_INVALID.
   */
  double viewport_width;
  double viewport_height;      ///< As `viewport_width`.
  /**
   * What `vw`, `vh`, `vmin` and `vmax` in the document's attributes and animations are relative to where that is not the viewport above:
   * the host document's viewport, for an `svg` inline in a page. Zero (the default) takes `viewport_width` and `viewport_height`. Bounds as
   * theirs.
   */
  double unit_viewport_width;
  double unit_viewport_height; ///< As `unit_viewport_width`.
  GVEC_Color_Scheme color_scheme; ///< The scheme `light-dark()` and the system colors are resolved in; the default is light.
  /**
   * For gvec_doc_load_tree() (ignored by gvec_doc_load()): the declarations of the host document's style sheets for each element, and for the pseudo-elements of a `text`, applied as
   * author declarations over the subtree's own cascade, its `style` attributes included, so that an inline `svg` is drawn as the page styles
   * it. One that says `!important` is above the subtree's important ones and above its animations too. NULL (the default) applies none. The callback is called while the document's elements are styled (in a lowering), and
   * `host_user` must stay valid for the document's life.
   */
  GVEC_Host_Style_Fn host_style;
  void * host_user; ///< Passed to `host_style`.
  /**
   * The fragment of the URL the document was fetched by, percent-encoded as in the URL and without its `#`; NULL for none (SVG 2, 16.3,
   * "Linking into SVG content"). The id of an element makes it the one `:target` matches, and that of a `view` takes the view's `viewBox` and
   * `preserveAspectRatio` for the document's; `svgView(viewBox(...);preserveAspectRatio(...);transform(...))` gives them itself;
   * `xywh=`, in pixels or percentages of the document's natural size, gives the `viewBox`; `t=` is the time every lowering begins at, and is
   * stopped at the end it may have. A malformed fragment asks for nothing, and what follows a `:~:` (a fragment directive) is not part of
   * it. A caller's tree is not changed.
   */
  const char * fragment;
  /**
   * The document is drawn as an image of `viewport_width` by `viewport_height`: the outermost `svg` is that size whatever its own `width` and
   * `height` say. One with no `viewBox` has the one that its own used size gives, `0 0 width height`, stretched to the image (a
   * `preserveAspectRatio` of its own is not read; that of the view `fragment` selects is).
   */
  bool image;
  /**
   * The outermost `svg` is as large as the viewport whatever its own `width` and `height` say, and the document is one of its own otherwise: how both
   * pinned browsers show one in an `object` or an `embed`. In an `iframe` it has its own size, and this is false.
   */
  bool fills_viewport;
  /**
   * The link parameters the document is embedded with (CSS Linked Parameters 1), copied: each is what `env()` with its name gives in the
   * document, and `color` and `accent-color` give the root element's of those names too, below every style of the document itself. Of two
   * with one name the last is used. NULL with a count of 0 for none.
   */
  const GVEC_Link_Parameter * parameters;
  size_t parameter_count;
  uint8_t _reserved[8];        ///< Zero.
  /**
   * For gvec_doc_load_tree(): the declarations of the host document's root element, as a CSS declaration block of its font properties. The
   * root-relative units (`rem`, `rex`, `rlh` and the like) of the subtree are then the host's, as they are in an inline `svg` of an HTML page
   * (CSS Values 4: relative to the root element). NULL (the default) leaves them the subtree's own root's. It must stay valid for the
   * document's life.
   */
  const char * host_root_style;
} GVEC_Load_Options;

/**
 * Load a document.
 *
 * @param stream Read to its end (within the input limit).
 * @param options NULL for the defaults.
 * @param diagnostics Appended to on success and on failure; may be NULL.
 * @param out_doc Receives the document on success; free it with gvec_doc_free().
 * @return GVEC_ERR_UNSUPPORTED when no codec recognises the bytes;
 *   GVEC_ERR_FORMAT for a malformed document; GVEC_ERR_LIMIT, GVEC_ERR_CORRUPT,
 *   GVEC_ERR_IO, GVEC_ERR_OOM, GVEC_ERR_INVALID.
 */
GVEC_API GVEC_Result gvec_doc_load(GVEC_Stream * stream, const GVEC_Load_Options * options,
    GVEC_Diagnostics * diagnostics, GVEC_Doc ** out_doc);

/**
 * Make a document from an `svg` element of a markup tree that the caller holds (an inline `svg` of a page), as gvec_doc_load() makes one from
 * bytes: the typed document is built from the subtree and the tree is not copied. The tree is borrowed: it must outlive the document and not change
 * while it is alive, and a `foreignObject`'s content is the tree's own nodes (GVEC_Foreign_Request::markup, lower.h). The page's style sheets
 * are not applied to the document (only the document's own `style` elements and attributes are), which is the page's to do before it asks.
 *
 * @param svg The `svg` element, in the SVG namespace.
 * @param options NULL for the defaults; `limits` and `allocator` mean what they mean to gvec_doc_load().
 * @return GVEC_OK; GVEC_ERR_FORMAT for an element that is not `svg` in the SVG namespace; GVEC_ERR_LIMIT, GVEC_ERR_OOM, GVEC_ERR_INVALID.
 */
GVEC_API GVEC_Result gvec_doc_load_tree(const GMARK_Tree_Node * svg, const GVEC_Load_Options * options, GVEC_Diagnostics * diagnostics,
    GVEC_Doc ** out_doc);

/** Free a document. Ignored when NULL. */
GVEC_API void gvec_doc_free(GVEC_Doc * doc);

/** The codec that loaded the document; NULL for NULL. */
GVEC_API const GVEC_Codec * gvec_doc_codec(const GVEC_Doc * doc);

/** The name of the document's format, for example "svg"; NULL for NULL. */
GVEC_API const char * gvec_doc_format(const GVEC_Doc * doc);

/** The transport the document arrived in. */
GVEC_API GVEC_Transport gvec_doc_transport(const GVEC_Doc * doc);

/**
 * Write the document's dump: a line-oriented text, identical on every target,
 * that begins `vector-doc 1` (the dump format).
 *
 * @return GVEC_ERR_IO if a write fails; GVEC_ERR_INVALID for NULL.
 */
GVEC_API GVEC_Result gvec_doc_dump(const GVEC_Doc * doc, GVEC_Stream * out);

/**
 * The document's content hash: the low 64 bits of MurmurHash3 x64-128, seed
 * 0, over the dump's bytes, read little-endian. Identical on every target.
 */
GVEC_API GVEC_Result gvec_doc_hash(const GVEC_Doc * doc, uint64_t * out_hash);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GVEC_CODEC_H
