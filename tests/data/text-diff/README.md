# Text-diff cases

One small SVG for each behaviour of the text layout that a change of layout engine could move. `MANIFEST.tsv` accounts for every
one: the case, the row of the behaviour it exercises, what it exercises, whether its output is expected to change when the text layout
moves onto the paragraph layout (`yes`, `no` or `unknown`) and why, and its status. A case a fixture font cannot express is a
`BLOCKED` row with no SVG and the reason; it is counted by `make check-text-diff`, never dropped.

The cases are laid out with the test fonts of `tests/data/fonts` and the fonts of `fonts/` here: small TrueType fixtures, drawn from
outlines and licensed like the rest of the repository (they are copies of the font library's fixtures), that give the cases what
`vector-test.ttf` lacks: joining Arabic, kerning pairs, CJK punctuation with vertical forms and half-width forms, and a face with
only a regular weight (so that bold and italic are synthesized). A case names the family it needs: `Vector Test` (and `sans-serif`
and `serif`, which the gate maps to it), `Vector Test Variable`, `Ghoti Fixture Arabic Join`, `Ghoti Fixture Layout GPOS`,
`Ghoti Fixture Layout GSUB`, `Ghoti Fixture Vertical Text` and `Ghoti Fixture Latin boxes`.

The frozen output of each case is in `tests/ref-text`, with the way to read a difference and to classify it.
