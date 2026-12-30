# Design

**Status:** the library, the format registry, loading SVG and the typed SVG document are built (rules L1 to L11 and
T1 to T14 below). The conformance harness scores the library against a published corpus (`conformance.md`). The
cascade (the typing of CSS properties and presentation attributes) and the lowering are not built; the lowering entry
points exist and refuse every document at its root.

`vector` reads vector formats and lowers them into `shape-scene`'s two recording forms, an edit of
the retained scene and an immediate-mode list. It is a *front end* of the shape family: it never
renders, never publishes a scene and never links a renderer, so that the scene it produces serves
every sink alike. The pipeline is

```
bytes ─transport─▶ format bytes ─text─▶ XML tree ─build─▶ typed document ─lower─▶ edit or list
       (gzip)                    (XML)             (vector)                (vector)
```

Each stage is separate. The lowering reads no XML and makes no parsing decision; the build pass
turns the tree into a typed document and then frees it. The first three stages exist.

## The rules

The numbers are stable; tests and plants cite them.

**L1 Results.** `GVEC_Result` is the suite's vocabulary, `GVEC_OK` to `GVEC_ERR_INTERNAL`, closed by
`GVEC_RESULT_COUNT`; `gvec_result_string` names each and says "unknown" past the end. Output
parameters come last, are written only on success, and a failure leaves nothing allocated.

**L2 Streams.** A reading stream is a borrowed memory buffer or a file the caller names, read in
binary mode; a writing stream collects bytes in memory. Every reading stream has a lookahead buffer
in front of its source, so `peek` works on one that cannot seek, and `tell` is the source position
less what is buffered. There is no `read_line`: nothing here reads by line, because the XML parser
takes the whole document at once.

**L3 Limits.** `GVEC_Limits` caps input bytes, inflated bytes, elements, nesting depth, attributes
per element, entity expansion, entity nesting, references and diagnostics kept. Every field has a
finite default; zero selects it, and no field means unlimited, because "zero means unlimited" and
"zero means default" are two meanings for one value. Each field also has a ceiling, the limit of the
XML parser it is enforced by, which is also its default: a cap larger than the one enforcing it
would be a promise nothing keeps. A field above its ceiling is `GVEC_ERR_INVALID`, with a
`GVEC_DIAG_LIMIT` entry naming it. The diagnostics cap's default is 4096 and its ceiling 2^20.

Elements are counted by this library, after the parse, because the parser's own count is of nodes
of every kind. Every other cap is the parser's, and the parser's status is mapped back to the field.
The parser's caps that `GVEC_Limits` does not expose (name length, attribute-value length, namespace
declarations, declarations, total work) keep the parser's defaults; reaching one is `GVEC_ERR_LIMIT`
with a `GVEC_DIAG_XML` entry carrying the parser's status.

**L4 Diagnostics.** The caller owns a `GVEC_Diagnostics` and every load and lowering appends to it,
on success and on failure: a failed load has no document to hold them. An entry has a severity, a
stable code, a code-specific `detail`, a line and column in characters of the original encoding, a
byte offset in the parsed UTF-8 form (of the inflated bytes for a gzip transport), the element's
local name (owned by the list) and a static message. Past the cap the first entries are kept and
the rest counted in `dropped`; an entry that could not be stored for lack of memory is counted
there too. Nothing is lost silently.

**L5 The registry.** The codecs are a `const` table in the library, in probe order. A constructor
would fill the table before `main`, but a constructor in a static archive is dropped by the linker
unless the caller links the whole archive, which is a trap for every static user; a table needs no
registration step and is complete however the library is linked. It is never written, so reading it
is safe from any thread. Each codec has a name, capability bits, and callbacks for probe, load,
dump, the two lowerings and a save slot reserved for the writer.

**L6 Transports.** A load buffers the whole input within `max_input_bytes`. If it begins with a gzip
member (`1f 8b 08`), the members are inflated one after another, each through `compress`'s streaming
decoder, and their outputs concatenated (RFC 1952: a gzip file is a series of members). The members
are walked here rather than by `compress`'s own concatenation, because only then is the input
position after the last member known: bytes there that do not begin another member are ignored with
a warning, as gzip(1) does. The output buffer is never larger than `max_inflated_bytes + 1`, so a
small member that would inflate past the cap is stopped at the cap, not after. A damaged member is
`GVEC_ERR_CORRUPT`; inflated bytes that are gzip again are `GVEC_ERR_UNSUPPORTED`. The document
records the transport.

**L7 The probe.** Each codec is asked, in order, whether the bytes are its format. SVG's probe runs
`markup`'s pull reader, with L9's options, until the first start tag, and says yes when that element
is `svg` in the SVG namespace. SVG has no magic number, and the root can sit behind a doctype whose
internal subset has no length a fixed window could know, in any of five encodings; only an XML
parser can say where the root is, so the probe asks the parser that will read the file, and the two
cannot disagree. The probe parses the prolog and stops, so a bomb in the content does not reach it.

A probe that says no gives its reason, and a load that no codec claims reports the reasons: the XML
error that stopped the probe, located, or the root element it found. A probe that cannot decide,
because an allocation failed or a limit was reached before the root, passes that result on rather
than saying no: a limit or a lack of memory is not a verdict on the format.

**L8 Loading.** The probe, then the matched codec's load: SVG's parses the bytes with
`gmark_xml_parse`, checks the root again (unreachable after L7, kept against a defect in the probe),
counts the elements against `max_elements`, reports each kept external entity reference where it is
used, and reports once when an external DTD subset or parameter entity was not read. The tree is
freed before the load returns. `GVEC_Load_Options` carries the limits and the document's allocator;
each further input (languages for `switch`, a viewport, a colour scheme, a default font) will be
added by the step that reads it, and none comes from the environment.

**L9 The XML options.** One function writes `markup`'s parse options from the limits: the DTD
processed, so internal entities expand in content and attributes; external access denied and no
resolver, so the parser has no way to fetch anything; the policy for an unavailable external general
entity set to keep it as a reference node instead of failing the load; no base URI. Every other
field is the parser's default. A test reads the options field by field.

**L10 The dump and hash.** `gvec_doc_dump` writes `vector-doc 1` (the dump format), then `format`
and `transport` lines, then the codec's own lines (none yet). `gvec_doc_hash` is the low 64 bits of
MurmurHash3 x64-128 (cutil's), seed 0, over the dump's bytes, read little-endian, so it is the same
on every target. Before the first release the format stays 1 and is extended in place.

**L11 The lowering entry points.** `gvec_doc_lower_edit` and `gvec_doc_lower_list` walk the document once and
emit the same drawing into an edit of the retained scene or into an immediate-mode list (the lowering, P1 to P10, below).
Neither publishes, renders or touches a sink.

## The typed document (T1 to T14)

`svg.h` is the public face; `src/codec/svg/` holds the build. The tree `markup` reads the file into is built into the document
and freed inside the load, so no pointer into it survives.

**T1 Tables.** The element kinds, the attributes the SVG 2 attribute index defines for each element, the presentation
attributes and the properties are generated by `tools/svg2/gen-tables.py` from the pinned pages of the Candidate
Recommendation (`tools/svg2/fetch.sh`), and `grammars.tsv` assigns a grammar to every (element, attribute) pair of the
index. The generator fails on a pair no rule maps and on a rule that maps no pair; `check-tables` regenerates the
committed tables and fails if they differ, and is shown to fail on its plants. `documentation/elements.md` is the
coverage it prints.

**T2 Ownership.** One arena per document, taken from the caller's allocator and released together. Every accessor
borrows from it; nothing has a lifetime of its own.

**T3 Elements.** One kind per SVG 2 element, `UNKNOWN` for an element in the SVG namespace that SVG 2 does not define and
`FOREIGN` for another namespace; both are kept in place with their children and attributes, and never rendered.
Character data is kept where it is read (`title`, `desc`, `style`, `script`, the text elements, `a`, `foreignObject`,
`metadata`, and under unknown and foreign elements) and, anywhere else, when it is not only white space, exactly as
written and in order among the elements around it.

**T4 Attribute classes.** Every attribute is kept, in source order, with its raw text and where it was, in one class:
`TYPED` (parsed), `INVALID` (its grammar failed; unspecified, with a located diagnostic), `PROPERTY` (a CSS property or
presentation attribute, held as written for the cascade), `RAW` (defined by SVG 2 but not read in this version:
animation, filters, ARIA, `data-*`, SVG 1.1 leftovers), `UNKNOWN` (not defined for the element, or foreign) and
`SCRIPT` (an event handler, never evaluated). Namespace declarations are not attributes. `style` is a property;
`d` of `path` is path data and also a presentation attribute.

**T5 Numbers and lengths.** SVG 2's `<number>` through `math`'s correctly rounded conversion, the same bits on every
target; an overflow is invalid, an underflow is zero. A length is a number and one of the CSS units (ASCII
case-insensitive), kept as written and never converted here (`em` and `ex` need the cascade). Angles likewise.

**T6 Lists.** Numbers or lengths separated by white space and one optional comma, bounded by `max_list_items`; a trailing
comma is an error; a `points` list accepts SVG 2's coordinate followed directly by a negative one, and an odd count
keeps the complete pairs.

**T7 Path data.** The grammar of SVG 2 section 9.3, both forms: the commands as written (letter, arguments, and
whether the letter was an implicit repeat) and the absolute form (every point absolute, `H`/`V` as lines, the
reflected control points of `S`/`T` written out, an arc left in endpoint form for the shape family to convert).
An error keeps the segments before it with the byte offset; a path must begin with a moveto; a coordinate that
overflows is an error at its segment; `max_path_segments` bounds the count.
The bearing commands `B` and `b` (SVG Paths) are read too: they set, or turn, the angle that the relative commands after them are turned by, make no
segment, and stay in the first form.

**T8 Other grammars.** `viewBox` (a negative size is invalid, a zero size is kept), `preserveAspectRatio` (with the SVG 1.1
`defer` accepted and ignored), `orient`, a stop's `offset`, integers, enumerations (case-sensitive, from the CR),
`refX`/`refY` with their keywords, language lists, extension lists, and references.

**T9 References.** `href`, or `xlink:href` when there is none, is an internal reference (`#id`, percent-decoded),
a `data:` URI (RFC 2397, parsed here; decoded by `gvec_svg_data_uri_decode`, through `cutil`'s base64 for the base64
form), or an external reference, kept and never fetched. Ids resolve within the document only; a duplicate keeps the
first in document order and is diagnosed.

**T10 Cycles and expansion.** A `use` is on a cycle when it is in a strongly connected component of the graph in which a
`use` points at every `use` inside its referent's subtree, or is itself inside its referent; every member is marked,
diagnosed once, and its reference cut. Gradient and pattern `href` chains are cut the same way (a `filter` has no `href`: Filter Effects 1 took it out, and Chromium with it). The number of
elements each `use` instantiates is computed bottom-up without expanding anything, in O(n log n) however large the
ranges are, and compared with `max_reference_expansion` per `use` and for the uses no other `use` contains; a
`use` over a bound is marked and not instantiated, and the document still loads.

**T11 Conditional processing.** `systemLanguage` is true when a language of the caller (`GVEC_Load_Options.languages`,
default `en`) equals one of its tags or is a prefix of one followed by `-`, ASCII case-insensitively; `requiredExtensions`
is true when every URL of its list is in `GVEC_Load_Options.extensions`, which is empty by default: the library has no language extension of its
own, and only the caller knows what it draws in a `foreignObject`; an empty value of either is false; `requiredFeatures`
is not SVG 2 and is ignored. An element whose condition is false is treated as `display: none`, and a `switch` records
the first renderable child whose conditions are true.

**T12 Animation and script** are kept. Script is never evaluated. Animation is not applied in a static lowering, the default, with one notice per
document; a lowering at a time applies it (A1 to A12). The typed document is the one the file says; the animated one is made from it for each time.

**T13 Keys.** An element's 64-bit key is the hash (Murmur3, little-endian bytes) of its parent's key and either its
`id` or its kind and its place among the siblings of that kind. Two elements that come out equal are told apart
deterministically and the later is flagged. An element with an id keeps its key when elements of other kinds
are inserted around it.

**T14 Dump and hash.** `vector-doc 1` is extended in place with an element line, an attribute line and a text line
per node in document order: keys in hex, numbers in the shortest spelling that reads back to the same bits, strings
with every byte outside printable ASCII, the quote and the backslash escaped. The hash is unchanged.

**Limits** added: `max_path_segments`, `max_list_items`, `max_reference_expansion`, `max_text_bytes`. Character data
past the last is a failed load (a structural bound); the others are located errors on the attribute or the `use`, so
one hostile attribute does not erase the rest of a drawing.

## The style of the document (C1 to C14)

`style.h` is the public face; `src/codec/svg/style/` holds the parts. The engine is the `markup` library's: its registry of
properties, its cascade, `var()` and the computed value of every type. This library does not tokenise, parse or cascade
CSS; it supplies the SVG view of the engine, runs it over the document, and resolves the used values only an SVG
renderer can.

**C1 The property set.** `tools/svg2/properties.tsv` names every property of the Candidate Recommendation's property
index and presentation attribute list, and the properties the chapters take from other modules (`transform`, `mask`,
`filter`, `mix-blend-mode`, `isolation`, `paint-order`, `vector-effect`, the geometry properties, the font and text
properties). The generator fails when a property of either page is not in the file, writes `svg_prop.h` (one enumerator
for each) and `documentation/properties.md`, and `check-tables` fails when they differ.

**C2 Registration and overrides.** Each property is `generated` (the pin the registry of `markup` is made from defines it
and the definition stands), `registered` (the pin lacks it: `color-rendering`, `glyph-orientation-horizontal`, `shape-subtract`) or
`overridden` (the pin defines it differently from the CR or cannot decide a value for it: `fill` and `stroke`, whose
`<paint>` has no `<color>` in Fill and Stroke 3; `stroke-width`, which that module makes a list; `stop-color` and
`stop-opacity`, which have no initial value; `text-spacing-trim`, whose pin is older than CSS Text 4 and refuses most of its keywords, and the shorthand `text-spacing`, which takes that grammar and expands it here). An override is never silent:
`gvec_svg_style_context_override_at()` lists them with the sentence they rest on, and building the registry fails if a
`generated` property is not in the pin or a `registered` one is.

**C3 Instances.** An element is drawn once for each place it is drawn, and a style is a property of the element *as
drawn*. The handle is an instance: an element and the instance it inherits from. The root, a child of an instance, and
the referent of a `use` are made by the caller as it walks; the referent's inheritance parent is the `use`, its tree
parent the element it is written in, and every descendant has the clone's root as an inheritance ancestor. A style is
computed the first time an instance is read, from its parent's style, iteratively (a chain of `use` is bounded by memory
and not by the stack), and kept. Nothing expands `use`: the cost is what is drawn.

**C4 Feeding the cascade.** A presentation attribute enters at the engine's presentation-attribute origin (author level,
specificity 0, ahead of every rule) with SVG's attribute-only spellings as options of the engine (a unitless number is a
length in `px`, `transform` in SVG's list syntax); `style` enters as the element's declaration block, with `!important`.
A declaration that is not a value of its property is dropped, as CSS says, and reported
(`GVEC_DIAG_STYLE_INVALID`) once for the element, at the attribute that holds it, with the declaration's byte offset in
the attribute's value in `detail`. The registry's table of presentation attributes is the engine's SVG 2 table with the two
attributes of the CR's list that the served draft dropped.
The root of a document that is embedded with link parameters also has `color: env(color)` and `accent-color: env(accent-color)` at the user agent
origin (CSS Linked Parameters 1, 3.1), and every `env()` of the document reads the parameters by name.

**C5 Computed values** are the engine's: `em`, `ex`, `ch` and `rem` are absolute, a color is the declared color, `calc()`
is simplified. A document has no fonts, so the metrics a font would give are the fallbacks CSS names (`ex` and `ch` are half
the font size, `cap` seven tenths, `ic` one `em`, a `normal` line height 1.2 `em`).

**C6 Lengths and viewports.** A length is read as a used value in user units: absolute units by CSS's fixed ratios, `vw`
`vh` `vmin` `vmax` against the viewport of the load options (300 by 150 by default), and a percentage against the basis
the property names: the width of the nearest viewport (`x`, `width`, `cx`, `rx`), its height (`y`, `height`, `cy`, `ry`) or
the normalised diagonal `sqrt((w^2 + h^2) / 2)` (`r`, `stroke-width`, `stroke-dasharray` and `stroke-dashoffset`). The
viewport an instance is resolved against is the one its parent establishes: the outermost `svg` is the load options'
viewport sized by its own `width` and `height`; a nested `svg`, a `symbol` drawn by a `use` (which overrides its `width`
and `height`) and a `marker` (`markerWidth` by `markerHeight`) establish their own; and when the element that establishes
one has a usable `viewBox` the basis is the `viewBox` size in user units.

**C7 `currentColor`** is the element's computed `color`, not the host's foreground. When `color` is `CanvasText`, its
initial value, the used value is the waist's foreground, so that a host (an icon, a font's glyph) can supply it; a `color`
that is specified is a concrete color even when it is black. Keyword `currentcolor` is inherited as a keyword, so it is
resolved against the element that uses it.

**C8 Colors** are straight `double` components and the color space of the waist, never 8 bits. sRGB, linear sRGB, Display P3,
linear Display P3 and Adobe RGB (1998) are carried as they are; Rec. 2020 and ProPhoto RGB, which the waist cannot carry as
written, are converted with the `color` library's matrices to linear Rec. 2020; `hsl()` and `hwb()` are converted in
`double`. `lab()`, `lch()` (D50), `oklab()`, `oklch()` and `color(xyz ...)` are converted exactly (CSS Color 4, 9) and Bradford-adapted
to linear Rec. 2020 too, a color outside the gamut kept with a component beyond `[0, 1]` for the sink to map into its target. `color-mix()`, relative colors,
`alpha()` and `contrast-color()` are computed by the engine to a color of one of these forms (with the element's `color` where `currentcolor` is written) and read
from it; `device-cmyk()` is the naive conversion unless the document names a `@color-profile device-cmyk` for it. The system colors are a table of the library's own (CSS Color 4 leaves their values to the user
agent, and the two browsers differ): Chromium's values, light and dark, a deprecated name being the color CSS Color 4 maps it to; `Canvas` and
`CanvasText` are the document's background and foreground. A `color()` in a space a `@color-profile` names (and `device-cmyk()` when the document names a profile for it) is converted through the ICC profile that
rule's `src` names, which the caller's resolver supplies (`GVEC_RESOURCE_COLOR_PROFILE`, bounded by `max_image_bytes`, resolved against the document's base; an `@font-face` font is `GVEC_RESOURCE_FONT`, likewise,
asked once per document), by the `color` library's transform at the rule's rendering intent to linear Rec. 2020; the browsers ignore `@color-profile`, so the oracle
draws such a declaration as if it were not written and a document that uses one is not compared. What is refused is a profile that cannot be had (no resolver,
refused, not found, not an ICC profile, not RGB, CMYK or gray, with no table for the intent, or with other channels than the color writes): reading one is `GVEC_ERR_UNSUPPORTED` and a `GVEC_DIAG_UNSUPPORTED_COLOR_SPACE` with the element's
location. A system color inside a `color-mix()` or a relative color is written to the engine as the `rgb()` color the table gives in the element's scheme (`CanvasText`, the
document's foreground, which a computation cannot leave open, as black in the light scheme and white in the dark). `Canvas`, `CanvasText` and `light-dark()` follow the element's used color scheme: `color-scheme:
normal` is light, and the preference of the load options decides only for an element that supports both. `gvec_doc_color_scheme()` reports the root's
used scheme: a caller that shows the document in a frame paints an opaque canvas where it is not the embedding element's (CSS Color Adjust 1).

