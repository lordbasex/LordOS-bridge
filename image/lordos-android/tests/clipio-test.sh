#!/bin/sh
# clipio-test.sh — TEST — builds and runs clipio_test.cpp against the ClipboardIO.h that hardware/waydroid 0021 adds
# (taken out of the patch: the shipped code, no Lineage tree needed). Run from anywhere: sh clipio-test.sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
patch="$here/../patches/lineage-23.2/hardware/waydroid/0021-hwcomposer-clipboard-transfers-bounded-no-sigpipe.patch"
command -v c++ >/dev/null || { echo "clipio test: skipped: needs c++"; exit 0; }
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
awk '/^\+\+\+ b\/hwcomposer\/ClipboardIO.h/ { f = 1; next } f && /^diff / { f = 0 } f && /^@@/ { next } f && /^\+/ { print substr($0, 2) }' \
    "$patch" > "$d/ClipboardIO.h"
[ -s "$d/ClipboardIO.h" ] || { echo "clipio test: no ClipboardIO.h in $patch" >&2; exit 1; }
c++ -std=c++17 -Wall -Wextra -Werror -I"$d" -o "$d/clipio-test" "$here/clipio_test.cpp"
"$d/clipio-test"
