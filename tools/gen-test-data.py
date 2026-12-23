#!/usr/bin/env python3
#
# Write the load tests' fixtures (tests/data/svg) and the load fuzzer's seed
# corpora (tests/fuzz/corpus/load and tests/fuzz/corpus/style), or with --check, fail unless the committed
# files are exactly what this writes.
#
# The fixtures are written by a program rather than by hand because several are
# byte-level constructions: other encodings, gzip members with every optional
# header field, two members, a damaged CRC, an inflation bomb. Each fixture is
# named for the rule it tests; the tests state the expected outcome, not this
# file.
#
# gzip members are assembled here from the RFC 1952 layout around a raw
# deflate stream (zlib with wbits -15), so every header byte is the one written
# below: mtime 0, no name unless a fixture asks for one.

import base64
import os
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, "tests", "data", "svg")
CORPUS = os.path.join(ROOT, "tests", "fuzz", "corpus", "load")
CORPUS_STYLE = os.path.join(ROOT, "tests", "fuzz", "corpus", "style")
CORPUS_LOWER = os.path.join(ROOT, "tests", "fuzz", "corpus", "lower")
CORPUS_RESOLVER = os.path.join(ROOT, "tests", "fuzz", "corpus", "resolver")
LOWER_FIXTURES = os.path.join(ROOT, "tests", "data", "svg-lower")
FONTS = os.path.join(ROOT, "tests", "data", "fonts")
# Faces that only the tests which name them scan: the text layout dump (tests/ref-text) scans the others, and a character that several faces have is
# taken from the first, so a face with CJK punctuation is kept out of that directory.
LANG_FONTS = os.path.join(ROOT, "tests", "data", "lang-fonts")
VERTICAL_TEXT = os.path.join(ROOT, "tests", "data", "text-diff", "fonts", "vertical-text.ttf")

SVG_NS = "http://www.w3.org/2000/svg"
MINIMAL = ('<svg xmlns="%s" width="10" height="10"/>\n' % SVG_NS).encode()


def gzip_member(payload, name=None, comment=None, extra=None, header_crc=False, crc=None):
    flags = 0
    if header_crc:
        flags |= 0x02
    if extra is not None:
        flags |= 0x04
    if name is not None:
        flags |= 0x08
    if comment is not None:
        flags |= 0x10
    header = bytes([0x1F, 0x8B, 0x08, flags]) + struct.pack("<I", 0) + bytes([0x00, 0xFF])
    if extra is not None:
        header += struct.pack("<H", len(extra)) + extra
    if name is not None:
        header += name + b"\x00"
    if comment is not None:
        header += comment + b"\x00"
    if header_crc:
        header += struct.pack("<H", zlib.crc32(header) & 0xFFFF)
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    body = c.compress(payload) + c.flush()
    if crc is None:
        crc = zlib.crc32(payload) & 0xFFFFFFFF
    return header + body + struct.pack("<II", crc, len(payload) & 0xFFFFFFFF)


