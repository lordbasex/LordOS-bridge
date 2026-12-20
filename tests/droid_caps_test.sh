#!/bin/sh
# droid_caps_test.sh — the capability words LordOS reads from lord-droid's usage text (its `lord-droid-caps:` line)
# and the usage text it read before (`[--locale <tag>]`, kept for older LordOS). Run from the repository root after
# `make`. A word is only ever added: LordOS turns a feature on when it sees its word.
set -u
out=$(./build/lord-droid 2>&1); rc=$?
pass=0 fail=0
check() { if [ "$2" = 1 ]; then pass=$((pass + 1)); else fail=$((fail + 1)); echo "FAIL: $1" >&2; fi; }
has() { printf '%s\n' "$out" | grep -q -- "$1" && echo 1 || echo 0; }
check "usage exits 2" "$([ $rc = 2 ] && echo 1 || echo 0)"
check "one caps line" "$([ "$(printf '%s\n' "$out" | grep -c '^lord-droid-caps: ')" = 1 ] && echo 1 || echo 0)"
caps=" $(printf '%s\n' "$out" | sed -n 's/^lord-droid-caps: //p') "
for w in microg microg-vending-remove locale-tz app-stop; do
    case $caps in *" $w "*) check "caps word $w" 1 ;; *) check "caps word $w" 0 ;; esac
done
check "caps words are [a-z0-9-] only" "$(printf '%s' "$caps" | grep -qv '^[ a-z0-9-]*$' && echo 0 || echo 1)"
check "usage keeps [--locale <tag>]" "$(has '\[--locale <tag>\]')"
check "usage keeps [--tz <Area/City>]" "$(has '\[--tz <Area/City>\]')"
echo "droid-caps-test: $pass checks, $fail failed"
[ "$fail" = 0 ]