**Wide colors.** `color(rec2020 ...)` is decoded by a power of 2.4 (BT.1886); `rec2100-pq`, `rec2100-hlg` and `rec2100-linear` are
read into linear Rec. 2020 with HDR reference white (203 cd/m^2) as 1, a PQ or HLG signal past 1 being held at 1.

**C9 Other used values.** `transform` is the list of its functions, the origin and the box; with the initial
`transform-box: view-box` every percentage is of the nearest viewport and the map is final, with another box a percentage
depends on a bounding box that only the lowering has and `gvec_svg_transform_resolve()` makes the map from it. The maps
come from the shape family's constructors (a quarter turn is exact). An undeclared `transform-origin` is `0 0`, the used
value of the initial value of an SVG element without a layout box. A dash array has an even number of entries (an odd
list is repeated) and is `none` when its entries sum to zero. A paint is `none`, a color, a paint server with its
fallback, `context-fill` or `context-stroke`; a `url()` with no target, or whose target is no paint server, is the
fallback and otherwise `none`, and is reported. `clip-path`, `mask`, `marker-*` and `filter` are read as lists of
references.

**Motion paths.** An element with an `offset-path` (Motion Path 1) is put on it between `scale` and `transform`: the lowering makes the path
(`ray()`, a basic shape, the shape a `url()` names, or a `<coord-box>` alone), measures it, and `gvec_svg_transform_resolve()` applies the placing.
For an SVG element every `<coord-box>` is the view box, as the module says; the offset anchor is in the element's user space, by default the
`transform-origin`, so the drawing is `translate(position) rotate(direction) translate(-anchor)`. An `offset-position` of `auto` leaves the anchor
where it is. Chromium 159 gives a basic shape of an SVG element a reference box of no size, and Firefox 162 takes the element's own place off the
position; on `path()`, `url()` and `offset-position` lengths they agree with what is built here between them. The root `svg`, a CSS box, is left to
its host.

**Three dimensions.** A transform with a 3D function (or a `translate`, `rotate` or `scale` that leaves the plane, or a parent's `perspective`)
is composed as a 4 by 4 matrix and the plane z = 0 flattened: the map is the element's if it is affine, and the element is refused if it is
a projection, the waist being affine. A percentage, and a parent's `perspective`, need `transform-box: view-box`. Chromium 159 does not apply
`perspective` to an SVG element and Firefox 162 does, as the module says.

**C10 Reference cycles through properties.** `gvec_svg_style_resolve_references()` adds the references of properties
to the typed document's graph (`href`, containment and the properties) and finds its strongly connected components with
Tarjan's algorithm, without recursion. A component that holds a reference of a property is a cycle: every element in it
is reported once, and the reference that closes it is read as cut. A cycle that exists only inside a `use` clone is the
lowering's, which holds the stack of the elements it is instantiating.

**C11 Limits.** `max_style_bytes` (a longer `style` attribute is dropped and reported), `max_declarations` (a list with
more is dropped and reported), `max_custom_expansion` (a value that expands past it is invalid at computed-value time,
and reported), `max_gradient_stops` (a gradient with more stops is refused with `limit`). The engine's other bounds are its defaults.

**C12 The accessor.** `gvec_svg_get()` is one generic read of a typed value over the generated enumeration, and
`gvec_svg_get_specified()` the computed value as text with where the cascade got it. A value is owned by the context.

**C13 The dump** of an instance's style is the engine's canonical text; the hash covers every element of the document in
its own context. The document's dump is independent of styles and does not change when the cascade does.

**The oracle of style.** Two browsers are the independent readers. `tools/doc-oracle/style_dump.c` writes the used value and
the computed value of every property of every element with an id of a fixture (`tests/data/svg-style/`), and the same
properties are asked of a pinned Chromium and a pinned Firefox (`tools/oracle/containers/browser`) for the same document,
compared as typed values. A browser does not expose the style of the clone a `use` makes, so the fixture is first rewritten
with every `use` replaced by a group that carries its attributes and holds a copy of its referent, which is what SVG 2
defines a `use` to be; the rewriting shares no code with the library. Every difference is classified with the sentence of the
text that decides it, and a difference of class `ours` is refused. The lengths, percentages, colors and rotations are also
checked against vectors computed outside the library in exact arithmetic (`tools/gen-style-vectors.py`): a length is within
one unit in the last place of the exact conversion, a percentage of an axis within one, of the diagonal within two.

**C14 The engine is shared.** Building the registry and the initial values costs milliseconds, about forty times what
loading an icon costs, and depends only on the viewport, the color scheme and the bound of `var()` expansion. Contexts made
with the default allocator share engines kept for each environment (eight at most), which are immutable and safe on any
thread; `gvec_svg_style_cache_clear()` releases them. A context with another allocator builds its own engine through it.

The `userSpaceOnUse` percentages of a box's `clip-path` or `mask` that is a `url()` are of the viewport of the `svg` that holds
the element referred to (a `<svg width="0" height="0">` of definitions gives zero), as both pinned browsers take them; those of
its `filter` are of the box's border box.

## The lowering (P1 to P10)

`lower.h` is the public face; `src/codec/svg/lower/` holds the walk and the two emitters. The lowering reads the typed
document and the used values of the style layer and nothing else: no XML and no CSS text, and `check-front-end` fails if
an object of the lowering references the `markup` library or the loader.

**P1 One walk, two emitters.** The walk (`lower_walk.c`) visits every element in the context it is drawn in and builds a
drawing tree: fills, opacity groups, clips, and `use` nodes that hold a picture's content. It owns every decision: what is
drawn, what is refused and why, the maps, the paints and the paths. The list emitter records the tree in a `GSHSCENE_List`;
the edit emitter makes keyed nodes of it. An emitter decides nothing, so a decision cannot be made twice, once for each
form. Every map is composed once and normalised (composed with the identity, which is what a retained scene does to the
groups above an item), so the recorded list and the list a published version emits are equal in every bit.

**P2 The equality gate.** For every document the list a published edit emits equals the list recorded directly
(`gshscene_list_equal`, and the same hash), and the two render to the same raster. The unit tests check the first on every
document they lower; `make check-lower-gate` checks both on the fixtures of `tests/data/svg-lower`, and against the golden
file of each (`tests/golden/lower`: the hashes, the diagnostics and the list's dump, which `make update-lower-goldens`
rewrites for review). The load fuzzer lowers every document it loads both ways and requires the same, and `fuzz_lower` does it
under each structural limit of the scene shrunk by its input, then renders with a sink that refuses most fills and maps every
entry of the report back through the trace.

**P3 The root and the viewports.** The outermost `svg` is laid out in `GVEC_Load_Options.viewport`: a missing `width` or
`height` is 100% of it. A `viewBox` and `preserveAspectRatio` make the map from the box to the viewport (all nineteen forms:
nine alignments with `meet` and with `slice`, and `none`). The scale is the correctly rounded quotient of the viewport's size
and the box's; the translation is the exact value of `a * size - scale * (origin + a * box)` (`a` being 0, 1/2 or 1) summed
as a non-overlapping expansion and rounded once, so no fused multiply-add is needed and the result is the same on every target.
`tools/gen-lower-vectors.py` computes the same entries in rational arithmetic from the decimal text of the numbers, and the
test reads them: they are an independent reference. A viewport or a `viewBox` of zero size disables the rendering of its
element (`GVEC_DIAG_RENDERING_DISABLED`, a notice, not a refusal); a negative `viewBox` is an invalid attribute and is ignored.
A fragment the caller gives (`GVEC_Load_Options.fragment`) is read as SVG 2, 16.3.1 says: an `id` makes that element the `:target` and shows a `view`
or the viewport of it, `svgView(...)` gives a `viewBox`, a `preserveAspectRatio` and a transform, and the media fragments `xywh=` and `t=` give a part
of the picture and the time of the animations. One that is not well formed asks for nothing.

**P4 Nested viewports.** A nested `svg`, and a `symbol` or `svg` drawn by a `use`, is a viewport at `x`, `y`, `width` and
`height` (the `use`'s own size overrides the referent's). `overflow` decides the clip: `visible` does not clip, nor `auto` on the outermost `svg`, any
other value clips to the viewport rectangle, which is a four-line path (exact for an axis-aligned rectangle) placed in the
parent's space, outside the viewBox map.
An `svg` that a `symbol` or a `use` places with no size is 100% of its viewport, and only the outermost `svg` and those inside a `foreignObject` take
a `width` or `height` from a style sheet.

**P5 Composition without groups.** `transform` composes into the map each item carries. A group exists for `opacity` below 1
over painted content (it carries the opacity) and for a viewport's clip; a plain `g`, a `use` with only a transform and a
nested `svg` with only a viewBox make none and cost no node. `fill-opacity` is the alpha of the paint and is no group.
`opacity` over nothing painted makes no group, and `opacity: 0` draws nothing.

**P6 What is drawn, and what is refused.** `display: none` removes an element and its subtree (a `use` of it draws
nothing); `visibility: hidden` removes an element's own painting and not its descendants' that are `visible`; a `switch`
draws the child the loader selected. Elements that are never rendered by definition (`defs`, descriptive elements, paint
servers, markers, clip paths, masks and filters as definitions, `style`, `script`, animation, unknown and foreign elements)
draw nothing and are no refusals. An element that is drawn and uses what is not lowered yet is **refused whole**: one
`GVEC_DIAG_LOWER_REFUSED` with its name, line, column and a reason (`refusals.md`), and none of it drawn, so the report and
the picture say the same thing. A rectangle, circle, ellipse or arc is refused, not approximated: they wait for the shape
family's exact primitives.

**P7 Solid fills.** `path`, `polygon` and `polyline` become a model path (move, line, quadratic and cubic, close), interned
by content; a `line` has no area and draws nothing. A path whose segments have no length draws nothing. Path data that ends
in an error draws its valid prefix. The paint is straight `double` components in their color space with the alpha multiplied
by `fill-opacity`; `currentColor` is the waist's foreground until the document sets a `color` (`GVEC_Lower_Options` can set the
foreground of the list or the edit); `fill: none` and an alpha of zero emit nothing.

**P8 `use` and `symbol`.** A `use` draws its referent in the clone's context into a picture (a list of its own, interned by
content, so equal drawings share one) and is one instance with the map `transform` then `translate(x, y)`. In an edit the
picture is a hidden group beside the instance node that draws it. A `use` that is on a cycle, that expands past the limit or
that names another document is refused (`external-reference`) unless the caller gave a resolver (the Resources section); one that names nothing draws nothing.
The clone is in a tree of its own that ends at the referent (SVG 2, 5.6.2): a selector of the document's sheets does not match across the `use`, and a
sheet sees the clone's root as a root with no parent. A `use` of another document with no fragment is a `use` of its root element, and `:target` in it
is that root or the element the fragment names. A `symbol` whose `display` is `none` by an attribute or a style is not drawn, though the user agent
sheet of SVG 2 has it always displayed: both browsers leave it out.

**P9 Keys, and the trace.** An edit's nodes are keyed in one domain of this library, by the element's key, the chain of `use`
elements above it and the node's role, so a lowering again finds its nodes: it sets each to the properties it has (which
changes nothing), adds the new ones, moves the ones that are out of place and removes the ones the document no longer has.
All of them are under one group of the library's, placed under `GVEC_Lower_Options.parent`, so that removing what is stale
cannot reach a node of the caller's. A `GVEC_Lower_Trace` records which element every item came from, so an entry of a sink's
report prints as `line 40, path: ...`: for a list through the chain of indexes (an instance and then an item of its picture),
for an edit through the version, the node and its key. An entry it cannot place is returned as unplaced, not dropped.

**P10 The scene's limits.** The walk holds the drawing to the structural limits of the scene it is told of
(`GVEC_Lower_Options.scene_limits`, else the defaults): the levels of nodes, the clips and groups open in one list, the
pictures nested in pictures, the items of a list, the items once every instance is expanded and the nodes of a version. An
element that does not fit is refused whole with the reason `limit`, in both forms, so a hostile document cannot make the
caller's publish fail. The walk's model of each is tested against the scene's own: the deepest drawing it accepts is the
deepest the scene publishes. (A retained scene counts the occurrences of its nodes against `max_expansion`, a use being its
instance and the target it draws, and a list counts items, a group being a push and a pop; the walk checks both.) The depth of the
walk itself is bounded by `max_depth`.

**K1 Strokes.** A stroke is an item of the shape waist beside the fill: this library names the style (`stroke-width`,
`stroke-linecap`, `stroke-linejoin`, `stroke-miterlimit`, `stroke-dasharray`, `stroke-dashoffset`) and the paint, and the
shape family outlines, dashes and joins. Nothing here approximates a join or a dash. A width, a dash or an offset outside
the range the waist carries refuses the element with `limit`; a miter limit above the waist's bound is clamped to it, the edge
a join that sharp cannot be told from a bevel. `miter-clip` and `arcs` are joins of the waist. A stroke that cannot be seen
(a width or an opacity of zero, or `none`) draws nothing.

**K2 A pair, whole.** A shape's fill and stroke are appended together, both or neither, under the one opacity group of the
element: a refusal of either (a gradient, a paint outside the waist's colors, a value past a limit) refuses the element and
nothing of it is half drawn. A `polyline` is stroked open and filled closed; a `polygon` is closed for both; a `line` has a
stroke and no area; a subpath of no length is kept for a stroke, whose cap draws it.

**K3 Paint.** A stroke's paint is read as a fill's, with `stroke-opacity` as the alpha. `context-fill` and `context-stroke`
are the paints of the element a marker is drawn for (K8) or of the `use` whose referent they are in (P8); anywhere else they are refused with `context-paint`.

**K4 `vector-effect`.** `non-scaling-stroke` makes the stroke in the host coordinate space (SVG 2, 8.12), which is the box of the outermost
`svg`: a zoom or a transform of what embeds the document scales it as it scales the rest. Where the way from the element to that space keeps shapes, the
width, the dashes and the offset are divided by its scale; where it does not, the path itself is taken there and stroked. Any other value is
refused with `vector-effect`: the others change what the picture is, not how a stroke is drawn. `pathLength` scales the dashes and the offset by the
length of the path as measured over the one the author gives, in the space the stroke is made in; one of zero makes every length that is not zero longer
than the path.

**K5 `paint-order`.** `normal`, or the keywords `fill`, `stroke` and `markers` in the order listed with the ones left out
following in that order, decide the order of the fill, the stroke and the marker instances within the element, in the list and
in the edit's child order.

**K6 The geometry of a stroke and of a marker are the same path.** The centerline is the element's path as written (a polyline
open, a polygon closed); the vertices markers go on are read from it.

**K7 Marker positions.** `marker-start`, `marker-mid` and `marker-end` (and the `marker` shorthand) apply to `path`, `line`,
`polyline` and `polygon` and to no other shape. The start marker is at the first vertex of the whole path, the end marker at the
last, and a mid marker at every other vertex, including the starts and the ends of the other subpaths; the vertex of a close is
a vertex. The vertices, and the direction at each (the incoming and the outgoing, the bisector, and the rule for a segment of no
length and for the corner at the start of a closed subpath), are the geometry library's: this library computes no tangent. A
reference to nothing draws no marker, and a reference to an element that is no marker draws none and is said. A close right after a close is a vertex of its
own. Where a path turns straight back on itself there are two bisectors, and the one a quarter turn before the way in is taken. Both are what the browsers do.

By default a closed path's first and last vertex take the direction the geometry library gives, the bisector of the segment before and
the one after. SVG 2 (13.7.4) does not say whether the closing segment is the one before the start, and says nothing of a reversal or a
segment of no length, and the renderers differ: the browsers bisect; `resvg`, Batik and Inkscape point the start marker along the first
segment and the end marker along the last. `GVEC_LOWER_MARKER_CLOSED_ENDS_OPEN` selects the second, taking the incoming and outgoing
directions of the vertex from the same library; the vertices in the middle of a path are unchanged. The conformance runner sets it,
because the reference images are `resvg`'s.