def fixtures():
    f = {}
    f["minimal.svg"] = MINIMAL
    f["prefixed.svg"] = ('<s:svg xmlns:s="%s" width="1" height="1"/>\n' % SVG_NS).encode()
    f["bom.svg"] = b"\xef\xbb\xbf" + MINIMAL
    text = '<?xml version="1.0"?>\n' + MINIMAL.decode()
    f["utf16le.svg"] = b"\xff\xfe" + text.encode("utf-16-le")
    f["utf16be.svg"] = b"\xfe\xff" + text.encode("utf-16-be")
    f["utf32le.svg"] = b"\xff\xfe\x00\x00" + text.encode("utf-32-le")
    f["utf32be.svg"] = b"\x00\x00\xfe\xff" + text.encode("utf-32-be")
    f["latin1.svg"] = (
        b'<?xml version="1.0" encoding="ISO-8859-1"?>\n<!-- caf\xe9 -->\n' + MINIMAL
    )
    f["ascii.svg"] = b'<?xml version="1.0" encoding="US-ASCII"?>\n' + MINIMAL
    # The root on line 7, behind every kind of prolog item.
    f["prolog.svg"] = (
        '<?xml version="1.0" encoding="UTF-8" standalone="no"?>\n'
        "<!-- a comment before the doctype -->\n"
        '<?xml-stylesheet href="style.css" type="text/css"?>\n'
        '<!DOCTYPE svg [\n  <!ENTITY w "10">\n]>\n'
        '<svg xmlns="%s" width="&w;" height="10"/>\n' % SVG_NS
    ).encode()
    # The way illustration programs write their namespaces: as internal entities,
    # used in attributes and in content.
    f["entities.svg"] = (
        "<!DOCTYPE svg [\n"
        '  <!ENTITY ns_svg "%s">\n'
        '  <!ENTITY ns_xlink "http://www.w3.org/1999/xlink">\n'
        '  <!ENTITY w "10">\n'
        "]>\n"
        '<svg xmlns="&ns_svg;" xmlns:xlink="&ns_xlink;" width="&w;" height="&w;"><title>&w;</title></svg>\n'
        % SVG_NS
    ).encode()
    # An internal subset of about 1 MiB before the root.
    decls = "".join('  <!ENTITY e%d "value %d">\n' % (i, i) for i in range(32768))
    f["big-subset.svg"] = ("<!DOCTYPE svg [\n%s]>\n" % decls).encode() + MINIMAL
    f["external-dtd.svg"] = (
        '<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" '
        '"http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd">\n'
    ).encode() + MINIMAL
    f["external-pe.svg"] = (
        '<!DOCTYPE svg [\n  <!ENTITY % ext SYSTEM "ext.dtd">\n  %ext;\n]>\n'
    ).encode() + MINIMAL
    f["external-ge.svg"] = (
        '<!DOCTYPE svg [\n  <!ENTITY ext SYSTEM "ext.xml">\n]>\n'
        '<svg xmlns="%s">\n  <g>&ext;</g>\n</svg>\n' % SVG_NS
    ).encode()
    f["external-ge-attr.svg"] = (
        '<!DOCTYPE svg [\n  <!ENTITY ext SYSTEM "ext.xml">\n]>\n'
        '<svg xmlns="%s" width="&ext;"/>\n' % SVG_NS
    ).encode()
    f["no-namespace.svg"] = b'<svg width="10" height="10"/>\n'
    f["html.xhtml"] = (
        '<html xmlns="http://www.w3.org/1999/xhtml"><body><svg xmlns="%s"/></body></html>\n' % SVG_NS
    ).encode()
    f["other-namespace.svg"] = b'<svg xmlns="http://example.com/not-svg"/>\n'
    f["plain.txt"] = b"this is not XML at all\n"
    f["png.bin"] = b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR"
    f["pdf.bin"] = b"%PDF-1.7\n%\xe2\xe3\xcf\xd3\n"
    f["empty.bin"] = b""
    # The gzip magic with a compression method other than deflate (8) is not
    # a gzip member (RFC 1952: CM 8 is the only method defined).
    f["gzip-method-7.bin"] = b"\x1f\x8b\x07\x00" + b"\x00" * 16
    # Malformed: the end tag on line 7, column 3, does not match.
    f["mismatched.svg"] = (
        '<svg xmlns="%s">\n  <g>\n    <rect/>\n  </g>\n  <g>\n    <circle/>\n  </x>\n</svg>\n' % SVG_NS
    ).encode()
    f["bad-utf8.svg"] = ('<svg xmlns="%s"><title>' % SVG_NS).encode() + b"\xc3\x28" + b"</title></svg>\n"
    f["truncated.svg"] = ('<svg xmlns="%s"><g><rect' % SVG_NS).encode()
    # Entity bombs.
    laughs = ['<!ENTITY lol0 "lol">']
    for i in range(1, 10):
        laughs.append('<!ENTITY lol%d "%s">' % (i, ("&lol%d;" % (i - 1)) * 10))
    f["billion-laughs.svg"] = (
        "<!DOCTYPE svg [\n%s\n]>\n<svg xmlns=\"%s\">&lol9;</svg>\n" % ("\n".join(laughs), SVG_NS)
    ).encode()
    f["quadratic.svg"] = (
        '<!DOCTYPE svg [\n<!ENTITY a "%s">\n]>\n<svg xmlns="%s">%s</svg>\n'
        % ("x" * 50000, SVG_NS, "&a;" * 2000)
    ).encode()
    deep = ['<!ENTITY d0 "x">']
    for i in range(1, 40):
        deep.append('<!ENTITY d%d "&d%d;">' % (i, i - 1))
    f["deep-entities.svg"] = (
        "<!DOCTYPE svg [\n%s\n]>\n<svg xmlns=\"%s\">&d39;</svg>\n" % ("\n".join(deep), SVG_NS)
    ).encode()
    # Shapes of the limits, at a size a test can set a small cap against.
    f["elements-8.svg"] = ('<svg xmlns="%s">' % SVG_NS + "<g/>" * 7 + "</svg>\n").encode()
    f["depth-8.svg"] = ('<svg xmlns="%s">' % SVG_NS + "<g>" * 7 + "</g>" * 7 + "</svg>\n").encode()
    f["attributes-8.svg"] = (
        '<svg xmlns="%s" %s/>\n' % (SVG_NS, " ".join('a%d="1"' % i for i in range(7)))
    ).encode()
    f["references-8.svg"] = ('<svg xmlns="%s">' % SVG_NS + "&#65;" * 8 + "</svg>\n").encode()
    # gzip transports.
    f["minimal.svgz"] = gzip_member(MINIMAL)
    f["two-members.svgz"] = gzip_member(MINIMAL[:20]) + gzip_member(MINIMAL[20:])
    f["header-fields.svgz"] = gzip_member(
        MINIMAL, name=b"drawing.svg", comment=b"a comment", extra=b"AB\x02\x00xy", header_crc=True
    )
    f["not-svg.svgz"] = gzip_member(b"<html/>\n")
    f["double.svgz"] = gzip_member(gzip_member(MINIMAL))
    whole = gzip_member(MINIMAL)
    f["truncated.svgz"] = whole[: len(whole) - 10]
    f["bad-crc.svgz"] = gzip_member(MINIMAL, crc=0x12345678)
    f["trailing.svgz"] = whole + b"this is not a gzip member"
    # About 2 KiB that inflates to 2 MiB of a comment: past a 1 MiB cap.
    f["bomb.svgz"] = gzip_member(
        ('<svg xmlns="%s"><!--' % SVG_NS).encode() + b" " * (2 * 1024 * 1024) + b"--></svg>\n"
    )
    # The typed document (story 5): one fixture per family, each a requirement of the grammar chapters.
    svg = lambda attrs, body: ('<svg xmlns="%s" xmlns:xlink="http://www.w3.org/1999/xlink" %s>%s</svg>\n' % (SVG_NS, attrs, body)).encode()
    f["doc-kinds.svg"] = svg("", "<g><rect/><circle/><ellipse/><line/><path/><polygon/><polyline/><use/><symbol/><defs/>"
                             "<switch/><text>t<tspan>u</tspan></text><linearGradient/><radialGradient/><stop/><clipPath/>"
                             "<mask/><pattern/><marker/><image/><a/><title>x</title><desc/><metadata><r:RDF xmlns:r='urn:r'/></metadata>"
                             "<style>g{}</style><script>1</script><filter/><feGaussianBlur/><foreignObject/><view/>"
                             "<animate/><set/><blink/></g>")
    f["doc-attributes.svg"] = svg('viewBox="0 0 100 50" preserveAspectRatio="xMidYMid slice" width="100%" version="1.1" '
                                  'xml:space="preserve" data-note="1" foo:bar="x" xmlns:foo="urn:foo"',
                                  '<line id="l" x1="1" y1="2em" x2="3%" y2="4" fill="red" style="stroke:blue" onclick="x" '
                                  'aria-label="a" mystery="1" tabindex="3"/>'
                                  '<linearGradient id="g" gradientUnits="objectBoundingBox" spreadMethod="reflect"><stop offset="25%"/></linearGradient>'
                                  '<marker id="m" orient="auto-start-reverse" refX="center" markerWidth="3" markerUnits="strokeWidth"/>')
    f["doc-paths.svg"] = svg("", '<path id="a" d="M 10 20 L 30 40 Z m 5 5 l 1 1 h 3 v -3 z"/>'
                             '<path id="b" d="M0 0 C 1 1 2 2 3 3 S 5 5 6 6 Q 1 1 2 2 T 4 4 A1 1 0 11 5 5 a 2 3 45 0 1 10 -4"/>'
                             '<path id="c" d="M10-5.5L.5.5 1e2-1e-1"/><path id="d" d="M 1 2 L 3"/><path id="e" d="L 1 1"/>'
                             '<path id="f" d="M 0 0 A 1 1 0 2 0 5 5"/><polygon points="0,0 10,0 10,10"/><polyline points="1 2 3"/>')
    f["doc-references.svg"] = svg("", '<defs><rect id="r"/><g id="a"><use href="#r"/></g></defs><use id="u1" href="#a"/>'
                                  '<use id="u2" xlink:href="#r"/><use id="u3" href="#missing"/><use id="self" href="#self"/>'
                                  '<g id="anc"><use href="#anc"/></g><linearGradient id="g1" href="#g2"/><linearGradient id="g2" href="#g1"/>'
                                  '<image href="data:image/png;base64,iVBORw0KGgo="/><image href="data:,hello%20world"/><rect id="r"/>')
    pyr = "<defs><g id=\"a0\"><rect/></g>"
    for k in range(1, 31):
        pyr += '<g id="a%d"><use href="#a%d"/><use href="#a%d"/></g>' % (k, k - 1, k - 1)
    pyr += '</defs><use href="#a30"/>'
    f["doc-pyramid.svg"] = svg("", pyr)
    f["doc-conditional.svg"] = svg("", '<switch><g systemLanguage="fr"/><g systemLanguage="en-US" id="en"/><g/></switch>'
                                   '<g requiredExtensions="http://example.org/x"/><g systemLanguage=""/><g requiredFeatures="x"/>')
    f["doc-text.svg"] = svg("", "<text>one<tspan>two</tspan>three <b>four</b></text>stray<title>A &amp; B</title>")
    f["doc-lists.svg"] = svg("", '<text x="1 2,3em" y="4" dx="5%" rotate="1 2 3">x</text><polygon points="1,2 3,4 5"/>'
                             '<rect pathLength="-1" id=" bad"/>')
    return f


def corpus(fx):
    # Each seed is two option bytes and an input. 0x0f shrinks no limit; an
    # even second byte reads in one piece.
    c = {}
    # The entity bombs run under the default caps now: the XML parser stops them quickly.
    for name, data in fx.items():
        if name == "big-subset.svg":
            continue  # a megabyte: the unit tests load it; a seed that size only slows the fuzzer
        c["plain-" + name] = b"\x0f\x00" + data
    c["capped-billion-laughs.svg"] = b"\xf5\x00" + fx["billion-laughs.svg"]
    c["amplification-billion-laughs.svg"] = b"\x08\x00" + fx["billion-laughs.svg"]
    c["chunked-minimal.svg"] = b"\x0f\x05" + fx["minimal.svg"]
    c["chunked-minimal.svgz"] = b"\x0f\x0b" + fx["minimal.svgz"]
    # Each limit driven by the options byte, at its smallest value.
    for field, name in [
        (0, "minimal.svg"),
        (1, "minimal.svgz"),
        (2, "elements-8.svg"),
        (3, "depth-8.svg"),
        (4, "attributes-8.svg"),
        (5, "entities.svg"),
        (6, "deep-entities.svg"),
        (7, "references-8.svg"),
        (8, "billion-laughs.svg"),
        (9, "doc-paths.svg"),
        (10, "doc-lists.svg"),
        (11, "doc-pyramid.svg"),
        (12, "doc-text.svg"),
        (13, "external-ge.svg"),
    ]:
        c["limit-%d-%s" % (field, name)] = bytes([field, 0x00]) + fx[name]
    return c


