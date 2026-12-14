#!/bin/sh
# droid_app_cli_test.sh — `lord-droid app <uid> install|remove` end to end without root or Android: the test re-runs
# itself in a user + mount namespace (unshare -rm), mounts a tmpfs on /run for the state file, and bind-mounts a fake
# over /usr/bin/nsenter that answers like Android's `cmd package` (and records its argv and the state file it saw).
# Covers every exit code (0..7), the TOCTOU case (the source rewritten while pm runs), the busy=install line while a step runs and its removal after, the state file's
# mode, the per-person lock, and SIGTERM stopping the whole step. Run from the repository root after `make`.
set -u
if [ "${DROID_APP_IN_NS:-}" != 1 ]; then
    if ! unshare -rm true 2>/dev/null; then echo "droid-app-cli-test: skipped: needs unshare -rm (user namespaces)"; exit 0; fi
    me=$(id -u)
    if [ "$me" -lt 1000 ] || [ "$me" -gt 2023 ]; then echo "droid-app-cli-test: skipped: needs a uid in 1000..2023"; exit 0; fi
    DROID_APP_IN_NS=1 DROID_APP_UID=$me exec unshare -rm sh "$0" "$@"
fi
U=$DROID_APP_UID
LD=$(pwd)/build/lord-droid
W=$(mktemp -d)
pass=0 fail=0
ok() { pass=$((pass + 1)); }
bad() { fail=$((fail + 1)); echo "FAIL: $1" >&2; }
check() { if [ "$2" = "$3" ]; then ok; else bad "$1 (got '$2', want '$3')"; fi; }

mount -t tmpfs tmpfs /run || { echo "droid-app-cli-test: skipped: can't mount a tmpfs on /run"; exit 0; }
R=/run/lordos-android/$U
mkdir -p "$R"
cat > "$W/nsenter" <<'EOF'
#!/bin/sh
# the fake: nsenter -t <pid> -a /system/bin/cmd package <verb...>
printf '%s\n' "$@" > "$FAKE/argv.$(date +%s%N)"
# app stop: exactly nsenter -t <pid> -a /system/bin/am force-stop --user 0 <package>
if [ "$4" = /system/bin/am ]; then
    [ "$#" = 8 ] && [ "$1" = -t ] && [ "$3" = -a ] && [ "$5 $6 $7" = "force-stop --user 0" ] || { echo "bad am argv" >&2; exit 97; }
    echo "$8" > "$FAKE/stopped"; exit 0
fi
[ "$1" = -t ] && [ "$3" = -a ] && [ "$4" = /system/bin/cmd ] && [ "$5" = package ] || { echo "bad argv" >&2; exit 99; }
shift 5
cp "/run/lordos-android/$FAKE_UID/state" "$FAKE/state-during" 2>/dev/null
case "$1 $2" in
"install -S")
    if [ -n "${FAKE_SLOWREAD:-}" ]; then touch "$FAKE/reading"; i=0; while [ ! -e "$FAKE/go" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
        cat > "$FAKE/got.apk"; sha256sum < "$FAKE/got.apk" > "$FAKE/got.sha"; n=$(wc -c < "$FAKE/got.apk" | tr -d ' ')
    else n=$(wc -c | tr -d ' '); fi
    [ "$n" = "$3" ] || { echo "Failure [INSTALL_FAILED_INVALID_APK: stdin $n bytes]"; exit 1; }
    [ "$4 $5" = "-i org.lordos.store" ] || { echo "Error: no installer"; exit 1; }
    case $FAKE_MODE in
    ok) echo "$FAKE_VC" > "$FAKE/installed"; echo Success ;;
    wrongvc) echo 1 > "$FAKE/installed"; echo Success ;;
    fail) echo "Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE: signatures do not match]"; exit 1 ;;
    slow) sleep 30 & echo $! > "$FAKE/child"; wait ;;
    esac ;;
"list packages")
    case $3 in
    --show-versioncode) [ -f "$FAKE/installed" ] && echo "package:$4 versionCode:$(cat "$FAKE/installed")"
                        echo "package:$4.other versionCode:999" ;;
    -s) [ "$FAKE_MODE" = system ] && echo "package:$4"; [ "$FAKE_MODE" = sysbroken ] && { echo "Error: boom"; exit 1; } ;;
    *) [ -f "$FAKE/installed" ] && echo "package:$3"; echo "package:$3x" ;;
    esac ;;
"uninstall "*)
    case $FAKE_MODE in
    ok) rm -f "$FAKE/installed"; echo Success ;;
    stuck) echo Success ;;
    refuse) echo "Failure [DELETE_FAILED_INTERNAL_ERROR]"; exit 1 ;;
    esac ;;
