#!/bin/sh
# boot-check.sh: boot a TEST lordos-android image under lord-droid on the shared test VM and check it.
# Run as root (sudo) from the directory holding lordos-android-TEST-{system,vendor}.img, inside
# `flock /tmp/lbr-droid.lock` (build-host.sh test-boot does both). Never on a person's computer.
#
#   boot-check.sh <uid> [--keep] [--warm]
#     --warm  keep the previous test /data (second boot timing); default is a first boot on an empty /data
#     --keep  leave our image running afterwards (default: put Waydroid's images and /data back as they were)
#     --multiwin  start with --multiwin (each Android app is its own LordOS window, as the product runs)
#     --route-fixup  start without --native-route (the supervisor adds its route), to tell a routing failure
#             apart from the rest of the checks
#     --microg  start with --microg (the person's microG choice on: ro.lordos.microg=1; docs/proto/microg-eval.md)
#     --microg-push  with --microg: turn microG's check-in and push on (its own settings provider, as its Self-Check would)
#             and look for its Google check-in and the push connection to mtalk.google.com (no FCM sender here: delivery
#             of one message is not tested)
#     --microg-check yes|no  the M1 checks (microg_check below): ro.lordos.microg as started, that no app can set it,
#             and, with microG's APKs and sigprobe.dex next to the images, whether PackageManager reports microG's
#             two packages with Google's certificate (yes: spoofing expected; no: refused) and never GsfProxy
#
# The VM is shared: Waydroid's images and the person's Android /data are moved aside and restored on exit,
# whatever happens, and a line goes to ~/COORD-droid.txt of the VM's person. It refuses to run while
# ~/COORD-droid-busy exists (another agent's run).
set -eu
U=${1:?usage: boot-check.sh <uid> [--keep] [--warm]}; shift
KEEP=0 WARM=0 EARLY=0 NATIVE=--native-route MW= MICROG= MGCHECK= MGPUSH= LOCALE=
while [ $# -gt 0 ]; do
    case $1 in
        --keep) KEEP=1 ;; --warm) WARM=1 ;; --route-fixup) NATIVE= ;; --multiwin) MW=--multiwin ;; --microg) MICROG=--microg ;;
        --microg-push) MGPUSH=1 ;;
        --locale) shift; case ${1:-} in [a-z][a-z]-[A-Z][A-Z]|[a-z][a-z]) LOCALE=$1 ;; *) echo "--locale <ll[-CC]>" >&2; exit 2 ;; esac ;;   # lord-droid start --locale; checks system_locales
        --early) EARLY=1 ;;   # open DocumentsUI from the moment SystemUI runs (retried each second until it opens), before boot_completed (a session opening apps at once)
        --microg-check) shift; case ${1:-} in yes|no) MGCHECK=$1 ;; *) echo "--microg-check yes|no" >&2; exit 2 ;; esac ;;
        *) echo "unknown $1" >&2; exit 2 ;;
    esac
    shift
done
HERE=$(pwd)
LD=${LORD_DROID:-/usr/local/sbin/lord-droid-image}     # lord-droid built from the image branch (--native-route)
A=/var/lib/lordos/android
IMG=$A/images SAVE=$A/images.waydroid-saved
D=$A/$U
HOMEDIR=$(getent passwd "$U" | cut -d: -f6)
COORD=$HOMEDIR/COORD-droid.txt
PERSON=$(getent passwd "$U" | cut -d: -f1)
# Everything in $HERE and $HOMEDIR belongs to the person: root only reads and writes there as that person
# (runuser), so a symlink planted there cannot make root read or write another file. Results are written to a
# root-owned temporary directory and handed over at the end the same way.
as_person() { runuser -u "$PERSON" -- "$@"; }
STAMP=$(date +%Y%m%d-%H%M%S)
T0=$(date +%s.%N)   # set again just before Android starts
RES=$(mktemp -d /var/tmp/lordos-image-test.XXXXXX)
# Android's own screenshot of its display (screencap inside the container), into the results
# (screencap waits for SurfaceFlinger, which may not be up yet during boot: bounded by a timeout)
shot() { timeout -k 5 20 "$LD" shell "$U" 'screencap -p' > "$RES/$1.png" 2>/dev/null && [ -s "$RES/$1.png" ] && log "screenshot $1.png" || rm -f "$RES/$1.png"; }
log() { echo "$(date '+%F %T') $*" | tee -a "$RES/summary.txt"; }
# The LordOS session's own screenshot (what the person sees: Android apps as LordOS windows), over the headless
# session's remote.sock with the root-owned copy of LordOS's e2e ui.py that build-host.sh test-boot installs
UI=/usr/local/lib/lordos-android-test/lordos-ui.py LSOCK=/run/user/$U/lordos/remote.sock
lshot() { [ -f "$UI" ] && [ -S "$LSOCK" ] && timeout -k 5 30 python3 -I "$UI" "$LSOCK" wait:2 "grab:$RES/lordos-$1.png" >/dev/null 2>&1 \
          && log "LordOS screenshot lordos-$1.png" || true; }
coord() { echo "$(date) image-build: $*" | as_person sh -c 'cat >> "$1"' _ "$COORD"; }
sh_() { "$LD" shell "$U" "$@" 2>/dev/null; }
# A marker in Android's log, and the log since the last one with that name (case-local log, whatever the clocks say)
mark() { sh_ log -t LordOSCheck "mark $1" > /dev/null 2>&1 || true; }
since() { sh_ logcat -d | awk -v m="LordOSCheck: mark $1" 'index($0, m) { n = NR; delete L } { L[NR] = $0 } END { for (i = n; i <= NR; i++) if (i in L) print L[i] }'; }
[ ! -e "$HOMEDIR/COORD-droid-busy" ] || { echo "another agent holds $HOMEDIR/COORD-droid-busy; not touching Android" >&2; exit 3; }
[ -x "$LD" ] || { echo "$LD missing (build-host.sh test-boot installs it)" >&2; exit 2; }