def style_corpus():
    """The style fuzzer's seeds: an options byte, then seven pieces separated by line feeds: the style of the root, of the clip
    path's rect, of the symbol's rect and of the group, and the group's fill, transform and stroke-dasharray attributes."""
    def seed(option=0x0f, root="", clip="", symbol="", group="", fill="", transform="", dash=""):
        return bytes([option]) + "\n".join([root, clip, symbol, group, fill, transform, dash]).encode()

    c = {}
    c["empty"] = seed()
    c["colors"] = seed(group="fill: red; stroke: rgb(1 2 3 / 50%); color: hsl(10 20% 30%)")
    c["named-and-hex"] = seed(group="fill: rebeccapurple; stroke: #f80; color: #ff880080; stop-color: transparent")
    c["wide-gamuts"] = seed(group="fill: color(display-p3 1 0 0); stroke: color(prophoto-rgb .5 .5 .5); color: color(rec2020 0.1 0.2 0.3)")
    c["unsupported-color"] = seed(group="fill: lab(50% 10 10); stroke: color-mix(in srgb, red, blue)")
    c["system-colors"] = seed(root="color-scheme: light dark", group="fill: Canvas; stroke: CanvasText; color: ButtonFace")
    c["invalid"] = seed(group="fill: rgb(1; stroke-width: abc; a:;b:c; opacity: 2")
    c["important"] = seed(group="fill: blue !important; stroke: red !IMPORTANT", fill="green")
    c["var"] = seed(group="--c: red; --w: 3; fill: var(--c); stroke-width: var(--w); stroke: var(--none, blue)")
    c["var-cycle"] = seed(group="--a: var(--b); --b: var(--a); fill: var(--a, green)")
    c["var-bomb"] = seed(option=0x02, group="--a: 1 1 1 1 1 1 1 1; --b: var(--a) var(--a) var(--a) var(--a); --c: var(--b) var(--b) var(--b) var(--b); stroke-width: calc(1px * 2); stroke-dasharray: var(--c)")
    c["units"] = seed(group="font-size: 12px; stroke-width: 2em; stroke-dashoffset: 3ex; letter-spacing: 1ch; word-spacing: 1rem; opacity: 50%")
    c["overflowing-number"] = seed(group="stroke-width: 2e66666666666666666666666666666; stroke-dashoffset: 1e999px; font-size: 1e999in; transform-origin: 1e999px 5px", transform="translate(1e999) rotate(1e999deg)")
    c["viewport-units"] = seed(group="stroke-width: 10vw; stroke-dashoffset: 5vmin; font-size: 2vh")
    c["percentages"] = seed(symbol="width: 50%; height: 25%; x: 10%; r: 10%; stroke-width: 20%")
    c["dash"] = seed(dash="5 10 15")
    c["dash-percent"] = seed(dash="10%, 2em 3")
    c["dash-invalid"] = seed(dash="-1 2")
    c["dash-zero"] = seed(dash="0 0")
    c["paint-servers"] = seed(fill="url(#g) red", group="stroke: url(#g) none")
    c["paint-missing"] = seed(fill="url(#missing) blue", group="stroke: url(#missing)")
    c["paint-not-a-server"] = seed(fill="url(#c)", group="stroke: url(#m) red")
    c["context-paints"] = seed(fill="context-fill", group="stroke: context-stroke")
    c["transform-attribute"] = seed(transform="rotate(45 10 10) translate(1 2) scale(2) skewX(30) matrix(1 2 3 4 5 6)")
    c["transform-style"] = seed(group="transform: translate(50%, 10%) rotate(0.25turn); transform-origin: 10% 20px")
    c["transform-fill-box"] = seed(group="transform: translate(50%, 10%); transform-origin: 50% 50%; transform-box: fill-box")
    c["transform-3d"] = seed(group="transform: rotateX(30deg) perspective(100px)")
    c["transform-skew"] = seed(group="transform: skew(10deg, 20deg) skewY(5deg) scale(-1, 2)")
    c["transform-huge"] = seed(group="transform: scale(1e300) scale(1e300)")
    c["transform-quarter"] = seed(group="transform: rotate(1e30deg)", transform="rotate(90)")
    c["references"] = seed(group="clip-path: url(#c); mask: url(#c); marker: url(#m); filter: url(#nothere) blur(2px)")
    c["reference-cycle"] = seed(clip="clip-path: url(#c)", group="clip-path: url(#c)")
    c["pattern-cycle"] = seed(clip="fill: url(#g)", group="fill: url(#g)")
    c["use-inheritance"] = seed(group="fill: red; stroke-width: 5", symbol="fill: inherit; stroke-width: 50%")
    c["geometry"] = seed(group="x: 10; y: 5%; width: calc(10% + 2px); height: auto; rx: 1; ry: auto; cx: 1; cy: 2; r: 3")
    c["text-properties"] = seed(group="font: italic bold 12px/1.5 serif; text-decoration: underline; white-space: pre; writing-mode: vertical-rl")
    c["shorthands"] = seed(group="marker: none; overflow: hidden scroll; mask: none; font-variant: small-caps")
    c["limit-style-bytes"] = seed(option=0x00, group="fill: red; stroke: blue; stroke-width: 4; opacity: 0.5")
    c["limit-declarations"] = seed(option=0x01, group="fill: red; stroke: blue; stroke-width: 4; opacity: 0.5")
    c["limit-expansion"] = seed(option=0x02, group="--a: 1 2 3 4 5 6 7 8; --b: var(--a) var(--a) var(--a); fill: var(--b, red)")
    c["limit-references"] = seed(option=0x03, group="fill: red")
    c["limit-attributes"] = seed(option=0x04, group="fill: red")
    c["xml-markup"] = seed(group='fill: red"/><evil/>', fill="&amp;<>", transform="\"")
    c["binary"] = (bytes([0x0f]) + bytes(range(1, 128)).replace(b"\n", b" "))
    return c


def write_all(directory, files, check):
    bad = []
    if not check:
        os.makedirs(directory, exist_ok=True)
        for old in os.listdir(directory):
            if old not in files:
                os.remove(os.path.join(directory, old))
    present = set(os.listdir(directory)) if os.path.isdir(directory) else set()
    for name, data in sorted(files.items()):
        path = os.path.join(directory, name)
        if check:
            if name not in present:
                bad.append("missing " + path)
                continue
            with open(path, "rb") as h:
                if h.read() != data:
                    bad.append("differs " + path)
        else:
            with open(path, "wb") as h:
                h.write(data)
    if check:
        for extra in sorted(present - set(files)):
            bad.append("not generated " + os.path.join(directory, extra))
    return bad


