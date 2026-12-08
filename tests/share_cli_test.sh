#!/bin/sh
# share_cli_test.sh — lord-droid-wm launch / share / share-targets (docs/proto/android-share-dnd.md §9): arguments
# checked again (exit 2), then exactly `<prog> app <own uid> launch PKG` / `… share PKG ID` / `… share-targets MIME...`,
# its exit code passed through; and sync from Android's export (no link followed, only LordOSIconExport's format).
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
u=$(id -u)
check 0 "[app][$u][launch][org.fdroid.fdroid]" launch org.fdroid.fdroid
check 1 "" launch 'org.a.b;reboot'
check 1 "" launch ../x
check 1 "" info 'a.b c'
check 0 "[app][$u][share][org.telegram.messenger][$id]" share org.telegram.messenger $id
FAKE_RC=4; export FAKE_RC
check 4 "[app][$u][share][org.a.b][$id]" share org.a.b $id
FAKE_RC=3
check 3 "[app][$u][share-targets][image/png]" share-targets image/png
unset FAKE_RC
check 0 "[app][$u][share-targets][image/png][application/pdf][text/x-c++src]" share-targets image/png application/pdf text/x-c++src
check 2 "" share 'org.a.b;reboot' $id
check 2 "" share org.a.b ../../etc/passwd
check 2 "" share org.a.b 0123456789ABCDEF0123456789abcdef
check 2 "" share org.a.b
check 2 "" share org.a.b $id extra
check 2 "" share-targets
check 2 "" share-targets 'image/png&reboot x'
check 2 "" share-targets '*/*'
check 2 "" share-targets a/a b/b c/c d/d e/e f/f g/g h/h i/i
check 0 "[app][$u][share-targets][a/a][b/b][c/c][d/d][e/e][f/f][g/g][h/h]" share-targets a/a b/b c/c d/d e/e f/f g/g h/h

# sync from the export: <root>/<uid>/data/lordos/icons/apps.list, written into a scratch XDG_DATA_HOME
r="$t/root"; x="$t/xdg"
mkdir -p "$r/$u/data/lordos/icons" "$x/applications"
printf '# lordos-icon-export 1\nName: F-Droid\npackageName: org.fdroid.fdroid\ncategories:\n\tandroid.intent.category.LAUNCHER\nName: Settings\npackageName: com.android.settings\ncategories:\n\tandroid.intent.category.LAUNCHER\nName: Add\npackageName: com.android.privatespace\ncategories:\n\tandroid.intent.category.LAUNCHER\n' > "$r/$u/data/lordos/icons/apps.list"
printf '[Desktop Entry]\nName=Android\nExec=/usr/bin/waydroid show-full-ui\nX-LordOS-Android=main\n' > "$x/applications/lordos-android.desktop"
syncit() { LORD_DROID_EXPORT_ROOT="$r" XDG_DATA_HOME="$x" ./build/lord-droid-wm sync >/dev/null 2>&1; }
expect() { if ! eval "$1"; then echo "FAIL: $2" >&2; fails=$((fails + 1)); fi; }
syncit; expect '[ $? = 0 ]' "sync from the export"
f="$x/applications/waydroid.org.fdroid.fdroid.desktop"
expect 'grep -qx "Exec=/usr/lib/lordos/bin/lord-droid-wm launch org.fdroid.fdroid" "$f"' "Exec through lord-droid-wm"
expect '! grep -rq waydroid\ app "$x/applications"' "no waydroid command anywhere"
expect 'grep -qx "Name=Android settings" "$x/applications/waydroid.com.android.settings.desktop"' "Android settings named"
expect 'grep -qx "NoDisplay=true" "$x/applications/waydroid.com.android.privatespace.desktop"' "private space hidden"
expect '[ ! -e "$x/applications/lordos-android.desktop" ]' "the old show-full-ui entry removed"
# info: only an installed app (the entry sync wrote)
out=$(LORD_DROID_PROG="$t/prog" XDG_DATA_HOME="$x" ./build/lord-droid-wm info org.fdroid.fdroid 2>/dev/null)
expect '[ "$out" = "[app][$u][info][org.fdroid.fdroid]" ]' "info for an installed app"
XDG_DATA_HOME="$x" LORD_DROID_PROG="$t/prog" ./build/lord-droid-wm info org.not.installed >/dev/null 2>&1
expect '[ $? = 1 ]' "info refused for an app that isn't installed"
# a link anywhere on the way, or a list that isn't the exporter's: nothing read
mv "$r/$u/data/lordos" "$r/$u/data/real"; ln -s real "$r/$u/data/lordos"
syncit; expect '[ $? != 0 ]' "a linked folder is not followed"
rm "$r/$u/data/lordos"; mv "$r/$u/data/real" "$r/$u/data/lordos"
mv "$r/$u/data/lordos/icons/apps.list" "$t/apps.list"; ln -s "$t/apps.list" "$r/$u/data/lordos/icons/apps.list"
syncit; expect '[ $? != 0 ]' "a linked list is not followed"
rm "$r/$u/data/lordos/icons/apps.list"; printf 'Name: X\npackageName: org.x.y\n' > "$r/$u/data/lordos/icons/apps.list"
syncit; expect '[ $? != 0 ]' "a list without the exporter's first line is refused"
[ "$fails" = 0 ] && echo "share-cli-test: ok" || { echo "share-cli-test: $fails failure(s)" >&2; exit 1; }
