#!/bin/sh
# share_cli_test.sh — lord-droid-wm share / share-targets (docs/proto/android-share-dnd.md §9): arguments checked again
# (exit 2), then exactly `<prog> app share PKG ID` / `<prog> app share-targets MIME...`, its exit code passed through.
set -u
cd "$(dirname "$0")/.." || exit 1
t=$(mktemp -d) || exit 1
trap 'rm -rf "$t"' EXIT
cat > "$t/prog" <<'P'
#!/bin/sh
for a in "$@"; do printf '[%s]' "$a"; done
echo
exit "${FAKE_RC:-0}"
P
chmod +x "$t/prog"
fails=0
check() {   # expected-rc expected-stdout args...
    want_rc=$1 want_out=$2
    shift 2
    out=$(LORD_DROID_PROG="$t/prog" ./build/lord-droid-wm "$@" 2>/dev/null)
    rc=$?
    if [ "$rc" != "$want_rc" ] || [ "$out" != "$want_out" ]; then
        echo "FAIL: lord-droid-wm $* -> rc $rc, '$out' (want $want_rc, '$want_out')" >&2
        fails=$((fails + 1))
    fi
}
id=0123456789abcdef0123456789abcdef
check 0 "[app][share][org.telegram.messenger][$id]" share org.telegram.messenger $id
FAKE_RC=4; export FAKE_RC
check 4 "[app][share][org.a.b][$id]" share org.a.b $id
FAKE_RC=3
check 3 "[app][share-targets][image/png]" share-targets image/png
unset FAKE_RC
check 0 "[app][share-targets][image/png][application/pdf][text/x-c++src]" share-targets image/png application/pdf text/x-c++src
check 2 "" share 'org.a.b;reboot' $id
check 2 "" share org.a.b ../../etc/passwd
check 2 "" share org.a.b 0123456789ABCDEF0123456789abcdef
check 2 "" share org.a.b
check 2 "" share org.a.b $id extra
check 2 "" share-targets
check 2 "" share-targets 'image/png&reboot x'
check 2 "" share-targets '*/*'
check 2 "" share-targets a/a b/b c/c d/d e/e f/f g/g h/h i/i
check 0 "[app][share-targets][a/a][b/b][c/c][d/d][e/e][f/f][g/g][h/h]" share-targets a/a b/b c/c d/d e/e f/f g/g h/h
[ "$fails" = 0 ] && echo "share-cli-test: ok" || { echo "share-cli-test: $fails failure(s)" >&2; exit 1; }