**K8 The marker, and where it goes.** A marker is a viewport of `markerWidth` by `markerHeight` (3 by default), with a `viewBox`
and `preserveAspectRatio` as any other, and its content is **a picture drawn once for each vertex** under the map of the shape
(its `transform`), the vertex, the rotation, the scale and the reference point. `orient` is an angle in degrees, `auto` (the
vertex's direction, built from the unit direction itself, so the quarter turns are exact), or `auto-start-reverse` (`auto` turned
half way round at the start). `markerUnits` is `strokeWidth` (the used `stroke-width` of the shape, whether or not it is
painted; a width of zero draws no marker) or `userSpaceOnUse`. `refX` and `refY` are in the content's coordinates; their
keywords are 0%, 50% and 100% of the viewBox from its origin (of the viewport without one). `overflow` other than `visible`
and `auto` clips the content to the marker's viewport, a rectangle in the picture's own coordinates. A marker of no size draws
nothing and is said. The content inherits from where the marker is in the document (the instance it is drawn in is made from the
root down through the marker's ancestors) and not from the shape, and the percentages in it are of the marker's viewport.

**K9 Context paint, and the bound.** Inside a marker `context-fill` and `context-stroke` are the paints the shape has, so a
marker used by two shapes with different paints is two pictures, and by two with the same paints, one. The instances are counted
over the whole lowering, those of markers inside markers too, against `GVEC_Lower_Options.max_marker_instances` (by default and
at most half the nodes a version of the scene may hold); the element that would pass it is refused whole with `limit`. A picture
nested past the scene's depth is refused where it is. A marker whose content refers back to it, or a marker that names another that names it, is cut by a walk of the document's markers in document order, depth
first, each once: a reference in the content of a marker to a marker still on the walk is cut (Chromium's rule, which `painting/marker/recursive-5` follows), and
the document's reference graph says so when it loads: nothing recurses, because only the references that close a cycle of the walk are cut.
A context paint that is `currentcolor` is that keyword, and so the `color` of the element inside the marker or the `use` that is painted.

**K10 Which shapes have markers.** Every shape does, a `rect`, a `circle` and an `ellipse` included (SVG 2, 13.7: markers are painted along "any shape element"); the vertices are those of the shape's path, so the start and end markers of a closed shape are at its first vertex. A marker on a path with an
elliptical arc is placed like any other: an arc is one segment that ends one vertex, at its authoritative end.

**X1 Arcs.** Path data holds an arc in endpoint form and the lowering gives it, as written, to the geometry library's
endpoint constructor with the current point, the end, the radii, the rotation in degrees and the two flags. The library owns
SVG 2's radius correction (a zero radius is a line, a negative radius its absolute value, radii too small scaled up) and the
degenerate cases (equal ends add nothing). Nothing in this library computes a centre, an angle or a conic, and a path with
arcs stays a path with arcs all the way to the sink. The reference vectors of the tests are made by a script that shares no
code with either library (`tools/lower/gen-arc-vectors.py`, 80-digit decimal arithmetic).

**X2 `rect`.** The style layer gives `x`, `y`, `width`, `height`, `rx` and `ry` as used lengths in user units (a percentage
is already of its basis). A width or height that is zero, negative or `auto` is not rendered. `rx` and `ry` take each
other's value when one is `auto` (a negative value is an error and is dropped by the style layer, so it is `auto`); both
`auto` is square; each is then clamped to half its side; a zero radius is a plain rectangle. The waist is handed the resolved
radii, equal in the four corners, because the rule that clamps each radius alone is SVG's, not the waist's.

**X3 `circle` and `ellipse`.** `r` (or `rx` and `ry`, each taking the other's value when `auto`) of zero or less is not
rendered; otherwise the ellipse primitive, which starts at three o'clock and turns the positive way, as SVG 2 says, so dashes
and markers begin where a browser's do. A circle is an ellipse of equal radii.

**X4 A shape is its tag.** The path of a `rect`, `circle` or `ellipse` is interned through the waist's primitive constructor,
so the resource carries the tag a document writer or an analytic sink reads; the renderer ignores it and draws the path. A
stroke of one of them is a stroke of the tagged path.

**H1 Gradients.** A `linearGradient` or `radialGradient` paint is one gradient resource of the waist (interned, so equal content is
one handle however many shapes it paints), with a map from gradient space to the element's own space. With `objectBoundingBox`
units, the default, the map is the box of the element's fill geometry (the stroke left out, from the geometry library's bounds;
a line's is its extent) composed with `gradientTransform`, and a coordinate is a fraction of the box; with `userSpaceOnUse` the
map is `gradientTransform` and a percentage is of the viewport (of its normalized diagonal for a radius). A box with no width or no
height takes the paint after the `url()` when the document gave one (a color, or `none`), and is `none` with a notice when it did not; so is a
`gradientTransform` or a `patternTransform` with no inverse. An empty transform list is the identity, and a negative `r` or `fr` is an attribute in error, which is as one
that is not there. `spreadMethod` is the waist's extend mode. A paint server, a `clipPath`, a `mask`, a `marker` or a `filter` that stands where the content model has
no such element (in a `text`, a shape, an `image`, a `title`, a `filter`, or straight in a `foreignObject`) is not in the rendering tree: a reference to it, a
template's `href` among them, finds nothing. A `clipPath`, a `mask` or a `filter` of `display: none`, or under anything that is, is off, and the element is
drawn as though it were not named (the SVG Working Group's resolution of 2019-09-30 on fxtf-drafts issue 245, against the texts' "available for
referencing"). The texts say the same of gradients and patterns, and both pinned browsers do not paint with one that is `none` itself, or under a `defs`
or an `svg` that is, so such a one is not found either; under a `g` that is `none` it is, as the text says and Chromium does. A `marker` is as
those, except that its own `display` means nothing. For the property to say this the user agent sheet does not set it on these elements.

**H2 Stops and inheritance.** The stops are the `stop` children of the first gradient of an `href` chain that has any; each
offset is clamped to `[0, 1]` and never goes below the one before it. A stop's color is its `stop-color` with `stop-opacity`
multiplied in, and `currentColor` is the `color` of the stop as the cascade gives it (the waist's foreground when none is set). No
stops is `none`; one stop, a radius of zero and a gradient with both ends at one point are the last stop's color as a solid paint.
The attributes the two kinds share (`gradientUnits`, `gradientTransform`, `spreadMethod`) come from the first gradient of the chain
that has them, and the geometry (`x1`, `cx`, `fr` and the rest) from the first of the same kind; a chain that comes back to itself is
followed until it repeats, through `gvec_svg_element_href_target_uncut()`, because the document cuts the edges of a cycle and a
gradient on one still has what the chain gave it before it returned. What of a gradient does not depend on the element painted
with it (its stops, transform, units and spread) is read once.

**H3 Radial, and what is not lowered.** A radial gradient is the waist's two circles, the focal point and `fr` the start and the
center and `r` the end, with the focal point defaulting to the center; where they do not contain one another the waist's two-circle
rule decides, not a clamp in this library. A gradient with `color-interpolation: linearRGB` names linear-light sRGB as the waist's interpolation space; its stops stay the
document's sRGB colors and the waist converts each, so the ramp between them is walked in linear light (other renderers ignore the
property on a gradient and walk sRGB; this follows the property). A gradient named by `context-fill` or `context-stroke` is placed in the box
of the context element, not the element drawn (H13), and stays there when a marker or a `use` inside hands it on. Colors are
interpolated straight, as the waist's `premultiplied` field says. A gradient with more stops than `max_gradient_stops` (65,535,
the most the scene carries) is refused with `limit`; the option can lower it.
Where the start and the end circle are one and the same, SVG 2 has nothing be painted. The browsers paint, Firefox the last stop's color everywhere, and
this library, as Chromium, takes the limit of a start circle that grows to the end circle: the first stop's color inside it and the last's outside, or
with a repeated ramp its average color.

**H9 Clips.** `clip-path` naming a `clipPath` is a clip of the waist around what the element draws (never an alpha mask): one clip
push, then the element's fill, stroke, markers and opacity group inside it, then the pop. The clip's map is the element's own space
(its frame and its `transform`), then the `clipPath`'s `transform`, then, for `clipPathUnits="objectBoundingBox"`, the box of the
element's fill geometry (a group has no box here and is refused; a box with no width or height gives nothing to place the clip in,
so the element is not rendered), then the child's `transform`. A shape of `display: none`, `visibility: hidden` or no area adds
nothing to a clip, and a clip of nothing lets nothing through. `clip-rule` is the child's own. A reference to nothing, or to what is
no `clipPath`, draws the element unclipped.

**H10 Clips that are clipped.** A `clip-path` on the `clipPath`, or on its one shape, is an intersection: a nested push, outermost
first. A chain of references that comes back to a `clipPath` it has already made is followed until it repeats, through the same
uncut reference as a gradient's, and stops there.

**H11 Several shapes.** The shapes of a `clipPath` with more than one that draws are one union clip of the waist: its members are
the shapes' paths, each with its own `transform` and `clip-rule`, and the clip's map places them as a whole, as H9 says. The region
is the union of the members, quantized once, so abutting shapes leave no seam; overlapping members are the sink's work. What clips a
member in turn is an **inner clip** of it: the `clip-path` of a shape, of a `use` child (in the use's space, its `transform` and not its
`x` and `y`), of text, and of the `clipPath` itself (an intersection around the union) is a `clipPath` or a basic shape, and the
region it makes is a union of its own, so that a shape cut by several unions is a member for each term of their product (up to a
limit of terms, past which the element is refused). A clip in the units of the bounding box that clips a shape of a clipPath is
placed on **that shape's** box (a `use`'s the use's), not on the box of the element the outer clip is applied to; and a basic shape on
the `clipPath` itself is measured against the element the clipPath is applied to, as Chromium does (Firefox ignores one). Text in a
`clipPath` is the outlines of its glyphs and the lines of its decorations, each piece with the `clip-rule` of the span it is of; a
`use` of text is the same, placed by the use. A `use` child that names a shape or text is that shape or text, placed by the use's `transform` and its `x` and
`y` (the shape's own `transform` comes after), and one that names anything else (a group, a `symbol`, nothing) is not a valid child and adds
nothing, so a clip of only those lets nothing through.

**H12 Basic shapes.** `clip-path: inset() | circle() | ellipse() | polygon() | path() | shape()`, with an optional geometry box, on an element
is one clip region in that element's space (its `transform` moves it); `rect()` and `xywh()` are computed by the style engine to
`inset()`, so they are the same. The box is the fill box, the stroke box (the default: the fill box widened by half the stroke width,
which is exact for a rectangle, circle or ellipse; for a path, line, polyline or polygon a join or a cap reaches further and the box
is refused), or the view box (whose origin must be the viewport's). A group, a `use`, a nested `svg`, a `switch` and text are measured
by the box of what they draw (the stroke box takes in the strokes of what is inside); one that holds a `foreignObject` has the rectangle the caller's callback answered
with in its box (design F3), and is refused only where the callback is missing. A circle with no radius is `closest-side` of the fill box and a percentage is of the normalized diagonal, as
CSS Shapes says; a percentage in `inset()` is of the width for the left and the right and of the height for the top and the bottom,
whatever the number of values. `inset()` radii that overlap on a side are all scaled by one factor, as CSS Backgrounds does.
`shape()` is read as the path data it stands for (`move`, `line`, `hline`, `vline`, `curve` with one or two control points, `smooth`,
`arc` with its sweep, size and rotation, `close`; `to` is absolute and `by` relative, a curve's controls relative to the start of the
command), its coordinates from the box's top left corner. A shape with no area lets nothing through. A basic shape on a clip's
shapes is an inner clip (H11).

**H13 Bounding boxes of groups, and context gradients.** A `clipPath` in `objectBoundingBox` units on a group is placed in the box of what
the group draws: the union of the fill boxes of the shapes in it (and in the `g` and `a` inside it), each moved by its transforms; a
rotated or skewed shape is boxed by its segments, one with an arc by its box, `display` takes a shape out and `visibility` and `opacity`
do not. The box also takes in text, an image, a `use`, a `switch` (the child it draws) and a nested `svg` or a `symbol` drawn by a `use` (their content through the
viewBox, the clip of the viewport not shortening it, SVG 2, 8.10); a group that holds a `foreignObject` has the box of the rectangle its callback answered with (F3), and none, so a refusal, where there is no callback. A gradient that `context-fill` or `context-stroke` names is placed in the box of the context element, in that element's user
space: for a marker, the shape the marker is on (the picture's placement and the drawn shape's own map are undone), for a `use`, what its
referent draws, moved by `x` and `y`. A paint a shape takes from an outer context stays refused, and so does a pattern one.

The same box sizes a document that gives no size. With no `viewBox`, a missing `width` is the right edge of the drawing and a missing `height`
its bottom edge, from the origin, with each stroke reaching half its width past its shape (a join or cap that reaches further is not counted):
that is what `resvg` does and what the reference images show. A document that holds anything the box does not take in (a `use`, text, an image)
or draws nothing is the load's viewport, as before. A negative size is not treated this way (H16).

**H14 Shape rendering.** `shape-rendering` of `crispEdges` or `optimizeSpeed` asks the fill and the stroke of a shape for no antialiasing:
each item is recorded with the waist's no-antialiasing mode, so a pixel is covered whole when its center is inside the shape and not at all
otherwise. `auto` and `geometricPrecision` leave the default. The property is inherited, so it is read on each shape, and a group has none
of its own. A sink that cannot draw the mode draws the item antialiased and the plan reports it approximated.

**H15 A gradient with no stops.** Its paint is `none` (SVG 2, 13.2.3), and the paint after the `url()` is not used: the fallback is for a
reference that cannot be resolved. `resvg` and Batik use it, the browsers do not, so `GVEC_LOWER_GRADIENT_NO_STOPS_USES_FALLBACK` draws the
fallback, when the paint has one. A paint with no fallback is `none` either way.

**H16 A negative size on the root.** A negative `width` or `height` of the root `svg` is an error and nothing is drawn, with the notice that
rendering is disabled, as for a size of zero. SVG 1.1 says it is an error, SVG 2 is silent on a negative one, and the browsers and `resvg`
all draw nothing, so there is no flag. A negative size on a nested `svg` or a shape is as it was.

**H17 Patterns.** A `pattern` paint on a fill or a stroke is the waist's pattern resource. The cell is `x`, `y`, `width` and `height` (read through the
`href` chain, as are `patternUnits`, `patternContentUnits`, `patternTransform`, `viewBox` and `preserveAspectRatio`), the steps are the cell's size, both
axes repeat, and `patternTransform` is the map from pattern space to the user space of the element painted. With `patternUnits` of `objectBoundingBox`
(the default) the cell is a fraction of the element's box, a percentage being that over 100; in `userSpaceOnUse` a percentage is of the viewport. The
tile is a picture of the content of the first pattern in the chain that has a child element, walked as the content of a picture, under the move to the
cell's corner and then the viewBox's map into the cell, or the scale of the box when `patternContentUnits` is `objectBoundingBox` and there is no viewBox. A
pattern of no width or height, of a transform with no inverse, of a box with no area, or with no content is not rendered, with a notice: the paint is its
fallback, and with none nothing is painted. A pattern whose content paints with the pattern itself, at any depth, is a reference cycle: the style layer cuts the reference that closes it (a notice) and
the paint reads as its fallback or none; the lowering also refuses to nest a pattern in its own tile, and patterns nest to eight deep and to the scene's picture depth. `overflow` of `visible` or `auto` asks the scene for the unclipped tile (SVG 2),
which no reference engine draws; no case of the suite has content outside its cell, so none tells the two apart. A `context-fill` or `context-stroke` that names a pattern is the pattern of the context element, placed in that element's box (as a gradient is). The pattern's items are not traced: a refusal inside a tile is reported for the element that has it.

**H18 Style sheets.** The `style` elements of the document (of type `text/css` or of none, in document order, the text and CDATA of each) are parsed and
compiled by `markup` and held, once for the document, in one frozen rule index; the rules are matched against the document's own tree through the element
interface (the parent, siblings, `id`, the words of `class`, attributes, order), so a clone made by `use` is matched as the element it clones, in
a tree that ends at what the `use` names (P8): `defs > path` matches the path where it stands and not its clone. The cascade is `markup`'s: a rule beats a presentation attribute, the `style` attribute beats a
rule, and importance, specificity and order of appearance decide between rules. A rule or declaration that is not valid is dropped and reported as a
warning at its `style` element. A sheet that cannot be applied whole is not applied, and the lowering refuses its `style` element (GVEC_LOWER_STYLESHEET)
so that the document is not drawn half styled: an `@import` the caller's resolver does not supply (the Resources section; the library never fetches), or an imported sheet
that cannot be had. A conditional rule (`@media`, `@supports`, `@container`, `@when`) and an `@import` with a `media` or `supports` condition (a `scope` condition is refused) are answered by the engine's evaluator, in an environment
that is a screen of the viewport's size at 1 dppx, in the document's color scheme; no element is a container, so a container query is false, and `@supports` answers for the
properties of the engine's registry (what the renderer draws is not asked). Geometry given in style (`height: 160px` on a `rect`) is read as SVG 2 reads it.

**H19 Masks.** A `mask` naming a `mask` element is a group of the waist with a soft mask. The mask's picture is the `mask` element's content drawn in the
masked element's own user space (its frame and its `transform`), under a clip to the region `x`, `y`, `width` and `height` (default `-10%`, `-10%`,
`120%`, `120%`, of the box with `maskUnits` of `objectBoundingBox`, the default, or of the viewport in user units), or in the box's units when
`maskContentUnits` is `objectBoundingBox`. The mode is luminance, or alpha when `mask-type` says so, and `color-interpolation: linearRGB` is the space
the luminance is taken in while the picture is blended as it is, which is what the reference engines do. A box with no area, a region of no size and a
mask with nothing in it hide the element. A `mask` on the `mask` element is a mask of its picture; if the `mask` properties followed from a mask come back
to it, that mask has no mask of its own (as in the browsers and `resvg`), and a child of a mask that names a mask being made is drawn unmasked. A `mask`
naming nothing, or what is no `mask`, is as if it were not specified. A mask in the units of the box of an element that holds a refused `foreignObject`,
and a mask of a document the resolver does not supply (S9), are refused (GVEC_LOWER_MASK). Equal masks of equal boxes are one resource.

**H20 Blend modes and isolation.** `mix-blend-mode` (read in a style, never as a presentation attribute) is the composite operator of the group the
element is drawn in: one group carries the element's opacity and its blend, so the element is blended as a whole (fill, stroke and markers together),
and where the element is masked the mask's group carries the blend, because a mask is an isolated group and the element would blend with nothing
inside it. `normal` and a value that is not one of the fifteen modes make no group. A group that is not a stacking context (a `g` with no opacity,
mask, blend or isolation) makes no group, so its children blend with what was painted before it; `isolation: isolate` makes one, with opacity 1 and
the operator source-over. The waist drops a group node that is all defaults (it is a container, and a list would push a layer for it where an edit
would not), so the isolated group names the space it blends in, sRGB-encoded as CSS blends, which keeps it a group in both.
A `will-change` that names a property which could make the element such a group makes one now, as CSS Will Change 1 says; `will-change: transform`
makes none.

**H21 Text: fonts, chunks and glyph runs.** The caller gives the fonts (`GVEC_Fonts` over a `GFNT_FontSet`; the library scans nothing and reads no
environment, so a drawing of text is a function of the document and the fonts). The content of a `text` element is read in tree order into
characters: a text node's, with the white space of `xml:space` (stripped at the ends, runs collapsed, the collapse running on across spans and
after a preserved space; a newline is a segment break, which CSS Text 3 4.1.3 makes a space or removes with the white space about it, by the rule the paragraph layout applies to every
segment break (`glayinline_segment_break_removed()`: beside a zero width space, between two characters of the space-discarding set or of East Asian
wide, full-width or half-width characters that are not Hangul, and beside ambiguous-width punctuation in Chinese or Japanese), looking past default
ignorable characters and across spans: SVG 2's `white-space` and its user-agent sheet, which maps only `xml:space="preserve"`, replace SVG 1.1's
removal of every newline; Chromium draws a space everywhere and Firefox removes the break between wide characters), and each `tspan` and `a` (a span that is not displayed, or whose conditions fail, adds nothing). Each
character knows the span it is in, and the `x`, `y`, `dx` and `dy` lists of the elements apply to the characters of their own content in order (a character is a Unicode code point, as SVG 2 section 11.1.1 says: one beyond plane 0 takes one value, not two; the references index by UTF-16 unit and so differ on such text),
an inner list after an outer one so that it wins. A character with an absolute `x` or `y` begins a **text chunk** (as does the start of the text),
at that position, the other coordinate continuing from the pen. A chunk is one paragraph of the paragraph layout (`layout-inline`: the CSS text layout step
of SVG 2, 11.10), set on one line of unbounded width: its spans are the runs of characters of one element's style, and each span says its fallback list of faces
(for each character, the first name of the `font-family` list that has a face mapping it, the generic families being the set's aliases, else the set's `serif`,
else any face that maps it, in the weight, style and width the cascade gives, each face at its own place in its design space), its size, language (the OpenType language system, and the content language the layout's rules for CJK punctuation read), features,
`font-variant-caps` and `-position` with the bans on their synthesis, `font-size-adjust`, `text-orientation`, `text-combine-upright`, `letter-spacing` and
`word-spacing`, the spacing properties of CJK text (`text-autospace`, `text-autospace-size` and `text-spacing-trim`, of its own element and of the boundary at its start, H30g), and the direction and `unicode-bidi` of a span that has its own. Spans that ask for one font (they differ in spacing, paint or line height) are one
stretch of shaping, so kerning and joining run across a boundary that changes only those, and letters spaced apart in any of them keep the ligatures of all off.
The layout shapes, orders the runs by the bidirectional algorithm over the whole chunk, and places the glyphs along the line with the spacing; what it hands back for each
glyph is its character (its cluster), face, size, place in its face's design space, its own advance apart from the spacing after it (`letter-spacing`,
`word-spacing`, `text-autospace`, `text-spacing-trim`), and whether it is a synthetic small capital or position. The lowering reads that back into the glyphs of
the text (`lower_text_shape.c`) and keeps what is SVG's: the `dx` and `dy` of a character, which move the pen the first time the character's glyphs are met in
the order they are drawn; the baseline a run is set on (`dominant-baseline`, `alignment-baseline` and the shifts, from the run's own face); a glyph's cell; the turn
of a glyph in vertical text and of a mark with its base; the chunk's `text-anchor`, `textLength`, `textPath`, the decorations, the emphasis marks and the paint. The
characters the layout would end a line at are given to it as a space (U+000A, U+000D, U+2028, U+2029, and a tab that is not kept) or as U+FFFE, which every face draws as its
missing-glyph box (U+000B, U+000C, U+0085: CSS Text 3 shows a control as a glyph), so that the one line stays one. A tab that `white-space` keeps
goes to its stop and a line feed it keeps ends the line ("Kept line feeds and tabs", below); neither has a glyph (`GFNT_GLYPH_NONE`), so nothing is drawn for it where the face's space has an outline; a space no font given has takes the
advance of the missing-glyph box of the text's face, and the box is not drawn, as in Firefox. Such a character stays in the text's box and under its decorations; a character of size 0 is not in the paragraph, takes no room and draws
nothing; a span whose characters no font has is set in the first available font (the first of its families that has a space), whose missing glyph is drawn for each, as
the browsers do; one for which there is no such font either, or that needs more than sixteen faces, is reported and left out. The limits are the lowering's own where it sets them
(`TEXT_CHARACTERS_MAX` characters of text, four glyphs for each character, checked on what goes in and on what comes out) and the layout's where it does: a
paragraph whose sizes are further apart than the layout's range (a span about 16,384 to 32,768 times smaller than its largest cannot be told from nothing on the layout's grid), or
whose lengths are past it, is refused as `GVEC_LOWER_LIMIT`, any other failure of the layout as `GVEC_LOWER_TEXT` with the shaper's own words in the message, and a
failed allocation is out of memory; the layout allocates through the lowering's allocator, so the allocation sweeps reach it. The paragraph's `css_px_per_unit` is left at its default: it is read for the whole-pixel half-leading of a line height that is a length or a multiple, for the clearance of a skip-ink decoration and for the Japanese phrase model, and a chunk set on one line with a line height of `normal`, drawing its own decorations, has none of them. The positions are those of the layout's
grid (a step of at most 1/1024 of the smallest em of the chunk, so a spacing or an advance at another size is rounded to it; the layout's design, section 3), the rule
S11 of `tests/data/text-diff/GAPS.tsv`. A glyph run of the waist has one face and one size, so the glyphs are cut into runs where the span (its paint) or the face changes, each filled with the paint of its span;
spans that are not visible keep their room and draw nothing. The runs are unhinted (the references draw outlines), the size is `font-size` in user units, and the
glyphs carry their absolute positions in the element's user space. The face is interned in the scene through `font`'s glyph provider, so the `GVEC_Fonts` must outlive the scene.
Nothing in the lowering breaks a line: text with an `inline-size` or a `shape-inside` (SVG 2, 11.7) is laid out by the paragraph layout too (S17), which breaks it,
aligns and justifies the lines, gives each line box its height and fills the stretches of a shape, and `lower_text_flow.c` and `lower_text_area.c` read the properties and the
shape, hand them over, and read each line's glyphs back as one chunk. This library has no line breaker of its own, and no cross-section of a shape. The two classes of text have the same
advances, spacing and faces as any other, because they are the same paragraph.

**H22 Paint on text.** Each run is filled and stroked with the paint of the span it is of, in that span's `paint-order` (the scene strokes a glyph run's
centerline, so a stroke is an item over the same run); the opacity of a span other than the text element is one group around all that is inside
it, the runs of the spans it holds and the decorations declared there included, and groups nest as the spans do; and
a gradient or a pattern in the units of the bounding box is placed in the box of the whole text, whichever span is painted: the union of its
glyphs' cells, each an advance wide and the face's ascent and descent high (the references measure a text's height by the font, not by the
outlines). `text-rendering: optimizeSpeed` on the text element asks for no antialiasing; `shape-rendering` does not affect text, and
`text-rendering` on a span is ignored.

**H23 Spacing and adjustment.** After a character (the last glyph of its cluster) the pen moves by the span's `letter-spacing`, except for a
character of a cursive script (Arabic and its neighbors), which is not spaced; after a space it moves by `word-spacing` too. A percentage is of the
viewport's width (the references take it so). Letters that are spaced apart are shaped with `liga` and `clig` off. The space after a glyph is the paragraph layout's (H21): a negative spacing may take the pen back past a glyph's advance, and `word-spacing` applies after a no-break space as well as a space. `font-kerning: none` (read from a
style only, and reset by a `font` shorthand nearer the text) and `kerning="0"` turn `kern` off; `font-variant: small-caps` turns `smcp` on, so the
small capitals are the face's. A `textLength` is applied to the glyphs of its element's characters in one chunk, after the chunk is laid out and before
it is anchored: `spacing` spreads the extra length over the gaps between the glyphs and moves what follows; `spacingAndGlyphs` leaves the positions
and stretches the run's map about the start of the element's glyphs, so the outlines are stretched with them. A length of zero or less is ignored,
and one over several chunks is refused.

