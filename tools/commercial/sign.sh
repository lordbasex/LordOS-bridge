#!/bin/sh
# sign.sh — signs the Store's commercial list (docs/proto/store-commercial-design.md §2) with the LordOS release key, the
# way the desktop styles catalog is signed (LordOS tools/release/sign-themes-catalog.sh): checks it first
# (build-list.py --check: kind, arch, sequence, the fetch cap, every entry's fields), then writes <list>.sig = base64 of
# the Ed25519 signature over its exact bytes and verifies it against LordOS's tools/release/lordos-release.pub.pem.
# When the LordOS tree has its own tools/release/sign-android-commercial.sh (the design's name for it), that script
# signs instead, so there is one signing path.
#
#   tools/commercial/sign.sh [list.json] [private-key.pem]
#
# Run only by the release key holder, on the maintainer's LordOS machine; the private key never leaves it and this
# repository never holds a .sig of a test key. Default list: docs/proto/commercial/commercial-x86_64.json; default key:
# ~/.config/lordos-release/release-ed25519.key.pem; the LordOS tree: $LORDOS_REPO, else ../LordOS next to this one. A
# throwaway key can be tried with its public key in CODE_PUB=<public.pem> (on a scratch copy of the list).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
list=${1:-$repo/docs/proto/commercial/commercial-x86_64.json}
key=${2:-$HOME/.config/lordos-release/release-ed25519.key.pem}
lordos=${LORDOS_REPO:-$(cd "$repo/.." && pwd)/LordOS}
pub=${CODE_PUB:-$lordos/tools/release/lordos-release.pub.pem}
[ -r "$key" ] || { echo "no private key at $key" >&2; exit 1; }
[ -r "$pub" ] || { echo "no public key at $pub (set LORDOS_REPO or CODE_PUB)" >&2; exit 1; }
command -v openssl >/dev/null || { echo "openssl is needed" >&2; exit 1; }
(cd / && python3 -I "$here/build-list.py" --check "$list")
if [ -z "${CODE_PUB:-}" ] && [ -x "$lordos/tools/release/sign-android-commercial.sh" ]; then
    exec "$lordos/tools/release/sign-android-commercial.sh" "$list" "$key"
fi
rm -f "$list.sig"
openssl pkeyutl -sign -rawin -inkey "$key" -in "$list" | base64 | tr -d '\n' > "$list.sig"
echo >> "$list.sig"
tmp=$(mktemp)
trap 'rm -f "$tmp"' EXIT
base64 -d < "$list.sig" > "$tmp" 2>/dev/null || base64 -D < "$list.sig" > "$tmp"
openssl pkeyutl -verify -pubin -inkey "$pub" -rawin -in "$list" -sigfile "$tmp" >/dev/null
seq=$(sed -n 's/^ "sequence": \([0-9]*\),$/\1/p' "$list")
echo "signed $list (sequence $seq, $(wc -c < "$list" | tr -d ' ') bytes), signature verified"