# What was running is restarted the same way afterwards: the unit's own binary (another agent may run its own
# lord-droid build) and flags, from the transient unit's ExecStart ("<lord-droid> run [flags] <uid>").
WAS_RUNNING=0 PREV_BIN= PREV_FLAGS=
if systemctl is-active -q "lordos-android-$U.service"; then
    WAS_RUNNING=1
    set -- $(systemctl show -p ExecStart --value "lordos-android-$U.service" | sed -n 's/.*argv\[\]=\([^;]*\) ;.*/\1/p')
    case ${1:-} in /usr/local/sbin/lord-droid*) PREV_BIN=$1 ;; esac
    if [ -n "$PREV_BIN" ] && [ "${2:-}" = run ]; then shift 2; while [ $# -gt 1 ]; do PREV_FLAGS="$PREV_FLAGS $1"; shift; done
    else PREV_BIN=lord-droid PREV_FLAGS=" --multiwin"; fi
fi
# Android's own mounts under /data (e.g. /data/data on /data/user/0) can propagate back to the host's mount
# namespace (lord-droid issue, reported); they make the test /data impossible to remove. Lazily unmount what is
# left under a TEST data directory, deepest first, and only there (never under Waydroid's saved /data).
unleak() {
    findmnt -rn -o TARGET | awk -v p="$1/" 'index($0, p) == 1' | sort -r | while read -r t; do
        umount -l "$t" && log "unmounted a leaked mount: $t"
    done
}
rm_test_data() {
    local d
    for d in "$@"; do
        [ -e "$d" ] || continue
        unleak "$d"
        rm -rf "$d" || { log "FAIL: cannot remove $d"; return 1; }
    done
}

restore() {
    [ $KEEP -eq 1 ] && { log "left our TEST image running (--keep)"; coord "left the lordos-android TEST image running (--keep); restore: rerun boot-check.sh without --keep"; return; }
    "$LD" stop "$U" >/dev/null 2>&1 || true
    if [ -f "$SAVE/system.img" ]; then
        mv -f "$SAVE/system.img" "$SAVE/vendor.img" "$IMG/" && rmdir "$SAVE"
    fi
    if [ -d "$D/data.waydroid-saved" ]; then
        rm_test_data "$D/data.lordos-image-test"
        if [ -d "$D/data" ]; then unleak "$D/data"; mv -T "$D/data" "$D/data.lordos-image-test" || rm_test_data "$D/data"; fi
        mv -T "$D/data.waydroid-saved" "$D/data"
    fi
    if [ $WAS_RUNNING -eq 1 ]; then "$PREV_BIN" start $PREV_FLAGS "$U" >/dev/null 2>&1 || true; fi
    log "restored Waydroid's images and /data$( [ $WAS_RUNNING -eq 1 ] && echo "; Android restarted: $PREV_BIN start$PREV_FLAGS $U")"
    coord "done: Waydroid images + /data restored$( [ $WAS_RUNNING -eq 1 ] && echo ", Android restarted as before: $PREV_BIN start$PREV_FLAGS $U")"
}

modprobe binder_linux devices=binder,hwbinder,vndbinder
for m in ip6_tables ip6table_filter ip6table_mangle ip6table_raw dummy; do modprobe $m; done
coord "stopping Android to boot the lordos-android TEST image (Waydroid images + /data moved aside, restored after)"
"$LD" stop "$U" >/dev/null 2>&1 || true
sleep 2
# On every exit: Waydroid's images and /data back first, then the results go to the person.
# Everything that tells why something died, every run, so one round shows every blocker at once: the full
# logcat (all buffers), the container's kernel log, tombstones and ANR traces from the TEST /data, and
# blockers.txt, a count of what crashed or exited and why.
collect_diag() {
    local t
    # this boot only (the unit's journal also holds earlier runs)
    journalctl -q -u "lordos-android-$U.service" --since "@${T0%.*}" -o short-monotonic > "$RES/lord-droid.log" 2>&1 \
        || "$LD" logs "$U" > "$RES/lord-droid.log" 2>&1 || true
    if live_logcat > "$RES/logcat-final.txt" 2>/dev/null && [ -s "$RES/logcat-final.txt" ]; then
        mv -f "$RES/logcat-final.txt" "$RES/logcat.txt"
    else rm -f "$RES/logcat-final.txt"; fi
    dmesg -T 2>/dev/null | tail -n 3000 > "$RES/dmesg.txt" || true
    for t in tombstones anr; do
        [ -d "$D/data/$t" ] || continue
        mkdir -p "$RES/$t"
        find "$D/data/$t" -maxdepth 1 -type f -size -8M -newermt "@${T0%.*}" -exec cp {} "$RES/$t/" \; 2>/dev/null || true
    done
    {
        L=$RES/logcat.txt; [ -s "$L" ] || L=$RES/logcat-live.txt
        echo "# crashes (native tombstones, by executable)"
        grep -h 'F DEBUG   : Cmdline:' "$L" 2>/dev/null | sed 's/.*Cmdline: //' | sort | uniq -c | sort -rn
        echo "# abort messages"
        grep -h 'F DEBUG   : Abort message:' "$L" 2>/dev/null | sed 's/.*Abort message: //' | sort | uniq -c | sort -rn | head -20
        echo "# Java crashes (FATAL EXCEPTION, by process)"
        grep -h -A2 'FATAL EXCEPTION' "$L" 2>/dev/null | grep -o 'Process: [^,]*' | sort | uniq -c | sort -rn
        grep -h -A3 'FATAL EXCEPTION' "$L" 2>/dev/null | grep -E 'Exception|Error' | grep -v 'FATAL EXCEPTION' | sed 's/^.*: //' | sort | uniq -c | sort -rn | head -10
        echo "# init: services that exited with an error or a signal"
        sed 's/^.*\[android\] //' "$RES/lord-droid.log" | grep -oE "Service '[^']+' \(pid [0-9]+\) (exited with status [1-9][0-9]*|killed by signal [0-9]+)" \
            | sed -E 's/ \(pid [0-9]+\)//' | sort | uniq -c | sort -rn | head -30
        echo "# init: reboots, critical processes, fatal attributes"
        grep -hoE "(Reboot start, reason: [^,]*|critical process '[^']+'[^\r]*|cannot set attribute for [^:]+|InitFatalReboot)" "$RES/lord-droid.log" | sort | uniq -c
        echo "# SELinux denials"
        grep -hc 'avc:  denied' "$L" "$RES/dmesg.txt" 2>/dev/null
        echo "# ANRs"
        grep -h 'ANR in ' "$L" 2>/dev/null | sed 's/.*ANR in //' | sort | uniq -c
        echo "# watch list (look ahead)"
        for w in netd vold keystore2 surfaceflinger gralloc allocator composer system_server zygote bpf apexd binder; do
            printf '%s: %s error lines\n' "$w" "$(grep -ciE "($w).*(error|fail|fatal|abort)|(error|fail|fatal|abort).*($w)" "$L" 2>/dev/null)"
        done
    } > "$RES/blockers.txt" 2>&1
}

finish() {
    set +e
    collect_diag
    # the probes leave the test /data with the run: kept (--keep, or the /data a --warm run reuses) they showed in
    # LordOS's launcher, and LordOS can't remove them (org.lordos.* is refused as part of the system image)
    for p in crashprobe mediaprobe shareprobe windowprobe; do timeout -k 2 10 "$LD" shell "$U" pm uninstall org.lordos.test.$p > /dev/null 2>&1; done
    restore
    rm -f "$RES/F-Droid.apk"
    echo "results in $HERE/results-$STAMP" | tee -a "$RES/summary.txt"
    tar -C "$RES" -cf - . | as_person sh -c 'mkdir -p "$1" && tar -C "$1" -xf -' _ "$HERE/results-$STAMP"
    rm -rf "$RES"
}
trap finish EXIT
trap 'exit 1' INT TERM
if [ ! -f "$SAVE/system.img" ]; then
    mkdir -p "$SAVE" && mv "$IMG/system.img" "$IMG/vendor.img" "$SAVE/"
fi
for f in system vendor; do
    as_person cat "$HERE/lordos-android-TEST-$f.img" > "$IMG/$f.img.new"
    chmod 0644 "$IMG/$f.img.new" && mv -f "$IMG/$f.img.new" "$IMG/$f.img"
done
if [ -d "$D/data" ] && [ ! -d "$D/data.waydroid-saved" ]; then mv -T "$D/data" "$D/data.waydroid-saved"; fi
if [ $WARM -eq 1 ] && [ -d "$D/data.lordos-image-test" ]; then unleak "$D/data.lordos-image-test"; mv -T "$D/data.lordos-image-test" "$D/data"; else rm_test_data "$D/data.lordos-image-test" "$D/data" || exit 1; fi
log "images: $(sha256sum "$IMG/system.img" | cut -c1-16) system, $(sha256sum "$IMG/vendor.img" | cut -c1-16) vendor; $( [ $WARM -eq 1 ] && echo warm || echo first) boot"

# logcat from inside logd's own namespaces. Until apexd's second stage, Android 16 init's mount namespace has an
# empty /apex (apexd-bootstrap mounts into /bootstrap-apex, which only the bootstrap namespace sees as /apex), so
# `lord-droid shell` (nsenter into init) cannot run anything that needs the runtime APEX's linker yet.
live_logcat() {
    local cg p
    cg=$(sed -n 's/^cgroup=//p' "/run/lordos-android/$U/state" 2>/dev/null || true)
    case $cg in /sys/fs/cgroup/*) ;; *) return 1 ;; esac
    for p in $(find "$cg" -name cgroup.procs -exec cat {} + 2>/dev/null); do
        if [ "$(cat "/proc/$p/cmdline" 2>/dev/null | tr '\0' ' ')" = "/system/bin/logd " ]; then
            nsenter -t "$p" -a /system/bin/logcat -d -b all
            return
        fi
    done
    return 1
}

T0=$(date +%s.%N)
"$LD" start $NATIVE $MW $MICROG ${LOCALE:+--locale "$LOCALE"} "$U"
log "started: $LD start $NATIVE $MW $MICROG ${LOCALE:+--locale $LOCALE }$U"
BOOT=""
i=0 EARLY_DONE=0
while [ $i -lt 300 ]; do
    if [ "$(sh_ getprop sys.boot_completed | tr -d '\r')" = 1 ]; then BOOT=$(echo "$(date +%s.%N) - $T0" | bc); break; fi
    if [ "$EARLY" = 1 ] && [ "$EARLY_DONE" = 0 ] && [ -n "$(sh_ pidof com.android.systemui 2>/dev/null | tr -d '\r')" ]; then
        EARLY_DONE=1; echo "t=${i}s SystemUI up: launching DocumentsUI" >> "$RES/early.txt"
        ( t=0; until "$LD" app "$U" launch com.android.documentsui >> "$RES/early.txt" 2>&1 || [ $t -ge 120 ]; do
              t=$((t + 1)); sleep 1; done; echo "launched after ${t} retries" >> "$RES/early.txt" ) &
    fi
    systemctl is-active -q "lordos-android-$U.service" || break
    # logd lives only as long as this boot: keep its latest contents (all buffers, crash included), so a
    # service that makes init reboot (critical process, apexd) still leaves its abort message
    if [ $((i % 3)) -eq 0 ] && live_logcat > "$RES/logcat-live.new" 2>> "$RES/logcat-live.err" && [ -s "$RES/logcat-live.new" ]; then
        mv -f "$RES/logcat-live.new" "$RES/logcat-live.txt"
    fi
    # what the container's init sees, from the host side (read-only): its mounts and /apex
    # the boot animation, as Android draws it and as the LordOS session shows it
    case $i in 3|6|12|20) shot "boot-$i" || true; lshot "boot-$i" ;; esac
    if [ $i -eq 4 ] || [ $i -eq 10 ]; then
        IP=$(sed -n 's/^pid=//p' "/run/lordos-android/$U/state" 2>/dev/null || true)   # gone while Android restarts
        if [ -n "$IP" ]; then
            { echo "== t=${i}s pid $IP: $(cat "/proc/$IP/cmdline" 2>/dev/null | tr '\0' ' ')"
              cat "/proc/$IP/mountinfo" 2>&1
              ls -la "/proc/$IP/root/apex" "/proc/$IP/root/apex/com.android.runtime/bin" 2>&1
              ls -la "/proc/$IP/root/system/bin/linker64" "/proc/$IP/root/system/bin/sh" 2>&1; } >> "$RES/container-view.txt" || true
        fi
    fi
    sleep 1; i=$((i + 1))
done
rm -f "$RES/logcat-live.new"
if [ -z "$BOOT" ]; then
    log "FAIL boot: sys.boot_completed not set after ${i}s"
    exit 1
fi
log "PASS boot: sys.boot_completed after ${BOOT} s"
# lord-droid's cgroups: the memory and pids controllers on (they failed with EBUSY while the sound proxy still sat in
# the service's own cgroup, and the container's memory read 0 MiB; LordOS QA B7)
if journalctl -q -u "lordos-android-$U.service" --since "@${T0%.*}" 2>/dev/null | grep -q 'could not enable memory/pids'; then
    log "FAIL cgroups: lord-droid could not enable the memory/pids controllers"
else
    MEM=$("$LD" status "$U" 2>/dev/null | sed -n 's/^memory_current_mib=//p')
    if [ "${MEM:-0}" -gt 0 ] 2>/dev/null; then log "PASS cgroups: memory/pids controllers on (container memory ${MEM} MiB)"
    else log "FAIL cgroups: container memory reads ${MEM:-?} MiB"; fi
fi
sh_ getprop ro.build.fingerprint | sed 's/^/  fingerprint: /' | tee -a "$RES/summary.txt"
sh_ getprop ro.build.version.security_patch | sed 's/^/  security patch: /' | tee -a "$RES/summary.txt"
# the image version lord-droid recorded at this start for LordOS's Settings > Android (droid.h, droid_image_info): the same
# as Android's own properties, and stamped with this system.img
REC=$(cat "$IMG/.image-info" 2>/dev/null)
WANT_A=$(sh_ getprop ro.build.version.release | tr -d '\r')
WANT_L=$(sh_ getprop ro.lineage.build.version | tr -d '\r')
# LordOS's own build number (ro.lordos.image.build; none in images built before it, such as b24 and b25b: both empty)
WANT_I=$(sh_ getprop ro.lordos.image.build | tr -d '\r')
GOT_A=$(echo "$REC" | sed -n 's/^android=//p'); GOT_L=$(echo "$REC" | sed -n 's/^lineage=//p')
GOT_I=$(echo "$REC" | sed -n 's/^image=//p')
GOT_S=$(echo "$REC" | sed -n 's/^system=\([0-9]*\) \([0-9]*\) .*/\1 \2/p')
if [ -n "$GOT_A" ] && [ "$GOT_A" = "$WANT_A" ] && [ "$GOT_L" = "$WANT_L" ] && [ "$GOT_I" = "$WANT_I" ] \
    && [ "$GOT_S" = "$(stat -c '%i %s' "$IMG/system.img")" ]; then
    log "PASS image version: Android $GOT_A · LordOS build ${GOT_I:-none} (base ${GOT_L:-none}, day $(echo "$REC" | sed -n 's/^build=//p'))"
else
    log "FAIL image version: recorded '$GOT_A'/'$GOT_I'/'$GOT_L' (stamp '$GOT_S'), Android says '$WANT_A'/'$WANT_I'/'$WANT_L'"
fi

# HOME: our empty LordOSHome activity resumed (polled for 20 s: a warm boot can reach boot_completed before
# HOME's process is started)
home_up() { sh_ dumpsys activity activities | grep -E 'topResumedActivity|mResumedActivity' | tee "$RES/home.txt" | grep -q org.lordos.home; }
n=0; until home_up || [ $n -ge 10 ]; do n=$((n + 1)); sleep 2; done
if ! home_up; then
    # an asleep Android pauses every activity, HOME included (lord-droid wakes it before each launch)
    sh_ dumpsys power | grep -m1 mWakefulness= | sed 's/^ */  HOME not resumed; /' | tee -a "$RES/summary.txt" || true
    sh_ cmd power wakeup > /dev/null 2>&1 || true
    n=0; until home_up || [ $n -ge 5 ]; do n=$((n + 1)); sleep 2; done
fi
if home_up; then
    log "PASS home: org.lordos.home resumed"
    shot home
    lshot home
elif [ "$EARLY" = 1 ] && sh_ dumpsys activity activities | grep -q 'ActivityRecord{[^}]* org\.lordos\.home/'; then
    # With --early, DocumentsUI was opened on purpose during boot and may be the top resumed activity
    log "PASS home: org.lordos.home started (DocumentsUI, opened early, is on top: $(head -1 "$RES/home.txt" | sed 's/^ *//'))"
else log "FAIL home: $(head -1 "$RES/home.txt")"; fi
# --locale: lord-droid gives the person's language as persist.sys.locale; Android must take it as its locale list
# (Settings.System system_locales, what apps and the Settings app read) from the first boot on (QA 2026-12-13:
# null read on a 24.0 first boot)
if [ -n "$LOCALE" ]; then
    # (lord-droid writes system_locales once Android is ready: up to 30 s)
    n=0; until SL=$(sh_ settings get system system_locales | tr -d '\r'); [ "${SL%%,*}" = "$LOCALE" ] || [ $n -ge 15 ]; do n=$((n + 1)); sleep 2; done
    PL=$(sh_ getprop persist.sys.locale | tr -d '\r')
    # the locale Android actually runs with (its global configuration, e.g. "es_AR" in "[es_AR]")
    CL=$(sh_ dumpsys activity activities | sed -n 's/.*mGlobalConfig={[^[]*\[\([a-zA-Z_]*\).*/\1/p' | head -1 | tr _ -)
    if [ "$PL" = "$LOCALE" ] && [ "${SL%%,*}" = "$LOCALE" ]; then log "PASS locale: system_locales=$SL persist.sys.locale=$PL configuration=$CL"
    else log "FAIL locale: system_locales=${SL:-?} persist.sys.locale=${PL:-?} configuration=${CL:-?} (asked $LOCALE)"; fi
fi
# SystemUI must not crash in the first session (QA 2026-12-13: "Expected desk in display: 0" in wmshell.main on a
# first boot); later cases kill the composer on purpose, so this looks only at the boot so far
if live_logcat > "$RES/logcat-boot.txt" 2>/dev/null && [ -s "$RES/logcat-boot.txt" ]; then
    SUI=$(grep -A2 'FATAL EXCEPTION' "$RES/logcat-boot.txt" | grep -c 'Process: com.android.systemui' || true)
    if [ "$SUI" = 0 ]; then log "PASS systemui: no crash since boot$( [ "$EARLY" = 1 ] && echo " (DocumentsUI opened as SystemUI started)")"
    else log "FAIL systemui: $SUI crash(es) since boot"
        grep -A3 'FATAL EXCEPTION' "$RES/logcat-boot.txt" | grep -E 'Exception|Error' | head -4 | sed 's/^/  /' | tee -a "$RES/summary.txt"; fi
    # Waydroid's boot warnings that are no fault in LordOS (no container manager; no DMA-BUF heap by design) are
    # neither logged as warnings nor posted as notifications (lineage-sdk 0002; LordOS QA 2026-12-14)
    BW=$(grep -cE 'WayDroidService.*(integration is not functional|DMA-BUF system heap is missing)' "$RES/logcat-boot.txt" || true)
    if [ "$BW" = 0 ]; then log "PASS boot warnings: no Waydroid integration / DMA-BUF heap warning"
    else log "FAIL boot warnings: $BW Waydroid integration / DMA-BUF heap warning line(s)"; fi
fi
# A warm boot reopens nothing by itself: the last run's tasks (F-Droid, DocumentsUI, ... from the fresh run) are not
# restored as windows (frameworks/base 0003; 5-6 windows came back at every start, LordOS QA B10). With --early,
# DocumentsUI (and the desktop wallpaper task its freeform window brings) was opened in this boot on purpose.
if [ "$WARM" = 1 ]; then
    sleep 5
    sh_ dumpsys activity recents > "$RES/recents-at-boot.txt" 2>/dev/null || true
    EXCL='org\.lordos\.home|com\.android\.settings'; [ "$EARLY" = 1 ] && EXCL="$EXCL|com\.android\.documentsui|com\.android\.wm\.shell\.desktop_wallpaper"
    RT=$(grep -oE 'A=[0-9]+:[a-z][a-zA-Z0-9_.]+' "$RES/recents-at-boot.txt" | sed 's/^A=[0-9]*://' | grep -vE "^($EXCL)([.:]|\$)" | sort -u | tr '\n' ' ')
    if [ -z "$RT" ]; then log "PASS no task restore: no app task came back from the last run"
    else log "FAIL no task restore: restored at boot: $RT"; fi
fi

# Sound (LordOS QA 2026-12-13, A-1: no Android app had sound; the 64-bit libasound looked for its pulse plugin in
# /vendor/lib/hw, which a 64-bit-only image does not have). ShareProbe plays a tone through AudioTrack: the audio HAL
# must open pcm_out and the person's sound server must see a new playback stream through lord-droid's relay. Then the
# microphone, lent with mic-on: pcm_in must open, AudioRecord must get frames and the server must see a capture
# stream. A silent image cannot pass. Needs ShareProbe.apk next to this script and pw-dump on the host.
PKGP=org.lordos.test.shareprobe
pwstreams() { as_person env XDG_RUNTIME_DIR="/run/user/$U" pw-dump 2>/dev/null | grep -c "\"media.class\": \"$1\"" || true; }
if [ ! -f "$HERE/ShareProbe.apk" ] || ! command -v pw-dump > /dev/null; then
    log "SKIP sound: needs ShareProbe.apk here and pw-dump on the host"
elif ! as_person env XDG_RUNTIME_DIR="/run/user/$U" pw-dump > /dev/null 2>&1; then
    log "SKIP sound: no sound server in the person's session"
else
    "$LD" shell "$U" 'cat > /data/local/tmp/sp.apk' < "$HERE/ShareProbe.apk" 2>/dev/null
    sh_ pm install -r /data/local/tmp/sp.apk > "$RES/sound-install.txt" 2>&1 || true
    sh_ pm grant $PKGP android.permission.RECORD_AUDIO > /dev/null 2>&1 || true
    sh_ appops set $PKGP RECORD_AUDIO allow > /dev/null 2>&1 || true
    # Right after the install audioserver may not know the app's uid yet ("NPC::validateUidPackagePair: uid not
    # found", AudioTrack -22; seen on a slow first boot): try again then, up to three times
    for try in 1 2 3; do
        sh_ logcat -c > /dev/null 2>&1 || true
        O0=$(pwstreams Stream/Output/Audio)
        sh_ am start -n $PKGP/.ProbeActivity --ei org.lordos.test.shareprobe.TONE 6 > /dev/null 2>&1 || true
        sleep 4
        O1=$(pwstreams Stream/Output/Audio)
        sleep 5
        sh_ logcat -d > "$RES/logcat-sound.txt" 2>/dev/null || true
        grep -q 'validateUidPackagePair: uid not found' "$RES/logcat-sound.txt" || break
        echo "sound try $try: audioserver did not know the probe's uid yet" >> "$RES/sound-install.txt"
        sh_ am force-stop $PKGP > /dev/null 2>&1 || true
        sleep 5
    done
    PF=$(grep -c 'Failed to open pcm_out' "$RES/logcat-sound.txt" || true)
    PLAYED=$(sed -n 's/.*ShareProbe: tone done frames=[0-9]* played=\([0-9]*\).*/\1/p' "$RES/logcat-sound.txt" | tail -1)
    if [ "$PF" = 0 ] && [ "${PLAYED:-0}" -gt 0 ] && [ "$O1" -gt "$O0" ]; then
        log "PASS sound: pcm_out opened, ${PLAYED} frames played, the host saw a playback stream ($O0 -> $O1)"
    else log "FAIL sound: pcm_out failures $PF, frames played ${PLAYED:-none}, host playback streams $O0 -> $O1"; fi
    "$LD" mic-on "$U" > /dev/null 2>&1 || true
    sleep 2
    sh_ logcat -c > /dev/null 2>&1 || true
    I0=$(pwstreams Stream/Input/Audio)
    sh_ am start -n $PKGP/.ProbeActivity --ei org.lordos.test.shareprobe.RECORD 6 > /dev/null 2>&1 || true
    sleep 4
    I1=$(pwstreams Stream/Input/Audio)
    sleep 5
    sh_ logcat -d > "$RES/logcat-mic.txt" 2>/dev/null || true
    "$LD" mic-off "$U" > /dev/null 2>&1 || true
    MF=$(grep -c 'Failed to open pcm_in' "$RES/logcat-mic.txt" || true)
    GOT=$(sed -n 's/.*ShareProbe: record done frames=\([0-9]*\).*/\1/p' "$RES/logcat-mic.txt" | tail -1)
    if [ "$MF" = 0 ] && [ "${GOT:-0}" -gt 0 ] && [ "$I1" -gt "$I0" ]; then
        log "PASS microphone: pcm_in opened, ${GOT} frames recorded, the host saw a capture stream ($I0 -> $I1)"
    else log "FAIL microphone: pcm_in failures $MF, frames recorded ${GOT:-none}, host capture streams $I0 -> $I1"; fi
    sh_ am force-stop $PKGP > /dev/null 2>&1 || true
fi

# Media (LordOS QA 2026-12-13, R-1): MediaRecorder gave 0-byte files ("start failed: -2147483648"), SoundPool could not
# load a sound and MediaCodec reported NO_MEMORY: Codec2's linear buffers came from the "system" DMA-BUF heap, which
# the container does not have (debug.stagefright.c2-poolmask now takes them from gralloc's BLOB buffers). MediaProbe:
# record 3 s of the lent microphone to .m4a and decode it back; load and play a short WAV with SoundPool; encode 30
# H.264 frames and decode them. Needs MediaProbe.apk next to this script.
PKGM=org.lordos.test.mediaprobe
if [ -f "$HERE/MediaProbe.apk" ]; then
    "$LD" shell "$U" 'cat > /data/local/tmp/mp.apk' < "$HERE/MediaProbe.apk" 2>/dev/null
    sh_ pm install -r /data/local/tmp/mp.apk > "$RES/media-install.txt" 2>&1 || true
    sh_ pm grant $PKGM android.permission.RECORD_AUDIO > /dev/null 2>&1 || true
    sh_ appops set $PKGM RECORD_AUDIO allow > /dev/null 2>&1 || true
    sleep 3
    for c in record soundpool avc; do
        [ "$c" = record ] && { "$LD" mic-on "$U" > /dev/null 2>&1 || true; sleep 2; }
        mark "media-$c"
        sh_ am start -n $PKGM/.ProbeActivity --es org.lordos.test.mediaprobe.CASE $c > /dev/null 2>&1 || true
        i=0; while [ $i -lt 40 ] && ! since "media-$c" | grep -q "MediaProbe: $c "; do sleep 1; i=$((i + 1)); done
        since "media-$c" > "$RES/logcat-media-$c.txt" 2>/dev/null || true
        [ "$c" = record ] && { "$LD" mic-off "$U" > /dev/null 2>&1 || true; }
        MR=$(grep -o "MediaProbe: $c .*" "$RES/logcat-media-$c.txt" | tail -1 | sed "s/^MediaProbe: $c //")
        case $MR in
            ok*) log "PASS media $c: $MR" ;;
            *) log "FAIL media $c: ${MR:-no result in 40 s}"
               grep -E 'DMABUFHEAPS|cannot allocate|NO_MEMORY|unable to load' "$RES/logcat-media-$c.txt" | head -2 | sed 's/^/  media: /' | tee -a "$RES/summary.txt" || true ;;
        esac
        sh_ am force-stop $PKGM > /dev/null 2>&1 || true
    done
    # R-3 (LordOS QA 2026-12-14): with the microphone not lent the capture stream is refused; the HAL retried the open
    # on every read and a recorder crawled (42 s of recording, a 2.6 s file). Expected now: silence at real time, so
    # 3 s of recording make a file of about 3 s, and the failure logged once, not per read.
    mark media-muted
    sh_ am start -n $PKGM/.ProbeActivity --es org.lordos.test.mediaprobe.CASE record > /dev/null 2>&1 || true
    i=0; while [ $i -lt 40 ] && ! since media-muted | grep -q "MediaProbe: record "; do sleep 1; i=$((i + 1)); done
    since media-muted > "$RES/logcat-media-muted.txt" 2>/dev/null || true
    MR=$(grep -o "MediaProbe: record .*" "$RES/logcat-media-muted.txt" | tail -1 | sed "s/^MediaProbe: record //")
    ms=$(printf '%s\n' "$MR" | sed -n 's/.* ms=\([0-9]*\).*/\1/p')
    nf=$(grep -c "start_input_stream failed" "$RES/logcat-media-muted.txt" || true)
    # and the open's own errors once, not every second while it stays silent (24.0: hardware/waydroid 0022)
    nh=$(grep -c "Error setting HW params" "$RES/logcat-media-muted.txt" || true)
    case $MR in
        ok*) if [ "${ms:-0}" -ge 2500 ] && [ "${nf:-0}" -le 2 ] && [ "${nh:-0}" -le 2 ]; then
                 log "PASS media record, microphone not lent: ${ms} ms of silence for 3 s recorded, open failure logged $nf time(s), HW params error $nh time(s)"
             else log "FAIL media record, microphone not lent: ${ms:-?} ms for 3 s recorded (want >= 2500), open failure logged $nf time(s), HW params error $nh time(s) (want <= 2 each): $MR"; fi ;;
        *) log "FAIL media record, microphone not lent: ${MR:-no result in 40 s}" ;;
    esac
    sh_ am force-stop $PKGM > /dev/null 2>&1 || true
    # Microphone lent, taken back, recorded again (LordOS QA 2026-12-14, "stop failed"): once in a while the first
    # capture open after the take-back blocked ~9.7 s, MediaRecorder's stop waited on it and failed. Each round: lend,
    # record 3 s, take the microphone back mid-recording, wait for that result (even rounds: then SoundPool and the
    # H.264 codec, as in the failed runs), then after 0-2.5 s (the proxy reads
    # the microphone flag once a second) record again without it: that record must give ~3 s of silence and return
    # in time, and no binder call may wait on the HAL for seconds. A round that hangs gets the audio HAL's stacks
    # (debuggerd -b) while it hangs. MIC_LOOPS sets the rounds (default 30, 0 skips); MIC_LOOP_ONLY=1 ends the run
    # after this case (the exit trap restores the VM as always).
    ml_wait() {   # ml_wait MARK MAXS -> the result line (empty when none); at 4 s still waiting: the audio processes'
                  # stacks (debuggerd -b) and the host's I/O pressure, at most 3 times a run
        mw=0
        while [ $mw -lt $(($2 * 2)) ]; do
            ML=$(since "$1" | grep -o "MediaProbe: record .*" | tail -1)
            [ -n "$ML" ] && { echo "$ML"; return; }
            if [ $mw -eq 8 ] && [ "${MLSTK:-0}" -lt 3 ]; then
                MLSTK=$((${MLSTK:-0} + 1))
                { date '+%T'; cat /proc/pressure/io 2>/dev/null; } >> "$RES/mic-loop-stacks-$1.txt"
                for hp in $(sh_ ps -A -o PID,NAME | awk '/audio/ { print $1 }'); do
                    sh_ debuggerd -b "$hp" >> "$RES/mic-loop-stacks-$1.txt" 2>&1 || true
                done
            fi
            sleep 0.5; mw=$((mw + 1))
        done
    }
    ml=0 mlbad=0 mlmax=0
    while [ $ml -lt "${MIC_LOOPS:-30}" ]; do
        ml=$((ml + 1))
        "$LD" mic-on "$U" > /dev/null 2>&1 || true
        sleep 2
        mark "ml-a-$ml"
        sh_ am start -n $PKGM/.ProbeActivity --es org.lordos.test.mediaprobe.CASE record > /dev/null 2>&1 || true
        sleep "$(awk -v i=$ml 'BEGIN { print 0.5 + (i % 5) * 0.5 }')"
        "$LD" mic-off "$U" > /dev/null 2>&1 || true
        RA=$(ml_wait "ml-a-$ml" 40)
        sh_ am force-stop $PKGM > /dev/null 2>&1 || true
        # even rounds: SoundPool and the H.264 codec in between, as in the three runs that failed (playback and
        # codec clients come and go just before the muted record)
        if [ $((ml % 2)) = 0 ]; then
            for bc in soundpool avc; do
                mark "ml-$bc-$ml"
                sh_ am start -n $PKGM/.ProbeActivity --es org.lordos.test.mediaprobe.CASE $bc > /dev/null 2>&1 || true
                bw=0; while [ $bw -lt 30 ] && ! since "ml-$bc-$ml" | grep -q "MediaProbe: $bc "; do sleep 0.5; bw=$((bw + 1)); done
                sh_ am force-stop $PKGM > /dev/null 2>&1 || true
            done
        fi
        sleep "$(awk -v i=$ml 'BEGIN { print (i % 6) * 0.5 }')"
        mark "ml-b-$ml"
        t0=$(date +%s.%N)
        sh_ am start -n $PKGM/.ProbeActivity --es org.lordos.test.mediaprobe.CASE record > /dev/null 2>&1 || true
        RB=$(ml_wait "ml-b-$ml" 40)
        el=$(awk -v a="$t0" -v b="$(date +%s.%N)" 'BEGIN { printf "%.1f", b - a }')
        since "ml-a-$ml" > "$RES/logcat-mic-loop-$ml.txt" 2>/dev/null || true
        sh_ am force-stop $PKGM > /dev/null 2>&1 || true
        msb=$(printf '%s\n' "$RB" | sed -n 's/.* ms=\([0-9]*\).*/\1/p')
        slow=$(sed -n '/LordOSCheck: mark ml-b-/,$p' "$RES/logcat-mic-loop-$ml.txt" | grep -oE 'Binder transaction to [^ ]+ code [0-9]+ took [0-9]+ms' \
               | awk '{ v = $NF; sub(/ms/, "", v); if (v + 0 > 2000) print }' | head -1)
        mlmax=$(awk -v a="$mlmax" -v b="$el" 'BEGIN { print (b > a) ? b : a }')
        echo "round $ml: first ${RA#MediaProbe: record } | again ${RB#MediaProbe: record } in ${el} s${slow:+ | $slow}" >> "$RES/mic-loop.txt"
        case $RB in
            *"record ok"*) if [ "${msb:-0}" -lt 2500 ] || [ "${el%%.*}" -ge "${MIC_LOOP_MAX_S:-10}" ] || [ -n "$slow" ]; then
                               mlbad=$((mlbad + 1)); log "  mic loop round $ml: ${msb:-?} ms recorded, returned in ${el} s${slow:+, $slow}"; fi ;;
            *) mlbad=$((mlbad + 1)); log "  mic loop round $ml: ${RB:-no result in 40 s} (${el} s)${slow:+, $slow}" ;;
        esac
    done
    if [ "${MIC_LOOPS:-30}" -gt 0 ]; then
        if [ $mlbad -eq 0 ]; then log "PASS microphone taken back x$ml: every record after it returned ~3 s of silence in time (slowest ${mlmax} s), no binder call over 2 s"
        else log "FAIL microphone taken back x$ml: $mlbad round(s) failed or slow (slowest ${mlmax} s; mic-loop.txt)"; fi
    fi
    if [ "${MIC_LOOP_ONLY:-0}" = 1 ]; then
        NFAIL=$(grep -c ' FAIL ' "$RES/summary.txt" || true)
        if [ "${NFAIL:-0}" -gt 0 ]; then log "RESULT (MIC_LOOP_ONLY): $NFAIL check(s) failed"; exit 1; fi
        log "RESULT (MIC_LOOP_ONLY): all checks passed"; exit 0
    fi