*) echo "unexpected: $*" >&2; exit 98 ;;
esac
exit 0
EOF
chmod 755 "$W/nsenter"
mount --bind "$W/nsenter" /usr/bin/nsenter || { echo "droid-app-cli-test: skipped: can't bind over /usr/bin/nsenter"; exit 0; }
export FAKE="$W" FAKE_UID="$U" FAKE_VC=7 FAKE_MODE=ok FAKE_SLOWREAD=
sleep 300 & ALIVE=$!
CG=/sys/fs/cgroup$(sed -n 's/^0:://p' "/proc/$ALIVE/cgroup")   # as container.c writes it: the filesystem path
state() { printf 'pid=%s\nstarted=1.000\nlauncher_s=%s\ncgroup=%s/android\nrender=\nshared=on\n' "$ALIVE" "$1" "${2:-$CG}" > "$R/state"; chmod 640 "$R/state"; }
head -c 5000 /dev/urandom > "$W/a.apk"
SHA=$(sha256sum "$W/a.apk" | cut -c1-64)
# install with a.apk's own SHA-256 as the 5th argument (the cases that test a 5th argument use inst5)
inst() { "$LD" app "$U" install "$@" "$SHA" < "$W/a.apk" 2>"$W/err"; echo $?; }
inst5() { "$LD" app "$U" install "$@" < "$W/a.apk" 2>"$W/err"; echo $?; }
rem() { "$LD" app "$U" remove "$@" 2>"$W/err"; echo $?; }
clean() { rm -f "$W"/argv.* "$W/state-during" "$W/installed" "$W/reading" "$W/go" "$W/got.apk" "$W/got.sha"; }

# arguments (2) come first, then Android running (5), then the lock (6)
check "bad package" "$(inst hello 7 5000)" 2
check "package with a shell character" "$(inst 'org.a;b' 7 5000)" 2
check "versionCode 0" "$(inst org.a.b 0 5000)" 2
check "versionCode past 2^63-1" "$(inst org.a.b 9223372036854775808 5000)" 2
check "size past 2 GiB" "$(inst org.a.b 7 2147483649)" 2
check "size not stdin's" "$(inst org.a.b 7 4999)" 2
check "stdin a pipe" "$(cat "$W/a.apk" | "$LD" app "$U" install org.a.b 7 5000 "$SHA" 2>/dev/null; echo $?)" 2
check "extra argument" "$(inst org.a.b 7 5000 x)" 2
check "no sha256" "$(inst5 org.a.b 7 5000)" 2
check "sha256 in uppercase" "$(inst5 org.a.b 7 5000 "$(echo "$SHA" | tr a-f A-F)")" 2
check "not running (no state)" "$(inst org.a.b 7 5000)" 5
state -1.00
check "not running (launcher not up)" "$(inst org.a.b 7 5000)" 5
check "remove an image app" "$(rem com.android.settings)" 3
check "remove org.lordos.*" "$(rem org.lordos.home)" 3
state 12.50 /sys/fs/cgroup/system.slice/lordos-android-9999.service
check "a pid outside Android's unit isn't entered" "$(inst org.a.b 7 5000)" 5
state 12.50

clean; FAKE_MODE=ok
check "install" "$(inst org.a.b 7 5000)" 0
check "busy=install while pm runs" "$(grep -c '^busy=install$' "$W/state-during")" 1
check "busy cleared after" "$(grep -c '^busy=' "$R/state")" 0
check "the other state lines kept" "$(grep -c '^shared=on$' "$R/state")" 1
check "state mode kept" "$(stat -c %a "$R/state")" 640
check "no busy marker left" "$(ls "$R/busy" 2>/dev/null | wc -l)" 0
check "install argv" "$(cat "$(ls "$W"/argv.* | head -1)" | tr '\n' ' ')" "-t $ALIVE -a /system/bin/cmd package install -S 5000 -i org.lordos.store "
check "versionCode 2^32+5 accepted as an argument" "$(FAKE_VC=4294967301 inst org.a.b 4294967301 5000)" 0

clean; FAKE_MODE=ok
check "another file's sha256" "$(inst5 org.a.b 7 5000 "$(printf x | sha256sum | cut -c1-64)")" 7
check "nothing installed on a hash mismatch" "$(ls "$W/installed" 2>/dev/null | wc -l)" 0
check "pm never ran on a hash mismatch" "$(ls "$W"/argv.* 2>/dev/null | wc -l)" 0

