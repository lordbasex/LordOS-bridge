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
# hermetic: never this machine's own Android unit (a LordOS desktop may run one); no unit by default
LORD_DROID_CGROUP="$t/nounit"; export LORD_DROID_CGROUP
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
check 7 "[app][$u][stop][org.fdroid.fdroid]" stop org.fdroid.fdroid
check 4 "" stop org.not.installed
check 2 "" stop 'org.a.b;reboot'
check 2 "" stop org.lordos.share
check 2 "" stop android
check 2 "" stop
check 2 "" stop org.fdroid.fdroid extra
out=$(LORD_DROID_CTL="$t/none.sock" ./build/lord-droid-wm launch org.fdroid.fdroid 2>/dev/null); rc=$?
[ "$rc" = 3 ] || { echo "FAIL: no socket -> rc $rc (want 3)" >&2; fails=$((fails + 1)); }

# paused (the unit's cgroup frozen): answered at once as "not running", nothing sent
mkdir -p "$t/cg"; echo 1 > "$t/cg/cgroup.freeze"
out=$(LORD_DROID_CGROUP="$t/cg" LORD_DROID_CTL="$S" ./build/lord-droid-wm launch org.fdroid.fdroid 2>/dev/null); rc=$?
[ "$rc" = 3 ] && [ -z "$out" ] || { echo "FAIL: frozen -> rc $rc '$out' (want 3)" >&2; fails=$((fails + 1)); }
echo 0 > "$t/cg/cgroup.freeze"
check 7 "[app][$u][launch][org.fdroid.fdroid]" launch org.fdroid.fdroid