else log "SKIP media: needs MediaProbe.apk here"; fi

# Network, natively: netd's own rules and tables, no supervisor route (lord-droid runs with --native-route)
sleep 10
sh_ ip rule > "$RES/ip-rule.txt"; sh_ ip route show table all > "$RES/ip-route.txt"
sh_ dumpsys connectivity > "$RES/connectivity.txt" || true
# the supervisor's rule 9000 is the fixup itself: a failure only when Android was to route natively
if [ -n "$NATIVE" ] && grep -q 'pref 9000\|^9000:' "$RES/ip-rule.txt"; then log "FAIL net: supervisor rule 9000 present"; fi
grep -q 'table eth0' "$RES/ip-route.txt" && log "PASS net: netd filled table eth0" || log "FAIL net: no 'table eth0' route ($(wc -l < "$RES/ip-route.txt") routes)"
if sh_ ping -c 3 -W 3 1.1.1.1 > "$RES/ping-ip.txt"; then log "PASS net: ping 1.1.1.1"; else log "FAIL net: ping 1.1.1.1 ($(tail -1 "$RES/ping-ip.txt"))"; fi
if sh_ ping -c 2 -W 3 f-droid.org > "$RES/ping-dns.txt"; then log "PASS net: DNS + ping f-droid.org"; else log "FAIL net: f-droid.org ($(head -1 "$RES/ping-dns.txt"))"; fi
"$LD" logs "$U" 2>/dev/null | grep -c 'default route for Android set' | sed 's/^/  supervisor route re-applies: /' | tee -a "$RES/summary.txt"