# TOCTOU (2026-12-08): the source file rewritten (same size) while pm runs can't change what Android gets: pm reads
# only lord-droid's sealed copy, hashed before
clean; FAKE_MODE=ok; FAKE_SLOWREAD=1
cp "$W/a.apk" "$W/b.apk"
"$LD" app "$U" install org.a.b 7 5000 "$SHA" < "$W/b.apk" 2>"$W/err" & P=$!
i=0; while [ ! -e "$W/reading" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
head -c 5000 /dev/urandom > "$W/c.apk"; dd if="$W/c.apk" of="$W/b.apk" conv=notrunc status=none
touch "$W/go"; wait $P; rc=$?
check "install while the source is rewritten" "$rc" 0
check "pm got the checked bytes" "$(cut -c1-64 "$W/got.sha")" "$SHA"
FAKE_SLOWREAD=
clean; FAKE_MODE=fail
check "Android refuses" "$(inst org.a.b 7 5000)" 3
clean; FAKE_MODE=wrongvc
check "another versionCode listed" "$(inst org.a.b 7 5000)" 4

clean; FAKE_MODE=ok
flock "$R/app.lock" sleep 3 & HOLD=$!
sleep 0.5
check "another one running" "$(inst org.a.b 7 5000)" 6
check "busy remove" "$(rem org.a.b)" 6
wait $HOLD

# SIGTERM: the step's whole process group goes, busy is cleared, exit 1
clean; FAKE_MODE=slow
"$LD" app "$U" install org.a.b 7 5000 "$SHA" < "$W/a.apk" 2>/dev/null & P=$!
i=0; while [ ! -s "$W/child" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
kill -TERM $P; wait $P; rc=$?
check "SIGTERM once pm runs: unconfirmed (Android may still commit it)" "$rc" 4
sleep 0.2
check "the step's child killed" "$(kill -0 "$(cat "$W/child")" 2>/dev/null && echo alive || echo gone)" gone
check "busy cleared after SIGTERM" "$(grep -c '^busy=' "$R/state")" 0

# remove
clean; FAKE_MODE=ok; echo 7 > "$W/installed"
check "remove" "$(rem org.a.b)" 0
check "removed" "$(ls "$W/installed" 2>/dev/null | wc -l)" 0
check "busy=install while remove runs" "$(grep -c '^busy=install$' "$W/state-during")" 1
clean; FAKE_MODE=ok
check "remove something absent" "$(rem org.a.b)" 0
clean; FAKE_MODE=system; echo 7 > "$W/installed"
check "remove a system app" "$(rem org.a.b)" 3
check "system app still there" "$(ls "$W/installed" | wc -l)" 1
clean; FAKE_MODE=sysbroken; echo 7 > "$W/installed"
check "system list unreadable" "$(rem org.a.b)" 1
clean; FAKE_MODE=stuck; echo 7 > "$W/installed"
check "still listed after Success" "$(rem org.a.b)" 4
clean; FAKE_MODE=refuse; echo 7 > "$W/installed"
check "Android refuses the uninstall" "$(rem org.a.b)" 1
check "remove a bad package" "$(rem 'org.a b')" 2

# app stop (the control socket's `stop <package>`, run as root): grammar and ctl_stop_pkg_ok first (2), then a ready
# Android whose pid is in its unit and isn't paused (3), then the fixed am argv
stp() { rm -f "$W/stopped"; "$LD" app "$U" stop "$@" 2>"$W/err"; echo $?; }
state 12.50
check "stop" "$(stp org.a.b)" 0
check "stop's package, one argv entry" "$(cat "$W/stopped" 2>/dev/null)" org.a.b
check "stop org.lordos.*" "$(stp org.lordos.share)" 2
check "stop the framework" "$(stp android)" 2
check "stop systemui" "$(stp com.android.systemui)" 2
check "stop the launcher" "$(stp com.android.launcher3)" 2
check "stop microG" "$(stp com.google.android.gms)" 2
check "stop a package with a shell character" "$(stp 'org.a;reboot')" 2
check "stop a package with a space" "$(stp 'org.a b')" 2
check "stop ../" "$(stp ../x)" 2
check "stop with an extra argument" "$(stp org.a.b x)" 2
check "stop without a package" "$(rm -f "$W/stopped"; "$LD" app "$U" stop 2>/dev/null; echo $?)" 2
check "nothing stopped when refused" "$(ls "$W/stopped" 2>/dev/null | wc -l)" 0
state -1.00
check "stop: launcher not up" "$(stp org.a.b)" 3
state 12.50 /sys/fs/cgroup/system.slice/lordos-android-9999.service
check "stop: a pid outside Android's unit isn't entered" "$(stp org.a.b)" 3
rm -f "$R/state"
check "stop: not running" "$(stp org.a.b)" 3
check "nothing stopped when off" "$(ls "$W/stopped" 2>/dev/null | wc -l)" 0
# paused (Android's child or the whole unit frozen): refused at once, nothing asked of the frozen Android
if [ -d /sys/fs/cgroup/system.slice ] && mount -t tmpfs tmpfs /sys/fs/cgroup/system.slice 2>/dev/null; then
    UC=/sys/fs/cgroup/system.slice/lordos-android-$U.service
    mkdir -p "$UC/android"; echo 1 > "$UC/android/cgroup.freeze"; echo 0 > "$UC/cgroup.freeze"
    state 12.50
    check "stop: Android paused" "$(stp org.a.b)" 3
    echo 0 > "$UC/android/cgroup.freeze"; echo 1 > "$UC/cgroup.freeze"
    check "stop: unit frozen whole" "$(stp org.a.b)" 3
    check "nothing stopped while paused" "$(ls "$W/stopped" 2>/dev/null | wc -l)" 0
    echo 0 > "$UC/cgroup.freeze"
    check "stop once thawed" "$(stp org.a.b)" 0
    umount /sys/fs/cgroup/system.slice
else
    echo "droid-app-cli-test: stop while paused: skipped: needs a tmpfs over /sys/fs/cgroup/system.slice"
fi

kill $ALIVE 2>/dev/null
rm -rf "$W"
echo "droid-app-cli-test: $pass checks, $fail failed"
[ "$fail" = 0 ]