**H24 Baselines.** A span is set on the baseline its `dominant-baseline` names, or the one its `alignment-baseline` aligns it by, and lifted by
its `baseline-shift`s and its ancestors'. The positions of the baselines come from the face: `central` is half the sum of the ascent and the
descent, `middle` half the x-height, `hanging` four fifths of the ascent, `mathematical` half of it, `ideographic` and `after-edge` the
descent, `before-edge` the ascent. `sub` and `super` lift by the face's OS/2 offsets, and by a fifth and a third of the font size when it has
none. The shift of the `text` element itself is ignored; the values of SVG 1.1 that the cascade drops are read from the attribute.
`top`, `center` and `bottom` align the shifted span and what it holds by the line's top, middle or bottom, and a percentage is of
the line height (CSS Inline 3).

**H25 Rotation and decoration.** A `rotate` list turns each character about the origin of its glyph; a mark turns about the base of its
cluster, so that it keeps its place on it. A character that is not the first of its typographic character (a grapheme cluster) takes a value of
each list, but its `x`, `y` and `rotate` are of no use: it stays on its base, also when its glyph is of another face. `text-decoration` is drawn for each span from the first available font (the first that has a space)
of the element that declared it, whatever font its characters are found in: an
underline at the face's underline position, a line-through at its strikeout position, an overline at the ascent, each as wide as the span's
glyphs and as thick as the face says. A line of no width
(under a lone zero width space) is not drawn, though it had a stroke. An element outside the text that declares one draws it with its own fill and stroke, as SVG 2 says (the references paint it with the text's; Chromium and Firefox with the declaring element's). A decoration over
glyphs that are rotated, or whose baseline moves with `dy` or `y`, is refused.

**H26 Direction.** `direction` of the first character of a chunk is the base direction of the paragraph the bidirectional algorithm is run over, and the algorithm runs over
the whole chunk, across the edges of its spans (SVG 2, 11.10: the chunk is the paragraph; both browsers set a chunk of a size change inside a right-to-left run at the same positions, probed 2026-12-02), so right-to-left text is
shaped, joined and reordered as the paragraph layout does it, and the glyphs of a chunk are laid from its position in visual order. `start` and
`end` of `text-anchor` are those of the line, so a right-to-left chunk that starts at `x` ends there. `unicode-bidi: bidi-override` (and `isolate-override`) on a span gives
every character of it the direction of its `direction` and no reordering within it; a span whose `direction` points the other way from the chunk's is an embedding of it,
which the algorithm orders within itself. `unicode-bidi: isolate` and `plaintext` are not read.

**H27 Vertical text.** `writing-mode` of `tb`, `tb-rl`, `vertical-rl` or `vertical-lr` on the `text` element (it applies to no other
element, and `rl` and `lr` are the legacy spellings of a direction and an order that change nothing here) lays the text out in a vertical writing mode of the paragraph layout and
reads it into a frame turned a quarter: the line runs down, the next one to the left. The lists of positions trade axes with the frame, and
the glyphs are put back when the layout is done. Which characters stand upright is the layout's (Unicode's `Vertical_Orientation`, UAX #50, with a character that has a vertical form in the face standing upright, and each span's
`text-orientation` over it): the ideographs, kana, Hangul and full-width forms and their punctuation stand upright, shaped on the vertical axis
(`vert`, the face's vertical advances and origins, which put each glyph on the middle of the line); every other character lies on its side,
shaped as horizontal text and turned a quarter about its own origin, on the central baseline. A decoration on vertical text is a rectangle laid out
in the turned frame and turned back with the line (so an underline is on the left of the column), one across the glyphs of upright and sideways scripts
alike: they are on different baselines of the line, which is not a reason to cut the decoration. A stretched `textLength` is refused.

**Kept line feeds and tabs.** "Multi-line pre-formatted text may be created by using the white-space values pre or pre-line. In these cases, a line-feed or carriage return is preserved
as a forced line break which creates a new line box. The line boxes are stacked following the rules of CSS" (SVG 2, 11.6.1). So a line feed that `white-space` keeps (`pre`, `pre-line`,
`pre-wrap`, `break-spaces`) ends the line in text that is not wrapped too, and a kept tab goes to the next multiple of `tab-size` from the start of its line, or the one after when that is
nearer than half a digit's width (CSS Text 3, 4.1.2 and 4.2): a number is of the spaces of the `text` element, with its letter- and word-spacing, a length is itself, 0 draws no tab, and
the property is each element's own. `gvec_lw_text_lines` (`lower_text_flow.c`) lays the whole text out as CSS does and keeps where that puts each character and how long each tab is;
the chunks are then made as ever, by SVG 2's algorithm (11.5): a line starts a chunk of its own, anchored by itself, at the place CSS gives it plus all that `x`, `y`, `dx` and `dy` have moved the
characters before it (so an `x` in the first line moves the second too, and `text-indent` moves the later lines the other way when the first character has an `x`); a tab's stops are those of the
line CSS laid out, wherever its characters have been moved to; the line feed has its place in the lists of `x`, `y`, `dx`, `dy` and `rotate`; a `textLength` whose characters include a forced break
is not applied; and on a path the later lines are beside it, each from the path's start. `text-align`, `line-break` and the other properties that break and align lines do not apply (11.6).
Firefox 162 gives the same places, except that it applies such a `textLength`, reads it on `text` only, moves the text after a path by the width of the text on it, and measures the stops of vertical
text in ems (here they are of the space, as in the text of CSS). Chromium 159 draws a kept line feed and a kept tab as one space. `xml:space="preserve"` is the one case where SVG 2 keeps the rule of SVG 1.1: "It will
convert all newline and tab characters into space characters" (11.10.3.2), so there each is a space, as in Firefox.

