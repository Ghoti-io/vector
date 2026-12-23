# The frozen reference of the text layout

`cases/`, `lower/` and `resvg/` hold what the text layout of this library made of the documents below, written by `tools/text-diff/dump.c`:

- `cases/`: the SVGs of `tests/data/text-diff/cases`, one for each behaviour of the text layout that a change of layout engine could
  move (the manifest, `tests/data/text-diff/MANIFEST.tsv`, names the behaviour and says whether a change is expected; some rows are
  `BLOCKED` and have no case, with the reason);
- `lower/`: the other SVG documents under `tests/data` that have text in them (the lowering gate's fixtures, the style oracle's, the
  document oracle's), with the test fonts;
- `resvg/`: the documents of the pinned conformance corpus (`tools/resvg-tests/VERSIONS`) that have text in them (all of `tests/text`,
  and those of the other categories that have text), with the corpus's fonts and the generic families its reference renderer uses, and the viewport of the
  reference image beside each, as the conformance runner takes them.

`INDEX.tsv` lists every file here with its SHA-256 and records the commit the reference was made at. `classify.tsv` is the list of
differences that have been looked at and accepted: the text layout moved onto the paragraph layout after the reference was made (first the text that is not
wrapped, then the text wrapped by `inline-size` and `shape-inside`, whose line breaker and cross-section of a shape were deleted), and each cause of a
difference is one entry there (the grid of the layout's positions, text-autospace and text-spacing-trim, a composition's spacing, the bidirectional
algorithm over the whole chunk, the line separators and the range of sizes; for wrapped text the decisions the paragraph layout took from the browsers,
the room of a justified gap, the cross-section of a shape on an exact grid with its stated bound, the height a line box is asked of a shape at, and the room
emphasis marks take), with the evidence that decided it. Neither pinned browser lays out SVG text with an `inline-size` or a `shape-inside` (probed: one line in both),
so what is accepted for wrapped text rests on CSS Text and the paragraph layout's own measurements of the browsers' HTML text, which each entry says.

## What was made at which commit

The reference was made with the code of vector commit `c460d1ee6321b45d8b5e5e5d41aaedbc789fa47d` (`INDEX.tsv` records it), whose text
lowering is that of `9d38496`, the last commit before the text layout moved onto the paragraph layout: between the two, the lowering
changed only by the test probe that the dump reads (`gvec_lw_text_probe`, and its entry in the namespace header), which only observes and has a test that the list a lowering
makes is the same with it and without it. The cases of the reference are those of the commit that records it (a new case and its
reference are one change). It was made on the compiler of the pinned build image (GCC 16.2.0), and the dump was run twice and the two
outputs compared byte for byte before anything was written. It was not run on another compiler or another architecture.

The dump depends on the libraries under this one, the shaper in `font` above all (glyph ids, advances, kerning and joining come from it),
then `unicode` (line breaking, bidirectional order, scripts) and `math`. It was made against `cutil` c848ec9, `security` 80f9e81,
`unicode` 613b976, `chron` d3254d1, `compress` f79a28c, `math` a57a109, `regex` 3e34d89, `color` ef88910, `text` 560e1982, `markup` c9f3ceee,
`image` 6ff5e38b, `shape-geometry` 704610c, `shape-scene` afdaec2, `shape-cpu` 65d58c9, `font` ff7010d and `layout-inline` 8374e1b. A
difference that appears when one of them changes is a real difference in what the text layout makes, and is classified or fixed like any
other; the gate does not say which library caused it. Run against `font` 8f57e9f and `layout-inline` fe26a63, the newer checkouts at the time the
reference was made, every document came out identical.

Later runs: with `font` d72cfb9, `layout-inline` 8131e38 and then 7531233 (which gives each span its own `text-autospace`, `text-autospace-size` and
`text-spacing-trim`, and fixes the shape probe of a box of no height), and with the text lowering unchanged, the whole dump (687 documents) was the same
byte for byte between the two, so no classified difference moved: 12637 differences, all accepted by 111 entries, none stale. (The two dumps were made on
the host's GCC 14.2 and compared with `diff -r`.)

The same holds after the lowering began to give each span its own element's `text-autospace`, `text-autospace-size` and `text-spacing-trim` and the boundary between two spans
those of the element that contains it, and to pass the content language of a span: the dump is again identical byte for byte, because no case of the manifest or document of the corpus
gives two spans different spacing values or has CJK colon or dot marks under a `lang` the layout classes differently. A case that does would be a new case, with its own reference
(the reference is the frozen output of the earlier layout, which none of this was ever part of), so the behaviour is held by the unit tests of `test_lower_text_spacing.cpp` and
`test_lower_text_language.cpp`, which a plant of each rule makes fail.

Run on 2026-12-15 with `font` dd1d0ac, `layout-inline` f2a9ce7, `markup` 5ab7607f and vector e1e6a7d: 125 differences of 29 cases were not accepted and eight entries
were stale. Causes: markup 701c595a maps the obsolete SVG 1.1 values of writing-mode, so the diagnostic that dropped them is gone (rule G5, 21 documents of the
corpus and two of the lowering's); vector e1e6a7d's message for a foreignObject (rule F1, two documents); layout-inline 435ed19 and the changes after it balance the
lines of a shape's flow (rule G25, one case); layout-inline 2aec4f0 makes the grid a whole number of steps to the caller's unit, which moves the hanging baseline of
one vertical document by 0.004 (rule S11) and makes the letter-spacing, size-ratio and line-width entries that rounded to the old grid stale. The causes are attributed
from the commit messages and the measured values; the dump was not bisected over the layout-inline commits (each needs vector rebuilt against it).

Run on 2026-12-22 with `markup` 5fd2b61e: one case was not accepted, resvg's `baseline-shift/2mm`, whose glyphs differ by 1.2e-7 px because the length is read with every digit
(rule N1). This library needs markup c366abcc or later from here on: it asks for the exact numbers of a value, which an earlier markup does not have. Since the
text of a computed color is asked for with every digit too, it is markup ff25fb25 or later.

Run on 2026-12-22 with `layout-inline` f5cd8ff, which gives out places across the line as exact sums on a grid of 2^-28 of a step: all accepted, none stale. A height in
tenths comes out some 1e-11 off (95.168 as 95.16800000000512, 101.376 as 101.3760000000184), which the tolerance of 1e-9 for every case (`*`, rule S11) covers. The vertical document whose
hanging baseline 2aec4f0 had moved by 0.004 has the reference's 79.36 again, so its entry is gone. The layout-inline commits just before f5cd8ff had a coarser grid (up to 1.2e-7
off in these cases) and are not accepted: this library needs f5cd8ff or later. Twelve
more entries of rule S11, for steps of the old grid in the lowering's text document and in the corpus's letter-spacing, word-spacing, mixed font sizes and text on a path, accepted nothing beyond that tolerance
and are gone.

Run on 2026-12-23 with `layout-inline` c36818a: three cases were not accepted and seven entries of rule S12 were stale. A mark is trimmed now only by the half-width form its face has
(layout-inline "Trim a full-width mark by the half-width form its face has"), and neither the fixture face nor the corpus's CJK face has one, so the marks of these cases have their
full width again, as in the reference and in both browsers; the entries that stay are for `text-autospace`. The trimming itself is held by the unit tests, whose faces have the forms.
Punctuation in a run of its own takes the script of the text before it (rule SC1).

## What the dump holds, and what it does not

Each file is the dump of one document: the load and lowering results, every diagnostic (a refusal is one), the faces (a face at a
variation location is one), and for each text laid out (a text laid out twice, as a filter on a span does, is shown once if the two layouts
are the same):

- `line`: for wrapped text, the characters on each line (indexes into the characters the lowering kept, the ones a glyph's `ch` names),
  the characters dropped after it, the stretch of the layout's frame it is in, its baseline, and whether it ends a paragraph;
- `glyph`: for each glyph the layout placed, in the element's space, before runs are made of them: the character it is of (index and code
  point), glyph id, position, size, face, advance, the spacing after it (`trail`), baseline, rotation, squeeze, its cell, flags (hidden,
  sideways, on a path, placed, combined, textLength) and, for an emphasis mark, its shape;
- `piece` and `pg`: each run or decoration the lowering emits, with its owner element, its map (the matrix and shift it is drawn under),
  the paint flag, its box, its face and size, and the glyphs the scene holds (id and position).

A source byte offset is not recorded: the lowering does not keep one, only the index of the character in its own character sequence
(after white space is processed, and after the characters no line keeps are dropped). The groups, pivots and path frames that the layout
keeps for textLength and text on a path are not written; their effects are in the maps and positions. Numbers are written as the shortest
decimal that reads back as the same double, so a comparison is exact, or by a tolerance of the reader's choosing; a negative zero is
written `0`. Nothing in a dump is an address or a path.

What the reference does not cover: documents with no text; text in a font other than the fixtures and the corpus's; allocation failure
(the limits and the out-of-memory behaviour are held by the unit tests); the paint a glyph is drawn with beyond whether a run has one of
its own (the lowering gate's goldens hold the rendered output); a 1 MiB document. `glyph` and `line` records come from the test probe: when
the layout is replaced, whoever replaces it keeps the probe fed, or reimplements it from the new layout's own state with the same meaning
(the dump's field names are the contract). `piece` and `pg` records come from the scene the lowering emits, and need no such care.

## Running the gate

`make check-text-diff` dumps every case and compares with this directory. It fails on:

- a difference that no line of `classify.tsv` accepts (it prints the case, the text, the record, the field, both values and by how much a
  number differs);
- a line of `classify.tsv` that accepts no difference (`STALE`): the code no longer differs there, so the line goes;
- a case with no reference, a reference with no case, a reference file that is not what `INDEX.tsv` recorded (a hand edit), a manifest that
  does not account for every case, or the dump failing;
- a dump that is not the same when the font files are found in another order (it dumps a second time from copies of the fonts under names
  that list them differently): a character that several faces have, taken by a fallback that names no family, would come from a different
  face on another host, so the cases name every face they use;
- the conformance corpus not being fetched under `GHOTI_ORACLE_REQUIRED=1`. Without it the corpus's documents are `SKIPPED`, with their
  number in the summary, and the others are compared.

The summary prints the cases compared, how many are identical, classified (every difference accepted) and unclassified, the number
blocked in the manifest, the number skipped, and the number of differences, accepted and not, with the number of entries and how many are stale.
The comparison itself is first shown failing on planted differences (`python3 tools/text-diff/gate.py selftest`), and
`make check-planted` shows the gate failing on defects planted in the lowering.

## Classifying a difference

When the text layout changes on purpose, run the gate, read each unclassified difference, decide whether the new output is right, and add
a line to `classify.tsv` for each group of differences that has one cause: the case (a glob may name many), the selector (`*` for the
whole case, or the record kind and index and field), the rule id (a row of `tests/data/text-diff/GAPS.tsv` or a new one), a tolerance
(`any`, or a number when the difference is numeric and bounded: a quantization of the layout's grid, say), the justification, and the date.
Prefer the narrowest selector that covers the cause; a whole-case entry hides a second difference in the same case.
A difference that is a bug is fixed, not classified.

## Regenerating the reference

Never by hand and never as a side effect: `make update-text-diff-ref REASON="why"` rewrites the files and `INDEX.tsv` (the reason and the
commit are recorded there). It refuses a tree whose code, tool or cases are not committed, it needs the conformance corpus, and it dumps
twice and requires the two outputs to be identical. Regenerate it only when the reference itself is wrong or the dump's own format changes,
and review the diff; a change of the layout's output is classified, not regenerated over. Add a line here saying why.

| Commit | Why |
| --- | --- |
| `23521718bfd5` | The first reference: the text layout as it was before it moves onto the paragraph layout. |
| `cc71eb8c47c0` | Four line-break cases that could not tell loose, normal and strict apart were made to, four Latin cases were added beside them, and a blocked row was added. No behaviour of the layout changed. |
| `c460d1ee6321` | One case (`g22-break-all-ideographs`) took the face of a combining mark from whichever fixture font the host listed first, because no face of its family list had the mark: its reference differed between hosts. It names the face now. No behaviour of the layout changed. |