def lower_corpus():
    """The lowering fuzzer's seeds: an options byte (the low nibble names the structural limit of the scene to shrink, the high
    nibble how far), a flags byte (bit 0 a foreground, bits 1 and 2 the viewport, bit 3 a lowering at a time, the high nibble that time in
    quarters of a second), then the document. Every fixture of the
    lowering with no limit shrunk, the structural ones with each limit shrunk, and documents that press on each limit."""
    ns = 'xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"'
    c = {}

    def seed(doc, which=0x0f, value=0, flags=0):
        if isinstance(doc, str):
            doc = doc.encode()
        return bytes([(value << 4) | which, flags]) + doc

    fixtures = {}
    for name in sorted(os.listdir(LOWER_FIXTURES)):
        if name.endswith(".svg"):
            with open(os.path.join(LOWER_FIXTURES, name), "rb") as h:
                fixtures[name[:-4]] = h.read()
    for name, doc in fixtures.items():
        c["fixture-" + name] = seed(doc)
    for name in ("use-pictures", "opacity-groups", "nested-svg-overflow", "use-symbol-svg", "partial-refusals", "structure-transforms"):
        for which in range(1, 7):
            for value in (0, 1, 3):
                c["limit-%d-%d-%s" % (which, value, name)] = seed(fixtures[name], which, value)
    c["foreground"] = seed(fixtures["paints"], flags=1)
    c["viewport-small"] = seed('<svg %s viewBox="0 0 10 10"><path d="M0 0H4V4Z"/></svg>' % ns, flags=2)
    c["viewport-wide"] = seed('<svg %s viewBox="0 0 10 10" preserveAspectRatio="xMaxYMin slice"><path d="M0 0H4V4Z"/></svg>' % ns, flags=6)
    nested = "".join('<g opacity=".5">' for _ in range(30)) + '<path d="M0 0H4V4Z"/>' + "</g>" * 30
    for which in (1, 2, 6):
        for value in (0, 4, 15):
            c["deep-opacity-%d-%d" % (which, value)] = seed('<svg %s>%s</svg>' % (ns, nested), which, value)
    chain = '<defs><path id="u0" d="M0 0H5V5Z"/>' + "".join('<use id="u%d" href="#u%d"/>' % (i, i - 1) for i in range(1, 40)) + '</defs><use href="#u39"/>'
    for which in (1, 3, 5):
        for value in (0, 7):
            c["use-chain-%d-%d" % (which, value)] = seed('<svg %s>%s</svg>' % (ns, chain), which, value)
    pyramid = '<defs><path id="p0" d="M0 0H1V1Z"/>' + "".join('<g id="p%d"><use href="#p%d"/><use href="#p%d"/><use href="#p%d"/></g>' % (i, i - 1, i - 1, i - 1) for i in range(1, 8)) + '</defs><use href="#p7"/>'
    c["use-pyramid"] = seed('<svg %s>%s</svg>' % (ns, pyramid))
    c["use-pyramid-expansion"] = seed('<svg %s>%s</svg>' % (ns, pyramid), 5, 15)
    c["many-shapes-list-items"] = seed('<svg %s>%s</svg>' % (ns, '<path d="M0 0H4V4Z"/>' * 40), 4, 3)
    c["many-shapes-nodes"] = seed('<svg %s>%s</svg>' % (ns, '<path d="M0 0H4V4Z"/>' * 40), 6, 3)
    c["huge-coordinates"] = seed('<svg %s><path d="M 1e308 0 l 1e308 0 l 0 1e308 z"/><svg x="1e308" width="1e308" height="10"><path d="M0 0H4V4Z"/></svg><g transform="scale(1e30)"><g transform="scale(1e30)"><g transform="scale(1e30)"><path d="M0 0H1V1Z"/></g></g></g></svg>' % ns)
    c["refusals"] = seed('<svg %s><path d="M0 0A5 5 0 0 1 9 9"/><rect width="4" height="4"/><path d="M0 0H4V4Z" stroke="red"/><text>t</text><image/><foreignObject/><video/><use href="other.svg#x"/><use id="u" href="#u"/><path d="M0 0H4V4Z" filter="url(#f)" mask="url(#m)" clip-path="url(#c)" style="mix-blend-mode: multiply"/></svg>' % ns)
    # Images: the resource policy against hostile references (files of tests/data/images, the root the fuzzer lowers under), sizes at the
    # edge of what the waist carries, and the filter primitive with a subregion at the edge.
    c["images-policy"] = seed('<svg %s>%s</svg>' % (ns, "".join('<image width="4" height="4" href="%s"/>' % h for h in (
        "red-blue-2x1.png", "../red-blue-2x1.png", "%2e%2e/red-blue-2x1.png", "sub/../../red-blue-2x1.png", "/etc/hostname", "//host/a.png", "file:///a.png",
        "https://example.com/a.png", "a%5cb.png", "a.png%00", "red-blue-2x1.png%0a", "red-blue-2x1%20spaced.png", "red-blue-2x1.png?x#y", "document.svg",
        "empty.bin", "not-an-image.bin", "sparse-20000x20000.png", "exif-6.png", "photo-8x8.jpg", "animated-2x2.gif", "lossless-2x2.webp", ".", "..", "#r", "")) + "<rect id='r' width='1' height='1'/>"))
    png = base64.b64encode(open(os.path.join(ROOT, "tests", "data", "images", "red-blue-2x1.png"), "rb").read()).decode()
    uri = "data:image/png;base64," + png
    c["images-sizes"] = seed('<svg %s>%s</svg>' % (ns, "".join('<image %s href="%s"/>' % (a, uri) for a in (
        'width="1e308" height="1e308"', 'width="1e-300" height="1e-300"', 'width="auto" height="auto"', 'width="1e308"', 'height="1e-300"', 'x="1e308" y="-1e308" width="4"',
        'width="0" height="4"', 'width="-1" height="4"', 'width="50%" height="50%"', 'transform="scale(1e30)" width="4"', 'transform="scale(0)" width="4"',
        'preserveAspectRatio="xMaxYMax slice" width="4" height="1e-30"', 'preserveAspectRatio="none" width="1e30" height="4"', 'overflow="visible" preserveAspectRatio="xMinYMin slice" width="9" height="1"',
        'opacity="0.5" image-rendering="optimizeSpeed" width="4"', 'visibility="hidden" width="4"', 'display="none" width="4"'))))
    c["images-filter"] = seed('<svg %s><defs><filter id="f"><feImage x="1e308" width="1e308" href="%s"/></filter><filter id="g" primitiveUnits="objectBoundingBox"><feImage x="-1e30" y="0.5" width="1e-30" height="2" preserveAspectRatio="xMaxYMid slice" href="%s"/></filter>'
                              '<filter id="h"><feImage href="#r"/></filter><filter id="i"><feImage/><feImage href="" result="x"/><feOffset in="x" dx="1"/></filter></defs><rect id="r" width="4" height="4" filter="url(#f)"/>'
                              '<rect width="4" height="4" filter="url(#g)"/><rect width="4" height="4" filter="url(#h)"/><rect width="4" height="4" filter="url(#i)" transform="rotate(30)"/></svg>' % (ns, uri, uri))
    c["image-nested-in-picture"] = seed('<svg %s><defs><pattern id="p" width="4" height="4" patternUnits="userSpaceOnUse"><image width="4" height="4" href="%s"/></pattern><mask id="m"><image width="8" height="8" href="%s"/></mask>'
                                        '<marker id="k" markerWidth="4" markerHeight="4"><image width="4" height="4" href="%s"/></marker></defs><rect width="9" height="9" fill="url(#p)" mask="url(#m)"/>'
                                        '<path d="M2 2L9 9" stroke="black" marker-end="url(#k)"/><use href="#i"/><image id="i" width="4" height="4" clip-path="circle(40%%)" href="%s"/></svg>' % (ns, uri, uri, uri, uri))
    layers = ("mask: linear-gradient(30deg, black 10%, transparent 60%) 0 0 / 7px 5px round, radial-gradient(circle 4px at 20% 30%, red, rgba(0,0,0,.5) 80%) space subtract, "
              "repeating-linear-gradient(to top right, black 0 3px, white 3px 6px) intersect, url(#m), none, url(a.png) 10% 90% / contain no-repeat exclude, conic-gradient(black, white)")
    c["mask-layers"] = seed('<svg %s width="40" height="30"><mask id="m"><rect width="9" height="9" fill="white"/></mask><rect width="40" height="30" stroke="black" stroke-width="3" style="%s"/></svg>' % (ns, layers))
    c["mask-tiles"] = seed('<svg %s width="400" height="300"><rect width="400" height="300" style="mask: linear-gradient(black, white) 0 0 / 1px 1px repeat"/></svg>' % ns)
    c["text-wrap"] = seed('<svg %s width="200" height="100" font-family="sans-serif" font-size="20"><style>text { inline-size: 90px }</style><text y="20" style="white-space: pre-line; overflow-wrap: break-word">AA BB CC\nDD EEEEEEEEEE</text></svg>' % ns)
    c["text-flow"] = seed('<svg %s width="200" height="100" font-family="sans-serif" font-size="12"><defs><circle id="c" cx="50" cy="50" r="45"/><rect id="s" x="40" width="20" height="100"/></defs><text style="shape-inside: url(#c); shape-subtract: url(#s); shape-padding: 3px; shape-margin: 2px">A B C D E F G H I J K L M N O P Q R S T U V W X Y Z</text></svg>' % ns)
    c["text-flow-basic"] = seed('<svg %s width="200" height="100" font-family="sans-serif" font-size="12"><text style="shape-inside: polygon(0 0, 100px 0, 50px 90px); writing-mode: vertical-rl">AAA BBB CCC DDD EEE FFF</text></svg>' % ns)
    # The spacing properties of CJK text (design H30g), in the four ways the text is laid out: a line that is not wrapped, wrapped, justified and vertical, with the
    # keywords of each position, the size, replace, the shorthand and the one value that is refused (U+4EBA is the test font's ideograph).
    c["text-spacing"] = seed('<svg %s width="200" height="100" font-family="sans-serif" font-size="20"><text y="20" style="text-autospace: ideograph-alpha replace; text-autospace-size: .25; text-spacing-trim: trim-end space-adjacent">&#x4EBA;A&#x4EBA; 1&#x4EBA; A</text>'
                             '<text y="50" style="text-spacing: space-first ideograph-numeric insert; text-autospace-size: 0">&#x4EBA;1&#x4EBA;A</text><text y="80" style="text-spacing: none">&#x4EBA;A</text></svg>' % ns)
    c["text-spacing-wrapped"] = seed('<svg %s width="200" height="100" font-family="sans-serif" font-size="20"><style>text { inline-size: 60px; text-align: justify; text-autospace-size: .5; text-spacing: trim-both }</style><text y="20">&#x4EBA;A&#x4EBA;1&#x4EBA;A&#x4EBA; 1&#x4EBA;A&#x4EBA;1</text></svg>' % ns)
    c["text-spacing-vertical"] = seed('<svg %s width="200" height="100" font-family="sans-serif" font-size="20"><text x="100" y="5" style="writing-mode: vertical-rl; text-spacing-trim: trim-all; text-autospace: replace">&#x4EBA; A&#x4EBA;1&#x4EBA;</text>'
                                      '<text x="50" y="5" style="text-autospace: punctuation">&#x4EBA;A</text></svg>' % ns)
    # Animation at a time (design A1 to A12): SMIL timing and values, CSS Animations, motion, the attributes of the document, discard and
    # values that never resolve, and a ring of short intervals that reaches max_animation_intervals (the fuzzer lowers its 20000).
    def at(quarters):
        return 8 | (quarters << 4)
    c["anim-smil"] = seed('<svg %s width="64" height="64"><rect width="10" height="10" fill="red"><set attributeName="fill" to="green" begin="0.2s"/>'
                          '<animate attributeName="x" values="0;10;20" keyTimes="0;0.3;1" calcMode="spline" keySplines="0 0 1 1;0.5 0 0.5 1" dur="2s" repeatCount="indefinite" additive="sum" accumulate="sum"/>'
                          '<animate attributeName="opacity" to="0.2" dur="1s" begin="a.end+0.1s" fill="freeze"/></rect>'
                          '<rect id="b" width="5" height="5"><animate id="a" attributeName="width" from="5" by="10" dur="0.5s" begin="0;a.end"/></rect></svg>' % ns, flags=at(2))
    c["anim-css"] = seed('<svg %s width="64" height="64"><style>@keyframes k{from{fill:blue;transform:translate(0px,0px)}50%%{opacity:0.3}to{fill:green;transform:rotate(30deg)}} '
                         'rect{animation:k 1s ease-in-out -0.25s 3 alternate both}circle{animation:k 2s steps(3) paused}</style><rect width="10" height="10"/><circle r="5" cx="20" cy="20"/></svg>' % ns, flags=at(4))
    c["anim-motion"] = seed('<svg %s width="64" height="64"><path id="p" d="M0 0 C10 0 20 20 30 30 A5 5 0 0 1 40 40"/><rect width="4" height="4" transform="scale(2)">'
                            '<animateMotion dur="3s" rotate="auto-reverse" keyPoints="0;0.5;1" keyTimes="0;0.2;1" calcMode="linear"><mpath href="#p"/></animateMotion>'
                            '<animateMotion values="0,0;5,5;0,10" dur="1s" additive="sum"/><animateTransform attributeName="transform" type="rotate" from="0 2 2" to="360 2 2" dur="1s" additive="sum" repeatCount="2"/></rect></svg>' % ns, flags=at(6))
    c["anim-attributes"] = seed('<svg %s width="64" height="64"><linearGradient id="g" x2="0.5"><animate attributeName="x2" to="100%%" dur="1s"/><animate attributeName="spreadMethod" values="pad;reflect;repeat" dur="1s"/>'
                                '<stop offset="0" stop-color="red"><animate attributeName="offset" from="0" to="1" dur="2s"/></stop><stop offset="1" stop-color="blue"/></linearGradient>'
                                '<filter id="f"><feGaussianBlur stdDeviation="1 2"><animate attributeName="stdDeviation" to="4 0" dur="1s"/></feGaussianBlur></filter>'
                                '<polygon points="0,0 10,0 10,10" fill="url(#g)" filter="url(#f)"><animate attributeName="points" to="0,0 20,0 20,20" dur="1s"/><set attributeName="class" to="x"/></polygon>'
                                '<path d="M0 0 L5 5 A3 3 0 0 0 9 9"><animate attributeName="d" to="M1 1 L6 6 A4 4 0 1 1 10 10" dur="1s"/></path>'
                                '<svg viewBox="0 0 5 5" width="20" height="20"><animate attributeName="viewBox" to="0 0 10 10" dur="1s"/><rect width="5" height="5"/></svg></svg>' % ns, flags=at(8))
    c["anim-discard"] = seed('<svg %s width="64" height="64"><g><rect width="10" height="10"><discard begin="0.5s"/></rect><use href="#u"><discard begin="0.2s"/></use>'
                             '<rect id="u" width="3" height="3"><animate attributeName="opacity" from="0" to="1" dur="1s" begin="indefinite;click;wallclock(2000-01-01T00:00:00Z);u.repeat(1)"/></rect>'
                             '<discard href="#nothing"/></g></svg>' % ns, flags=at(3))
    c["anim-ring"] = seed('<svg %s width="64" height="64"><rect width="10" height="10"><set id="a" attributeName="fill" to="green" dur="0.001ms" begin="0;b.end"/>'
                          '<set id="b" attributeName="fill" to="red" dur="0.001ms" begin="a.end"/></rect></svg>' % ns, flags=at(15))
    # Found by the lower fuzzer (2026-11-30): an animation of an empty points list reached memcpy with a null pointer.
    c["anim-empty-points"] = seed('<svg %s width="64" height="64"><polygon points=" "><animate attributeName="points" to="0,0 20,0 20,20" dur="1s"/></polygon></svg>' % ns,
                                  flags=at(2))
    c["not-svg"] = seed(b"this is not xml")
    c["short"] = bytes([0x0f])
    return c


