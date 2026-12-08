#!/bin/sh
# share_cli_test.sh — lord-droid-wm as the client of the person's control socket (android/launcher/ctlproto.h; decision
# B, 2026-12-08): arguments checked first (exit 2, nothing sent), then one request to the real server (build/ctl-test
# serve, whose verbs print their argv and exit 7); its answer and exit code passed through; "not installed" exit 4;
# no socket exit 3. And sync through the socket: entries, the icons, no Waydroid command anywhere.
set -u
cd "$(dirname "$0")/.." || exit 1
t=$(mktemp -d) || exit 1
mkdir -p "$t/run" "$t/data/lordos/icons" "$t/xdg/applications"
printf '# lordos-icon-export 1\nName: F-Droid\npackageName: org.fdroid.fdroid\ncategories:\n\tandroid.intent.category.LAUNCHER\nName: Settings\npackageName: com.android.settings\ncategories:\n\tandroid.intent.category.LAUNCHER\nName: Add\npackageName: com.android.privatespace\ncategories:\n\tandroid.intent.category.LAUNCHER\n' > "$t/data/lordos/icons/apps.list"
./build/ctl-test serve "$t/run" "$t/data" &
srv=$!
trap 'kill $srv 2>/dev/null; wait $srv 2>/dev/null; rm -rf "$t"' EXIT
i=0; while [ ! -S "$t/run/ctl.sock" ] && [ $i -lt 50 ]; do i=$((i + 1)); sleep 0.1; done
S="$t/run/ctl.sock"
fails=0
u=$(id -u)
check() {   # expected-rc expected-stdout args...
    want_rc=$1 want_out=$2
    shift 2
    out=$(LORD_DROID_CTL="$S" ./build/lord-droid-wm "$@" 2>/dev/null)
    rc=$?
    if [ "$rc" != "$want_rc" ] || [ "$out" != "$want_out" ]; then
        echo "FAIL: lord-droid-wm $* -> rc $rc, '$out' (want $want_rc, '$want_out')" >&2
        fails=$((fails + 1))
    fi
}
id=0123456789abcdef0123456789abcdef
check 7 "[app][$u][launch][org.fdroid.fdroid]" launch org.fdroid.fdroid
check 7 "[app][$u][info][com.android.settings]" info com.android.settings
check 7 "[app][$u][share][org.fdroid.fdroid][$id]" share org.fdroid.fdroid $id
check 7 "[app][$u][share-targets][image/png][application/pdf][text/x-c++src]" share-targets image/png application/pdf text/x-c++src
check 7 "[app][$u][settings][locale=es-AR][tz=America/Argentina/Buenos_Aires][dark=1][accent=0a84ff]" apply-settings locale=es-AR tz=America/Argentina/Buenos_Aires dark=1 accent=0a84ff
check 7 "[app][$u][resize][org.fdroid.fdroid][800][600]" resize org.fdroid.fdroid 800 600
check 4 "" launch org.not.installed
check 4 "" share org.not.installed $id
check 2 "" launch 'org.a.b;reboot'
check 2 "" launch ../x
check 2 "" info 'a.b c'
check 2 "" share 'org.a.b;reboot' $id
check 2 "" share org.a.b ../../etc/passwd
check 2 "" share org.a.b 0123456789ABCDEF0123456789abcdef
check 2 "" share org.a.b
check 2 "" share org.a.b $id extra
check 2 "" share-targets
check 2 "" share-targets 'image/png&reboot x'
check 2 "" share-targets '*/*'
check 2 "" share-targets a/a b/b c/c d/d e/e f/f g/g h/h i/i
check 2 "" apply-settings dark=2
check 2 "" apply-settings tz=../../etc/passwd
check 2 "" apply-settings 'locale=es-AR;reboot'
check 2 "" resize org.fdroid.fdroid 10 10
out=$(LORD_DROID_CTL="$t/none.sock" ./build/lord-droid-wm launch org.fdroid.fdroid 2>/dev/null); rc=$?
[ "$rc" = 3 ] || { echo "FAIL: no socket -> rc $rc (want 3)" >&2; fails=$((fails + 1)); }