# F-Droid (the APK, gpg-checked on the build host, travels with the images)
if as_person test -f "$HERE/F-Droid.apk" && as_person cat "$HERE/F-Droid.apk" > "$RES/F-Droid.apk"; then
    "$LD" shell "$U" 'cat > /data/local/tmp/F-Droid.apk' < "$RES/F-Droid.apk"   # shell joins its args into sh -c
    if sh_ pm install -r /data/local/tmp/F-Droid.apk | grep -q Success; then
        sh_ logcat -c || true
        # its launcher activity, started the way LordOS's launcher does (am start of the component), output kept
        ACT=$(sh_ cmd package resolve-activity --brief -a android.intent.action.MAIN -c android.intent.category.LAUNCHER org.fdroid.fdroid | tr -d '\r' | tail -1)
        log "F-Droid launcher activity: ${ACT:-none}"
        if [ -n "$MW" ]; then   # as LordOS opens an app: lord-droid app launch (sets waydroid.active_apps first)
            "$LD" app "$U" launch org.fdroid.fdroid > "$RES/fdroid-start.txt" 2>&1 || true
        else case $ACT in */*) sh_ am start -W -n "$ACT" > "$RES/fdroid-start.txt" 2>&1 || true ;;
                     *) sh_ monkey -p org.fdroid.fdroid -c android.intent.category.LAUNCHER 1 > "$RES/fdroid-start.txt" 2>&1 || true ;; esac
        fi
        sed 's/^/  am: /' "$RES/fdroid-start.txt" | head -8 | tee -a "$RES/summary.txt" || true
        sleep 45
        shot fdroid
        lshot fdroid
        sh_ logcat -d > "$RES/logcat-fdroid.txt" || true
        if [ -n "$(sh_ pidof org.fdroid.fdroid)" ]; then log "PASS F-Droid: running"; else log "FAIL F-Droid: not running"; fi
        if [ -n "$MW" ]; then   # its own normal-size LordOS window: a freeform task with bounds smaller than the display
            sh_ dumpsys activity activities > "$RES/activities.txt" || true
            FT=$(grep -m1 -E '^ *\* Task\{.*org\.fdroid\.fdroid' "$RES/activities.txt" || true)
            FB=$(grep -A3 -E '^ *\* Task\{.*org\.fdroid\.fdroid' "$RES/activities.txt" | grep -o 'mBounds=Rect([^)]*)' | head -1 || true)
            case $FT in *mode=freeform*) log "PASS F-Droid window: freeform task, $FB" ;; *) log "FAIL F-Droid window: not freeform (${FT:-no task})" ;; esac
            grep -c 'creating toplevel' "$RES/logcat-fdroid.txt" 2>/dev/null | sed 's/^/  hwcomposer toplevels: /' | tee -a "$RES/summary.txt" || true
            # the LordOS window itself: the hwcomposer must have made a toplevel for F-Droid's task. A freeform task
            # alone is not enough: on Android 17 its layers were named "VRI-..." (client surfaces) with no task id, and
            # no window was ever made (LordOS QA 2026-12-13, F-Droid and VLC; vendor/lineage 0001)
            FTID=$(printf '%s\n' "$FT" | sed -n 's/.*#\([0-9][0-9]*\) .*/\1/p')
            if [ -n "$FTID" ] && grep -q "creating toplevel task=$FTID app=org.fdroid.fdroid" "$RES/logcat-fdroid.txt"; then
                log "PASS F-Droid toplevel: the hwcomposer made task $FTID's LordOS window"
            else log "FAIL F-Droid toplevel: no LordOS window for task ${FTID:-?} (layers: $(grep -m1 -o 'layer set changed: [^|]*|[^|]*|[^|]*' "$RES/logcat-fdroid.txt" | tail -c 160))"; fi
            if grep -q 'host resized .*display' "$RES/logcat-fdroid.txt" 2>/dev/null; then log "FAIL display: the host resized Android's display"; fi
            # a second app, DocumentsUI: its launcher activity opens the real one in a new task (a trampoline);
            # it must get its own window too, and no new freeform window may run past the display or span over 90 % of it
            "$LD" app "$U" launch com.android.documentsui > "$RES/documentsui-start.txt" 2>&1 || true
            sleep 10
            lshot documentsui
            sh_ dumpsys activity activities > "$RES/activities-2.txt" || true
            if grep -qE '^ *\* Task\{.*com\.android\.documentsui.*mode=freeform' "$RES/activities-2.txt"; then
                log "PASS second app: DocumentsUI in a freeform task"; else log "FAIL second app: DocumentsUI not in a freeform task"; fi
            DS=$(sh_ wm size | tr -d '\r' | sed -n 's/.*size: \([0-9]*\)x\([0-9]*\).*/\1 \2/p' | tail -1)
            # every freeform task's bounds (task line, then its mBounds), checked against the display. A task the
            # LordOS session itself sized (its window placement, logged by the hwcomposer as "the host asked for")
            # may span the work area; it must still stay inside the display. Android alone must never open one that big.
            HOSTSIZED=$(sh_ logcat -d | sed -n 's/.*hwcomposer: task \([0-9]*\): the host asked for.*/\1/p' | sort -u | tr '\n' ' ')
            awk -v ds="$DS" -v hs=" $HOSTSIZED" '
                BEGIN { split(ds, d, " ") }
                /^ *\* Task\{/ { ff = ($0 ~ /mode=freeform/ && $0 ~ /type=standard/); name = $0; sub(/.*A=[0-9]+:/, "", name); sub(/ .*/, "", name)
                                  tid = $0; sub(/.*#/, "", tid); sub(/ .*/, "", tid); next }
                ff && /mBounds=Rect\(/ {
                    b = $0; sub(/.*mBounds=Rect\(/, "", b); sub(/\).*/, "", b); gsub(/ - |, /, " ", b); split(b, r, " ")
                    if (r[3] > r[1]) { n++
                        if (r[1] < 0 || r[2] < 0 || r[3] > d[1] || r[4] > d[2]) bad = bad " " name "(" b ")"
                        else if ((r[3]-r[1]) * 10 > d[1] * 9 || (r[4]-r[2]) * 10 > d[2] * 9) {
                            if (index(hs, " " tid " ")) host = host " " name "#" tid; else bad = bad " " name "(" b ")" } }
                    ff = 0 }
                END { if (d[1] == "") print "FAIL windows: no display size"
                      else if (bad != "") print "FAIL windows: past the " d[1] "x" d[2] " display or opened by Android over 90 % of it:" bad
                      else print "PASS windows: " n " freeform windows inside the " d[1] "x" d[2] " display" (host != "" ? "; sized by the LordOS session:" host : "") }
            ' "$RES/activities-2.txt" | while read -r line; do log "$line"; done
            sh_ logcat -d | grep -E 'first frame|opened at .* display: asking for|the host asked for|resizeTask .* not done' | sed 's/^/  fit: /' | tee -a "$RES/summary.txt" || true
            # A transparent start activity (LordOS QA 2026-12-13, r15e: VLC's StartActivity, an app asking for
            # SYSTEM_ALERT_WINDOW): Android's desktop took it for a system modal, the task stayed fullscreen and every
            # resizeTask was refused (frameworks/base 0006). WindowProbe opens the same way: its task must be freeform,
            # a resize through LordOS's hook (lord-droid app resize, N2) must be accepted and reach the app and the
            # LordOS window (hwcomposer 0016 logs "task <id>: window WxH"). Then its portrait-only, not resizable
            # window must still be a freeform window inside the display. Needs WindowProbe.apk next to this script.
            windowprobe_case() {   # a function: its set -- leaves the script's arguments alone
                PKGW=org.lordos.test.windowprobe
                "$LD" shell "$U" 'cat > /data/local/tmp/wp.apk' < "$HERE/WindowProbe.apk" 2>/dev/null
                sh_ pm install -r /data/local/tmp/wp.apk > "$RES/windowprobe-install.txt" 2>&1 || true
                wtask() {   # <affinity regex> -> "id mode left top right bottom" of that app's task
                    sh_ dumpsys activity activities > "$RES/activities-windowprobe.txt" 2>/dev/null || true
                    awk -v a="$1" '/^ *\* Task\{/ { t = ($0 ~ ("A=[0-9]+:" a "[ }]")); if (t) { id = $0; sub(/.*Task\{[0-9a-f]* #/, "", id); sub(/ .*/, "", id)
                            m = ($0 ~ /mode=freeform/) ? "freeform" : "other" } }
                        t && /mBounds=Rect\(/ { b = $0; sub(/.*mBounds=Rect\(/, "", b); sub(/\).*/, "", b); gsub(/ - /, " ", b); gsub(/[^0-9-]+/, " ", b); print id, m, b; exit }' \
                        "$RES/activities-windowprobe.txt"
                }
                mark windowprobe
                "$LD" app "$U" launch $PKGW > "$RES/windowprobe.txt" 2>&1 || true
                sleep 10
                # a window the session remembers maximized keeps the display's size whatever Android asks
                [ -f "$UI" ] && [ -S "$LSOCK" ] && timeout -k 5 30 python3 -I "$UI" "$LSOCK" unmax > /dev/null 2>&1 || true
                set -- $(wtask 'org\.lordos\.test\.windowprobe') x x 0 0 0 0
                WID=$1 WM=$2 WW=$(( $5 - $3 )) WH=$(( $6 - $4 ))
                since windowprobe > "$RES/logcat-windowprobe.txt" 2>/dev/null || true
                # the policy decides at every launch; whether the task then stays freeform depends on the desk's
                # state, so the decision itself is checked too
                INC=$(grep -cE "handleIncompatibleTaskLaunch taskId=$WID |windowprobe.*exempt from desktop" "$RES/logcat-windowprobe.txt" || true)
                if [ "$WM" = freeform ] && [ "${INC:-0}" = 0 ]; then
                    log "PASS transparent start: WindowProbe (transparent first activity) in a freeform task, ${WW}x${WH}"
                    NW=$(( WW - 160 )) NH=$(( WH - 100 )); [ $NW -lt 400 ] && NW=400; [ $NH -lt 300 ] && NH=300
                    "$LD" app "$U" resize $PKGW $NW $NH >> "$RES/windowprobe.txt" 2>&1 || true
                    sleep 5
                    set -- $(wtask 'org\.lordos\.test\.windowprobe') x x 0 0 0 0
                    RW=$(( $5 - $3 )) RH=$(( $6 - $4 ))
                    since windowprobe > "$RES/logcat-windowprobe.txt" 2>/dev/null || true
                    REF=$(grep -c "resizeTask not allowed on task=Task{[0-9a-f]* #$WID " "$RES/logcat-windowprobe.txt" || true)
                    APP=$(grep -o 'WindowProbe: size main [0-9]*x[0-9]*' "$RES/logcat-windowprobe.txt" | tail -1 | sed 's/.* //')
                    HW=$(grep -o "hwcomposer: task $WID: window [0-9]*x[0-9]*" "$RES/logcat-windowprobe.txt" | tail -1 | sed 's/.* //')
                    if [ "${REF:-0}" = 0 ] && [ "$RW" = "$NW" ] && [ "$RH" = "$NH" ] && [ -n "$HW" ] && [ "$HW" = "${NW}x${NH}" ]; then
                        log "PASS transparent start resize: ${WW}x${WH} -> ${RW}x${RH} accepted; the app lays out at ${APP:-?}, the LordOS window is $HW"
                    else log "FAIL transparent start resize: asked ${NW}x${NH}, task ${RW}x${RH}, refusals ${REF:-?}, app ${APP:-?}, LordOS window ${HW:-none}"; fi
                else log "FAIL transparent start: WindowProbe's task ${WID}: ${WM}, ${WW}x${WH}; Android took it for a desktop-incompatible task ${INC:-?} time(s)"; fi
                sh_ am force-stop $PKGW > /dev/null 2>&1 || true
                # portrait only and resizeableActivity=false: Android's desktop still gives it a freeform window, sized
                # for its orientation, and letterboxes the app when the window is resized
                sh_ am start -n $PKGW/.FixedActivity > /dev/null 2>&1 || true
                sleep 8
                set -- $(wtask 'org\.lordos\.test\.windowprobe\.fixed') x x 0 0 0 0
                FID=$1 FM=$2 FL=$3 FTp=$4 FR=$5 FB_=$6 FW=$(( $5 - $3 )) FH=$(( $6 - $4 ))
                DSZ=$(sh_ wm size | tr -d '\r' | sed -n 's/.*size: \([0-9]*\)x\([0-9]*\).*/\1 \2/p' | tail -1)
                set -- $DSZ 0 0
                # and a resize: Android accepts it for a freeform task and letterboxes the app inside
                mark windowfixed
                sh_ am task resize "$FID" "$FL" "$FTp" $(( FL + 480 )) $(( FTp + 520 )) >> "$RES/windowprobe.txt" 2>&1 || true
                sleep 4
                since windowfixed > "$RES/logcat-windowfixed.txt" 2>/dev/null || true
                FREF=$(grep -c 'resizeTask not allowed' "$RES/logcat-windowfixed.txt" || true)
                if [ "$FM" = freeform ] && [ "$FL" -ge 0 ] && [ "$FTp" -ge 0 ] && [ "$FR" -le "$1" ] && [ "$FB_" -le "$2" ] && [ "$FW" -ge 220 ] && [ "$FH" -ge 220 ]; then
                    log "PASS fixed window: portrait-only, not resizable app in a freeform task ${FW}x${FH} inside the $1x$2 display ($( [ "$FH" -gt "$FW" ] && echo portrait || echo landscape)); resize refusals ${FREF:-?}"
                    set -- $(wtask 'org\.lordos\.test\.windowprobe\.fixed') x x 0 0 0 0
                    echo "  fixed after a resize to 480x520: task $(( $5 - $3 ))x$(( $6 - $4 )), app $(grep -o 'WindowProbe: size fixed [0-9]*x[0-9]*' "$RES/logcat-windowfixed.txt" | tail -1 | sed 's/.* //')" | tee -a "$RES/summary.txt"
                else log "FAIL fixed window: mode ${FM}, bounds ${FL},${FTp} ${FW}x${FH} on a $1x$2 display"; fi
                sh_ logcat -d | grep -o 'WindowProbe: size fixed [0-9]*x[0-9]*' | tail -1 | sed 's/^/  fixed: /' | tee -a "$RES/summary.txt" || true
                sh_ am force-stop $PKGW > /dev/null 2>&1 || true
            }
            if [ -f "$HERE/WindowProbe.apk" ]; then windowprobe_case
            else log "SKIP transparent start: needs WindowProbe.apk here"; fi
            # An app that dies right after its window shows (VLC's own service crash on a cold start, LordOS QA
            # 2026-12-14, C-1): the launch must end with 5 and the state file say launch_failed=<package> <time>, which
            # LordOS reads to tell the person the app didn't open; the next good launch clears it
            if [ -f "$HERE/CrashProbe.apk" ]; then
                PKGC=org.lordos.test.crashprobe
                "$LD" shell "$U" 'cat > /data/local/tmp/cp.apk' < "$HERE/CrashProbe.apk" 2>/dev/null
                sh_ pm install -r /data/local/tmp/cp.apk > "$RES/crashprobe-install.txt" 2>&1 || true
                sleep 2
                CRC=0; "$LD" app "$U" launch $PKGC > "$RES/crashprobe.txt" 2>&1 || CRC=$?
                LF=$(sed -n 's/^launch_failed=//p' "/run/lordos-android/$U/state" 2>/dev/null || true)
                case "$CRC:$LF" in
                    "5:$PKGC "[0-9]*) log "PASS app closes as it opens: launch exit 5, state file launch_failed=$LF" ;;
                    *) log "FAIL app closes as it opens: launch exit $CRC, launch_failed='${LF}' ($(tail -1 "$RES/crashprobe.txt"))" ;;
                esac
                ARC=0; "$LD" app "$U" launch com.android.documentsui > "$RES/crashprobe-after.txt" 2>&1 || ARC=$?
                LF2=$(sed -n 's/^launch_failed=//p' "/run/lordos-android/$U/state" 2>/dev/null || true)
                if [ "$ARC" = 0 ] && [ -z "$LF2" ]; then log "PASS next launch: exit 0, launch_failed cleared"
                else log "FAIL next launch: exit $ARC, launch_failed='${LF2}'"; fi
                # Android's own crash and ANR dialogs are off (LordOSHome sets hide_error_dialogs at every start): on a
                # repeated crash "X keeps stopping" was drawn inside ANOTHER app's LordOS window and raised that app over
                # LordOS's notice (Store e2e of C-1, 2026-12-14). DocumentsUI stays open; CrashProbe crashes three times
                # (AppErrors: the 2nd quick crash marks it bad, the 3rd is "repeating" and gets "keeps stopping");
                # then HangActivity stops responding to a key: no error dialog window, no "Showing crash dialog", the
                # composer never asks the host to raise DocumentsUI's window, and Android closes the hung app itself.
                sleep 2
                HED=$(sh_ settings get global hide_error_dialogs | tr -d '\r')
                DTASK=$(sh_ logcat -d | sed -n 's/.*creating toplevel task=\([0-9]*\) app=com\.android\.documentsui.*/\1/p' | tail -1)
                crash3() {   # crash3 TAG: three crashes 2 s apart, then the dialog windows and "Showing crash dialog" lines
                    mark "$1"
                    for cn in 1 2 3; do "$LD" app "$U" launch $PKGC >> "$RES/crashprobe-$1.txt" 2>&1 || true; sleep 2; done
                    sleep 3
                    sh_ dumpsys window windows > "$RES/windows-$1.txt" 2>/dev/null || true
                    since "$1" > "$RES/logcat-$1.txt" 2>/dev/null || true
                    DLG=$(grep -cE 'Application Error|AppErrorDialog|Application Not Responding' "$RES/windows-$1.txt" || true)
                    SHOWN=$(grep -c 'Showing crash dialog' "$RES/logcat-$1.txt" || true)
                }
                # DIALOG_AB=1 (an image without LordOSHome's setting): first the bug as it is, then the setting put by
                # hand, to show that the setting alone removes the dialog. min_crash_interval 20 s (the launches are
                # ~5 s apart, so the 2nd is still "quick" and the 3rd "repeating") and a 21 s gap, so the second series
                # is judged afresh, as the first.
                if [ "${DIALOG_AB:-0}" = 1 ] && [ "$HED" != 1 ]; then
                    sh_ settings put global activity_manager_constants min_crash_interval=20000 > /dev/null 2>&1 || true
                    crash3 crash-dialogs-before
                    RB0=0
                    [ -n "$DTASK" ] && RB0=$(grep -cE "asking the host to raise $DTASK( |\$)" "$RES/logcat-crash-dialogs-before.txt" || true)
                    # the dialog lives ~1.5 s (the dump after the series may miss it): its log line and the raise count
                    log "  DIALOG_AB without the setting: 'Showing crash dialog' ${SHOWN:-?}, dialog windows at the end ${DLG:-?}, raises of DocumentsUI ${RB0:-?}"
                    sh_ settings put global hide_error_dialogs 1 > /dev/null 2>&1 || true
                    HED=$(sh_ settings get global hide_error_dialogs | tr -d '\r')
                    sleep 21
                fi
                crash3 crash-dialogs
                RAISED=0
                [ -n "$DTASK" ] && RAISED=$(grep -cE "asking the host to raise $DTASK( |\$)" "$RES/logcat-crash-dialogs.txt" || true)
                [ "${DIALOG_AB:-0}" = 1 ] && sh_ settings delete global activity_manager_constants > /dev/null 2>&1 || true
                if [ "$HED" = 1 ] && [ "${DLG:-0}" = 0 ] && [ "${SHOWN:-0}" = 0 ] && [ "${RAISED:-0}" = 0 ]; then
                    log "PASS crash three times with another app open: no Android error dialog, DocumentsUI (task ${DTASK:-?}) not raised"
                else log "FAIL crash three times with another app open: hide_error_dialogs=${HED:-?}, dialog windows ${DLG:-?}, 'Showing crash dialog' ${SHOWN:-?}, raises of DocumentsUI ${RAISED:-?}"; fi
                mark anr
                sh_ am start -n $PKGC/.HangActivity > /dev/null 2>&1 || true
                sleep 3
                for k in 1 2 3; do sh_ input keyevent KEYCODE_A > /dev/null 2>&1 || true; sleep 1; done
                an=0; while [ $an -lt 30 ] && [ -n "$(sh_ pidof $PKGC)" ]; do sleep 1; an=$((an + 1)); done
                sh_ dumpsys window windows > "$RES/windows-after-anr.txt" 2>/dev/null || true
                since anr > "$RES/logcat-anr.txt" 2>/dev/null || true
                ANR=$(grep -c "ANR in $PKGC" "$RES/logcat-anr.txt" || true)
                ADLG=$(grep -cE 'Application Not Responding|AppNotRespondingDialog' "$RES/windows-after-anr.txt" || true)
                ALIVE=$(sh_ pidof $PKGC | tr -d '\r')
                if [ "${ANR:-0}" -ge 1 ] && [ "${ADLG:-0}" = 0 ] && [ -z "$ALIVE" ]; then
                    log "PASS app not responding: Android declared the ANR, showed no dialog and closed the app (gone ${an} s after the last key)"
                else log "FAIL app not responding: ANR lines ${ANR:-?}, dialog windows ${ADLG:-?}, still running '${ALIVE}'"; fi
                sh_ am force-stop $PKGC > /dev/null 2>&1 || true
                sh_ am force-stop com.android.documentsui > /dev/null 2>&1 || true
                sh_ pm uninstall $PKGC > /dev/null 2>&1 || true
            else log "SKIP app closes as it opens: needs CrashProbe.apk here"; fi
            # SystemUI restarting with freeform windows open (as after a crash, or when it starts late on a first
            # boot): WM Shell gets the existing freeform tasks before its desk exists, and must not crash
            # ("Expected desk in display: 0", wmshell.main, QA 2026-12-13)
            SP=$(sh_ pidof com.android.systemui | tr -d '\r')
            if [ -n "$SP" ]; then
                sh_ logcat -b crash -c > /dev/null 2>&1 || true
                sh_ kill "$SP" > /dev/null 2>&1 || true
                sleep 20
                sh_ logcat -d -b crash > "$RES/systemui-restart.txt" 2>/dev/null || true
                SN=$(sh_ pidof com.android.systemui | tr -d '\r')
                if grep -q 'Process: com.android.systemui' "$RES/systemui-restart.txt"; then
                    log "FAIL systemui restart: it crashed with freeform windows open"
                    grep -E 'Exception|Error' "$RES/systemui-restart.txt" | head -3 | sed 's/^/  /' | tee -a "$RES/summary.txt"
                elif [ -z "$SN" ] || [ "$SN" = "$SP" ]; then log "FAIL systemui restart: no new SystemUI (${SN:-none})"
                else log "PASS systemui restart: SystemUI came back with freeform windows open, no crash"; fi
            fi
            # closing an app's window must not take the composer down: it crashed in snapshot_inactive_app_window
            # when the closed task's card had no layers left (hwcomposer 0009), and surfaceflinger, zygote and
            # system_server restarted with it. Five times: open DocumentsUI, remove its task as closing its window
            # does, and the composer, surfaceflinger and system_server keep their pids, with no new tombstone.
            # (the composer HAL found by its binary under /vendor/bin/hw, not by a word in a command line: this
            # very shell's command line contains it)
            cpids() { sh_ 'echo sf=$(pidof surfaceflinger) ss=$(pidof system_server); for p in /proc/[0-9]*; do case $(readlink $p/exe 2>/dev/null) in /vendor/bin/hw/*composer*) echo hwc=${p#/proc/};; esac; done' | tr -d '\r' | sort | tr '\n' ' '; }
            tombs() { sh_ 'ls /data/tombstones 2>/dev/null | grep -c tombstone' | tr -d '\r'; }
            P0=$(cpids) T0=$(tombs) closed=0
            for n in 1 2 3 4 5; do
                "$LD" app "$U" launch com.android.documentsui >> "$RES/close-window.txt" 2>&1 || true
                sleep 6
                tid=$(sh_ am stack list | tr -d '\r' | sed -n 's/.*taskId=\([0-9]*\): com\.android\.documentsui.*/\1/p' | head -1)
                if [ -n "$tid" ] && sh_ am stack remove "$tid" >> "$RES/close-window.txt" 2>&1; then closed=$((closed + 1))
                else sh_ am force-stop com.android.documentsui >> "$RES/close-window.txt" 2>&1 || true; closed=$((closed + 1)); fi
                sleep 4
            done
            P1=$(cpids) T1=$(tombs)
            if [ -n "$P0" ] && [ "$P0" = "$P1" ] && [ "${T0:-0}" = "${T1:-0}" ] && [ "$(sh_ getprop sys.boot_completed | tr -d '\r')" = 1 ]; then
                log "PASS close window: $closed app windows closed, composer stayed up ($P1)"
            else
                log "FAIL close window: composer or system services restarted (before: $P0 tombstones ${T0:-?}; after: $P1 tombstones ${T1:-?})"
                sh_ logcat -d -b crash | tail -20 | sed 's/^/  crash: /' | tee -a "$RES/summary.txt" || true
            fi
            # Closing from LordOS (the red button, here the session's ❖Q on the front window: an xdg_toplevel.close)
            # made the composer reconnect to the session ("last toplevel closed by compositor, forcing wayland
            # reconnect") and re-create the closed task's window from its last frames ("never pushed by WMS;
            # self-healed", "creating toplevel task=N"; LordOS QA 2026-12-13, r15e; hwcomposer 0017 and
            # persist.waydroid.reconnect_on_close=false). Five closes: zero reconnects, zero windows made again.
            if [ -f "$UI" ] && [ -S "$LSOCK" ]; then
                hclosed=0 RCN=0 HEAL=0 AGAIN=0
                for n in 1 2 3 4 5; do
                    "$LD" app "$U" launch com.android.documentsui >> "$RES/host-close.txt" 2>&1 || true
                    sleep 6
                    tid=$(sh_ am stack list | tr -d '\r' | sed -n 's/.*taskId=\([0-9]*\): com\.android\.documentsui.*/\1/p' | head -1)
                    [ -n "$tid" ] || continue
                    mark hostclose
                    timeout -k 5 20 python3 -I "$UI" "$LSOCK" combo:125+16 >/dev/null 2>&1 || true
                    sleep 5
                    since hostclose > "$RES/logcat-host-close-$n.txt" 2>/dev/null || true
                    if ! sh_ am stack list | tr -d '\r' | grep -q "taskId=$tid:"; then hclosed=$((hclosed + 1))
                    else sh_ am stack remove "$tid" > /dev/null 2>&1 || true; fi
                    RCN=$((RCN + $(grep -c 'forcing wayland reconnect\|Wayland client was disconnected' "$RES/logcat-host-close-$n.txt" || true)))
                    HEAL=$((HEAL + $(grep -c "task $tid (.*never pushed by WMS" "$RES/logcat-host-close-$n.txt" || true)))
                    AGAIN=$((AGAIN + $(grep -c "creating toplevel task=$tid " "$RES/logcat-host-close-$n.txt" || true)))
                done
                if [ "$hclosed" = 5 ] && [ "$RCN" = 0 ] && [ "$HEAL" = 0 ] && [ "$AGAIN" = 0 ]; then
                    log "PASS host close: 5 windows closed from LordOS, no reconnect, no window made again"
                else log "FAIL host close: $hclosed of 5 closed from LordOS; reconnects $RCN, self-healed $HEAL, windows made again $AGAIN"; fi
                # Fifty host closes in a tight loop: the close handler raced Android's taskRemoved, which freed the
                # window under it on a binder thread (SIGSEGV in xdg_toplevel_handle_close, 24.0 build 17, the 4th of
                # 5 closes; hwcomposer 0019 and 0020). The composer, surfaceflinger and system_server keep their pids
                # and no tombstone is written. STRESS_CLOSES shortens it (tests of this script).
                DA=$(sh_ cmd package resolve-activity --brief -a android.intent.action.MAIN -c android.intent.category.LAUNCHER com.android.documentsui | tr -d '\r' | tail -1)
                sh_ setprop waydroid.active_apps com.android.documentsui > /dev/null 2>&1 || true
                P0=$(cpids) T0=$(tombs) sclosed=0 sn=0
                while [ $sn -lt "${STRESS_CLOSES:-50}" ]; do
                    sn=$((sn + 1))
                    mark "stress-$sn"
                    # as lord-droid app launch does: asleep, SurfaceFlinger composes nothing and no window maps
                    sh_ cmd power wakeup > /dev/null 2>&1 || true
                    sh_ am start -W --windowingMode 5 -n "$DA" > "$RES/stress-start.txt" 2>&1 || true
                    i=0; while [ $i -lt 25 ] && ! since "stress-$sn" | grep -q 'creating toplevel task=.* app=com.android.documentsui'; do sleep 0.2; i=$((i + 1)); done
                    sleep 1.5   # LordOS maps the new window and gives it the focus; ❖Q closes the focused one
                    timeout -k 5 20 python3 -I "$UI" "$LSOCK" combo:125+16 >/dev/null 2>&1 || true
                    i=0; while [ $i -lt 15 ] && sh_ am stack list | tr -d '\r' | grep -q ': com\.android\.documentsui/'; do sleep 0.2; i=$((i + 1)); done
                    if [ $i -lt 15 ]; then sclosed=$((sclosed + 1))
                    else   # not closed: start the next round from no task, as a fresh window is what takes the focus
                        for t in $(sh_ am stack list | tr -d '\r' | sed -n 's/.*taskId=\([0-9]*\): com\.android\.documentsui\/.*/\1/p'); do
                            sh_ am stack remove "$t" > /dev/null 2>&1 || true
                        done
                        sleep 1
                    fi
                done
                sh_ am force-stop com.android.documentsui > /dev/null 2>&1 || true
                P1=$(cpids) T1=$(tombs)
                since "stress-1" > "$RES/logcat-stress.txt" 2>/dev/null || true
                if [ -n "$P0" ] && [ "$P0" = "$P1" ] && [ "${T0:-0}" = "${T1:-0}" ] && [ "$sclosed" = "$sn" ]; then
                    log "PASS host close x$sn in a loop: all closed, composer stayed up ($P1), no tombstone"
                else
                    log "FAIL host close x$sn in a loop: $sclosed closed; before: $P0 tombstones ${T0:-?}; after: $P1 tombstones ${T1:-?}"
                    sh_ logcat -d -b crash | tail -20 | sed 's/^/  crash: /' | tee -a "$RES/summary.txt" || true
                fi
            else log "SKIP host close: no LordOS session to drive (remote.sock)"; fi
            # Long drags from LordOS (LordOS QA 2026-12-14, RZ-1 and RZ-2 on 24.0 build 16): Android 17 animates a
            # task resize, and the window used to pass those frames to LordOS, which answered with them; drags ended
            # short with both sides agreeing on the wrong size, and at rest the sides could cycle a pixel apart
            # (hardware/waydroid 0021 on 24.0). Three drags of the window's top-left corner, each a stream of 48 pointer
            # events at 60 Hz, on an app with a transparent first activity (WindowProbe, as VLC) and a plain one
            # (DocumentsUI): the host must ask for a new size, the task and the LordOS
            # window must end at exactly that size, and nothing may change in the 20 s after.
            dtask() {   # <affinity regex> -> "id mode left top right bottom" of that app's task
                sh_ dumpsys activity activities > "$RES/activities-drag.txt" 2>/dev/null || true
                awk -v a="$1" '/^ *\* Task\{/ { t = ($0 ~ ("(A=[0-9]+:|I=)" a "[ }/]")); if (t) { id = $0; sub(/.*Task\{[0-9a-f]* #/, "", id); sub(/ .*/, "", id)
                        m = ($0 ~ /mode=freeform/) ? "freeform" : "other" } }
                    t && /mBounds=Rect\(/ { b = $0; sub(/.*mBounds=Rect\(/, "", b); sub(/\).*/, "", b); gsub(/ - /, " ", b); gsub(/[^0-9-]+/, " ", b); print id, m, b; exit }' \
                    "$RES/activities-drag.txt"
            }
            drag_case() {   # <package> <affinity regex> <label>
                dpkg_=$1 daff=$2 dlab=$3
                for p in org.lordos.test.windowprobe com.android.documentsui org.fdroid.fdroid org.videolan.vlc; do sh_ am force-stop $p > /dev/null 2>&1 || true; done
                sleep 4
                "$LD" app "$U" launch "$dpkg_" > "$RES/drag-$dlab.txt" 2>&1 || true
                sleep 8
                # a viewer on the session makes it draw, and so map and size the new window (it may restore a size
                # it remembers for the app) before anything is measured
                timeout -k 5 30 python3 -I "$UI" "$LSOCK" wait:6 > /dev/null 2>&1 || true
                # the window settles first (the session may still size a new window): the same size twice, 4 s apart
                dprev=
                for _ in 1 2 3 4 5 6; do
                    set -- $(dtask "$daff") x x 0 0 0 0
                    [ "$*" = "$dprev" ] && break; dprev="$*"; sleep 4
                done
                did=$1 dw=$(( $5 - $3 )) dh=$(( $6 - $4 ))
                if [ "$2" != freeform ] || [ "$dw" -le 0 ]; then log "FAIL drag resize ($dlab): no freeform task ($*)"; return 0; fi
                dbad=0 dnotes= dpx= dpy=
                dn=0
                # the three changes add up to nothing, so the app's size the session remembers stays put run after
                # run; the second is a long stream (150 events, 2.5 s)
                for dd in -150,-100,48 200,120,150 -50,-20,48; do
                    ddx=${dd%%,*} ddy=${dd#*,} dst=${ddy#*,} ddy=${ddy%,*} dn=$((dn + 1))
                    # the size it has now (the session may have given the new window a size it remembers)
                    set -- $(dtask "$daff") x x 0 0 0 0; dw=$(( $5 - $3 )) dh=$(( $6 - $4 ))
                    mark "drag$dlab"
                    # the focused window (the app's) is found by its title bar's buttons before each drag
                    dout=$(timeout -k 5 90 python3 -I "$UI" "$LSOCK" "dragtl:$ddx,$ddy,$dst,60,$RES/drag-$dlab-$dn.png" 2>&1 | tail -1)
                    case "$dout" in *"window corner"*) ;; *) dbad=$((dbad + 1)); dnotes="$dnotes [$ddx,$ddy: $dout]"; continue ;; esac
                    # the corner it found and the change it asked for (a growing drag is cut short below the top bar)
                    set -- $(echo "$dout" | sed -n 's/.*window corner \(-*[0-9]*\),\(-*[0-9]*\) grows by \(-*[0-9]*\),\(-*[0-9]*\).*/\1 \2 \3 \4/p') 0 0 0 0
                    dcx=$1 dcy=$2 ddx=$3 ddy=$4
                    # measured on the screen, not from the composer: the corner moved by the last drag's size change
                    dcorner=ok
                    [ -n "$dpx" ] && { [ "$dcx" = "$dpx" ] && [ "$dcy" = "$dpy" ] || dcorner="corner $dcx,$dcy, expected $dpx,$dpy"; }
                    sleep 4
                    mark "dragrest$dlab"
                    set -- $(dtask "$daff") x x 0 0 0 0; dsz1="$(( $5 - $3 ))x$(( $6 - $4 ))"
                    sleep 20
                    set -- $(dtask "$daff") x x 0 0 0 0; dsz2="$(( $5 - $3 ))x$(( $6 - $4 ))"
                    since "drag$dlab" > "$RES/logcat-drag-$dlab-$dn.txt" 2>/dev/null || true
                    since "dragrest$dlab" > "$RES/logcat-dragrest-$dlab-$dn.txt" 2>/dev/null || true
                    dask=$(grep -o "hwcomposer: task $did: the host asked for [0-9]*x[0-9]*" "$RES/logcat-drag-$dlab-$dn.txt" | tail -1 | sed 's/.* //')
                    dwin=$(grep -o "hwcomposer: task $did: window [0-9]*x[0-9]*" "$RES/logcat-drag-$dlab-$dn.txt" | tail -1 | sed 's/.* //')
                    dlate=$(grep -c "hwcomposer: task $did: \(the host asked for\|window \)" "$RES/logcat-dragrest-$dlab-$dn.txt" || true)
                    # the drag reached Android: the host asked for a new size (the top bar may stop a growing window
                    # short of the pointer's way, so how far is not checked)
                    # and the host asked for exactly the pointer's way: the old size plus the drag
                    dwant="$(( dw + ddx ))x$(( dh + ddy ))"
                    dnotes="$dnotes [$ddx,$ddy in $dst events: from ${dw}x${dh}, pointer's way $dwant, asked ${dask:-none}, task $dsz1 then $dsz2, window ${dwin:-none}, changes at rest ${dlate:-?}, $dcorner]"
                    echo "  drag $dlab $dd: $dout" | tee -a "$RES/summary.txt"
                    if [ "$dask" = "$dwant" ] && [ "$dsz1" = "$dask" ] && [ "$dsz2" = "$dask" ] && [ "$dwin" = "$dask" ] && [ "${dlate:-1}" = 0 ] && [ "$dcorner" = ok ]; then :
                    else dbad=$((dbad + 1)); fi
                    # where the next drag must find the corner: the right and bottom edges stay
                    dpx=$(( dcx - (${dsz2%x*} - dw) )) dpy=$(( dcy - (${dsz2#*x} - dh) ))
                done
                sh_ am force-stop "$dpkg_" > /dev/null 2>&1 || true
                if [ "$dbad" = 0 ]; then log "PASS drag resize ($dlab): 3 drags at 60 Hz (48, 150 and 48 pointer events), each exactly the pointer's way on both sides and still for 20 s, the corner where the sizes put it;$dnotes"
                else log "FAIL drag resize ($dlab): $dbad of 3 drags not exact or not still;$dnotes"; fi
            }
            if [ -f "$UI" ] && [ -S "$LSOCK" ]; then
                if sh_ pm path org.lordos.test.windowprobe > /dev/null 2>&1; then drag_case org.lordos.test.windowprobe 'org\.lordos\.test\.windowprobe' transparent
                else log "SKIP drag resize (transparent): needs WindowProbe.apk here"; fi
                drag_case com.android.documentsui 'com\.android\.documentsui' plain
                # VLC itself, the app QA's long drags ended short with (RZ-1): a release gate for Android 17
                # (F-Droid's org.videolan.vlc 3.7.2, fetched and checked against the signed index with
                # lordos-bridge-store download, as Nivel and NewPipe)
                if [ -f "$HERE/org.videolan.vlc-13070208.apk" ]; then
                    as_person cat "$HERE/org.videolan.vlc-13070208.apk" | "$LD" shell "$U" 'cat > /data/local/tmp/t.apk'
                    sh_ pm install -r /data/local/tmp/t.apk > "$RES/install-org.videolan.vlc.txt" 2>&1 || true
                    drag_case org.videolan.vlc 'org\.videolan\.vlc' vlc
                else log "SKIP drag resize (vlc): org.videolan.vlc-13070208.apk not given"; fi
            else log "SKIP drag resize: no LordOS session to drive (remote.sock)"; fi
            # Nivel (a SurfaceView, RGB_565) and NewPipe crashed the composer on launch: update_shm_buffer_default read
            # 2-byte pixels as 4 and ran past the buffer (hwcomposer 0011). Each must open with the composer up.
            for app in org.woheller69.level:org.woheller69.level-35 org.schabi.newpipe:org.schabi.newpipe-1017; do
                pkg=${app%%:*} apk=${app#*:}.apk
                if [ ! -f "$HERE/$apk" ]; then log "SKIP $pkg: $apk not given"; continue; fi
                as_person cat "$HERE/$apk" | "$LD" shell "$U" 'cat > /data/local/tmp/t.apk'
                sh_ pm install -r /data/local/tmp/t.apk > "$RES/install-$pkg.txt" 2>&1 || true
                P0=$(cpids) T0=$(tombs)
                "$LD" app "$U" launch "$pkg" > "$RES/start-$pkg.txt" 2>&1 || true
                sleep 12
                lshot "$pkg"
                P1=$(cpids) T1=$(tombs)
                if [ -n "$P0" ] && [ "$P0" = "$P1" ] && [ "${T0:-0}" = "${T1:-0}" ] && [ -n "$(sh_ pidof "$pkg")" ]; then
                    log "PASS $pkg: opened, composer stayed up ($P1)"
                else
                    log "FAIL $pkg: composer restarted or the app is not running (before: $P0 tombstones ${T0:-?}; after: $P1 tombstones ${T1:-?})"
                    sh_ logcat -d -b crash | tail -20 | sed 's/^/  crash: /' | tee -a "$RES/summary.txt" || true
                fi
                sh_ am force-stop "$pkg" > /dev/null 2>&1 || true
            done
            # Level repaints all the time: the composer's connection was ended every 75-140 s with "wl_display error
            # 2: no memory" (lord-server caps a wl_region at 16384 add/subtract requests, and the composer refilled
            # one region every frame; hwcomposer 0013), and the window came back under a new id and took the focus
            # (LordOS QA 2026-12-13, N-3). Five minutes of Level in front: no display error, no reconnect, its window
            # made once, and lord-server's fds for this session bounded. LEVEL_SECS shortens it (tests of this script).
            if [ -f "$HERE/org.woheller69.level-35.apk" ]; then
                LSV=$(pgrep -u "$PERSON" -x lord-server | head -1)
                F0=$( [ -n "$LSV" ] && ls "/proc/$LSV/fd" | wc -l || echo 0)
                sh_ logcat -c > /dev/null 2>&1 || true
                "$LD" app "$U" launch org.woheller69.level > "$RES/level-long.txt" 2>&1 || true
                sleep "${LEVEL_SECS:-300}"
                sh_ logcat -d -s hwcomposer:V wayland-hwc:V > "$RES/logcat-level-long.txt" 2>/dev/null || true
                F1=$( [ -n "$LSV" ] && ls "/proc/$LSV/fd" | wc -l || echo 0)
                NM=$(grep -c 'error 2: no memory' "$RES/logcat-level-long.txt" || true)
                RC=$(grep -c 'rebound wayland globals\|Wayland client was disconnected' "$RES/logcat-level-long.txt" || true)
                TL=$(grep -c 'creating toplevel task=.* app=org.woheller69.level' "$RES/logcat-level-long.txt" || true)
                MADE=$(sed -n 's/.*get_wl_buffer: \([0-9]*\) wl_buffers created.*/\1/p' "$RES/logcat-level-long.txt" | tail -1)
                if [ "$NM" = 0 ] && [ "$RC" = 0 ] && [ "$TL" -le 1 ] && [ $((F1 - F0)) -lt 32 ]; then
                    log "PASS level ${LEVEL_SECS:-300} s: no display error or reconnect, window made once ($TL), lord-server fds $F0 -> $F1, ${MADE:-?} wl_buffers made"
                else log "FAIL level ${LEVEL_SECS:-300} s: no-memory errors $NM, reconnects $RC, windows made $TL, lord-server fds $F0 -> $F1"; fi
                sh_ am force-stop org.woheller69.level > /dev/null 2>&1 || true
            fi
            # A busy compositor must not break Android's windows: with 6-7 windows on a GPU-less VM lord-server paints
            # 300-400 ms per frame without reading, the hwcomposer's socket filled, and the EAGAIN was fatal: every
            # window recreated with a new id, or none served any more (LordOS QA B9; external/wayland 0001, hwcomposer
            # 0012). Open 7 apps while the session's compositor is stopped for 2 s four times; then the hwcomposer must
            # not have hit a send error or reconnected, and one more app must still get its window.
            LS=$(pgrep -u "$PERSON" -x lord-server | head -1)
            if [ -n "$LS" ]; then
                APPS=$(sh_ cmd package query-activities --brief -a android.intent.action.MAIN -c android.intent.category.LAUNCHER \
                    | tr -d '\r' | sed -n 's|/.*||p' | grep -vE '^(org\.lordos\.|com\.android\.settings$)' | sort -u | head -7)
                TL0=$(sh_ logcat -d | grep -c 'creating toplevel' || true)
                # earlier cases (Level 300 s) may have reconnected already: count only what this case adds
                mark busy
                ( for n in 1 2 3 4; do kill -STOP "$LS"; sleep 2; kill -CONT "$LS"; sleep 1; done ) &
                for pkg in $APPS; do "$LD" app "$U" launch "$pkg" >> "$RES/busy.txt" 2>&1 & sleep 1; done
                wait
                kill -CONT "$LS" 2>/dev/null || true
                sleep 8
                "$LD" app "$U" launch com.android.settings >> "$RES/busy.txt" 2>&1 || true
                sleep 8
                sh_ logcat -d > "$RES/logcat-busy.txt" 2>/dev/null || true
                since busy > "$RES/logcat-busy-case.txt" 2>/dev/null || true
                ERR=$(grep -cE 'Error sending request|Wayland client was disconnected|rebound wayland globals|display in error' "$RES/logcat-busy-case.txt" || true)
                TL1=$(grep -c 'creating toplevel' "$RES/logcat-busy.txt" || true)
                if [ "${ERR:-0}" = 0 ] && [ "${TL1:-0}" -gt "${TL0:-0}" ]; then
                    log "PASS busy compositor: $(echo $APPS | wc -w) apps opened under a stopped compositor, no send error or reconnect, windows still made ($TL0 -> $TL1 toplevels)"
                else
                    log "FAIL busy compositor: $ERR send errors/reconnects, toplevels $TL0 -> $TL1"
                    grep -E 'Error sending request|disconnected|rebound|display in error' "$RES/logcat-busy-case.txt" | head -5 | sed 's/^/  wl: /' | tee -a "$RES/summary.txt" || true
                fi
                for pkg in $APPS; do sh_ am force-stop "$pkg" > /dev/null 2>&1 || true; done
            else log "SKIP busy compositor: no lord-server of $PERSON (headless session) on this VM"; fi
            # The cached-apps freezer must stay off whatever is asked of it: BINDER_FREEZE compares Android's pid with
            # host pids, and froze the host process of the same number (surfaceflinger in QA run 1; frameworks/base
            # 0002). Turn it on every way Android offers, put apps in the background past the freezer's debounce,
            # and nothing may be frozen: use_freezer stays false and the kernel logs no new frozen binder process.
            fz() { dmesg | grep -c 'frozen process or thread' || true; }
            FZ0=$(fz)
            sh_ settings put global cached_apps_freezer enabled > /dev/null 2>&1 || true
            sh_ device_config put activity_manager_native_boot use_freezer true > /dev/null 2>&1 || true
            for pkg in com.android.documentsui org.fdroid.fdroid com.android.settings; do
                "$LD" app "$U" launch "$pkg" >> "$RES/freezer.txt" 2>&1 || true; sleep 4
            done
            sh_ input keyevent KEYCODE_HOME > /dev/null 2>&1 || true
            sleep 25
            UF=$(sh_ dumpsys activity | tr -d '\r' | sed -n 's/^ *use_freezer=//p' | head -1)
            FZ1=$(fz)
            if [ "$UF" = false ] && [ "$FZ0" = "$FZ1" ]; then log "PASS freezer: off although enabled in Settings and DeviceConfig; no frozen binder process"
            else log "FAIL freezer: use_freezer=${UF:-?}, kernel frozen-binder lines $FZ0 -> $FZ1"; fi
            sh_ settings delete global cached_apps_freezer > /dev/null 2>&1 || true
            sh_ device_config delete activity_manager_native_boot use_freezer > /dev/null 2>&1 || true
            # After a composer crash the next window opened larger than the screen (hwcomposer 0011: the fit waits
            # for the restarted composer's display size and task HAL). Kill the composer, let Android bring its
            # display back, open DocumentsUI, and its freeform bounds must stay inside the display and under 90 % of it.
            HWC=$(cpids | tr ' ' '\n' | sed -n 's/^hwc=//p' | head -1)
            ntomb() { sh_ 'ls /data/tombstones 2>/dev/null | grep -c "^tombstone_[0-9]*$"' | tr -d '\r'; }
            if [ -n "$HWC" ]; then
                TC0=$(ntomb)
                sh_ kill -SEGV "$HWC" > /dev/null 2>&1 || true
                n=0; until [ "$(sh_ getprop sys.boot_completed | tr -d '\r')" = 1 ] && [ -n "$(cpids | grep -o 'hwc=[0-9]*')" ] \
                    && [ "$(cpids | sed -n 's/.*hwc=\([0-9]*\).*/\1/p')" != "$HWC" ] || [ $n -ge 60 ]; do n=$((n + 2)); sleep 2; done
                # surfaceflinger restarts with the composer and system_server with it, while sys.boot_completed stays
                # 1: wait for PackageManager too, and launch again while DocumentsUI has no task yet (a launch during
                # the restart answers "no launcher activity")
                n=0; until sh_ service check package | grep -q ': found' || [ $n -ge 60 ]; do n=$((n + 2)); sleep 2; done
                sleep 15
                for try in 1 2 3; do
                    sh_ cmd power wakeup > /dev/null 2>&1 || true
                    "$LD" app "$U" launch com.android.documentsui >> "$RES/after-crash.txt" 2>&1 || true
                    sleep 10
                    sh_ dumpsys activity activities | grep -q 'Task{.*com\.android\.documentsui' && break
                    echo "after-crash launch $try: no DocumentsUI task yet" >> "$RES/after-crash.txt"
                done
                lshot after-crash
                sh_ dumpsys activity activities > "$RES/activities-after-crash.txt" || true
                DS=$(sh_ wm size | tr -d '\r' | sed -n 's/.*size: \([0-9]*\)x\([0-9]*\).*/\1 \2/p' | tail -1)
                B=$(grep -A3 -E '^ *\* Task\{.*com\.android\.documentsui.*mode=freeform' "$RES/activities-after-crash.txt" | grep -o 'mBounds=Rect([^)]*)' | head -1 \
                    | sed 's/mBounds=Rect(//; s/)//; s/ - /,/; s/, /,/g')
                echo "$DS $B" | awk -F'[ ,]' '{ if (NF < 6 || $1 == "") { print "FAIL after composer crash: no DocumentsUI freeform window (" $0 ")"; exit }
                    w = $5 - $3; h = $6 - $4
                    if ($3 < 0 || $4 < 0 || $5 > $1 || $6 > $2 || w * 10 > $1 * 9 || h * 10 > $2 * 9)
                        print "FAIL after composer crash: window " w "x" h " at " $3 "," $4 " on a " $1 "x" $2 " display"
                    else print "PASS after composer crash: window " w "x" h " inside the " $1 "x" $2 " display" }' | while read -r line; do log "$line"; done
                sh_ logcat -d | grep -E 'fit waits|asking for|first frame' | tail -4 | sed 's/^/  fit: /' | tee -a "$RES/summary.txt" || true
                # the kill above makes one tombstone; a second one is the restarted composer (or another process)
                # crashing on its own (VM 155, r15d: xdg_toplevel_handle_configure 0.6 s after the provoked crash)
                TC1=$(ntomb)
                if [ -n "$TC0" ] && [ -n "$TC1" ] && [ "$TC1" -le $((TC0 + 1)) ]; then
                    log "PASS after composer crash: only the provoked crash ($TC0 -> $TC1 tombstones)"
                else log "FAIL after composer crash: another crash besides the provoked one (${TC0:-?} -> ${TC1:-?} tombstones)"; fi
            else log "FAIL after composer crash: no composer pid"; fi
        fi
        grep -iE 'UnknownHost|ENETUNREACH|Network is unreachable|SSLHandshake' "$RES/logcat-fdroid.txt" | head -3 | sed 's/^/  fdroid net error: /' | tee -a "$RES/summary.txt"
        grep -icE 'index.*(update|download)|IndexV[12]|RepoUpdate|Downloading' "$RES/logcat-fdroid.txt" | sed 's/^/  fdroid index log lines: /' | tee -a "$RES/summary.txt"
    else log "FAIL F-Droid: pm install"; fi
fi

# microG (M1, docs/proto/microg-eval.md): the gate property as lord-droid wrote it, that nothing inside Android can
# change it, and what PackageManager reports to apps for microG's packages
MG_REAL=9bd06727e62796c0130eb6dab39b73157451582cbd138e86c468acc395d14165
MG_FAKE=f0fd6c5b410f25cb25c3b53346c8972fae30f8ee7411df910480ad6b2d60db83
microg_check() {
    local want got lbl f p line b
    want=0; [ -n "$MICROG" ] && want=1
    got=$(sh_ getprop ro.lordos.microg | tr -d '\r')
    lbl=$(sh_ getprop -Z ro.lordos.microg | tr -d '\r')
    if [ "$got" = "$want" ]; then log "PASS microG gate: ro.lordos.microg=$got (label ${lbl:-none})"
    else log "FAIL microG gate: ro.lordos.microg='$got', expected $want (label ${lbl:-none})"; fi
    grep -h "ro.lordos.microg" "$RES/lord-droid.log" "$RES/logcat-live.txt" 2>/dev/null | grep -i "permission\|denied" | head -3 \
        | sed 's/^/  init: /' | tee -a "$RES/summary.txt" || true
    # root inside Android tries to change it (a ro. key is set once, by init), then an app's uid and the shell's, from
    # the host with nsenter (the image has no su): they must not change it, nor set a ro. key nobody set
    sh_ setprop ro.lordos.microg $((1 - want)) > /dev/null 2>&1 || true
    got=$(sh_ getprop ro.lordos.microg | tr -d '\r')
    if [ "$got" = "$want" ]; then log "PASS microG gate: root in Android cannot change it"
    else log "FAIL microG gate: root in Android changed it to '$got'"; fi
    IP=$(sed -n 's/^pid=//p' "/run/lordos-android/$U/state" 2>/dev/null || true)
    if [ -n "$IP" ]; then
        for p in 10999 2000; do
            nsenter -t "$IP" -a -S "$p" -G "$p" /system/bin/setprop ro.lordos.microg $((1 - want)) > /dev/null 2>&1 || true
            got=$(sh_ getprop ro.lordos.microg | tr -d '\r')
            if [ "$got" = "$want" ]; then log "PASS microG gate: uid $p cannot change it"
            else log "FAIL microG gate: uid $p changed it to '$got'"; fi
        done
        nsenter -t "$IP" -a -S 10999 -G 10999 /system/bin/setprop ro.lordos.forgetest 1 > /dev/null 2>&1 || true
        got=$(sh_ getprop ro.lordos.forgetest | tr -d '\r')
        if [ -z "$got" ]; then log "PASS microG gate: an app uid cannot set an unset ro. key either"
        else log "  info: an app uid set an unset ro. key ('$got'): lord-droid writing the gate on every start is what protects it"; fi
    else log "FAIL microG gate: no container pid for the uid checks"; fi
    [ -n "$MGCHECK" ] || return 0
    for f in com.google.android.gsf-8.apk com.android.vending-84022636.apk com.google.android.gms-252432036.apk sigprobe.dex; do
        as_person test -f "$HERE/microg/$f" || { log "FAIL microG: $HERE/microg/$f missing"; return 0; }
    done
    for f in com.google.android.gsf-8.apk com.android.vending-84022636.apk com.google.android.gms-252432036.apk; do
        as_person cat "$HERE/microg/$f" | "$LD" shell "$U" "cat > /data/local/tmp/$f"
        # GsfProxy targets an old SDK that Android 14+ refuses: allowed here only (a test of the allowlist, rule 2)
        b=; case $f in com.google.android.gsf-*) b=--bypass-low-target-sdk-block ;; esac
        if sh_ pm install -r $b "/data/local/tmp/$f" | grep -q Success; then log "PASS microG: installed $f"
        else log "FAIL microG: pm install $f"; fi
        sh_ rm -f "/data/local/tmp/$f"
    done
    as_person cat "$HERE/microg/sigprobe.dex" | "$LD" shell "$U" 'cat > /data/local/tmp/sigprobe.dex && chmod 0644 /data/local/tmp/sigprobe.dex'
    # PackageManager's answer is the same for every caller (the spoofing doesn't look at who asks): asked as root here,
    # with app_process (lord-droid shell joins its arguments into one sh -c); its errors are kept in the file too
    # (nsenter gives the host's environment: Android's own, BOOTCLASSPATH and the rest, comes from system_server's)
    "$LD" shell "$U" "for v in \$(tr '\\0' '\\n' < /proc/\$(pidof system_server)/environ); do export \"\$v\"; done; CLASSPATH=/data/local/tmp/sigprobe.dex app_process /system/bin SigProbe com.google.android.gms com.android.vending com.google.android.gsf" \
        < /dev/null 2>&1 | tr -d '\r' > "$RES/microg-sigprobe.txt" || true
    sed 's/^/  sigprobe: /' "$RES/microg-sigprobe.txt" | tee -a "$RES/summary.txt"
    for p in com.google.android.gms com.android.vending; do
        line=$(grep "^$p " "$RES/microg-sigprobe.txt" || true)
        case "$MGCHECK:$line" in
            "yes:$p $MG_FAKE $MG_FAKE") log "PASS microG spoof: $p reported with Google's certificate" ;;
            "no:$p $MG_REAL $MG_REAL") log "PASS microG refused: $p reported with its own certificate" ;;
            *) log "FAIL microG $p: expected spoof=$MGCHECK, got '$line'" ;;
        esac
    done
    line=$(grep "^com.google.android.gsf " "$RES/microg-sigprobe.txt" || true)
    case "$line" in
        "com.google.android.gsf $MG_REAL $MG_REAL") log "PASS microG refused: com.google.android.gsf (microG's key, not on the allowlist) keeps its own certificate" ;;
        *) log "FAIL microG gsf: '$line'" ;;
    esac
    # the same package name with another certificate (microg/vending-othercert.apk: Companion re-signed with a throwaway
    # key): never reported as Google's, whatever the gate (framework rule 3: microG's real certificate only)
    if as_person test -f "$HERE/microg/vending-othercert.apk"; then
        sh_ pm uninstall com.android.vending > /dev/null 2>&1 || true
        as_person cat "$HERE/microg/vending-othercert.apk" | "$LD" shell "$U" "cat > /data/local/tmp/oc.apk"
        sh_ pm install -r /data/local/tmp/oc.apk > "$RES/microg-othercert-install.txt" 2>&1 || true
        if grep -q Success "$RES/microg-othercert-install.txt"; then
            "$LD" shell "$U" "for v in \$(tr '\\0' '\\n' < /proc/\$(pidof system_server)/environ); do export \"\$v\"; done; CLASSPATH=/data/local/tmp/sigprobe.dex app_process /system/bin SigProbe com.android.vending" \
                < /dev/null 2>&1 | tr -d '\r' > "$RES/microg-othercert.txt" || true
            sed 's/^/  sigprobe (other cert): /' "$RES/microg-othercert.txt" | tee -a "$RES/summary.txt"
            line=$(grep "^com.android.vending " "$RES/microg-othercert.txt" || true)
            case "$line" in
                "com.android.vending $MG_FAKE"*|"com.android.vending $MG_REAL"*|"") log "FAIL microG other cert: '$line'" ;;
                *) log "PASS microG refused: com.android.vending signed by another key keeps that key" ;;
            esac
        else log "FAIL microG other cert: the re-signed APK didn't install ($(head -1 "$RES/microg-othercert-install.txt"))"; fi
        sh_ rm -f /data/local/tmp/oc.apk
    fi
}
# microG's push path, as far as it goes without an FCM sender: check-in with Google, then the MCS connection
microg_push() {
    # `content` is an app_process program: it needs Android's own environment (system_server's), as SigProbe does
    E="for v in \$(tr '\\0' '\\n' < /proc/\$(pidof system_server)/environ); do export \"\$v\"; done;"
    { "$LD" shell "$U" "$E content update --uri content://com.google.android.gms.microg.settings/check-in --bind checkin_enable_service:b:true" 2>&1
      "$LD" shell "$U" "$E content update --uri content://com.google.android.gms.microg.settings/gcm --bind gcm_enable_mcs_service:b:true" 2>&1
      "$LD" shell "$U" "$E content query --uri content://com.google.android.gms.microg.settings/check-in --projection checkin_enable_service" 2>&1
      "$LD" shell "$U" "$E content query --uri content://com.google.android.gms.microg.settings/gcm --projection gcm_enable_mcs_service" 2>&1
      "$LD" shell "$U" "am broadcast -a android.server.checkin.CHECKIN -n com.google.android.gms/org.microg.gms.checkin.TriggerReceiver" 2>&1
    } < /dev/null > "$RES/microg-push-setup.txt"
    sed 's/^/  push setup: /' "$RES/microg-push-setup.txt" | tee -a "$RES/summary.txt"
    local i=0 got=""
    while [ $i -lt 300 ]; do
        got=$(sh_ logcat -d -s GmsCheckinSvc:D | grep -o 'Checked in as [0-9a-f]*' | tail -1)
        [ -n "$got" ] && break
        sleep 2; i=$((i + 2))
    done
    if [ -n "$got" ]; then log "PASS microG push: Google check-in done (an Android ID was given)"; else log "FAIL microG push: no check-in in 300 s"; fi
    i=0; got=""
    while [ $i -lt 300 ]; do
        got=$(sh_ logcat -d -s GmsGcmMcsSvc:D | grep -iE 'Logged in|HeartbeatAck' | tail -1)
        [ -n "$got" ] && break
        sleep 2; i=$((i + 2))
    done
    sh_ logcat -d -s GmsGcmMcsSvc:D GmsCheckinSvc:D GmsCheckinClient:D | tail -40 > "$RES/microg-push.txt" 2>&1 || true
    if [ -n "$got" ]; then log "PASS microG push: the MCS connection to Google's push servers is up ($got)"; else log "FAIL microG push: no MCS connection in 300 s"; fi
}
if [ -n "$MICROG$MGCHECK" ]; then microg_check; fi
if [ -n "$MGPUSH" ] && [ -n "$MICROG" ]; then microg_push; fi

# RAM idle: container cgroup after 60 s of quiet
sleep 60
"$LD" status "$U" > "$RES/status.txt" 2>&1 || true
MEM=$(systemctl show -p MemoryCurrent --value "lordos-android-$U.service")
log "RAM idle: $((MEM / 1048576)) MiB (service cgroup memory.current, 60 s after checks)"
sh_ dumpsys meminfo | sed -n '/Total RAM/,/Lost RAM/p' > "$RES/meminfo.txt" || true
"$LD" logs "$U" > "$RES/lord-droid.log" 2>&1 || true
true   # logcat, logs and crash files: collect_diag (finish)
log "checks done"
# A failed check fails the run (the exit trap still restores Waydroid's images and /data and hands over the results)
NFAIL=$(grep -c ' FAIL ' "$RES/summary.txt" || true)
if [ "${NFAIL:-0}" -gt 0 ]; then log "RESULT: $NFAIL check(s) failed"; exit 1; fi
log "RESULT: all checks passed"
