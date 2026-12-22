# Ghoti.io Vector

Vector formats, read into a document and lowered into the shape family's scene, so that one drawing
serves every renderer: the CPU rasterizer, GPU sinks, writers and toolpaths. SVG comes first. It is
part of the [Ghoti.io suite](https://github.com/Ghoti-io/suite).

```c
#include <ghoti.io/vector/vector.h>

GVEC_Stream * stream = NULL;
GVEC_Diagnostics diagnostics;
GVEC_Doc * doc = NULL;

gvec_stream_create_file("drawing.svg", &stream);
gvec_diagnostics_init(&diagnostics, NULL);
if (gvec_doc_load(stream, NULL, &diagnostics, &doc) == GVEC_OK) {
  /* gvec_doc_lower_list(doc, &options, list, &diagnostics) fills a shape-scene list; options.store is its store */
  gvec_doc_free(doc);
}
for (size_t i = 0; i < diagnostics.count; i++) {
  printf("line %zu: %s\n", diagnostics.items[i].line, diagnostics.items[i].message);
}
gvec_diagnostics_destroy(&diagnostics);
gvec_stream_destroy(stream);
```

`examples/load.c` is the same program, complete, and `make run-examples` runs it. `examples/lower.c` lowers a document into
a list, renders it, and prints what a sink's report says in terms of the document: the element and the line of each item the
sink refused, and each element the lowering refused.

## What is implemented

This is the first milestone's first step: the library, and loading.

* **Recognising SVG.** A document is SVG when its first element is `svg` in the SVG namespace,
  however the file begins: a byte order mark, any of the encodings the XML parser reads (UTF-8,
  UTF-16 and UTF-32 in either byte order, ISO-8859-1, US-ASCII), comments, processing instructions,
  a doctype with an internal subset. The question is answered by the same XML parser that then
  reads the file, so the two cannot disagree. An `svg` element in no namespace is not SVG.
* **`.svgz`.** A gzip file is a transport, not a format: it is inflated, every member of it, within
  `GVEC_Limits.max_inflated_bytes`, and what is inside is recognised. Bytes after the last member are
  ignored with a warning; gzip inside gzip is refused.
* **Loading.** XML through `markup`, with the DTD processed so that files declaring their own entities
  load, and nothing outside the file ever read: the load has no resolver, so an external DTD or entity
  cannot be fetched. A reference to an external entity is kept in place and reported where it is
  used.
* **Diagnostics.** Every load reports what it found to a list the caller owns, on success and on
  failure, each entry with a stable code, the line and column, and the element. A file this library
  does not read says why: the XML error that stopped it, or the root element it found.
* **Limits.** Input bytes, inflated bytes, elements, depth, attributes, entity expansion, entity
  nesting, references and diagnostics are each capped, with finite defaults equal to the XML
  parser's own limits. Zero selects the default; nothing is unlimited.
* **Lowering.** `gvec_doc_lower_edit` and `gvec_doc_lower_list` walk the document once and emit the same drawing
  into an edit of the retained scene (keyed, so lowering again changes only what changed) or into an
  immediate-mode list: viewports and `preserveAspectRatio`, transforms, `use` and `symbol` as pictures and
  instances, `display`, `visibility`, `switch`, `opacity` groups, and solid fills of paths, polygons and
  polylines. What cannot be drawn yet is refused whole, one diagnostic with the element, its line and a
  reason (`documentation/refusals.md`), and a `GVEC_Lower_Trace` maps an entry of a sink's report back to the
  element it came from.
* **Effects of a box.** A page's `filter: url(#f)`, `clip-path: url(#c)` or `mask-image: url(#m)` on an HTML
  box names an element of the document: `gvec_effects_lower` lowers it for the box (the border box, for the
  units of the bounding box) into a filter resource, a mask resource or clips of the caller's store.
* **A `foreignObject`'s content.** The options take a callback that lays out and draws the content (HTML, for a page) and answers with a
  rectangle and a picture; the lowering places the picture at the rectangle, clipped to it, and reports a clamped rectangle as a warning.
  `gvec_doc_load_tree` loads an `svg` element of a tree the caller already holds, so the callback is handed the caller's own node.
* **Resources.** A document that names bytes it does not hold (an `image` of a URL, a `style` with an
  `@import`, a `use` of an element of another file) is refused by default. `GVEC_Lower_Options::resolver` is
  the one door: a callback the caller supplies, asked for each reference resolved against the document's
  `base_uri`, that hands back bytes (copied, bounded, cached once per lowering) or says why not. The library
  opens no socket and no file for a reference; a URL is a string the resolver may map. Bytes, resources,
  nesting depth and instantiations are limited, and cycles are refused (`documentation/design.md`, Resources).
* **The typed document.** An SVG file is read into a tree of elements, one kind for every element of SVG 2, with
  each attribute parsed by its own grammar (numbers, lengths, lists, points, `viewBox`, path data in the form it
  was written and in absolute form, references, `data:` URIs, conditional processing), its errors located, its
  references and cycles resolved, and a key for every element that is stable across loads (`svg.h`). CSS
  properties and presentation attributes are held as written for the cascade, which reads them.
* **Style.** The cascade is the `markup` library's. `style.h` gives each element its specified, computed and used
  values *as it is drawn*: an element drawn by a `use` inherits from the `use`, so the handle is an instance. A
  presentation attribute and the `style` attribute are cascaded with SVG 2's user agent style sheet and `var()`; a
  declaration that is not valid is dropped and reported; and `gvec_svg_get` reads a property as a typed value:
  lengths in user units with percentages resolved against the nearest viewport, colors that are never 8 bits,
  paints with their fallbacks, dash arrays, transforms, and references with cycles cut. `properties.md` says where
  the definition of each of the 78 properties comes from.
* **The dump.** `gvec_doc_dump` writes a line-oriented text that is the same on every target,
  and `gvec_doc_hash` is a hash of it.

## Building

```sh
make PREFIX=/your/prefix          # shared and static libraries
make test PREFIX=/your/prefix     # the tests and every gate
make install PREFIX=/your/prefix
```

Dependencies are found by pkg-config only: `cutil`, `compress`, `unicode`, `markup`, `shape-scene`,
`shape-geometry`, `color`, `math`, `font`, `layout-inline` and `image`, each
installed into a prefix (the suite repository's `install.sh` builds them all in order). All text is shaped, broken
into lines (`inline-size`, `shape-inside`), aligned and placed by `layout-inline` (and `font` under it): the library has no
line breaker and no cross-section of a shape of its own, and keeps what is SVG's: per-character positions, `textPath`,
`text-anchor`, `textLength`, reading a shape's references and flattening it, decorations, emphasis marks and paint. The CSS Text 4 properties of the spacing of CJK text
(`text-autospace`, `text-autospace-size`, `text-spacing-trim` and the shorthand `text-spacing`) are read with their whole grammars and applied to every text, wrapped or not,
horizontal or vertical, with each element's own values for its characters and, between two spans, the values of the innermost element that contains the boundary; `text-autospace: punctuation`
is refused, because the text defines it only by typographic guidelines outside the specification it follows. The language of a span (`lang`, `xml:lang`) is passed to the layout as the OpenType
language system of the shaper and as the content language that its rules for CJK punctuation take (Japanese, Korean, Simplified and Traditional Chinese).
`make help` lists every target.

## The gates

`make test` runs, beside the unit tests:

* `check-fp-contract`, `check-libm`, `check-no-x87`: no fused multiply-add, no libm, no x87, so a
  result is the same bits on every target.
* `check-edges`: this library includes and links only `cutil`, `compress`, `unicode`, `markup`, `shape-scene`,
  `shape-geometry`, `color`, `math`, `font`, `layout-inline` and `image`.
  No renderer is reachable from it; its tests and examples may link one.
* `check-front-end`: no include of `shape-scene/scene.h` (publishing a scene is the application's),
  and no reference to a function that reads the environment, the locale or the clock.
* `check-gates`: plants a violation for each gate above and requires it to fail.
* `check-planted`: every defect of its list, planted one at a time, is caught by a test, a fuzz replay or `check-text-diff`. A plant
  that does not build or has to be cut off at its time limit is not caught. It is the longest gate; `JOBS=N` says how many
  plants run at once, and `SHARD=I/N` runs every N-th plant from the I-th, for several runs side by side.
* `check-test-data`: the fixtures, the fuzz seeds, the reference vectors and the reason tables are exactly what the
  generators in `tools/` write.
* `check-lower-gate`: every fixture of `tests/data/svg-lower` lowered into a list and into a published edit gives two
  equal lists that render to the same raster, and matches its golden file.
* `check-text-diff`: the text layout's output (lines, glyphs, runs and diagnostics of every case: one for each behaviour
  the layout could change, the other documents with text, and the conformance corpus's documents with text) equals the frozen reference in
  `tests/ref-text`, or every difference is accepted by a line of its classification, and every line accepts one; the
  comparison is shown failing on planted differences, and `check-planted` shows it failing on defects planted in the
  lowering. See `tests/ref-text/README.md`.
* `fuzz-replay`: every seed through the load fuzzer (which also lowers each document both ways and requires the
  equality gate) and the style fuzzer, whose invariants abort on a violation.
* `check-tables`, `check-doc-oracle`: the element and attribute tables are what the pinned specification pages
  generate, and the typed document agrees with an independent reader of the same documents.
* `check-style-oracle`: the computed style agrees with two pinned browsers, Chromium and Firefox, except where
  `tools/doc-oracle/style_divergences.txt` classifies a difference and quotes the text that decides it.
* `check-conformance-score`: the fetched corpus scores as its reviewed rows say, so a change of a drawing is reviewed, not unseen
* `check-conformance`, `check-conformance-planted`: the conformance harness is shown to produce each outcome
  and to reject a malformed case table, and a defect planted in it is caught.
* `run-examples`: every example, each checking what it shows.

## Conformance

`make conformance` scores the library against the resvg test suite (fetched at a pinned commit, never vendored)
with every case that is refused or not run still in the denominator, and writes the result under `build/`.
`documentation/conformance.md` says what the score means and how the tolerance is measured against two
independent renderers in pinned containers (`make oracle-images`, `make oracle-tolerance`).

## Status

Not released; nothing in the suite is yet. The design is in `documentation/design.md` and the SVG
choices in `documentation/formats/svg.md`.

## License

LGPL-3.0-only. See `COPYING` and `COPYING.LESSER`. Patches are not being accepted at this time; see
`CONTRIBUTING.md`.
