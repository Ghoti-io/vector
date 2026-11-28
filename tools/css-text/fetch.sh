#!/bin/sh
#
# Fetch the Editors' Drafts of the CSS modules that the text of a lowering
# follows beyond SVG 2's own list (design.md, "Text: the CSS text properties"),
# and verify each by its SHA-256. They are the Bikeshed sources (Overview.bs)
# of w3c/csswg-drafts at one commit: an Editors' Draft page changes, a commit
# does not. Nothing is built from them; the tests and the design notes quote
# them, so that a reader can check a rule against the text this library cites.
#
# The sources are W3C documents under the W3C Software and Document License;
# they are fetched, never copied into this repository.
#
# Usage:  tools/css-text/fetch.sh [DIR]     (default third_party/css-text)
#
# Raising the pin is a deliberate edit of COMMIT and every hash below, in one
# commit that says what the new text changed for this library.
#
# Copyright 2026 by Corey Pennycuff

set -eu
dir=${1:-third_party/css-text}
mkdir -p "$dir"
COMMIT=0dd8e5bd9128c2779631822ed8645c07ad9b2ee4
base=https://raw.githubusercontent.com/w3c/csswg-drafts/$COMMIT

fetch() {
  module=$1
  want=$2
  out="$dir/$module.bs"
  if [ ! -f "$out" ]; then
    curl -sSfL -o "$out.part" "$base/$module/Overview.bs"
    mv "$out.part" "$out"
  fi
  got=$(sha256sum "$out" | awk '{print $1}')
  if [ "$got" != "$want" ]; then
    rm -f "$out"
    printf 'css-text: %s has SHA-256 %s, pinned %s; removed\n' "$module" "$got" "$want" >&2
    exit 1
  fi
  printf 'css-text: %s ok\n' "$module"
}

fetch css-text-4          9be828d156e80cabd0e1a8be8efee1282b531581480f6168e364c8022ab9b715
fetch css-text-decor-4    db3f0c5f70d39229833dbee04c3d09a4df422c321350a87311dbc5bdf0761a8f
fetch css-fonts-4         64995f5bcef11e05e859bba3a3888d1fb3ff17fb29d4f395d3df8758b6857893
fetch css-inline-3        d9437b0205060a109028aad685bc9b59ef8ff16d14057e4b3c0b8bc285e34128
fetch css-writing-modes-4 b7346127107657e86868e201cdbe3c476776d094ca4df87096932768efa5cd87
fetch css-ruby-1          fdafe93b5fb3758f0bbbef8eadeb6e0ce2b43b05dc733b41b81ff1bd8bf215b6
fetch css-pseudo-4        5fa772703b17ffc82bb769885288fe6431e2937cd9ac662b7e78e31c63e8fe7f