**H28 Text on a path.** A `textPath` that is a child of the `text` and names a `path` starts a chunk of its own, and so does the text after it.
The chunk is laid out as a straight line (its glyphs, kerning, spacing, anchor and `textLength` as any chunk's) that starts at the
`startOffset` along the path, with an absolute `x` of its first character added to it (SVG 2, 11.5, and both browsers; a `y` has no place on it,
and a `textPath` has no positions of its own). The path is measured (shape-geometry's measured path, so a curve's length is the arc length,
and the subpaths run one after the other). Each glyph is then put with the middle of its advance at the distance of that middle along the
line, turned to the direction of the path there, with its baseline on the path (a `dy`, a baseline shift and the dominant baseline move it
off); a glyph whose middle is beyond either end is not drawn. The text after the `textPath` goes on from where the text on the path ended
(clamped to the path's end). The `path` attribute (SVG 2), when it parses, is the path and is preferred to the `href`; when it does not, the `href` names it. A `textPath` with no path to follow has no characters (a space after it is kept). Refused: a path with a
and text on a path in vertical text. The path is under the `transform` of the element it is (the text's own is not part of it). `side="right"` puts the text on the other side: it runs along the path backwards, from its end. `method` is read as `align` whatever it says: no engine the references come from stretches the glyphs. A `rect`, `circle` or `ellipse` is the path of its outline (from where
its fill starts), as SVG 2 says. A decoration on text on a path is cut at each glyph, each piece turned and placed as its glyph is. So is a decoration over glyphs that are turned (a `rotate` list) or are not on one baseline (a `dy` or `y` list): a piece for each glyph, on its own baseline and turned with it, as the references draw it. A piece that is turned is built turned, and the paint of a turned glyph is not turned with it, so a pattern stays where the element puts it.

**H29 `tref`, and text in a clip.** A `tref` is a span whose characters are the character data of the element its `href` names, in the
`tref`'s own style and with its own `x`, `y`, `dx`, `dy` and `rotate` (read from the attribute as written, since the document does not type the
attributes of an element it does not know), under its own `xml:space`; what is inside the `tref`, a `tref` inside the named element, and an
element that is not of the SVG language give no characters. Text in a `clipPath` is a member of the clip's union for each of its glyph runs
(the run's outlines, made as the scene makes the centerline of a run, under the run's map) and for each line of a decoration, each with the
`clip-rule` of the span it is of; its fill, stroke and paint do not matter, and a `clip-path` on the text is refused.

**H30 What text does not read.** An `em` or an `ex` in a list of positions is the element's font size, or half of it. `glyph-orientation-horizontal`
and `-vertical` are not read (SVG 2 dropped them, and the references ignore them); the refusals `refusals.md` lists for `GVEC_LOWER_TEXT` refuse
the text. A `textPath` whose `href` names something that is not a shape has no characters.

**H30b What text reads besides.** `text-transform` (`uppercase`, `lowercase`, `capitalize` and `full-width`) maps the characters before they are shaped, by the
full case mappings (so `ß` is `SS`: one character becomes two), a letter that begins a word being titlecased for `capitalize`; a text whose mapped characters no face
has is drawn as missing glyphs, as any such text is. `white-space` and `white-space-collapse` decide whether spaces are kept, as `xml:space` does through the user-agent sheet.
A decoration draws with its own `text-decoration-color` (not `currentcolor`, which is the fill and stroke of the declaring element), `text-decoration-style` (solid; double,
two lines a thickness apart; dotted, squares of the thickness a thickness apart; dashed, dashes of three thicknesses; wavy, a band a thickness thick that rises and
falls a thickness about the line, four thicknesses long), `text-decoration-thickness` (a length, or a percentage of the font size) and `text-underline-offset`
(a length or a percentage, from the zero position `text-underline-position` gives, outward). The wave's shape is this library's; the references draw it each their own way. The face's `@font-face` rules
of the document give faces too (H34).

**H30d Capitals and positions.** `font-variant-caps` and `font-variant-position` reach the shaper as what they ask for (font's `GFNT_ShapeCaps` and
`GFNT_ShapePosition`), not as features, and font decides there, as for every caller: the face's `smcp`, `c2sc`, `pcap`, `c2pc`, `unic`, `titl`, `sups`
and `subs` where its feature list has them, CSS Fonts 4's fallbacks, and otherwise synthetic forms (6.4, 6.5). A synthetic small capital is the
letter's full uppercase mapping in the language's tailoring, drawn at the face's x-height over its cap height; a run whose face has no superscript
(or subscript) for some visible character is drawn throughout at 0.82 of the size up to 20 CSS pixels and two thirds from 45, raised 0.34 em (or
lowered 0.20 em). `font-synthesis-small-caps: none` and `font-synthesis-position: none` (and the `font-synthesis` shorthand without them) forbid the
synthetic forms: the letters stay lowercase and the run stays on the baseline. The lowering draws a synthetic glyph at the run's scale of its size
(the shaper has scaled its advance and offsets). The section fixes none of the numbers: Firefox draws small capitals at 0.8 and Chromium at 0.7
whatever the face, Firefox's sub- and superscripts follow the curve above, and Chromium synthesizes none (probed 2026-11-27).

**H30e Emphasis marks.** `text-emphasis-style`, `-color` and `-position` (CSS Text Decoration 4, "Additional Controls for Emphasis Marks") put a mark on
each typographic character unit (grapheme cluster, UAX #29) that takes one: not a separator alone, not punctuation other than the symbols the module
lists, not a control or unassigned character (`layout-inline`'s `glayinline_emphasis_marks_unit`, which its paragraph layout uses too). The mark is the style's
character (`filled` and `open` of `dot`, `circle`, `double-circle`, `triangle`, `sesame`, whose code points the module gives; the cascade resolves
a lone `filled` or `open` to a circle in horizontal text and a sesame in vertical text), or the first grapheme cluster of a string, in the span's
fonts at half the size with the `ruby` feature, centered on its unit's advance (a cluster of several units shares its advance), outside the text's
over edge (`under`: its under edge), "as if each character was assigned the mark as its ruby annotation text". In a vertical typographic mode the
marks stand upright to the right of the column (`left`: to its left). A mark is painted with `text-emphasis-color` alone (`currentcolor` is the
waist's foreground), turns and follows a path with its character, and is not in the text's box. When no face has the mark's character it is drawn
here as the shape it names (the module lets the UA synthesize marks): in its em box (half the size wide, 0.8 of it above the baseline), a disc of
0.15 em for a dot and 0.3 em for a circle, a ring about a disc for a double circle, a triangle pointing up, a leaned ellipse for a sesame, an open
one hollow with a 0.06 em outline. Firefox draws the marks in SVG text so; Chromium computes `text-emphasis-style` as `none` on SVG text (both probed
2026-11-27). Ruby is not in SVG, so nothing moves a mark outside one. In wrapped text (S17) the module makes the marks' effect on the line height
that of ruby, and a line has that room: a span with marks is given to the paragraph layout as an emphasis annotation (half its size, the mark as its text), so the line box has the track the marks stand in.

**H30f `text-combine-upright`.** In vertical text (CSS Writing Modes 4) `all` combines the characters of its box and `digits n` each run of at most n
ASCII digits (2 when n is left out); a sequence that a box boundary cuts, where the character across it would continue the sequence, does not
combine (the module's `12<span>34</span>`, at risk in the module), and spans shaped as one run are told apart by their element. A composition is the paragraph layout's
(shaped as one horizontal run fitted into an em: the face's `hwid`, `twid` or `qwid` when it has them for every character, and compressed otherwise), and placed as one upright character
of the column: an em square on the column's middle, the glyphs centered across it and their em box along it, the pen moved an em, with no letter-spacing inside it or after it
(Firefox, probed 2026-12-02: after a composition the next character starts where it does with no spacing, and the text is longer by the spacing after the other characters only). A compressed composition draws each glyph narrower about its origin.
For emphasis it is one character, U+FFFC, which takes one mark. Firefox combines in SVG text so; Chromium does not apply the property to SVG text
(probed 2026-11-27).

**H30g `text-autospace`, `text-autospace-size`, `text-spacing-trim` and `text-spacing`.** All are properties of CSS Text 4 (the pinned Editors' Draft, `tools/css-text/fetch.sh`), set by a
`style` attribute or a sheet (none is a presentation attribute), and inherited. The style layer holds their whole grammars:
`text-autospace` is `normal | auto | no-autospace | [ ideograph-alpha || ideograph-numeric || punctuation ] || [ insert | replace ]` (initial `normal`), `text-spacing-trim`
is `normal | auto | trim-both | space-all | trim-all | [ trim-start | space-start | space-first ] || [ trim-adjacent | space-adjacent ] || [ trim-end | space-end | allow-end ]`
(initial `normal`, which the draft defines in its list of values and leaves out of its Value line), `text-autospace-size` is `<number [0,∞]>` (initial 0.125), and the shorthand
`text-spacing` is `none | auto | <spacing-trim> || <autospace>`. The registry of `markup` has `text-autospace` as the draft has it; its `text-spacing-trim` is older and refuses most of the
keywords, and its `text-spacing` takes the older grammar, so this library registers the draft's for those two (overrides, `properties.md`).
The shorthand is expanded here: `none` is `space-all` and `no-autospace`, `auto` is `auto` for both, `normal` is `normal` for both (the draft's note says so, its grammar does not list it), and
a value is its `<autospace>` keywords for `text-autospace` and the others for `text-spacing-trim`, a longhand left out being its initial value; it does not set `text-autospace-size`.
A value outside a grammar is dropped and reported (`GVEC_DIAG_STYLE_INVALID`), and the inherited value stands, as for any property.
**The computed value of `text-spacing-trim` is the draft's**: the keyword `auto`, the keyword `trim-all`, or three keywords, one for each of the start, adjacent and end positions, with
the keywords a value leaves out taken from `trim-start trim-adjacent allow-end` ("Omitted values are taken from the set ..."), so `normal` is `space-start trim-adjacent allow-end`, `space-all` is
`space-start space-adjacent space-end`, `trim-both` is `trim-start trim-adjacent trim-end`, and `trim-end` is `trim-start trim-adjacent trim-end`. The registry computes a keyword grammar as specified,
so `gvec_svg_get()` writes it so (`svg_get.c`); `text-autospace` is computed as the draft says, the specified keywords.

The text lowering keeps the computed values of each element of the text and hands them to the paragraph layout for each span: a span carries those of its own element (what applies between two
of its characters, and at the start and the end of a line at one of its characters), and the boundary at its start carries those of the innermost element that contains that boundary, which decides the
gap and the collapse of a pair between the last character of the span before and the first of this one. CSS Text 4 gives the spacing at an element boundary to that element (under `text-autospace`) and
states no rule for `text-spacing-trim`, so the same one is used for it. It is the nearest common ancestor of the two spans' elements in the tree of the `text`, its `tspan`, `tref`, `a` and `textPath`
elements: for two sibling spans their parent, for a parent's own text beside a child span the parent, for a span nested two deep beside one nested one deep the element that holds both, and for a span
beside the text's own text the `text` element. The lowering finds it from the tree it walks (each style knows the style of the element it is inside), in plain, wrapped and vertical text and on a path
alike, and a text chunk, which is a paragraph of its own, has no boundary at its first character. Each span is given all three properties, because the style layer computes a value for each, so the
paragraph's own values, which the layout reads only for a span that gives none, are never read. A text with no spacing declaration anywhere has the initial values at every boundary.
**The initial value is the specification's `normal`**, so the text of an SVG that says nothing has
space between an ideograph and a letter or a digit (an eighth of 1ic), and its CJK punctuation trimmed beside punctuation of the other kind, in horizontal and in vertical text. A mark is trimmed
by the half-width form its face has (the OpenType features `halt` and, for an upright glyph of a column, `vhal`): it gives up the half that is blank, which for an opening mark is the half before its
ink. A mark of a face that has no such form keeps its full width, as in both browsers.
What is handed over: `text-autospace` as `normal`, `no-autospace`, `ideograph-alpha` or `ideograph-numeric` (`auto` is the user agent's choice, and `normal` is one) with `insert` or `replace`
(`text_autospace_replace`: a U+0020 between an ideograph and a letter or digit that the keywords space is replaced by the gap, and without it the gap goes only where there is no space of any kind);
`text-autospace-size` as the number (`text_autospace_size`; the gap is that many times 1ic, 1ic being the advance of U+6C34 in the first face that has it and the em when none does, which the test
faces do not); and `text-spacing-trim` as its three positions (`GLAYINLINE_TEXT_SPACING_TRIM_POSITIONS` with start, adjacent and end), or `trim-all` as itself; `auto` is the user agent's choice and
is `normal`'s three. **`text-autospace: punctuation` is refused**, not drawn as another value: the pinned text defines it only by "narrow no-break space (U+202F) and no-break space (U+00A0) is inserted
where required by French typographic guidelines", and the guidelines are an archived page that is not part of the pin, so what to insert and where would be written from memory. The element is
refused (`GVEC_LOWER_TEXT`, counted like every refusal, with the reason in its message) and draws nothing; neither pinned browser has the value. Every other value is applied, with no nearest value
standing for one it does not have. The positions are held by `tests/unit/test_lower_text_spacing.cpp` on a line that is not wrapped, wrapped, justified and vertical, and the rule for the boundary by the same file's tests of ten
nestings of two characters (siblings, a parent's text beside a child, nested spans, and a span beside the text's own text), each with the deciding value on the element that contains the boundary and
the other value on every other, in both directions, for the gap, its size and the collapse of two marks; the line-start and line-end positions are the values of the span the mark is in.
The browsers do not apply the two properties of the text by default: both compute `no-autospace` for the root `svg` element, Chromium (156.0.8078.47) takes only `normal` and `no-autospace` for
`text-autospace`, Firefox (158.0.1) has no `punctuation` and no `replace`, neither has `text-autospace-size` or `text-spacing` (an unknown property computes to the empty string, probed 2026-12-02),
Chromium has `text-spacing-trim` with the values of an older draft (`normal`, `space-all`, `trim-start`, `space-first`) and Firefox has none; the style oracle records each difference in
`tools/doc-oracle/style_divergences.txt`. Both apply `text-autospace: normal` to SVG text when a document sets it (probed 2026-12-02: six boundaries of full-width ideographs and Latin letters
or digits at 40 add 30), and neither trims in SVG text whatever the value of `text-spacing-trim` (probed 2026-12-02: `normal`, `space-all`, `trim-start`, `trim-all` give the same advances in both, in a face without half-width forms, where they are the same here too).
This library follows the specification, with the browsers as the evidence for what is possible, so a document that sets `no-autospace` or `space-all` gets what it asks for and one that does
not gets what CSS Text 4 gives; the difference is recorded in the frozen reference's classification (rule S12). The content language (`lang`) of a span is handed over too (S14), because the layout
reads it for the class of the colon and dot marks under `text-spacing-trim`: the ideographic comma and full stop and the fullwidth comma are closing marks in Simplified Chinese, Japanese and Korean and middle dots
in Traditional Chinese, the fullwidth colon and semicolon are closing in Simplified Chinese and middle dots in the other three, and a text with no language is classed as Simplified Chinese. (The layout reads it
for Japanese phrase breaking as well, `word-break: auto-phrase`, which the text lowering does not read.)
The gap is an eighth of 1ic, the advance of U+6C34 in the first face that has it and the em when none does, which is what the browsers add: the test faces have no U+6C34, so it is an eighth of the em.

**H30c `text-underline-position`.** Read from the element that declares the decoration (CSS Text Decoration 4: "It affects all decorations originating from this element"),
with the zero position and direction of its table "Underline Offset Origin (Zero Position)", the line lying outside the zero position. `auto` is this library's choice: the
line centered on the face's `post` underline position, or a tenth of the size below the baseline, and an offset from the alphabetic baseline. `from-font` puts the top of the
line at the face's position (OpenType gives `underlinePosition` as the top of the underline), offset from there. `under` is the lowest text-under edge (the face's descent)
of the glyphs the line is drawn across, so a larger span lowers the whole line. In a vertical typographic mode (vertical text that is not `sideways`), `left`, `under` and `under
left` are the text-under (left) edge and `right` the text-over (right) edge, outward, and an underline on the right sends an overline to the left; in horizontal text `left` and
`right` say nothing. Firefox draws the sides so, and puts `under` further below the text than the text-under edge, by an amount the specification does not give;
Chromium does not apply the property to SVG text (both probed 2026-11-27).

**H34 `@font-face`.** A family a span names is looked for first among the `@font-face` rules of the document, then in the caller's fonts, family by family in order, and
the fonts' own fallback comes last. Of the rules that define the family and whose `unicode-range` holds the character the nearest by style, width and weight is used (the
later of two as near wins); its `src` entries are tried in order, a `data:` URI decoded and any other `url()` asked of the caller's resolver (`GVEC_RESOURCE_FONT`, bounded by
`max_image_bytes`), a `local()` entry skipped, until one is a font the font library reads (TrueType, OpenType, WOFF, WOFF2). A rule that gives none is as if it were not written: the
family falls through to the caller's fonts. The face is made once for each lowering and kept, with the scene fonts made from it, by the `GVEC_Fonts` the lowering was given as long as
they live (at most 256 faces and 128 MB of font data), because the scene's glyph runs refer to what is made of it; the same bytes are the same face.

**H34A The page's fonts.** An `svg` element inline in an HTML page is set in the page's fonts, and the page's `@font-face` rules are in sheets this library never sees. The set under `GVEC_Fonts`
is made of files, so it cannot hold a face a rule describes (its range, its axes, its features): the page is asked, for each character (`GVEC_Lower_Options::page_font`), with the whole family list
and the style. Its answer goes before the caller's fonts, which are then what is left. Where a rule of the document's own defines a family of the list, the page is asked for the families before it and
a fallback it answers with is not taken. The units of a font (`ex`, `ch`, `cap`, `ic`, a `normal` line height) are of the same face the text is set in, the document's own included, and scaled by the
rule's `size-adjust`. The scene fonts made of the page's faces go with the lowering, and not with `GVEC_Fonts`, which may outlive the page. An SVG image does not see the page's fonts (it is a document of its own);
elements a `use` takes from another document do, and their units read the rules of the document that names them.

**H31 `font-size-adjust`, `kerning`.** `font-size-adjust` (a number, or `ex-height` and a number; `none` and `from-font` change nothing) is read as
the presentation attribute SVG 2 makes it: each run is drawn at the size that gives the ratio asked for between the x-height of the face it is
shaped in and the size, so a fallback face is adjusted by its own x-height. The face's x-height is its `OS/2` value, or half the em when it has none.
Letter and word spacing in `em` stay the computed font size's. `kerning` is the SVG 1.1 property that SVG 2 dropped: `0` switches kerning off,
any other value is ignored, as resvg and Chromium treat a percentage.

**H32 A `textLength` over several chunks.** The content of an element's `textLength` may cover more than one text chunk (a `tspan` with an
absolute `x` or `y` starts one). The length is the whole content's: it is measured on a first layout in which such lengths are left out (the sum of
the chunks' widths, innermost lengths already applied), and the text is laid out again with the same extra spacing after every glyph but the last of the
whole content, or the same stretch of every chunk's glyphs about its own start. A chunk still begins where its own position says. The layout keeps the
characters' offsets so it can run twice. The references leave such a length out; Chromium applies it, which is what SVG 2 says.

**H33 A stretched glyph is turned, stretched and placed in that order.** `lengthAdjust="spacingAndGlyphs"` is a map along the line: in vertical text it
is the horizontal stretch conjugated by the quarter turn the layout frame is; on a path it is a stretch about each glyph's own origin along the path's
direction there, because the glyph is put on the path by its own place. A glyph that is also turned (a `rotate` list, a letter on its side) is turned
first, so the stretch is always along the line. Glyphs on a path with a stretch are runs of their own.

**H34 Vertical text on a path.** The text is laid out in the turned frame as it always is, and each glyph is put on the path as horizontal text is, by
the distance of its middle along the line; its position is then in the element's space already, and its turn is its own plus the path's direction
measured from the line pointing down (a letter on its side on a path that runs along the line stands upright; an upright ideograph is turned a quarter
back so that its top is on the side the line comes from). The pen continues from the path's end in the turned frame's coordinates.

**H35 The box of a text.** A group or `use` that holds text has a bounding box once the text is laid out: the union of its glyph cells, whether or not
the glyphs are visible (an invisible text counts, as the test of that name says). That is what a context gradient on a `use` and an
`objectBoundingBox` clip or mask on a group are placed in.

### The characters beside the runs of text

The fill of each run of glyphs carries the characters it stands for (the scene's run text), in logical order, for a sink that keeps
text as text; a run that only strokes carries them on its stroke. It changes no pixel and no content hash. The characters are those
laid out, after white-space processing; `text-transform` does not change it (CSS Text 3, 2), so the glyphs of an uppercased "ß" stand
for that letter. A second draw of a run (the stroke, a synthetic bold) has a text of no
characters. The hyphen of a line broken at a soft hyphen stands for that soft hyphen (U+00AD), whatever it is drawn as
(ISO 32000-1, 14.8.2.2.3); a hyphen the text wrote is itself. A color glyph drawn as an image, a stroke drawn as a path, a mark that is not a glyph and text used as a clip have none.

## Images (R1 to R11)

`image` and `feImage` read a raster. `lower_image.c` and `lower_image_file.c` read the bytes, decode them under the document's limits and
place the picture; `lower_walk.c` draws an `image` element and `lower_filter.c` an `feImage`.

**R1 Sources.** The `href` (or `xlink:href`; `href` wins) is a `data:` URI, base64 or percent-encoded, or a path to a file. The media type is
never believed: the bytes decide the format (the image library reads PNG, JPEG, GIF, WebP and the rest it supports), so a PNG called
`image/jpeg`, or with no type, is a PNG. The first frame of an animation is the image. An element of the document as an `href` (`#id`) is not
an image. A file is read only under the resource policy (R2).

**R2 The resource policy.** The library never reads outside its input except where the caller names a directory, or gives a resolver (the Resources section, which answers the same references for an `image`, a `style` and a `use`, and takes over an `image` from `image_root` when there is one). `GVEC_Lower_Options` has
`image_root`, the directory every file must lie in, and `image_base`, the directory a relative reference is resolved against (the document's
directory; the root when it is NULL). With no root every file is refused. A reference with a scheme (`http:`, `https:`, `file:`, `javascript:`,
a Windows drive), a network path (`//host/x`), an absolute path, a path with a backslash, a NUL or another control character (written or
percent-encoded), or a path that leaves the root is **refused** (`external-reference`), and nothing is fetched from a network. The check is
lexical first: the reference is cut at its query or fragment, percent-decoded (so `%2e%2e` is `..`), applied to the base's components, and the
result must have the root's components as a prefix (`/root-other` is not inside `/root`), the root itself not being a file. Where the platform can
say (POSIX) the file and the root are then resolved through links and the file must still be inside the root and a regular file (a device, a pipe
or a directory is never opened); the file opened is the resolved one. On Windows the check is the lexical one alone. A file that does not exist,
or cannot be read, is a broken image (R10), not a refusal: the policy refuses what the document may not name, and a missing file is not that.

**R3 Nested documents.** An image that is an SVG document (the media type, markup after an optional byte order mark and white space, a gzip
stream, a UTF-16 byte order mark) is loaded as a document of its own, under the same limits and the same policy for what it may name (a
`data:` URI, or a file under the image root; nothing is fetched), and drawn as a picture: an instance whose map places the document's own box by
the same `preserveAspectRatio` arithmetic as a raster, under a clip to that box. The document's size is its used width and height; a side it does
not give is the viewBox's, so a document with a viewBox and no size has the viewBox's size and an aspect ratio, and the `image` scales it. It is
loaded twice, once at the default viewport to read that size and once laid out in the size its viewBox (or its natural size) has in the element's viewport, whose
`preserveAspectRatio` is the element's and not the document's. The document is lowered by a context of its own that shares
the lowering's store, diagnostics and limits and records its nodes' sites at the `image` element (the trace names the element that drew them, not
one of the image's own), so refusals inside it are reported and make the case refused, as everywhere. Its identifiers and references are its own: it
cannot see the outer document and the outer cannot see it. A document that cannot be parsed is a broken image (R10). Images nest at most
`GVEC_LW_IMAGE_NESTING_MAX` deep, past which the image is refused (`limit`). A document that is the image of itself, directly or through others
(the same bytes inside the context that is lowering them), draws nothing where it names itself again: the outer one is drawn once, as every renderer
draws it, and the notice says the image is unusable. An `feImage` of a document is a slot of the filter's picture (R11): the document is lowered by a
context of its own into a picture, clipped to its size and placed into the subregion by `preserveAspectRatio` as a raster is.
The fragment of its URL is read as P3 says. Its **link parameters** (CSS Linked Parameters 1) are those of the element's `link-parameters` and then of the URL's
`:~:param(...)` directives, computed against the element by `markup`; the document's `env()` gives them. One that cannot be computed refuses the element (`style`), and
an image with parameters is read for each instance of its element, because `param(color)` is each instance's own.

**R4 Limits.** `max_image_bytes` bounds the encoded bytes of one image (the decoded payload of a URI, the length of a file, read up to one byte
past it and no further), `max_image_pixels` the pixels of one decoded image, `max_image_decoded_bytes` the bytes of decoded samples of every
image one lowering decodes. A hostile size in a small file is refused before anything is allocated: the decoder is given the pixel limit, and
its one-allocation cap is the budget that is left (never below one mebibyte, so that its working buffers fit), and the raster is held to the
budget again exactly once it is known. An image is counted when it is decoded, once for each element that names it, however many `use`
instances draw it (the answer is kept for the element). An image past a limit is **refused** (`limit`); the rest of the document is drawn.

**R5 Orientation.** An Exif orientation is applied, as every browser does for an image (`image-orientation: from-image`, the initial value in CSS
Images 3): the image library's decode hands back the picture as displayed, so the raster interned is the oriented one and the intrinsic size is its
size (a picture stored 3 by 2 with orientation 6 is 2 by 3). The reference renderer has no case for it; the browsers' behavior is the authority.

**R6 Color and format.** The waist's image resource keeps the samples as decoded (gray, RGBA, 8 or 16 bits; the decoder expands an indexed picture
and gives color pictures with an opaque alpha channel); a format it does not carry (a four-ink JPEG) is converted to RGBA at the depth it had.
The color space is the one the raster states if the waist carries it, and otherwise the target's (sRGB): an embedded ICC profile is not applied.

**R7 Placement.** `x` and `y` are the viewport's corner, `width` and `height` its size; a missing or `auto` side is the image's own (one user unit
for each pixel), or, with one given, the other side at the image's aspect ratio; a size of zero disables the element (a notice, not a broken image);
a negative one is invalid, and the style layer then takes the initial value, `auto`. `preserveAspectRatio` is the arithmetic of a `viewBox`
(`gvec_lw_viewbox_map`, exact): the image's size is the box and the viewport the target. The element's `overflow` clips to the viewport (the user
agent sheet gives an `image` `overflow: hidden`), and only a **slice** reaches past it, so only a slice is given a clip; `overflow: visible` removes it.
The bounding box of an image is its viewport, so a clip, a mask or a filter in the units of the box, and a basic shape's reference box, work on it.

**R8 What is drawn.** A fill of the rectangle the paint's window maps to, with an image paint and `PAD` on both axes: the waist's *drawn image*
(IP14), which a writer recognizes with `gshscene_image_fill_is_draw`. The map of the paint takes texels to the element's user space; the item's map is
the element's. Opacity, `mix-blend-mode`, `clip-path`, `mask` and `filter` are the groups every element has (`lw_element`). A `use` of an image is an
instance of a picture whose content is the fill.

**R9 `image-rendering`.** The paint carries two filters, one for an enlargement and one for a reduction (shape-scene IP8). `auto`, `optimizeQuality`
and `high-quality` enlarge with the cubic (Mitchell) filter, as the reference renderer does, and reduce with the area filter, the exact mean over
the pixel's preimage (the reference point-samples a reduced image; a mean does not alias); `smooth` enlarges with the linear one; `optimizeSpeed`,
`crisp-edges` and `pixelated` use the nearest texel both ways. The property's grammar is the union of SVG 2's (`auto | optimizeSpeed |
optimizeQuality`) and CSS Images 3's, because the pinned CSS has only the second and browsers and the reference read both. It inherits.

**R10 A broken image.** Data that cannot be used (no `href`, an empty one, a payload that is not base64 or percent-encoding, a file that is not there,
bytes that no decoder reads, a damaged picture, an `href` naming an element) draws nothing and is reported as `GVEC_DIAG_IMAGE_UNUSABLE`, a warning
whose `detail` says which (`GVEC_Image_Problem`). It is not a refusal: a browser draws nothing for it, and the report and the picture agree. An image that
is not seen (`display: none`, `visibility: hidden`, opacity zero, inside `defs`) is not read at all.

**R11 `feImage`.** The image of the element's `href` is fitted by `preserveAspectRatio` (default `xMidYMid meet`) into the primitive subregion, read as
FL4 reads it: the filter region where none of `x`, `y`, `width` and `height` is given, and what is given over the region's edges otherwise (a `width`
or `height` that is not given runs to the region's right or bottom edge). The map that places the image is the element's map composed with that fit,
and the subregion is passed to the waist as it was written, so that its clip is the clip of a slice. A result with nothing to draw (no `href`, a
reference to an id that names nothing, an image that cannot be used, a subregion of no area) is transparent black, a flood, and the element is still
drawn through the filter. An element of the document as the `href` is lowered as a `use` of it would be, into a
picture of its own, in the user space of the filtered element moved by the subregion's `x` and `y` (the filter region's where none is given); the
primitive draws a slot of the filter's picture (`GSHSCENE_Filter.picture`, one instance of each such element's picture under that placement), so
two such `feImage`s are two slots. The element's own `transform`, opacity, clip, mask and filter apply as anywhere; an element that draws nothing, a
reference to nothing and a cycle (the element's own filter is one being built) are a transparent result. Filters nest at most `GVEC_LW_FILTER_NESTING`
deep through their `feImage`s, past which the filter is refused (`limit`). The rendering the primitive carries is the magnify filter of R9, which the CPU sink
does not yet use: it draws the primitive with the nearest texel only (the corpus rows say so).

**What a filter sees of its source.** A sink draws a filtered group into the extent of the target, so a filter finds the source graphic only where it is on the target:
the offset of a skewed element, a tile or a blur that would bring content in from outside it finds nothing there, where the browsers and the references draw the
filter over its whole region. A caller that wants that draws over the extent joined with `gshscene_filter_reach(list, target_map, extent, ...)`, the device rectangle that the
regions of the list's filters reach (a raster of that size, the target's map moved by its origin), and keeps the extent; the conformance runner does so, at most one
extent's size beyond it on a side.

## Resources: the resolver (S1 to S10)

A document may name bytes it does not hold: an `image` of a URL, a `style` with an `@import`, a `use` of an element of another file. By default none of them
is read and each is refused (`external-reference`, `stylesheet`), as before. `GVEC_Lower_Options::resolver` is the one door by which they may be: a callback
the caller supplies, asked for a reference, that answers with bytes or says why not. `svg_resource.c` holds the state, `lower_image.c`, `svg_sheet.c` and
`lower_external.c` the three uses.

**S1 The library opens nothing.** A URL is a string. The library never opens a socket or a file for a reference but through the resolver (and, for images with no
resolver, `image_root`, R2); it reads `size` bytes at the address a reply gives, once, into a copy of its own, and keeps no pointer into the resolver's memory.
The resolver cannot make the library read what it was not handed: a reply longer than the limit is refused without being read (the address may be anything), a
size with no bytes is a failure, a media type that is not a short NUL-terminated string is ignored. A resolver that maps a URL to a path owns that policy
(`..`, links, schemes): the library gives it the resolved string and nothing more.

**S2 What the resolver is asked.** A `GVEC_Resource_Request`: the `kind` (`image`, `style`, `document`, `color-profile`), the `reference` as written (without its `#fragment`),
the `url` (the reference resolved against the `base`, RFC 3986 section 5.2.2, the fragment dropped, the dot segments removed; with no base, or a base that is
itself relative, a `..` with nothing above it is kept, so that the string names what the document named and nothing else), the `base` (the options' `base_uri`,
or the `url` of the resource that named this one), the byte limit (the smaller of the kind's limit, `max_image_bytes`, `max_style_bytes` or `max_input_bytes`, and
`max_resource_bytes`) and the `depth` (1 for what the document names, 2 for what a resource it loaded names). It is never asked for a `data:` URI, for a reference
to an element of the same document, or for anything past a limit. Statuses: `OK`; `REFUSED` (the caller's policy: the element is refused,
`external-reference`); `NOT_FOUND` and `FAILED` (an image or a `use` draws nothing and says so, and a style sheet that cannot be had is not applied and refuses its
`style` element); `OOM` (the lowering fails with `GVEC_ERR_OOM`). A status the enum does not have is `FAILED`.

**S3 Cache and limits.** Each (kind, url) is asked once per lowering: the answer, a refusal and a failure included, is kept (the list and the edit entry points
each have their own lowering and so their own cache, and ask the same questions). `max_resources` (default 64, ceiling 4096) bounds the calls, the one past it
refused with `limit` without being asked; `max_resource_depth` (default 8, ceiling 64) bounds documents and sheets that name one another; `max_resource_instances`
(default 1024, ceiling 1,048,576) bounds the `use` elements that instantiate an element of another document, each of which styles its elements afresh, so
documents that name one another cost at most that many instantiations and not their product; `max_resource_bytes` (default 32 MiB, ceiling 1 GiB).

**S4 `image_root` and the resolver.** With a resolver, an `image` that names a file or a URL is answered by the resolver and `image_root` is not consulted; without
one, `image_root` and `image_base` still serve images from a directory (R2). The directory is kept as the convenience it is: a resolver that maps its `url` into a
directory is the same policy with the caller holding it, and folding the fields away would only make the common case longer. It does not extend to `style` and
`use`: nothing the library reads is named by a field that is not the resolver.

**S5 An image from the resolver.** The bytes are decoded as for any image; the bytes decide the format, not the media type the resolver gave. An SVG document is
lowered as an image (R3) with its own references resolved against its own `url` and one level deeper, so an image of a document that imports a sheet, or draws
another image, asks for those at depth 2, and a recursion (the document being drawn as its own image) draws nothing.

**S6 `@import`.** The sheet of a `style` element is compiled by `markup`, which asks the caller for each `@import` and keeps the order of appearance, the layers and the
import depth: the library's callback resolves the URL against the sheet that names it (the document's `base_uri` for the inline sheet), asks the resolver for a
`style` resource, parses and compiles what it returns the same way (so its own imports are resolved against it, one level deeper), and gives it to `markup` to enter
the cascade where the `@import` stands. A rule after the import is later than it, and an import in a later `style` element is later than an earlier element's rules.
`layer` and `layer(name)` are the engine's. An import with `media`, `supports` or `scope` is refused as a sheet that cannot be applied whole (the library has no evaluator
of the environment, S4 of the style layer's rule above, and a scope's root would be the document's) and is not asked for. A sheet that imports itself, directly or
through others, is a cycle and is refused; so is an imported sheet that is too long, one that cannot be had, or one past `max_resource_depth`
(the whole chain is not applied, the `style` element is refused with the reason, and the rest of the document is drawn as it has it).

**S7 `use` of an element of another document.** `href="other.svg#id"` asks for a `document`, loads it once for the lowering in the viewport of the document that names it,
finds the element by its id (percent-escapes decoded) and lowers it in a context of its own for that document: the ids and the references the element makes (`url(#g)`, a `use`
of its own `#inner`), the style sheets of that document and their selectors are the other document's, while what the element inherits is what the `use` gives it, as
for a `use` of the same document (the clone's parent is the `use`, whose own style is computed first, by its context, and only read; the clone and what is under it are
styled and walked by the other document's context). The `use`'s `context-fill` and `context-stroke` are its colors; a paint server in the `use`'s `fill` or `stroke` is an element of the using
document, so the element is refused (`context-paint`). A document that does not load, is not SVG, or has no such id draws nothing and says so
(`GVEC_DIAG_REFERENCE_MISSING`), and so does a `data:` URL, which both browsers take for no document a `use` may name; a reference with no id names no element and draws nothing.
A document is loaded once for
all that name it, so a `use` with link parameters (R3) is refused (`external-reference`) rather than drawn without them.

**S8 Cycles.** A `use` that is instantiated inside its own instantiation is a cycle across documents (found by the `use` elements the nested contexts were made for, so a
document that names itself through others is found at the second visit, not the depth limit) and is refused (`external-reference`); what lies outside the cycle is drawn.
Internal cycles are the document's own rule (P8) inside each context.

**S9 Clips, masks, filters, paint servers and markers of another document.** `clip-path`, `mask`, `filter`, `fill`, `stroke` and `marker-*` may name an element of another
document (`url(other.svg#id)`): the style layer asks the lowering's resolver for the document (kind `document`, once, as for a `use`), finds the element by its id, and the
reference is then as local as any, its `target` an element of that document. Each document is held by a context of its own (on the outermost one), and everything that reads
an element goes through the context of its document: an instance records its owner, the style entry points use it (`gvec_svg_owner`), `gvec_lw_instance_of` and the marker's
placement make an element's instances through its document's context, and a refusal marks the element in its own document's table. So a clip, a mask, a filter or a paint server
reads its own `url(#inner)` and its own style sheets, inherits from its own ancestors, and is measured against the element it is applied to. The reference graph (cycles, the walk of the
markers) is a document's own and leaves out what is in another; documents that name one another through these properties are bounded by the resolver's limits (`max_resources`,
`max_resource_depth`, `max_resource_instances`) and end at the element a chain repeats. A reference the resolver does not supply (no resolver, refused, not found, a document that
is not SVG, an id it does not have) names nothing here, so the property is refused with its own reason as before (`clip-path`, `mask`, `filter`) or reads as the paint's fallback or none.

**S9 Hostile input.** A resolver may answer anything: bytes that are not XML, CSS made of braces, a document that names itself, a thousand documents that name one another, a
size that is a lie, a media type that does not end, a refusal where it said yes before. None of it crashes or runs without bound: the byte, count, depth and instance limits
stop what a set of documents can make, the load's limits (elements, depth, entity bombs) apply to each document and sheet as they do to the first, and the scene's limits
to what is drawn. `tests/fuzz/fuzz_resolver.c` drives the three paths with arbitrary answers.

**S11 `d`, `pathLength` and the property forms.** The `d` property (SVG 2 makes it a property whose value is a string of path data) overrides the attribute where a style says
it; the string's escapes are read first (`\a ` is how style text writes a line break of the data); the data is read as the attribute's is, and data with an error keeps what came before it. A `none` a style sheet or a `style` attribute declares is no
path data, and the element draws nothing (SVG 2, 9.3); `none` only as the initial value leaves the attribute. `path-length` (the draft of SVG 2, 9.6.2: `none` or a length; the attribute `pathLength` is
its presentation attribute) scales `stroke-dasharray`, `stroke-dashoffset` and a `startOffset` that is a length by the length of the path over it. `translate`, `rotate` (about z; an axis other than z is three-dimensional and the transform is not one this reads) and `scale` are composed before `transform`, in that order. A `style`
element's `media` is answered by the environment of a screen of the viewport's size in the document's color scheme, and a list that cannot be read is `not all`. A `drop-shadow()` color is any
color the style layer reads, in its own space.

**S12 Variable fonts.** A face with an `fvar` is drawn at a place in its design space made for the span (CSS Fonts 4, "apply font matching variations"): `wght` is the
weight, `wdth` the stretch, `slnt` the negated angle of an `oblique` (14 degrees when it gives none; an `italic` sets it too when the face has no `ital` axis), `ital` is 1 for an
`italic`, `opsz` is the font size in user units unless `font-optical-sizing` is `none`, and `font-variation-settings` has the last word on any axis it names. Each axis is clamped to the
face's range and an axis a face lacks is left alone. Every face of a fallback has its own axes, so each has its own location: the text is shaped once for each distinct location among the faces
it needs, and a stretch of a face is taken from the shaping at that face's location (the faces a character is drawn from do not depend on the location; a shaping that disagrees about the
stretches is not used). The glyph runs carry the location, so one face at two locations is two face resources. A face whose outlines do not move in its design space is drawn at its default.
The faces of a text are put in the order of the `font-family` list, the fonts' own fallback last, which is the order the shaper prefers them in; they used to be in the order the text first
needed them, so that a text beginning with a character only a later family had took the other characters from that family.

**Text shadow.** `text-shadow` (the computed value: a color and two or three lengths for each of a list of shadows, the spread of CSS Text Decoration 4 ignored as the browsers ignore it) is a filter on each run of the span: the glyphs' alpha blurred
(a standard deviation of half the blur radius), moved by the offset, colored, merged from the last shadow up to the first, and the text over them. The offsets and the radius go through the element's map, as every filter length does.

**Synthetic slant and bold.** A text asked for in `italic` or `oblique` whose face is upright (no italic or oblique flag in its `OS/2` or `post`, no `slnt` or `ital` axis to move) is leaned about its baseline, by the angle of the oblique (14 degrees for
`italic` and for an oblique with none, the browsers' 1/4 skew), a run at a time (a run is cut where the baseline changes); a text asked for at a weight of 600 or more whose face is lighter than 600 and has no `wght` axis is emboldened by a stroke in
the fill's paint of 1/24 of the size at 9 and below to 1/32 at 36 and above, as the browsers do. `font-synthesis-style: none` (and `oblique-only`, for an italic) and `font-synthesis-weight: none` say no. Vertical text is not leaned or emboldened.

**S13 `text-orientation`.** In vertical text a span's characters stand upright or lie on their side as `text-orientation` says: `mixed` (the initial value) by the script of each
character (the ideographs, kana, Hangul and full-width forms upright, the rest on their side), `upright` for all of them (shaped on the vertical axis, with vertical advances), `sideways`
for none. The SVG 1.1 `glyph-orientation-vertical` of `0` and `90` is read as `upright` and `sideways` when `text-orientation` says `mixed` (CSS Writing Modes 3, 5.1). In horizontal
text it changes nothing. A column is set on its central baseline, and on the alphabetic one where the text element is `sideways` (`dominant-baseline: auto`, CSS Inline 3, 5.1); any other
baseline moves the upright characters as it moves the ones on their side.

**S14 `lang`.** The language of a span is the `xml:lang` (else the `lang`) of the nearest element that has either; an empty one says there is none. It is read as a BCP 47 tag and
gives three things: the OpenType language system the text is shaped in (so `locl` and the language systems of a font's other features apply), the language the fallback is asked
for a face in (a Han character in a text marked Japanese can be drawn from the face the caller's fonts prefer for Japanese), and the case tailoring of `text-transform`
(Turkish and Azerbaijani's dotted and dotless i, Lithuanian's retained dot above). Two spans of different languages are not shaped together. A tag that names no language the font
library knows leaves the text in the script's default language system. The tag also gives the content language the layout's rules for CJK punctuation take (`text-spacing-trim`, H30g): the
primary language subtag `ja` is Japanese and `ko` Korean, and `zh` is Traditional Chinese with the script `Hant` or, when the tag has no script, with the region `TW`, `HK` or `MO`, and Simplified Chinese
otherwise (the script `Hans`, any other region, none); the subtags are compared without regard to case, `_` is read as `-`, nothing after a singleton is a script or a region, and a tag whose primary
subtag is any other (`kok`, which begins with the letters of Korean, among them) gives none. Each span has its own, so the two marks of a pair are each classed by the language of the span they are in.

**S15 The root's background.** The `background-color` of the root element (the `background` shorthand sets it) is a fill of the whole viewport,
the first item of the drawing, in the viewport's own space whatever the `viewBox` says. Browsers paint it for a standalone document, as the canvas's background (CSS Backgrounds 3, 2.11.2);
a document that says nothing, or `transparent`, adds nothing, so the caller still composites it as it likes. The layers of `background-image` are over it, positioned in the viewport and clipped to it, by the code of the mask layers (S16);
the root has no border and no padding here, so every `background-origin` and `background-clip` is that box. Where a `background-blend-mode` is not `normal` the color and the layers are one isolated group and each blending layer a group in it with its operator, so that they blend with each other and with nothing the picture is drawn on (Compositing and Blending 1); a document of one color or with no image blends nothing and has no group. The background of any other element is a box of CSS layout, which SVG does not have.

**S16 `mask` layers.** A `mask` that is not one `url()` of a `mask` element is a list of layers (CSS Masking 1): each is `none`, a `url()` of an image (a raster, or an SVG document, read as an
`image` is, under the same resource policy), a `url()` of a `mask` element of this document, or a CSS gradient (`linear-gradient`, `radial-gradient` and their `repeating-` forms; stops with
one or two positions, an angle or `to` a side or a corner, a circle or an ellipse with a size or a keyword and a center; a gradient is interpolated premultiplied, as CSS does). The
longhands `mask-mode`, `mask-repeat` (all four), `mask-position`, `mask-size` (`auto`, `contain`, `cover`, lengths and percentages), `mask-origin`, `mask-clip` and `mask-composite` are
read, a shorter list being used again from its first value. The boxes of an SVG element are the fill-box (`fill-box`, `content-box`, `padding-box`), the stroke-box (`stroke-box`,
`border-box`, `margin-box`; the stroke's half width on each side) and the view-box; `no-clip` paints in the union of the view box and the stroke box. A single layer whose image
cannot be loaded masks nothing, as both pinned browsers have it for an SVG element (of several layers it is transparent black).
An image with no size of its own tiles at the size of the positioning area. A layer is drawn as the tiles of its image, each a fill, inside a clip to
its painting area: at most 4096 tiles, and more are refused (GVEC_LOWER_LIMIT). The layers are put in one picture, the last first, each over what is under it in a group with its
composite: `add` is source-over, `subtract` source-out, `intersect` source-in and `exclude` xor. The mask is the picture's alpha; the mode of a layer (`match-source` is luminance for a
`mask` element and alpha for an image or a gradient) matters when there are several, where a luminance layer is first made into the alpha its luminance is, by a mask of its own; one layer
passes its mode on to the mask. A layer of `none` is not there, and a list of nothing is no mask. A mask element of another document in a list and more than 16 layers are refused
(GVEC_LOWER_MASK), not half drawn. Where a repeated image's tiles meet, the edge of one tile does not blend into the next, as it does in Chromium; the size of a `round` tile is not snapped
to a whole pixel, as it is there.

An image of a layer is a `url()`, an `image-set()` (or `-webkit-image-set()`: the candidate of the least resolution that is at least 1x, else the greatest, its image sized by its density) or an
`image()` of one `url()`; a `filter()` (Filter Effects 1) of any of these or of a gradient is the image at its drawn size, each tile a picture of its own that is cut to the tile
and filtered there, so that the functions' lengths are the box's and are turned with it, a blur reading the edge past the edge; its functions are those of `filter` but a `url()`, which is refused, as is a
`filter()` in a `mask-border-source`. A `cross-fade()` and an `element()` are not read (Chromium and Firefox read neither, unprefixed). The gradients of a layer are `linear-gradient`, `radial-gradient`, `conic-gradient` and the repeating forms. A conic gradient is the waist's sweep (CSS starts at the top and runs clockwise, the
sweep at +x toward +y, so the sweep's angle is CSS's less 90 degrees), repeating by the turn, with a stop at each end of the turn so that the colors before the first stop and after the last are
the end colors. A hint between two stops (CSS Images 3, 3.4.3) and a color interpolation method (`in oklab`, `in hsl longer hue`: any space and hue method `color-mix()` takes) are not lines
in an RGB space, which is all the waist interpolates, so they are given to it as stops that sample the curve: the colors between two stops are made by `color-mix()` in that space and a stop is added wherever the
straight line between two samples is further than a 512th of a channel (premultiplied) from the true color at the middle of the stretch, at most 2048 stops. A `<position>` is read with
its offsets from the far edges (the cascade writes `right 10px` as `calc(100% - 10px)`, and browsers refuse the three-value forms), in `mask-position` and in the `at` of a gradient. A `mask-border` (CSS Masking 1,
6.2) is the top layer, added to the others: the image (a gradient has the size of the border image area, as an image with no size of its own does) is cut into nine by `mask-border-slice` (pixels of the image, or percentages),
each piece is shown in the border `mask-border-width` gives (an `auto` width is the slice, where the image has a size; a number is of the width of a border, which an SVG element does not have, and so none), stretched, repeated (centered, the ends cut off),
rounded or spaced along its edge as `mask-border-repeat` says, around the stroke box pushed out by `mask-border-outset`; the middle is drawn only with `fill`, and sides that together are wider than the area are shrunk to fit.
No browser draws a mask border. A `mask` element's own `mask` (a list, an image or a gradient) masks its content, in the mask element's own box.

**S17 Wrapped text.** A `text` with an `inline-size` (SVG 2, 11.4.1) is laid out in a rectangle that wide (that tall, in vertical text) and as tall as it needs. `inline-size` is a
property, set by a `style` or a sheet: it has no presentation attribute, and a number with no unit is not a length in CSS, so `inline-size: 300` is not read. A percentage is of the
viewport's width (its height in vertical text), and `0` and `auto` turn the area off. The first character's `x` and `y` put the area: `x` is its left edge (its right edge in a
right-to-left text), its middle or its other edge as the text's `text-anchor` says, and `y` the first baseline; the `dx`, `dy`, `rotate` and the other characters' positions are ignored, and so is `textLength` (SVG 2, 11.2.1 and 11.2.2). Text on a path is not
wrapped. **The lowering has no line breaker of its own:** the text of the element is one paragraph of the paragraph layout (`layout-inline`, the one that shapes every text, H21), made once
with the properties below, and the layout breaks it: UAX 14 as CSS Text 3 tailors it with `line-break` (`loose`, `normal`, `strict`, `anywhere`; `auto` is `normal`), `word-break`
(`break-all`, `keep-all`, `break-word`), `overflow-wrap` and `word-wrap` (`break-word` and `anywhere` break a word that is wider than the line, by a cluster, so a stretch narrower than a
letter gets one cluster to a line; without them a word that cannot be broken overflows its line), `hyphens: none` (a soft hyphen is a place to break, and `hyphens: auto` has no dictionary),
`text-wrap-mode: nowrap` and `text-wrap-style: balance` (the layout balances the lines of each group that a forced break ends, in the rectangle; a shape's lines are greedy; `pretty` and
`stable` are `auto`). `white-space` is read by its longhands, as the lowering has always read it: a line feed is a forced break when `white-space-collapse` is `preserve`, `preserve-breaks` or
`break-spaces` and a space otherwise (`xml:space="preserve"` is `preserve-spaces`), and `preserve-breaks` collapses the spaces, and the ones about a break go; the characters then reach the layout
as `pre-wrap` text (as `pre` under `nowrap`), the collapsing being done. The spaces at the end of a line hang (the space and the ideographic space), and are dropped from it. The spacing
after a line's last character, `letter-spacing` and `word-spacing`, counts in its width, for fitting, for alignment and in the text's box, as both pinned browsers have it. A character of font size 0 is
in the paragraph (its space is a place to break) and draws nothing. Each line box is as tall as what is on it, from the layout: a span's line height (a number is a multiple of the font size;
`normal` is the face's ascent, descent and line gap; fallback faces count), the text element's own style as a strut on every line, and, for a span with `text-emphasis-style`, the track its
marks stand in (an emphasis annotation of half the span's size, as ruby text would be: CSS Text Decoration 4 says the effect of the marks on the line height is that of ruby; the marks are drawn
by the lowering, H30e); the baselines are a line box apart. In vertical text the central baseline is in the middle of the box, and the columns go to the left (to the right for
`vertical-lr`). Each line is a text chunk of its own, with its glyphs where the layout put them; `text-align` (`start`, the initial value, leaves the line where `text-anchor` puts it in its
stretch; the others are the layout's) and `text-anchor`, which the lowering applies to the line within its stretch, with an overflowing line moved symmetrically about the anchor, not to the
end side; each line has its own text decoration. What is wrapped has at most as many glyphs as an unwrapped text.

`shape-inside` (CSS Shapes 2, which SVG 2's wrapped text names) is the area of a text that flows into a shape: one `url()` of a `rect`, `circle`, `ellipse`, `path` or `polygon` of this
document (under its own `transform`, by its `fill-rule`), or one basic shape (`circle()`, `ellipse()`, `inset()`, `rect()`, `xywh()`, `polygon()`, `path()`, `shape()`) against the
nearest viewport (a text has no box before it is laid out) unless the value names a box. **What is the library's is reading it:** the reference is resolved, the shape flattened (to about a
thousandth of a unit) under the element's transform, put in the frame the text is laid out in (vertical text is turned a quarter, and mirrored for `vertical-lr`, so a column of the page is a line of
the layout), and handed to the paragraph layout as polygons with their fill rule, with `shape-padding` and `shape-margin` read as lengths. **What the layout does** is the cross-section: a line
box is put where its stretches lie inside the shape at every height of the box and clear of every `shape-subtract` shape at every height of it (the padding insets the shape and the margin
outsets each subtracted one by the distance, as a disc moved along the box, the rounding sampled so that a stretch is taken out and never added), on an exact integer grid of 1/64 of a unit
or finer, so an edge is within `g*(2+s/2)` of the exact cross-section (`s` the steepest slope of the edge, the layout's design 2.12) and a line that ends exactly at a shape's edge may be one step
beyond it. A box on the shape's top or bottom edge is inside it, and one on a subtracted region's edge is clear of it (the inside is closed and a subtracted region open), which the tests of a line that begins on the top edge, one that ends on the bottom edge and a line box between two subtracted stretches hold. A line box is asked of the shape at its own height (not the tallest span's, for every line); the layout's first question about a box has no height, and the shape answers it as it answers a box of any height, including where the inside has more than one stretch (the ring of an even-odd path, which the test of a ring with a hole holds), so the lowering gives the layout the shape's own answers. A box has up to 64 stretches, filled in turn from the left (from the right in a
right-to-left text), a line feed ending the line box; each is a line of its own (its own breaks, alignment, indent and tab stops), and one the next piece does not fit even when broken is skipped:
the text goes to the next, or lower, to the highest position at which a stretch takes it (the layout's search, with hints from the shape where it has them). A shape wins over the `inline-size`.
**What does not fit the shape is not drawn**, as `flowRoot` of SVG 1.2 did, and that is only where the shape ends: a search for room that runs out of its budget, a box with more than 64 stretches
and a shape with more than 65536 points between all its parts are refused (GVEC_LOWER_LIMIT), never a text drawn short without a report. There is no limit to the number of shapes subtracted but the points.
A reference to nothing, or to what is not a shape, is as if the property were not given; more than one shape in a `shape-inside` (the grammar takes one; a list is not a value),
`outside-shape` (it names the `shape-outside` of a float, which a `text` element is not), an image and `display` are refused (GVEC_LOWER_TEXT). A line that ends at a soft hyphen shows a hyphen
(U+2010 from the first face of the font list that has it, else U+002D) and counts its width; one that does not hides it. A soft hyphen after an ideograph is invisible and is no place to break, as in
Chromium (Firefox breaks there; neither draws a hyphen).

`text-indent` (a length, a percentage of the `inline-size`, or `calc()` of them; `hanging` indents every line but the first, `each-line` the lines after a forced break too; a negative one pulls the
first line out) takes room from the edge the direction starts at, which the layout does. `text-align` puts each line in its stretch, and the last line of a paragraph (the text's end, or a forced
break) is aligned by `text-align-last` (`auto` is `start` when the text is justified). `justify` shares what a line has left over among the places the layout's `text-justify` names (a word separator,
the no-break space included; between two characters of a script written without spaces; every character for `inter-character`; none for `none`); a line with no such place is left as it
is, and so is one that overflows. The room is the glyph's `trail`, the spacing after it. Not done: `hyphens: auto` (it needs a dictionary of hyphenation patterns for each language, and the suite has none: a
decision about data, so it is `manual` until then). A kept tab goes to a stop of `tab-size`, as in text that is not wrapped.

**S18 `::first-line` and `::first-letter`.** SVG 2 has a `text` support both, and CSS Pseudo-Elements 4 says what they are: the rules
that match them are collected with the text as the originating element, and the properties that do not apply to them are dropped by
the style engine. Firefox draws them and Chromium has neither, so the text is what is followed.

- The first-letter text is found by the pattern of the draft ("Finding the First Letter") in the text's nodes in order, spans and all
  (`layout-inline`'s `glayinline_first_letter()`). The letter is a box inside the element its text is in, whose style it inherits. Punctuation that ends its
  node is first-letter text when a letter follows it in a later node, in the element the punctuation is in, and that letter is not.
- The first line of a text that is not wrapped is all of it, positioned characters included, up to the first line feed that
  `white-space` keeps. That of a wrapped text is the line it breaks at in that style: the content is read twice, once in the styles of the first
  line and once in the others, the first line is laid out from the one and the rest from the other, beginning at the character the
  line stopped before. A `text-transform` of the line may make other characters of the content; where the line then ends inside what is one
  character for the rest, the text is refused.
- An element inside the text has two styles, on the line and off it, by "Inheritance and the ::first-line Pseudo-element". It is one
  element all the same: its `opacity` and `filter` are of one group, and its decoration is drawn in the style of each part.
- The line box of the first line has the pseudo-element's style as its strut, and the lines after it are below that box.

**Not done, and why.** `audio`, `video`, `canvas` and `iframe` as SVG-namespace elements are not drawn by browsers either: in Chromium each is an unknown `SVGElement` with a 0 by 0 box that paints nothing, whatever its `x`, `y`, `width`, `height` or `poster`; the lowering matches that (it draws nothing and reports the element as embedded content that is not rendered). The HTML elements of those names inside a `foreignObject` are the callback's.
`text-overflow` has no effect on SVG text.

**S10 What is not done.** An `@import` with a `scope` condition is refused (the others are applied when they hold). The `tref` of SVG 1.1 (removed in SVG 2, and by the browsers) and the `feImage` of an
element of another file (browsers take an image there, not an element) are not resolved; a `mask`, `clip-path`, `filter`, `marker`, `pattern`, gradient `href`, `image`, `style` and `use` that name another file are.

## A filter on an element that paints nothing (X1 to X6)

A filter is applied to what its element renders (Filter Effects 1, 3), and an element with no visible paint renders an empty image. The
filter's primitives that need no source (`feFlood`, `feImage`, `feTurbulence`, a lighting over a flood, `feTile` of a flood) still draw. The
lowering used to drop such an element before its filter group existed in the output: `lw_element` builds the filter group around the element,
and `gvec_lw_attach` drops a group that has no content.

**X1 The element is rendered, whatever it paints.** `lw_element` records, for the filter group it is filling, whether the element was rendered
(`filter_owner` and `filter_rendered` in the context, the same shape as `opacity_moved`). The element's own walk sets the flag
(`mark_rendered`) when it is a group (`g`, `a`), a nested `svg` or `symbol` that has a size, a `switch` that selected a child, a `use` whose
target was instantiated, or a shape with geometry. The group is then given content and is emitted with its filter although nothing is inside it.
The flag belongs to one element: a child's walk saves and restores it.

**X2 Not rendered, no filtered result.** `display: none`, a false condition, an `opacity` of zero (the filter group carries the opacity, so
zero draws nothing whatever the filter makes), a shape with no geometry (a `rect` of no width, a radius of zero, an empty path or a lone move:
the format disables its rendering, SVG 2, 11.4) and a `use` of nothing. These are as before. A filter reference that names no filter is not among them:
Filter Effects 1 says "the whole filter chain is ignored" for one, so the element is drawn as it is, with the other filters of its list ignored too (Firefox
does so for a lone reference and a list; SVG 1.1, and the resvg corpus that follows it, do not render the element).

**X3 `visibility`.** A shape or a leaf with `visibility: hidden` or `collapse` is not drawn, but it is rendered: its filter is applied to an
empty image, so the primitives that need no source (a flood, an image, a turbulence) still draw. A container with `visibility: hidden` is not a leaf: its filter is applied and its children, which inherit the
value, draw nothing unless one sets `visible`.

**X4 The box is the geometry's.** A shape that paints nothing keeps its geometry's box for `objectBoundingBox` filter units and for the region;
the filter region is made before the element's content is walked, from the element's box, and the box never depended on the paint. The geometry
that decides whether the shape is rendered is read only for a filtered shape that has drawn nothing, so that an unfiltered or a painted shape is
lowered exactly as before (no resource is interned that nothing asked for, and no golden changed).

**X5 What is left as it was.** A filtered `text` or `image` that draws nothing (no glyphs, a picture that cannot be used) has no filtered
result: whether such an element is rendered is the element's own rule (R10 for an image, which is reported), and no corpus case or reference
renderer settles it. That is a decision, not a gap: an element that renders no content has no box for the filter's units and is not rendered in
the sense of SVG 2, 11.4, as a shape with no geometry is not.

**X5a A span has a filter of its own.** A `filter` on a `tspan` or a `textPath` is applied to that span's glyphs and the spans inside it (SVG 2
applies `filter` to every element; Chromium and the corpus's reference blur the span, `resvg` ignores it). The runs of the span become one filter
group inside the text's own: the filter's region and the units of the box are the union of the cells of those glyphs, and a glyph put on a path has
its cell turned to the path's direction there, not left along the line. The span's `opacity` is on the filter's group (the result is what is
faded), and its fill and stroke stay each glyph's. A filter on a span inside a span that has one is refused, not drawn with only one of them.

**X5b The font units are the faces'.** `ex`, `ch`, `cap`, `ic` and the `lh` of a `normal` line height need a face (CSS Values 4, 6.1). A style
read for a document alone gives the CSS engine no font callbacks, so it assumes what the specification says for a font that has none (half an em
for `ex` and `ch`, a whole em for `ch` where "0" is set upright, the ascent for `cap`, an em for `ic`), and the engine's own figures where the
specification states none (0.8 em for the ascent, 1.2 em for `normal`). A lowering that is given fonts makes an engine of its own whose callbacks
ask them: the face the computed `font-family`, weight, width and style (italic and oblique apart) select for the character the unit names (`x`,
`0`, `H`, U+6C34), its `OS/2` x-height and cap height, the advance of the glyph, and ascent, descent and gap of `hhea`; a face that has the value
zero, or no such glyph, gets the same assumption, with the face's ascent for a missing cap height. Where `ch` or `ic` asks for the advance of a
glyph set upright in a vertical line, the assumed em is used: the font library gives horizontal advances only. Nested documents
(an external `use`, an `image`) share their parent's engine, since their instances are read through it. The reference corpus is `resvg`'s, which
takes half the font size for `ex`, so the cases that use it are `ACCEPTED` on the specification and on Chromium, which sizes by the face.

**X5c A textLength inside a textLength.** An element with a `textLength` inside another with one is a unit of the outer spacing (SVG 2, 11.5 step 5:
"a single typographic character"; 11.2.1: its own `textLength` controls its characters): the outer length is shared out over the units, the glyphs
of the inner one move together by what its unit is given, and the outer's extent is the least start and greatest end of its glyphs' cells, as the
specification's `a` and `b` are. The specification's suggested loop is not followed to the letter: it moves the inner element's first glyph apart from
the rest and does not give the shift it requires, and Chromium alone draws that. The case is `ACCEPTED` as `UNDEFINED`.

**X6 A `use` has the box of what it draws.** A filter in the units of the box (and the default region) on a `use`, and on a group that holds one,
takes the box of the referent's instance, moved by the `use`'s `x` and `y` and the referent's own transform, in the `use`'s own space. A `use` of
nothing or of an element `display` removes adds nothing. The box of a `use` of a viewport (a `symbol` or a nested `svg`) is still not known,
and a clip or filter in the box units on it is refused as before.

## The effects of a box that is not an element (B1 to B5)

A page names a filter, a clip path or a mask of an SVG document from a box of CSS layout (`filter: url(#f)`, `clip-path: url(#c)`, `mask-image: url(#m)` on an HTML element). That box is not an element of
the document and the walk never meets it, so the caller holds it and asks for the effect: `gvec_effects_create()` makes a session over a document and the options of a lowering, and
`gvec_effects_lower()` answers one request (a kind, the id the `url()` names, the box, the map of the box's space to the group's, and for a mask a layer's `mask-mode`) with a filter resource, a mask
resource or the clips of the box, in the caller's store.

**B1 Same code.** The element the reference names is lowered by the code that lowers it for an SVG element, with the referenced element's own instance standing in as the subject, so that what
is reported is reported at it. The three questions the walk asks of the element a reference is applied to (its bounding box, for the units `objectBoundingBox`; its viewport, for the lengths in
percent; its map) are answered by the request: the box is the caller's border box (CSS Masking 1 and Filter Effects 1 give an element with associated CSS layout box the border box for
its reference box), the viewport is the document's, and the map is the request's. A gate holds the two forms equal: a rect with the property, lowered as SVG, gives the same resource, map and rule as
the request for the rect's box.

**B2 States.** A reference to nothing, or to an element of another kind, is no effect (`NONE`: the box is drawn as it is, as both browsers do and as the SVG element's own lowering has it). A
box with no area where the units are those of the box, a clip of nothing, a mask that covers nothing and a filter in error hide the box (`HIDES`). What is not lowered is `REFUSED`, reported as a
`GVEC_DIAG_LOWER_REFUSED` at the referenced element with the reason it has for an SVG element; it is reported for every request that meets it, not once for the session. A refusal is not an
effect that hides: a caller that draws the box without it draws the wrong picture.

**B3 A map that rotates.** No sink filters in the space of a list under a map that rotates or skews, so the filter of such a box is made in the box's own space and `own_space` is set: the caller
draws the box in a picture of its own, that picture under a group with the filter, and the group's picture under the map (the lowering does the same for an element, with a hidden container).

**B4 What a session is.** It keeps the style context of the document, so that a request does not style the document again; every request begins with nothing of the last (the nodes, the sites, the
refusals reported and the resources held are dropped; the resources of an answer are retained for the caller, which releases them with `gvec_effect_release()`). It is one thread at a time, as a
document is, and its options and store must outlive it.

**B5 Not here.** A list of filters, a list of mask layers, a basic shape and a geometry box are the caller's to split and measure (a basic shape's reference box is CSS layout's); a reference into
another document is the caller's to load and ask of; the box's own transform is in the request's map, and the box's background, border and content are not in the document.

## The content of a `foreignObject` (F1 to F5)

A `foreignObject` holds markup this library does not lay out or paint. The caller does, through `GVEC_Lower_Options.foreign`: the lowering reads the
element's `x`, `y`, `width` and `height` in user units (`auto` is 0, a percentage is of the viewport), and where both sizes are above zero it calls the
callback once for each instance it draws or measures. The request carries the element, its computed style, the node of the markup tree, the rectangle
and the map the element is drawn under; the answer is a rectangle and a picture of the caller's store.

- **F1. The picture is placed, not drawn.** It is an instance under the map of the element composed with a translation to the answered rectangle's
  corner (the picture's own origin is that corner), inside a clip of the rectangle unless the computed `overflow` is `visible` or `auto`. Opacity,
  `transform`, `clip-path`, `mask` and `filter` on the element apply to it as to any element. The edit emitter gives the picture's items as nodes
  of a hidden container, because a scene's instance names a node and not a picture; an item with no node form (a projective one) is the one refusal.
- **F2. A clamp is an answer.** A layout may need a rectangle other than the attributes' (a minimum content width). The rectangle the callback
  returns is the one drawn, clipped to and measured, and the difference is a warning, `GVEC_DIAG_FOREIGN_OBJECT_CLAMPED`, whose `detail` names the
  sides (`GVEC_FOREIGN_CLAMP_*`). A size of zero or below draws nothing, and the callback is not asked.
- **F3. The box.** The border box of a `foreignObject` is its rectangle, so a `clip-path`, `mask` or `filter` in the units of the box of a group that holds
  one is placed on it. A box is measured under the map the element is drawn with (the callback sees the same map in both, so one answer serves both).
  Without a callback the element has no box and what needs one is refused as before.
- **F4. The tree.** `gvec_doc_load_tree` loads an `svg` element of a tree the caller already has (an HTML document with an inline `svg`), borrowing
  it, so the request's markup node is the caller's own. A document loaded from bytes keeps its tree while it lives when it holds a `foreignObject`.
  The page's style sheets are not applied to a document loaded from a tree by themselves: the caller passes the computed
  declarations it has through `GVEC_Load_Options.host_style`, which are above the document's own sheets (author origin,
  `!important` as the text says, no sheet's specificity beats them). It is asked about a `text` for its `::first-line` and its
  `::first-letter` too, for which it answers with what the page's rules declare for them, and nothing they inherit.
  Of an element drawn in the clone a `use` makes, it is told what that element inherits from there (the elements from its parent in
  the clone out to the outermost `use`), since its computed style in the page is the one under the `use`, not the one it has
  where it was written (SVG 2, 5.5, "The use-element shadow tree").
- **The URL's fragment.** `GVEC_Load_Options.fragment` is the fragment the document was fetched by (SVG 2, "Linking"): a `view`
  element's id or an `svgView(...)` gives the root its `viewBox` and `preserveAspectRatio`, and any other element's id makes it the
  one `:target` matches. The markup (the caller's tree) is not changed, and a build again for an animation takes the same.
- **F5. The user agent sheet.** SVG 2 (6.8) leaves a `foreignObject`'s `overflow` at `visible`, and Chromium and Firefox both clip its content to the
  rectangle (a block larger than the rectangle is cut at the edge, probed in both), so the sheet here gives it `overflow: hidden`.

## The tags of elements

`GVEC_Lower_Options::tag` gives an element a number, which every item drawn for it carries (ghoti.io shape-scene, "Tags"): its fills and strokes, the push of its group or clip, and the instance of a `use`, in a list and on the node of an edit alike. The items in the picture of a `use` carry the numbers of the elements they are drawn from. The picture of a `foreignObject` is the caller's: it keeps its own tags, and an item of it with none goes with the instance, which has the `foreignObject`'s. With no callback, a lowering is as it is without one.

## Animation (A1 to A12)

The normative texts are SVG 2's processing modes (conform.html, "Processing modes") and styling 6.6 ("Animation of presentation attributes
is equivalent to animating the corresponding property"), SVG 1.1 Second Edition's chapter 19 for the animation elements SVG 2 hands on
(`animate`, `set`, `animateTransform`, `animateMotion`, `mpath`), SVG Tiny 1.2 for `discard`, and SMIL 3.0's Timing and Animation modules,
which those chapters defer to for the timing model and the animation function. They are fetched and checked by tools/svg-animations/fetch.sh.
SVG 2 links its animation elements to the SVG Animations editor's draft, a page that changes; the chapters above are the fixed texts that
draft was made from, and both browsers agree with them on every case the tests probe.

**A1 Modes.** A lowering is static unless `GVEC_Lower_Options.flags` has GVEC_LOWER_ANIMATED: the secure static and static modes of SVG 2,
in which "animation elements or CSS Transitions or Animations must not be applied or run". With the flag, the document is drawn as it is at
`animation_time_ms`, milliseconds of document time from 0 (the document's begin): SVG 2's animated modes, without events or script. A time
that is negative or not finite is GVEC_ERR_INVALID. The same time is the time of an SVG document an `image` draws (secure animated mode);
a `use` of an element of another document and a paint server of another document are drawn static, as SVG 2 requires of them.

**A2 What moves.** SMIL animation elements and CSS Animations (markup's sampler) are applied. Nothing in a snapshot makes a style change event,
so no CSS Transition runs; no event is dispatched and no script runs, so an event value, a repeat value (`id.repeat(n)` is the element's
repeat event, which a seek does not fire: both browsers ignore it when paused and seeked, probed), an `accessKey` value and `indefinite`
never resolve; the wall clock is not known, so a `wallclock()` value never resolves either. Both
browsers draw those documents the same way when paused at a time (probed).

**A3 Timing.** Every animation element is a timed element of the root time container, which begins at 0. Its intervals are those of SMIL 3.0
Timing ("Computing the active duration", "Getting the first interval", "Getting the next interval", "Restart"): `begin` and `end` are lists
of offsets and syncbase values (`id.begin`, `id.end`, with an offset; a `.` in the id escaped as `\.`), sorted into instance times; a
value that is not in the grammar, or names no element, is dropped from its list, and a list with nothing left never resolves (probed); `dur`,
`repeatCount`, `repeatDur`, `min`, `max` and `restart` make the active duration and the next interval. The model runs forward from 0 to the
time, interval boundary by boundary, and a new interval of one element gives its dependents their instance times as SMIL's "propagating
changes" does, so the usual loop (`begin="0;b.end"` and `begin="a.end"`) works. A boundary is an event, and their number per lowering is
bounded by `GVEC_Lower_Options.max_animation_intervals`: a document past it, like a ring of zero-length intervals, is refused with GVEC_LOWER_LIMIT and
drawn static. Within an interval the active time gives the iteration and the simple time; an indefinite simple duration samples the first
value; after the active end, `fill="freeze"` holds the value at the end of the active duration (the end of the last simple duration when the
active duration is a whole number of them) until the next interval, and a `min` that lengthens the active duration holds that value too.

**A4 What is animated.** The target is the element `href` (or `xlink:href`) names in this document, or else the parent. `attributeName`
names, by the presentation attribute table, either a property or an attribute. A presentation attribute of the target (`fill`, `x`, `d`,
`transform`, and `gradientTransform` and `patternTransform`, which are the `transform` of their element) animates the property (styling
6.6); `attributeType` does not change that. Its value goes into the cascade where both browsers put it: above every normal declaration, the
`style` attribute included, and below the important ones and below CSS Animations (probed). That is the animation origin, as the effects of
markup's sampler of the class of a replaced transition. Chromium is the one exception both ways: it keeps `animateTransform` at the level of
the attribute, under a style rule's `transform`, where Firefox and styling 6.6 put it above; this library follows styling 6.6. Any other
attribute that SVG 2 defines on the target is animated as the attribute unless its definition says "Animatable: no" (`id`, `lang`,
`xml:space`, `style`, `tabindex`, `role`, `systemLanguage`, `requiredExtensions`, `zoomAndPan`, an `a`'s `download`, `ping`, `rel`,
`hreflang`, `type` and `referrerPolicy`, `xlink:title`, the event attributes) or it belongs to an animation, `style` or `script` element: the document is made
again from the markup with the animated value in place of the written one (an attribute absent from the markup is added), so a changed
`class`, `href`, `points`, `viewBox`, gradient or filter attribute is read, cascaded, referenced and resolved exactly as if it had been
written. A name that is neither, a CSS property with no presentation attribute (`mix-blend-mode`: both browsers ignore it) and a
non-animatable attribute are ignored, with a warning on the animation element.

**A5 Values.** The values are `values`, else `from`/`to`/`by` (SMIL 3.0 Animation, "Simple animation functions"); `keyTimes`,
`keySplines` and `calcMode` (`discrete`, `linear`, `paced`, `spline`; `paced` is the default of `animateMotion`) place them in the simple
duration; a list that is invalid (a count that does not match, `keyTimes` that do not begin at 0 or, but for `discrete`, end at 1) makes
the animation an error that is ignored, as both browsers do (SVG 1.1 would stop every animation of the document; neither does). A value
that is not a value of the attribute and a `keySplines` that is not four numbers from 0 to 1 per interval are errors of the same kind. A
`dur`, `repeatCount`, `repeatDur`, `min` or `max` that is invalid (a `dur` of 0 or less included) is ignored alone: an animation with no valid
`dur` has an indefinite simple duration and shows its first value (probed). `additive="sum"` adds to the value beneath it and `accumulate="sum"` adds the last
value once for each finished iteration; a to-animation takes its start from the value beneath it and is never additive or cumulative; a
by-animation is additive. For a property the values are written as the presentation attribute is (markup's own conversion of an attribute's
value into CSS) and handed to markup's sampler as the keyframes of one effect, so a property is interpolated, added and accumulated by the
CSS rules for its type, in the element's own context (`em`, `currentColor`, `inherit`); calcMode is carried in the keyframes' offsets and the
progress, so no easing is needed. `paced` uses the distance of SMIL for the type: the difference of numbers and lengths, the Euclidean
distance of RGB colors, the angle of a rotation and the vector of a translation or a scale; a type with no distance is linear. Path data
(`d`, which text interpolates as a string, that is discretely) is interpolated here, by SVG 2's rule (paths.html: the same commands in the same
order, each parameter as a real number, a flag as a fraction that is true when it is not zero), as are an attribute's typed values: a number,
a length, a list of numbers or lengths, `points`, `viewBox` (each number). Lengths in different units are put in user units first (absolute
units by CSS's ratios; a percentage of the document's viewport along the attribute's axis, its width, height or normalized diagonal; an `em`
as 16 px, since the value is worked out before the cascade), unless the attribute is in object bounding box units, where a number is a
fraction and a percentage a hundredth and the result is written as a percentage (Chromium agrees; Firefox resolves the percentage against
the viewport there too). Any other type, and two values that cannot be interpolated, are
discrete: the first value until half way.

**A6 `animateTransform`** writes its `type` and values as the transform function they stand for (`rotate(a cx cy)` is the three-function
form markup's conversion makes), so its interpolation, addition (the function after the transform beneath it) and accumulation (the
arguments) are the CSS ones. Its distance for `paced` is the one in A5.

**A7 `animateMotion`** moves its target along `path` (or its `mpath`, which wins, or `values`, `from`, `to`, `by` as points), with
`keyPoints` and `rotate` (`auto`, `auto-reverse`, an angle). Under `paced`, the default, `keyTimes` is ignored and `keyPoints` is not: the way from point to point is
gone at one speed (Firefox; Chromium reads both, as for `linear`). The motion is a transform applied outside the target's own transform: the
transform an element is drawn with is its parent's, then the motion, then its `transform` (probed: a `scale(2)` element on the path at
(100, 50) facing down has the matrix 0 2 -2 0 100 50 in both browsers). The motion is outside the `transform-origin` too (Chromium; Firefox
turns the origin about the motion as well, which no text asks for). Several motions compose by the sandwich, a replace motion
discarding those beneath it. With a path and a calcMode other than `paced`, the values the keys index are the path's points, a move adding
none (SMIL 3.0 Animation, "path"): each segment takes an equal share of the time unless `keyTimes` say otherwise. Firefox does that;
Chromium moves by distance instead, as for `paced`, and also ignores a `rotate` that is an angle, which Firefox applies.

**A8 `discard`** removes its target, and the target's subtree, from the document at its begin time. Neither browser removes it when paused
and seeked (probed); SVG 2 lists the element and Tiny 1.2 defines it, so this library follows the text. The root is never discarded.

**A9 CSS Animations** are markup's sampler over the document's `@keyframes`. Every animation was made by the first style, at time 0, so the
current time of each is the document time (0 when `animation-play-state` is `paused`); an animation on a scroll or view timeline has no
scrolling to follow and is not sampled.

**A10 The sandwich.** Animations of one target attribute are applied in SMIL's order: the later begin of the current interval above, then
a syncbase's dependent above the syncbase, then the later in document order. An animation that is neither active nor frozen applies
nothing. The order of the animation origin between SMIL and CSS is A4's.

**A11 Instances.** A `use` draws the animations of what it refers to (its instance is the element). An animation element inside a `use`'s
subtree targets the element of the document it is in; the clone of it is not a second animation.

**Checks.** The values of A3 to A9 were probed in both browsers, paused and seeked (`pauseAnimations()`, `setCurrentTime()`, every
CSS animation that plays paused at the time). What is a computed style is a gate, `check-anim-oracle`; motion, the attributes that are not
presentation attributes and `discard` are unit tests with the values both browsers gave, and each place they disagree says which is
followed and why.

**A12 What is not done, and the value beneath `d`.** Not done: `begin`/`end` values that need events, an `accessKey`, the wall clock or a call (`indefinite`), CSS Transitions and
`timelineBegin` (Tiny 1.2 only) are A2's. A to-, by- or additive animation of `d` takes as the value beneath it the `d` a style sheet or a
`style` attribute declares, where one does, and otherwise the attribute: the style of the document as written is read for it (markup interpolates
`path()` discretely, so this library interpolates `d` itself and needs the value beneath it as a path). A declared `none` is not path data, so the
animation is discrete from it.

## The text layout's frozen output (the text-diff gate)

The text layout is what decides where each glyph goes: the paragraph layout's shaping, bidirectional order, spacing and vertical orientation (H21), and the lowering's
white space, line breaking of wrapped text, alignment and justification, shapes, baselines and line boxes (`lower_text*.c`). Its output is large and changes with
any decision in it, so a change of it, or of what lays it out (the libraries under this one included), must be seen and judged, not discovered in a golden hash. The gate that
shows it is `check-text-diff`.

**What it compares.** `tools/text-diff/dump.c` lowers an SVG document and writes what the text layout made of it as a canonical text:
every diagnostic, and for each text its wrapped lines (the characters on each, the stretch, the baseline), each glyph the layout placed
(character, glyph id, position, size, face, advance, the spacing after it, flags) and each run or decoration emitted with its map and
glyphs. Numbers are the shortest decimal that reads back as the same double, so a comparison is exact or by a tolerance; a dump holds no
address and no path. `tests/ref-text` holds the dumps, made at a recorded commit, of the cases of
`tests/data/text-diff/cases` (one SVG for each behaviour the layout could change, accounted for by `MANIFEST.tsv`: a case that a fixture
font or XML cannot express is a `BLOCKED` row with the reason, not a missing file), the other documents with text under `tests/data`, and
the documents of the conformance corpus that have text.

**How to read a failure.** `make check-text-diff` prints the counts first: the cases compared, how many are identical, classified and
unclassified, how many rows are blocked and how many cases were skipped (the corpus's, when it is not fetched), then each unaccepted
difference as `case: text record:index field: reference X, output Y (differ by D)`. A `glyph` difference is in the layout's own state
(`glyph:3 x` is the fourth glyph's position, `ch` the character it is of); a `piece` or `pg` difference is in the scene the lowering emits;
`line` is a wrapped line's box; `diag` is a diagnostic; a record `missing from the output` is a glyph, line or run that is gone, and one
`not in the reference` is new. A `STALE` line is an entry of the classification that accepts no difference: the code no longer differs
there. A reference file that is not what `INDEX.tsv` recorded, a case with no reference, a reference with no case, and a dump that changes when
the font files are found in another order each fail on their own.

**How to classify a difference.** Decide whether the new output is right. If it is a defect, fix the code. If it is a decision (the
layout now does what a specification says, or a quantization moves a position in its last bits), add a line to
`tests/ref-text/classify.tsv`: the case (a glob may name many), a selector (`*`, or `[Tn/]kind[:index][.field]`), the rule (a row of
`tests/data/text-diff/GAPS.tsv`, or a new id), a tolerance (`any`, or a number that bounds a numeric difference), the justification and
the date. The narrowest selector that covers one cause is the best; a whole-case entry hides a second difference in the same case.
The reference itself is rewritten only by `make update-text-diff-ref REASON="..."`, which refuses uncommitted code, cases or tool,
needs the corpus, and requires two dumps of the same code to be identical.

**What shows that it can fail.** `python3 tools/text-diff/gate.py selftest` runs the comparison over planted differences (a moved
glyph, a dropped glyph, a changed diagnostic, a moved line; an entry that accepts, a tolerance too small, a stale entry, a malformed
entry, an edited reference file, a manifest that does not account for a case) and over their controls. `make check-planted` plants a
defect in the lowering of each kind (a glyph moved in the layout and in the scene, a glyph dropped, a refusal changed in its reason
and in its message, a wrapped line moved) and requires the gate to fail on it with a difference it names; it also requires the unplanted
library to pass, a planted shift that a classification entry accepts to pass, and an entry that accepts nothing to fail.

## Gates

| Gate | What it refuses |
| --- | --- |
| `check-fp-contract` | a compile-flag set without `-ffp-contract=off`, or with fast math |
| `check-libm` | any reference to or definition of a libm function |
| `check-no-x87` | an x87 instruction in the objects |
| `check-edges` | an include or a linked library outside `cutil`, `compress`, `unicode`, `markup`, `shape-scene`, `shape-geometry`, `color`, `math`, `font`, `layout-inline`, `image`; so no renderer |
| `check-front-end` | an include of `shape-scene/scene.h`; a reference to `getenv`, `setlocale`, `localeconv`, a clock, or a C-library decimal reader; an object of the lowering that references the `markup` library or the loader |
| `check-gates` | runs each gate above on a control, a planted violation and an empty population |
| `check-test-data` | a fixture, a fuzz seed, a vector, a reason table or a namespace list that is not what its generator writes |
| `fuzz-replay` | a seed that crashes or breaks an invariant (the load, style and lowering fuzzers), and a corpus that leaves an outcome unreached |
| `check-planted` | a planted defect in an L-rule, a T-rule, a C-rule or a P-rule that no test catches, one that does not build, or one whose programs have to be cut off at the time limit |
| `check-lower-gate` | a fixture whose recorded list and published edit's list differ or render differently, or that differs from its golden file |
| `check-text-diff` | a difference between the text layout's output and the frozen reference in `tests/ref-text` that no line of its classification accepts, a classification line that accepts none, a reference file that is not what its index recorded, a case without a reference (or the reverse), a manifest that does not account for a case, or a comparison that does not fail on planted differences; the corpus's cases are skipped, counted, without the corpus, and fail under `GHOTI_ORACLE_REQUIRED=1` |
| `check-tables` | committed element and attribute tables that are not what the generator writes from the pinned pages; a generator that does not fail on its plants |
| `check-doc-oracle` | a dump that disagrees with an independent reader of the same documents (values, references, cycles, expansion counts, conditions), or a comparison that does not fail on a planted difference |
| `check-style-oracle` | a computed style that disagrees with Chromium and Firefox in a way `tools/doc-oracle/style_divergences.txt` does not classify (with the sentence that decides it), a classified difference that no longer occurs, or a comparison that does not fail on a planted difference; the browsers are a pinned image (`make oracle-images`), and without it the check is skipped, counted, and fails under `GHOTI_ORACLE_REQUIRED=1` |
| `check-anim-oracle` | a computed style at a time (`tests/data/svg-anim`, each fixture read at the times it names) that disagrees with Chromium and Firefox paused at that time in a way `tools/doc-oracle/anim_divergences.txt` does not classify, or a check that does not see time (our side read 100 ms away must differ); the same pinned image as `check-style-oracle`, with `tools/doc-oracle/anim_driver.mjs` (the style driver with its reading function paused and seeked) mounted beside it |
| `check-conformance` | a scorer, runner or oracle wrapper that gives a wrong outcome on a synthetic corpus (see `conformance.md`) |
| `check-conformance-score` | a case of the fetched resvg corpus whose drawing is not the one its row in `FAILS` or `ACCEPTED` was reviewed against, a FAIL with no row, or a row that no longer applies (SKIPPED without the corpus; required under `GHOTI_ORACLE_REQUIRED=1`) |
| `check-conformance-planted` | a defect planted in the runner, the scorer or the oracle wrapper that the check above does not catch |

`check-front-end` reads the archive's undefined symbols, not the source, so a call reached through a
macro or an inline wrapper is seen. The decimal conversions come from `math` because a C-library
reader depends on the locale.

## Entity bombs

A document that declares nested entities can ask for far more text than it contains. Four bounds stop it, each named
in the diagnostic: `max_entity_expanded_bytes` (the total replacement text), `max_entity_depth`,
`max_entity_references`, and `max_entity_amplification`, the factor by which the expanded text may exceed the input
once it is past 8 MiB. A billion laughs under the defaults is refused at the amplification bound in a few
milliseconds, and the tests run the bombs and a 1 MiB internal subset under the default caps.

## Coverage

`make coverage` measures line coverage of `src/` with the unit tests and the fuzz replay: 88.5% of 6,178 lines (GCC 16). The
lines not reached are mostly allocation-failure arms that the failing-allocator sweeps reach only for the documents they
use (the lowering's are swept for every allocation of its own, and for a spread of the style engine's), and the file-read
error arms of the stream. A 600 s libFuzzer run of each of the three targets (load, style, lowering; 9,324, 19,463 and
9,334 executions, the load and lowering fuzzers holding `max_reference_expansion` to 3,000 because a style is computed for
every element a `use` instantiates) found nothing.
