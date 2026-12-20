#!/bin/sh
# clipnotify-test.sh — TEST — builds and runs clipnotify_test.cpp against the ClipboardNotify.h that lineage-24.0
# hardware/waydroid 0030 adds (taken out of the patch: the shipped code, no Lineage tree needed). Run from anywhere.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
patch="$here/../patches/lineage-24.0/hardware/waydroid/0030-hwcomposer-host-selection-pushed-to-clipboardservice-before-next-key.patch"
command -v c++ >/dev/null || { echo "clipnotify test: skipped: needs c++"; exit 0; }
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
awk '/^\+\+\+ b\/hwcomposer\/ClipboardNotify.h/ { f = 1; next } f && /^diff / { f = 0 } f && /^@@/ { next } f && /^\+/ { print substr($0, 2) }' \
    "$patch" > "$d/ClipboardNotify.h"
[ -s "$d/ClipboardNotify.h" ] || { echo "clipnotify test: no ClipboardNotify.h in $patch" >&2; exit 1; }
c++ -std=c++17 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -I"$d" -o "$d/clipnotify-test" "$here/clipnotify_test.cpp"
"$d/clipnotify-test"