# paused (the unit's cgroup frozen): answered at once as "not running", nothing sent
mkdir -p "$t/cg"; echo 1 > "$t/cg/cgroup.freeze"
out=$(LORD_DROID_CGROUP="$t/cg" LORD_DROID_CTL="$S" ./build/lord-droid-wm launch org.fdroid.fdroid 2>/dev/null); rc=$?
[ "$rc" = 3 ] && [ -z "$out" ] || { echo "FAIL: frozen -> rc $rc '$out' (want 3)" >&2; fails=$((fails + 1)); }
echo 0 > "$t/cg/cgroup.freeze"
check 7 "[app][$u][launch][org.fdroid.fdroid]" launch org.fdroid.fdroid

# sync through the socket, into a scratch XDG_DATA_HOME
x="$t/xdg"
printf '[Desktop Entry]\nName=F-Droid\nExec=/usr/bin/waydroid app launch org.fdroid.fdroid\nX-LordOS-Android=org.fdroid.fdroid\n' > "$x/applications/waydroid.org.fdroid.fdroid.desktop"
printf '[Desktop Entry]\nName=Android\nExec=/usr/bin/waydroid show-full-ui\nX-LordOS-Android=main\n' > "$x/applications/lordos-android.desktop"
syncit() { LORD_DROID_CTL="$S" XDG_DATA_HOME="$x" ./build/lord-droid-wm sync >/dev/null 2>&1; }
expect() { if ! eval "$1"; then echo "FAIL: $2" >&2; fails=$((fails + 1)); fi; }
syncit; expect '[ $? = 0 ]' "sync through the socket"
f="$x/applications/waydroid.org.fdroid.fdroid.desktop"
expect 'grep -qx "Exec=/usr/lib/lordos/bin/lord-droid-wm launch org.fdroid.fdroid" "$f"' "an old waydroid entry rewritten, Exec through lord-droid-wm"
expect '! grep -rq waydroid\ app "$x/applications"' "no waydroid command anywhere"
expect 'grep -qx "Name=Android settings" "$x/applications/waydroid.com.android.settings.desktop"' "Android settings named"
expect 'grep -qx "NoDisplay=true" "$x/applications/waydroid.com.android.privatespace.desktop"' "private space hidden"
expect '[ ! -e "$x/applications/lordos-android.desktop" ]' "the old show-full-ui entry removed"
# the same list again: nothing asked for, nothing written (LordOS syncs every 20 s)
out=$(LORD_DROID_CTL="$S" XDG_DATA_HOME="$x" ./build/lord-droid-wm sync 2>/dev/null)
expect '[ "$out" = unchanged ]' "an unchanged list skips the sync"
rm "$f"; printf '# lordos-icon-export 1\nName: F-Droid\npackageName: org.fdroid.fdroid\nversionCode: 2\n' > "$t/data/lordos/icons/apps.list"
syncit; expect '[ -e "$f" ] && grep -qx "X-LordOS-Android-Version=2" "$f"' "a changed list syncs again (the version reaches the entry)"
# a list that isn't the exporter's: the server refuses it, sync fails, entries stay
printf 'Name: X\npackageName: org.x.y\n' > "$t/data/lordos/icons/apps.list"
syncit; expect '[ $? != 0 ]' "a list without the exporter's first line is refused"
LORD_DROID_CTL="$t/none.sock" XDG_DATA_HOME="$x" ./build/lord-droid-wm sync >/dev/null 2>&1
expect '[ $? != 0 ] && [ -e "$f" ]' "Android not running: sync fails, entries kept"
[ "$fails" = 0 ] && echo "share-cli-test: ok" || { echo "share-cli-test: $fails failure(s)" >&2; exit 1; }