# Android starting (ws237): the unit up, its launcher not yet. launch waits, then goes through once launcher_s is set;
# a paused or stopped unit still answers 3 at once, and so does one still not ready when the wait runs out.
mkdir -p "$t/unit"; echo 0 > "$t/unit/cgroup.freeze"
wl() { LORD_DROID_CGROUP="$t/unit" LORD_DROID_WAIT_S=${W:-10} LORD_DROID_CTL="$S" ./build/lord-droid-wm "$@" 2>/dev/null; }
printf 'pid=1\nstarted=1.000\nlauncher_s=-1.00\n' > "$t/run/state"
( sleep 1.5; printf 'pid=1\nstarted=1.000\nlauncher_s=23.41\n' > "$t/run/state.new"; mv "$t/run/state.new" "$t/run/state" ) & bg=$!
t0=$(date +%s.%N); out=$(wl launch org.fdroid.fdroid); rc=$?; t1=$(date +%s.%N)
wait $bg
[ "$rc" = 7 ] && [ "$out" = "[app][$u][launch][org.fdroid.fdroid]" ] || { echo "FAIL: starting -> rc $rc '$out' (want 7)" >&2; fails=$((fails + 1)); }
awk "BEGIN { exit !($t1 - $t0 >= 1.2) }" || { echo "FAIL: launch did not wait for the launcher" >&2; fails=$((fails + 1)); }
rm -f "$t/run/state"   # the unit up, no state file yet (the supervisor still setting up): waits too
( sleep 1; printf 'launcher_s=2.00\n' > "$t/run/state" ) & bg=$!
out=$(wl launch org.fdroid.fdroid); rc=$?; wait $bg
[ "$rc" = 7 ] || { echo "FAIL: no state yet -> rc $rc (want 7)" >&2; fails=$((fails + 1)); }
printf 'launcher_s=-1.00\n' > "$t/run/state"
( sleep 1; echo 1 > "$t/unit/cgroup.freeze" ) & bg=$!
t0=$(date +%s); out=$(wl launch org.fdroid.fdroid); rc=$?; t1=$(date +%s); wait $bg
[ "$rc" = 3 ] && [ -z "$out" ] && [ $((t1 - t0)) -lt 5 ] || { echo "FAIL: paused while waiting -> rc $rc '$out' (want 3 soon)" >&2; fails=$((fails + 1)); }
echo 0 > "$t/unit/cgroup.freeze"
mkdir -p "$t/unit2"; echo 0 > "$t/unit2/cgroup.freeze"
( sleep 1; rm -rf "$t/unit2" ) & bg=$!
t0=$(date +%s); out=$(LORD_DROID_CGROUP="$t/unit2" LORD_DROID_WAIT_S=10 LORD_DROID_CTL="$S" ./build/lord-droid-wm launch org.fdroid.fdroid 2>/dev/null); rc=$?; t1=$(date +%s); wait $bg
[ "$rc" = 7 ] && [ $((t1 - t0)) -lt 5 ] || { echo "FAIL: stopped while waiting -> rc $rc (want the request sent at once: 7 here)" >&2; fails=$((fails + 1)); }
t0=$(date +%s); out=$(W=1 wl launch org.fdroid.fdroid); rc=$?; t1=$(date +%s)
[ "$rc" = 3 ] && [ -z "$out" ] || { echo "FAIL: never ready -> rc $rc '$out' (want 3)" >&2; fails=$((fails + 1)); }
[ $((t1 - t0)) -lt 4 ] || { echo "FAIL: the wait was not bounded" >&2; fails=$((fails + 1)); }
echo 1 > "$t/unit/cgroup.freeze"
out=$(wl launch org.fdroid.fdroid); rc=$?
[ "$rc" = 3 ] || { echo "FAIL: paused before -> rc $rc (want 3)" >&2; fails=$((fails + 1)); }
echo 0 > "$t/unit/cgroup.freeze"
out=$(LORD_DROID_WAIT_S=1 LORD_DROID_CGROUP="$t/unit" LORD_DROID_CTL="$S" ./build/lord-droid-wm share-targets image/png 2>/dev/null); rc=$?
[ "$rc" = 7 ] || { echo "FAIL: share-targets doesn't wait -> rc $rc (want 7)" >&2; fails=$((fails + 1)); }
# the socket not there yet while the unit starts (launcher_s already set by a stale file): waits for it too
printf 'launcher_s=2.00\n' > "$t/run/state"
out=$(LORD_DROID_WAIT_S=1 LORD_DROID_CGROUP="$t/unit" LORD_DROID_CTL="$t/run/none.sock" ./build/lord-droid-wm launch org.fdroid.fdroid 2>/dev/null); rc=$?
[ "$rc" = 3 ] || { echo "FAIL: no socket while starting -> rc $rc (want 3 after the wait)" >&2; fails=$((fails + 1)); }
rm -f "$t/run/state"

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
# R-2 (2026-12-13): an entry of ours for an app no longer in the list goes at a sync even when the list is unchanged (a
# removal whose own sync never got the list); its icon too; someone else's waydroid.* entry (no X-LordOS-Android) stays
printf '[Desktop Entry]\nName=Gone\nExec=true\nX-LordOS-Android=org.example.gone\n' > "$x/applications/waydroid.org.example.gone.desktop"
printf 'png' > "$x/lordos/android/icons/org.example.gone.png"
printf '[Desktop Entry]\nName=Theirs\nExec=true\n' > "$x/applications/waydroid.org.example.theirs.desktop"
printf '[Desktop Entry]\nName=Odd\nExec=true\nX-LordOS-Android=org.example.other\n' > "$x/applications/waydroid.org.example.odd.desktop"
out=$(LORD_DROID_CTL="$S" XDG_DATA_HOME="$x" ./build/lord-droid-wm sync 2>/dev/null)
expect '[ "$out" = "unchanged, removed 1" ]' "an unchanged list still sweeps a gone app's entry ($out)"
expect '[ ! -e "$x/applications/waydroid.org.example.gone.desktop" ] && [ ! -e "$x/lordos/android/icons/org.example.gone.png" ]' "the gone app's entry and icon removed"
expect '[ -e "$x/applications/waydroid.org.example.theirs.desktop" ]' "an entry that isn't ours is left alone"
expect '[ -e "$x/applications/waydroid.org.example.odd.desktop" ]' "an entry marked for another package is left alone"
expect '[ -f "$x/lordos/android/sync.lock" ]' "syncs take the per-person lock"
expect '[ -e "$f" ] && [ -e "$x/applications/waydroid.com.android.settings.desktop" ]' "the listed apps' entries stay"
out=$(LORD_DROID_CTL="$S" XDG_DATA_HOME="$x" ./build/lord-droid-wm sync 2>/dev/null)
expect '[ "$out" = unchanged ]' "then unchanged again"
rm "$f"; printf '# lordos-icon-export 1\nName: F-Droid\npackageName: org.fdroid.fdroid\nversionCode: 2\n' > "$t/data/lordos/icons/apps.list"
syncit; expect '[ -e "$f" ] && grep -qx "X-LordOS-Android-Version=2" "$f"' "a changed list syncs again (the version reaches the entry)"
# a list that isn't the exporter's: the server refuses it, sync fails, entries stay
printf 'Name: X\npackageName: org.x.y\n' > "$t/data/lordos/icons/apps.list"
syncit; expect '[ $? != 0 ]' "a list without the exporter's first line is refused"
LORD_DROID_CTL="$t/none.sock" XDG_DATA_HOME="$x" ./build/lord-droid-wm sync >/dev/null 2>&1
expect '[ $? != 0 ] && [ -e "$f" ]' "Android not running: sync fails, entries kept"
[ "$fails" = 0 ] && echo "share-cli-test: ok" || { echo "share-cli-test: $fails failure(s)" >&2; exit 1; }