def test_font(bold, variable=False, cjk=False):
    """A TrueType font of boxes, for the text tests: every character of ASCII from space to tilde maps to a glyph that is a rectangle as
    wide as the glyph's advance less 50 units each side and as high as its code point says, so a shaped line is checked by arithmetic and
    needs no real font. The bold face is wider (700 against 600 units) and says so in `OS/2`, so matching by weight has two faces to pick.
    The variable face has the capital letters only, and five axes (`wght` 100 to 900 from 400, `wdth` 50 to 200 from 100, `slnt` -90 to 90
    from 0, `ital` 0 to 1, `opsz` 6 to 72 from 72) that move the right edge of every box and its advance, by the units `moves` names at the
    end of each axis, so a location is read off a glyph's advance.
    The CJK face (`cjk`) has the characters of the content-language tests and no others, with their half-width forms, each a box of a whole em: the ideograph U+65E5, the
    ideographic full stop U+3002, the fullwidth colon U+FF1A and the corner brackets U+300C and U+300D. Which of them a text-spacing-trim
    rule treats as a closing mark or a middle dot depends on the content language, so a language is read off a glyph's position."""
    upem = 1000
    first, last = (65, 90) if variable else (32, 126)
    advance = 700 if bold else 600
    if cjk:
        first, last = 0x3002, 0xFF1A
        advance = 1000
    glyphs = [b""]  # .notdef is filled in below
    widths = [advance]

    def box(x0, y0, x1, y1):
        out = struct.pack(">hhhhh", 1, x0, y0, x1, y1) + struct.pack(">H", 3) + struct.pack(">H", 0)
        out += bytes([1, 1, 1, 1])
        points = ((x0, y0), (x1, y0), (x1, y1), (x0, y1))
        out += b"".join(struct.pack(">h", x - px) for (x, _), (px, _) in zip(points, ((0, 0),) + points))
        out += b"".join(struct.pack(">h", y - py) for (_, y), (_, py) in zip(points, ((0, 0),) + points))
        return out + (b"\0" if len(out) % 2 else b"")

    glyphs[0] = box(50, 0, advance - 50, 700)
    cjk_cps = (0x3002, 0x300C, 0x300D, 0x65E5, 0xFF1A)
    for cp in (cjk_cps if cjk else range(first, last + 1)):
        if cp == 32:
            glyphs.append(b"")
            widths.append(300)
        else:
            glyphs.append(box(50, 0, advance - 50, 400 + (cp % 8) * 50))
            widths.append(advance)
    ideograph = None
    if not variable and not cjk:
        # one ideograph (U+4EBA, of the line-break class ID), after the ASCII range, so that the breaks between letters of that class can be tested
        ideograph = len(glyphs)
        glyphs.append(box(50, 0, advance - 50, 700))
        widths.append(advance)
    glyf = b""
    loca = [0]
    for g in glyphs:
        glyf += g
        loca.append(len(glyf))
    n = len(glyphs)
    head = struct.pack(">IIIIHHQQhhhhHHhhh", 0x00010000, 0x00010000, 0, 0x5F0F3CF5, 0x000B, upem, 0, 0, 50, 0, advance, 750, 1 if bold else 0, 8, 2, 0, 0)
    hhea = struct.pack(">IhhhH" + "h" * 11 + "H", 0x00010000, 800, -200, 0, advance, 50, 50, advance, 1, 0, 0, 0, 0, 0, 0, 0, n)
    maxp = struct.pack(">IHHHHHHHHHHHHHH", 0x00010000, n, 4, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0)
    hmtx = b"".join(struct.pack(">Hh", w, 50) for w in widths)
    loca_t = b"".join(struct.pack(">H", o // 2) for o in loca)
    # cmap format 4: one segment for the ASCII range, one for the end mark.
    seg = [(first, last, (1 - first) & 0xFFFF)] + ([(0x4EBA, 0x4EBA, (ideograph - 0x4EBA) & 0xFFFF)] if ideograph else []) + [(0xFFFF, 0xFFFF, 1)]
    if cjk:
        seg = [(cp, cp, (1 + k - cp) & 0xFFFF) for k, cp in enumerate(cjk_cps)] + [(0xFFFF, 0xFFFF, 1)]
    sub = struct.pack(">HHHHHHH", 4, 16 + 8 * len(seg), 0, 2 * len(seg), 4, 1, 0)
    if cjk:
        pow2 = 1 << (len(seg).bit_length() - 1)  # the binary search fields of a format 4 subtable
        sub = struct.pack(">HHHHHHH", 4, 16 + 8 * len(seg), 0, 2 * len(seg), 2 * pow2, pow2.bit_length() - 1, 2 * len(seg) - 2 * pow2)
    sub += b"".join(struct.pack(">H", e) for _, e, _ in seg) + struct.pack(">H", 0)
    sub += b"".join(struct.pack(">H", b) for b, _, _ in seg)
    sub += b"".join(struct.pack(">H", d) for _, _, d in seg)
    sub += b"".join(struct.pack(">H", 0) for _ in seg)
    cmap = struct.pack(">HH", 0, 1) + struct.pack(">HHI", 3, 1, 12) + sub
    style = "Bold" if bold else "Regular"
    family = "Vector Test Variable" if variable else "Vector Test CJK" if cjk else "Vector Test"

    def name_rec(nid, text):
        return (3, 1, 0x409, nid, text.encode("utf-16-be"))
    recs = [name_rec(1, family), name_rec(2, style), name_rec(4, family + " " + style), name_rec(6, family.replace(" ", "") + "-" + style)]
    if variable:
        recs += [name_rec(256, "Weight"), name_rec(257, "Width"), name_rec(258, "Slant"), name_rec(259, "Italic"), name_rec(260, "Optical size")]
    strings = b""
    entries = b""
    for plat, enc, lang, nid, data in recs:
        entries += struct.pack(">HHHHHH", plat, enc, lang, nid, len(data), len(strings))
        strings += data
    name = struct.pack(">HHH", 0, len(recs), 6 + 12 * len(recs)) + entries + strings
    os2 = struct.pack(">HhHHH" + "h" * 11, 3, advance, 700 if bold else 400, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
    os2 += bytes(10) + struct.pack(">IIII", 0, 0, 0, 0) + b"VCTR" + struct.pack(">HHHhhhHHII", 0x20 if bold else 0x40, first, last, 800, -200, 0, 800, 200, 1, 0)
    os2 += struct.pack(">hhHHH", 500, 700, 0, 32, 1)
    post = struct.pack(">IIhhIIIII", 0x00030000, 0, -100, 50, 0, 0, 0, 0, 0)
    tables = {b"OS/2": os2, b"cmap": cmap, b"glyf": glyf, b"head": head, b"hhea": hhea, b"hmtx": hmtx, b"loca": loca_t, b"maxp": maxp,
              b"name": name, b"post": post}
    if variable:
        def fixed(v):
            return struct.pack(">i", int(v * 65536))
        axes = [(b"wght", 100, 400, 900, 256), (b"wdth", 50, 100, 200, 257), (b"slnt", -90, 0, 90, 258), (b"ital", 0, 0, 1, 259), (b"opsz", 6, 72, 72, 260)]
        fvar = struct.pack(">HHHHHHHH", 1, 0, 16, 2, len(axes), 20, 0, 4 + 4 * len(axes))
        for tag, lo, default, hi, name_id in axes:
            fvar += tag + fixed(lo) + fixed(default) + fixed(hi) + struct.pack(">HH", 0, name_id)
        tables[b"fvar"] = fvar
        # GSUB: under the Latin script's `TRK ` language system the feature `locl` turns `A` (glyph 1) into `B` (glyph 2), so a language is read off a glyph
        coverage = struct.pack(">HHH", 1, 1, 1)
        subst = struct.pack(">HHHH", 2, 8, 1, 2) + coverage
        lookup = struct.pack(">HHHH", 1, 0, 1, 8) + subst
        lookup_list = struct.pack(">HH", 1, 4) + lookup
        feature = struct.pack(">HHH", 0, 1, 0)
        feature_list = struct.pack(">H", 1) + b"locl" + struct.pack(">H", 8) + feature
        langsys = struct.pack(">HHHH", 0, 0xFFFF, 1, 0)
        script = struct.pack(">HH", 0, 1) + b"TRK " + struct.pack(">H", 10) + langsys
        script_list = struct.pack(">H", 1) + b"latn" + struct.pack(">H", 8) + script
        header = 10
        gsub = struct.pack(">HHHHH", 1, 0, header, header + len(script_list), header + len(script_list) + len(feature_list)) + script_list + feature_list + lookup_list
        tables[b"GSUB"] = gsub
        # gvar: each box's right edge (points 1 and 2) and its advance (the second phantom point, 5) move with each axis, by the units of
        # (axis, side of the default, units at the end of the axis); the sides are -1 (toward the minimum) and +1
        moves = [(0, 1, 200), (0, -1, -100), (1, 1, 100), (1, -1, -50), (2, -1, -400), (2, 1, 400), (3, 1, 300), (4, -1, -100)]

        def deltas(units):
            return b"\0" + bytes([0x40 | 7]) + struct.pack(">8h", 0, units, units, 0, 0, units, 0, 0) + bytes([0x80 | 7])
        varied = []
        for g in glyphs:
            if not g:
                varied.append(b"")
                continue
            heads = b""
            data = b""
            for axis, side, units in moves:
                peak = [0] * len(axes)
                peak[axis] = side * 16384
                one = deltas(units)
                heads += struct.pack(">HH", len(one), 0x8000 | 0x2000) + struct.pack(">%dh" % len(axes), *peak)
                data += one
            blob = struct.pack(">HH", len(moves), 4 + len(heads)) + heads + data
            varied.append(blob + b"\0" * (len(blob) % 2))
        offsets = [0]
        for v in varied:
            offsets.append(offsets[-1] + len(v))
        array_at = 20 + 2 * (n + 1)
        gvar = struct.pack(">HHHHIHHI", 1, 0, len(axes), 0, array_at, n, 0, array_at)
        gvar += b"".join(struct.pack(">H", o // 2) for o in offsets) + b"".join(varied)
        tables[b"gvar"] = gvar
    if cjk:
        half_widths(tables, struct.unpack(">H", head[18:20])[0])
    return sfnt(tables)


def sfnt(tables):
    """The font file of `tables`, a dictionary of tag to bytes, whose `head` has a zero for the checksum of the file."""
    head = tables[b"head"]
    tags = sorted(tables)
    offset = 12 + 16 * len(tags)
    directory = b""
    body = b""

    def checksum(data):
        data += b"\0" * (-len(data) % 4)
        return sum(struct.unpack(">%dI" % (len(data) // 4), data)) & 0xFFFFFFFF
    for tag in tags:
        data = tables[tag]
        directory += tag + struct.pack(">III", checksum(data), offset + len(body), len(data))
        body += data + b"\0" * (-len(data) % 4)
    search = 1
    log = 0
    while search * 2 <= len(tags):
        search *= 2
        log += 1
    font = struct.pack(">IHHHH", 0x00010000, len(tags), search * 16, log, len(tags) * 16 - search * 16) + directory + body
    adjust = (0xB1B0AFBA - checksum(font)) & 0xFFFFFFFF
    head_at = font.index(b"head" + struct.pack(">I", checksum(head)))
    head_offset = struct.unpack(">I", font[head_at + 8:head_at + 12])[0]
    return font[:head_offset + 8] + struct.pack(">I", adjust) + font[head_offset + 12:]


def sfnt_tables(font):
    """The tables of a font file, the checksum of the file in its `head` cleared."""
    tables = {}
    for i in range(struct.unpack(">H", font[4:6])[0]):
        tag, _, offset, length = struct.unpack(">4sIII", font[12 + 16 * i:28 + 16 * i])
        tables[tag] = font[offset:offset + length]
    tables[b"head"] = tables[b"head"][:8] + b"\0\0\0\0" + tables[b"head"][12:]
    return tables


def cmap_glyph(cmap, cp):
    """The glyph of a character of the Basic Multilingual Plane in the first format 4 subtable, 0 for none."""
    for i in range(struct.unpack(">H", cmap[2:4])[0]):
        at = struct.unpack(">I", cmap[8 + 8 * i:12 + 8 * i])[0]
        if struct.unpack(">H", cmap[at:at + 2])[0] != 4:
            continue
        n = struct.unpack(">H", cmap[at + 6:at + 8])[0] // 2

        def column(k):
            start = at + 14 + 2 * n * k + (2 if k else 0)
            return struct.unpack(">%dH" % n, cmap[start:start + 2 * n])
        ends, starts, deltas, offsets = column(0), column(1), column(2), column(3)
        for k in range(n):
            if starts[k] <= cp <= ends[k]:
                if not offsets[k]:
                    return (cp + deltas[k]) & 0xFFFF
                word = at + 16 + 6 * n + 2 * k + offsets[k] + 2 * (cp - starts[k])
                glyph = struct.unpack(">H", cmap[word:word + 2])[0]
                return (glyph + deltas[k]) & 0xFFFF if glyph else 0
        return 0
    return 0


def half_widths(tables, em, uprights=()):
    """Give a face the half-width forms of its CJK marks: a GPOS table with `halt`, for a line, and `vhal`, for a column. Each mark gives up half an em, an
    opening one the half before its ink, which moves back by as much, and any other the half after it. `uprights` has the pairs
    of a mark's glyph and the one the face draws for it in a column."""
    all_marks = list((g, em // 2 if cp == 0x300C else 0) for cp in (0x3001, 0x3002, 0x300C, 0x300D, 0xFF1A)
                     for g in [cmap_glyph(tables[b"cmap"], cp)] if g)

    def lookup(vertical):
        back_of = dict(all_marks)
        marks = sorted(all_marks + [(form, back_of[glyph]) for glyph, form in uprights if vertical])
        size = 8 + 4 * len(marks)
        sub = struct.pack(">HHHH", 2, size, 0x000A if vertical else 0x0005, len(marks))  # placement and advance along the line
        sub += b"".join(struct.pack(">hh", back if vertical else -back, -(em // 2)) for _, back in marks)
        sub += struct.pack(">HH", 1, len(marks)) + b"".join(struct.pack(">H", g) for g, _ in marks)
        return struct.pack(">HHHH", 1, 0, 1, 8) + sub
    first, second = lookup(False), lookup(True)
    lookups = struct.pack(">HHH", 2, 6, 6 + len(first)) + first + second
    features = struct.pack(">H", 2) + b"halt" + struct.pack(">H", 14) + b"vhal" + struct.pack(">H", 20)
    features += struct.pack(">HHH", 0, 1, 0) + struct.pack(">HHH", 0, 1, 1)
    scripts = struct.pack(">H", 1) + b"DFLT" + struct.pack(">H", 8) + struct.pack(">HH", 4, 0) + struct.pack(">HHHHH", 0, 0xFFFF, 2, 0, 1)
    tables[b"GPOS"] = struct.pack(">HHHHH", 1, 0, 10, 10 + len(scripts), 10 + len(scripts) + len(features)) + scripts + features + lookups


def vertical_text_half():
    """The vertical text fixture with half-width forms of its marks: what `text-spacing-trim` sets where a face has them. The fixture itself has glyphs of half
    the width under `halt` and `vhal`, substituted and not positioned, which are left out here with the rest of its GSUB table but `vert`."""
    with open(VERTICAL_TEXT, "rb") as handle:
        tables = sfnt_tables(handle.read())
    brackets = [cmap_glyph(tables[b"cmap"], cp) for cp in (0x300C, 0x300D)]
    uprights = list(zip(brackets, (0x35, 0x37)))  # as the fixture's `vert` has them
    half_widths(tables, struct.unpack(">H", tables[b"head"][18:20])[0], uprights)
    single = struct.pack(">HHHHH", 2, 10, 2, *(form for _, form in uprights)) + struct.pack(">HHHH", 1, 2, *brackets)
    lookups = struct.pack(">HH", 1, 4) + struct.pack(">HHHH", 1, 0, 1, 8) + single
    features = struct.pack(">H", 1) + b"vert" + struct.pack(">H", 8) + struct.pack(">HHH", 0, 1, 0)
    scripts = struct.pack(">H", 1) + b"DFLT" + struct.pack(">H", 8) + struct.pack(">HH", 4, 0) + struct.pack(">HHHH", 0, 0xFFFF, 1, 0)
    tables[b"GSUB"] = struct.pack(">HHHHH", 1, 0, 10, 10 + len(scripts), 10 + len(scripts) + len(features)) + scripts + features + lookups
    return sfnt(tables)


def font_fixtures():
    return {"vector-test.ttf": test_font(False), "vector-test-bold.ttf": test_font(True), "vector-test-variable.ttf": test_font(False, True)}


def lang_font_fixtures():
    return {"vector-test-cjk.ttf": test_font(False, False, True), "vertical-text-half.ttf": vertical_text_half()}


def resolver_corpus():
    """The resolver fuzzer's seeds: a byte for the limits (the low nibble the most resources minus one, the high nibble the depth minus one), a byte for
    the instances minus one, a document, a NUL, then the script of the resolver's answers: a status byte (0 and 1 OK, 2 refused, 3 not found, 4 failed, 5 a
    size over the limit, 6 a size and no bytes, 7 a status the enum lacks; bit 7 gives a media type, bits 3 and 4 choose it), a length byte and the bytes."""
    ns = 'xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"'
    c = {}

    def rec(status, body=b""):
        if isinstance(body, str):
            body = body.encode()
        return bytes([status, len(body)]) + body

    def seed(doc, records, limits=0x7f, instances=15):
        return bytes([limits, instances]) + doc.encode() + b"\0" + b"".join(records)

    main = ('<svg %s width="40" height="40"><style>@import "a.css";</style><path id="a" d="M0 0H4V4Z"/>'
            '<image width="8" height="8" href="pic.svg"/><use href="doc.svg#p" fill="green"/></svg>' % ns)
    css = rec(0, "#a{fill:green}")
    pic = rec(0x80, '<svg xmlns="http://www.w3.org/2000/svg" width="4" height="4"><path d="M0 0H4V4Z"/></svg>')
    doc = rec(0x80, '<svg xmlns="http://www.w3.org/2000/svg"><path id="p" d="M0 0H3V3Z"/></svg>')
    c["all-ok"] = seed(main, [css, pic, doc])
    for status in (2, 3, 4, 5, 6, 7):
        c["every-answer-%d" % status] = seed(main, [rec(status)] * 3)
        c["css-answer-%d" % status] = seed(main, [rec(status), pic, doc])
        c["image-answer-%d" % status] = seed(main, [css, rec(status), doc])
        c["document-answer-%d" % status] = seed(main, [css, pic, rec(status)])
    c["limits-one"] = seed(main, [css, pic, doc], limits=0x00, instances=0)
    c["limits-resources-two"] = seed(main, [css, pic, doc], limits=0x71)
    c["limits-depth-one"] = seed(main, [css, pic, doc], limits=0x0f)
    c["css-cycle"] = seed(main, [rec(0, '@import "b.css"; #a{fill:red}'), rec(0, '@import "a.css"; #a{fill:blue}'), pic, doc])
    c["css-self"] = seed(main, [rec(0, '@import "a.css";'), pic, doc])
    c["css-conditions"] = seed('<svg %s><style>@import "a.css" screen; @import "b.css" layer(x) supports(display:block);</style><path d="M0 0H4V4Z"/></svg>' % ns,
                               [css, css])
    c["css-garbage"] = seed(main, [rec(0, b"\x01\xff\xfe{{{{}}}}@import url(("), pic, doc])
    c["css-braces"] = seed(main, [rec(0, b"{" * 200), pic, doc])
    c["image-garbage"] = seed(main, [css, rec(0x88, b"\x89PNG\r\n\x1a\n" + b"\xff" * 40), doc])
    c["image-self"] = seed('<svg %s><image width="4" height="4" href="s.svg"/></svg>' % ns,
                           [rec(0x80, '<svg xmlns="http://www.w3.org/2000/svg" width="4" height="4"><image width="4" height="4" href="s.svg"/><path d="M0 0H2V2Z"/></svg>')])
    c["image-chain"] = seed('<svg %s><image width="4" height="4" href="1.svg"/></svg>' % ns,
                            [rec(0x80, '<svg xmlns="http://www.w3.org/2000/svg" width="4" height="4"><image width="4" height="4" href="2.svg"/></svg>'),
                             rec(0x80, '<svg xmlns="http://www.w3.org/2000/svg" width="4" height="4"><image width="4" height="4" href="3.svg"/></svg>'),
                             rec(0x80, '<svg xmlns="http://www.w3.org/2000/svg" width="4" height="4"><path d="M0 0H4V4Z"/></svg>')])
    c["doc-not-svg"] = seed(main, [css, pic, rec(0, "plain text, not markup")])
    c["doc-no-id"] = seed(main, [css, pic, rec(0x80, '<svg xmlns="http://www.w3.org/2000/svg"><path d="M0 0H3V3Z"/></svg>')])
    selfdoc = '<svg xmlns="http://www.w3.org/2000/svg"><g id="x"><use href="s.svg#x"/><path d="M0 0H3V3Z"/></g></svg>'
    c["doc-self"] = seed('<svg %s><use href="s.svg#x"/></svg>' % ns, [rec(0x80, selfdoc)])
    b = '<svg xmlns="http://www.w3.org/2000/svg"><g id="x"><use href="c.svg#x"/><use href="c.svg#x" x="1"/><path d="M0 0H3V3Z"/></g></svg>'
    cc = '<svg xmlns="http://www.w3.org/2000/svg"><g id="x"><use href="b.svg#x"/><use href="b.svg#x" x="1"/><path d="M0 0H3V3Z"/></g></svg>'
    c["doc-pair-cycle"] = seed('<svg %s><use href="b.svg#x"/></svg>' % ns, [rec(0x80, b), rec(0x80, cc)], limits=0xff, instances=63)
    many_c = "".join('<use href="c.svg#x" x="%d"/>' % i for i in range(5))
    many_b = "".join('<use href="b.svg#x" x="%d"/>' % i for i in range(5))
    c["doc-fanout"] = seed('<svg %s><use href="b.svg#x"/></svg>' % ns,
                           [rec(0x80, '<svg xmlns="http://www.w3.org/2000/svg"><g id="x">%s<path d="M0 0H3V3Z"/></g></svg>' % many_c),
                            rec(0x80, '<svg xmlns="http://www.w3.org/2000/svg"><g id="x">%s<path d="M0 0H3V3Z"/></g></svg>' % many_b)],
                           limits=0x3f, instances=40)
    c["doc-style-and-symbol"] = seed('<svg %s><use href="d.svg#s" width="8" height="8"/></svg>' % ns,
                                     [rec(0x80, '<svg xmlns="http://www.w3.org/2000/svg"><style>#s{fill:green}</style><symbol id="s" viewBox="0 0 4 4"><path d="M0 0H4V4Z"/></symbol></svg>')])
    c["relative-bases"] = seed('<svg %s><image width="2" height="2" href="../../x.png"/><image width="2" height="2" href="//h/y.png"/>'
                               '<image width="2" height="2" href="https://h/a/../b.png#f"/><use href="./o.svg?q=1#p"/></svg>' % ns, [rec(3)] * 4)
    c["empty-script"] = seed(main, [])
    return c


def main():
    check = "--check" in sys.argv[1:]
    fx = fixtures()
    bad = (write_all(DATA, fx, check) + write_all(CORPUS, corpus(fx), check) + write_all(CORPUS_STYLE, style_corpus(), check) +
           write_all(CORPUS_LOWER, lower_corpus(), check) + write_all(CORPUS_RESOLVER, resolver_corpus(), check) +
           write_all(FONTS, font_fixtures(), check) + write_all(LANG_FONTS, lang_font_fixtures(), check))
    if check:
        if bad:
            for b in bad:
                print("check-test-data: " + b, file=sys.stderr)
            print("check-test-data: run tools/gen-test-data.py and commit the result", file=sys.stderr)
            return 1
        print("check-test-data: %d fixtures and %d + %d + %d + %d seeds are what the generator writes"
              % (len(fx), len(corpus(fx)), len(style_corpus()), len(lower_corpus()), len(resolver_corpus())))
    return 0


if __name__ == "__main__":
    sys.exit(main())
