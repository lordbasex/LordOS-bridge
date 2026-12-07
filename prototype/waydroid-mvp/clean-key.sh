#!/bin/sh
# clean-key.sh IN OUT FPR — write to OUT only the OpenPGP key with primary fingerprint FPR taken from the keyring IN
# (binary or armored). Fails unless OUT ends up with exactly one primary key, and it is FPR. Used before a downloaded
# key file becomes an apt `signed-by` keyring: apt trusts every key in that file, so extra keys must never get in.
set -eu
[ $# -eq 3 ] || { echo "usage: clean-key.sh IN OUT FPR" >&2; exit 2; }
IN=$1 OUT=$2 FPR=$(printf '%s' "$3" | tr 'a-f' 'A-F')
case $FPR in *[!0-9A-F]*|"") echo "clean-key: bad fingerprint" >&2; exit 2;; esac
[ ${#FPR} -eq 40 ] || { echo "clean-key: fingerprint must be 40 hex digits" >&2; exit 2; }
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
chmod 700 "$T"
g() { gpg --homedir "$T" --no-default-keyring --keyring "$T/kr.gpg" --batch --quiet "$@"; }
g --import "$IN" 2>/dev/null || true
g --export "$FPR" > "$T/out.gpg"
[ -s "$T/out.gpg" ] || { echo "clean-key: $FPR not found in $IN" >&2; exit 1; }
prims=$(gpg --show-keys --with-colons "$T/out.gpg" 2>/dev/null | awk -F: '$1=="pub"{p=1;next} p&&$1=="fpr"{print $10;p=0}')
[ "$prims" = "$FPR" ] || { echo "clean-key: exported keyring is not exactly $FPR" >&2; exit 1; }
cp "$T/out.gpg" "$OUT"
