#!/bin/sh
# clean_key_test.sh — prototype/waydroid-mvp/clean-key.sh keeps only the pinned key (run from the repository root).
set -u
command -v gpg >/dev/null 2>&1 || { echo "clean-key-test: skipped: needs gpg"; exit 0; }
CK=prototype/waydroid-mvp/clean-key.sh
T=$(mktemp -d); trap 'gpgconf --homedir "$T/h" --kill all 2>/dev/null; rm -rf "$T"' EXIT
mkdir -m 700 "$T/h"
G="gpg --homedir $T/h --batch --quiet --pinentry-mode loopback --passphrase ''"
$G --quick-gen-key "Pinned Test <pinned@test.invalid>" ed25519 sign never 2>/dev/null
$G --quick-gen-key "Attacker Test <attacker@test.invalid>" ed25519 sign never 2>/dev/null
fpr() { gpg --homedir "$T/h" --with-colons --list-keys "$1" | awk -F: '$1=="fpr"{print $10; exit}'; }
P=$(fpr pinned@test.invalid); A=$(fpr attacker@test.invalid)
gpg --homedir "$T/h" --export "$P" "$A" > "$T/two.gpg"
gpg --homedir "$T/h" --export "$A" > "$T/attacker.gpg"
gpg --homedir "$T/h" --armor --export "$A" "$P" > "$T/two.asc"
n=0 f=0
expect() { n=$((n + 1)); if sh -c "$2"; then :; else f=$((f + 1)); echo "FAIL: $1"; fi; }
count() { gpg --show-keys --with-colons "$1" 2>/dev/null | grep -c '^pub'; }
expect "two-key file: only the pinned key kept" "sh $CK $T/two.gpg $T/out1.gpg $P && [ \$(gpg --show-keys --with-colons $T/out1.gpg | grep -c '^pub') = 1 ] && gpg --show-keys --with-colons $T/out1.gpg | grep -q 'fpr:::::::::$P:'"
expect "armored, attacker first: only the pinned key" "sh $CK $T/two.asc $T/out2.gpg $P && [ \$(gpg --show-keys --with-colons $T/out2.gpg | grep -c '^pub') = 1 ] && ! gpg --show-keys --with-colons $T/out2.gpg | grep -q $A"
expect "pinned key missing: refused, no output" "! sh $CK $T/attacker.gpg $T/out3.gpg $P 2>/dev/null && [ ! -e $T/out3.gpg ]"
expect "bad fingerprint refused" "! sh $CK $T/two.gpg $T/out4.gpg 'ZZ' 2>/dev/null"
expect "short fingerprint refused" "! sh $CK $T/two.gpg $T/out5.gpg ${P#????} 2>/dev/null"
echo "clean-key-test: $n checks, $f failed"
[ $f -eq 0 ]
