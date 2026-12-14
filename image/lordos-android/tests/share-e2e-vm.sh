#!/bin/sh
# share-e2e-vm.sh — TEST VM ONLY, TEST — not for release. Share e2e session (docs/proto/android-share-dnd.md):
# boot the TEST image (boot-check.sh --keep, first boot), start again on the same /data (packages.list now exists,
# ~/Android shared), run (a)-(f) with ShareProbe, then restore as boot-check.sh restore() does.
# Run as root from the test folder that holds boot-check.sh, the TEST images, lord-droid-wm, waydroid-shim,
# ShareProbe.apk and drop.png, inside flock /tmp/lbr-droid.lock:
#   flock /tmp/lbr-droid.lock sh share-e2e-vm.sh <uid>
# (d) also fails when the probe handles the drop more than once or any read of it fails, and (d2) when the dropped
# copy is still there after the read.
set -u
U=${1:?usage: share-e2e-vm.sh <uid>}
P=$(getent passwd "$U" | cut -d: -f1) H=$(getent passwd "$U" | cut -d: -f6)
[ -n "$P" ] && [ -d "$H" ] || { echo "no person with uid $U" >&2; exit 2; }
A=/var/lib/lordos/android D=$A/$U IMG=$A/images SAVE=$A/images.waydroid-saved
LD=${LORD_DROID:-/usr/local/sbin/lord-droid-image} WM=${LORD_DROID_WM:-$(pwd)/lord-droid-wm}
HERE=$(pwd)
STAMP=$(date +%Y%m%d-%H%M%S)
R=$(mktemp -d /var/tmp/share-e2e.XXXXXX)
UI=/usr/local/lib/lordos-android-test/lordos-ui.py LSOCK=/run/user/$U/lordos/remote.sock
PKG=org.lordos.test.shareprobe
as_person() { runuser -u "$P" -- "$@"; }
log() { echo "$(date '+%F %T') $*" | tee -a "$R/summary.txt"; }
say() { p=${1:-}; while IFS= read -r l; do printf '   %s%s\n' "$p" "$l"; done | tee -a "$R/summary.txt"; }
coord() { echo "$(date) share-e2e-vm: $*" | as_person sh -c 'cat >> "$1"' _ "$H/COORD-droid.txt"; }
ash() { "$LD" shell "$U" "$@" 2>&1; }
lshot() { timeout -k 5 30 python3 -I "$UI" "$LSOCK" wait:2 "grab:$R/lordos-$1.png" >/dev/null 2>&1 && log "LordOS screenshot lordos-$1.png"; }
ashot() { timeout -k 5 20 "$LD" shell "$U" 'screencap -p' > "$R/android-$1.png" 2>/dev/null && [ -s "$R/android-$1.png" ] && log "Android screenshot android-$1.png"; }
probe_log() { ash logcat -d -s ShareProbe:V | grep -v '^-----'; }
unleak() { findmnt -rn -o TARGET | awk -v p="$1/" 'index($0, p) == 1' | sort -r | while read -r t; do umount -l "$t" && log "unmounted a leaked mount: $t"; done; }

[ ! -e "$H/COORD-droid-busy" ] || { echo "COORD-droid-busy exists; not touching Android" >&2; exit 3; }
WAS=$(systemctl show -p ExecStart --value "lordos-android-$U.service" | sed -n 's/.*argv\[\]=\([^;]*\) ;.*/\1/p')
WAS_RUNNING=0 PREV_BIN= PREV_FLAGS=
if systemctl is-active -q "lordos-android-$U.service"; then
    WAS_RUNNING=1
    set -- $WAS; PREV_BIN=$1; shift 2; while [ $# -gt 1 ]; do PREV_FLAGS="$PREV_FLAGS $1"; shift; done
fi
log "was running: $( [ $WAS_RUNNING = 1 ] && echo "$PREV_BIN start$PREV_FLAGS $U" || echo nothing)"
HAD_ANDROID=0; [ -e "$H/Android" ] && HAD_ANDROID=1
[ $HAD_ANDROID = 0 ] || [ -z "$(ls -A "$H/Android")" ] || { log "~/Android is not empty; refusing (it would be emptied after)"; exit 3; }

restore() {
    set +e
    log "restore: stopping the TEST image"
    "$LD" stop "$U" >/dev/null 2>&1
    sleep 2
    unleak "$D/data"
    if findmnt -rn -o TARGET | grep -q "^$D/"; then
        log "FATAL: mounts left under $D; test /data NOT removed, Waydroid's NOT moved back (manual restore needed)"
        coord "FAILED restore: mounts left under $D; Waydroid /data still at data.waydroid-saved"
        return 1
    fi
    if [ -f "$SAVE/system.img" ]; then mv -f "$SAVE/system.img" "$SAVE/vendor.img" "$IMG/" && rmdir "$SAVE"; fi
    if [ -d "$D/data.waydroid-saved" ]; then
        if [ -e "$D/data.lordos-image-test" ]; then rm -rf "$D/data.lordos-image-test"; fi
        if [ -d "$D/data" ]; then mv -T "$D/data" "$D/data.lordos-image-test" || rm -rf "$D/data"; fi
        mv -T "$D/data.waydroid-saved" "$D/data"
    fi
    if [ $WAS_RUNNING = 1 ]; then "$PREV_BIN" start $PREV_FLAGS "$U" >/dev/null 2>&1; sleep 5; fi
    log "restored: images $(sha256sum "$IMG/system.img" | cut -c1-16) system ($(stat -c %s "$IMG/system.img") bytes); service $(systemctl is-active "lordos-android-$U.service")"
    if [ -d "$H/Android" ] && ! findmnt -rn -o TARGET | grep -q "^$H/Android"; then
        if [ $HAD_ANDROID = 0 ]; then as_person rm -rf "$H/Android" && log "removed the test ~/Android (there was none before)"
        else as_person find "$H/Android" -mindepth 1 -delete && log "emptied ~/Android again (it was empty before)"; fi
    fi
    coord "done: Waydroid images + /data restored$( [ $WAS_RUNNING = 1 ] && echo ", Android restarted as before: $PREV_BIN start$PREV_FLAGS $U" || echo "; Android left stopped, as it was")"
}
finish() {
    restore
    as_person sh -c 'mkdir -p "$1"' _ "$HERE/run-$STAMP"
    tar -C "$R" -cf - . | as_person sh -c 'tar -C "$1" -xf -' _ "$HERE/run-$STAMP"
    rm -rf "$R"
    echo "results in $HERE/run-$STAMP"
}
trap finish EXIT
trap 'exit 1' INT TERM

coord "share e2e rerun: booting the TEST image (boot-check.sh --keep), then restore"
LORD_DROID=$LD sh "$HERE/boot-check.sh" "$U" --keep --multiwin > "$R/boot-check.txt" 2>&1
log "boot-check rc=$? ($(grep -c PASS "$R/boot-check.txt") PASS, $(grep -c FAIL "$R/boot-check.txt") FAIL)"
if ! ash getprop sys.boot_completed | grep -q 1; then log "FAIL: the TEST image is not up"; exit 1; fi
log "== first boot: status (packages.list does not exist yet)"
"$LD" status "$U" 2>&1 | grep -E 'shared|launcher=' | say
"$LD" logs "$U" 2>/dev/null | grep -E '~/Android' | tail -1 | say "log: "
log "== second start on the same /data"
"$LD" stop "$U" > /dev/null 2>&1; sleep 3
"$LD" start --native-route --multiwin "$U" > /dev/null 2>&1
i=0; while [ $i -lt 180 ] && ! ash getprop sys.boot_completed | grep -q 1; do sleep 1; i=$((i + 1)); done
log "second boot_completed after ~${i}s"
"$LD" logs "$U" 2>/dev/null | grep -E '~/Android' | tail -1 | say "log: "
sleep 10

ash 'cat > /data/local/tmp/ShareProbe.apk' < "$HERE/ShareProbe.apk"
ash pm install -r /data/local/tmp/ShareProbe.apk | say "pm: "
ash appops set $PKG MANAGE_EXTERNAL_STORAGE allow
ash pm list packages -U | grep -E 'lordos|providers.media' | say

log "== status after the second start"
"$LD" status "$U" > "$R/status.txt" 2>&1; say < "$R/status.txt"
ash grep -E '^com.android.providers.media.module ' /data/system/packages.list | say "packages.list: "
ash 'grep -E "^(Uid|Gid|Groups)" /proc/$(pidof com.android.providers.media.module)/status' | say "MediaProvider "
ash ls -lnd /data/media/0/LordOS | say "inside Android: "
ash 'grep -E "LordOS" /proc/$(pidof com.android.providers.media.module)/mountinfo' | say "MediaProvider mountinfo: "

# (a) a host file, the person's and 0600, read by an app through /sdcard/LordOS
as_person sh -c 'umask 077; mkdir -p "$1/Android" && head -c 4096 /dev/urandom > "$1/Android/host-0600.bin" && chmod 0600 "$1/Android/host-0600.bin"' _ "$H"
h=$(sha256sum "$H/Android/host-0600.bin" | cut -d' ' -f1)
log "== (a) host ~/Android/host-0600.bin sha256 $h"
ls -ln "$H/Android/host-0600.bin" | say "host: "
ash logcat -c
ash am start -n $PKG/.ProbeActivity --es org.lordos.test.shareprobe.READ host-0600.bin > /dev/null; sleep 4
probe_log | grep 'fs read' | tee "$R/a.txt" | say
grep -q "sha256=$h" "$R/a.txt" && log "PASS (a): the app read the 0600 host file, sha256 matches" || log "FAIL (a)"

# (b) an app writes into /sdcard/LordOS: lands on the host as the person
log "== (b) the app writes /sdcard/LordOS/from-probe.txt"
ash am start -n $PKG/.ProbeActivity --es org.lordos.test.shareprobe.WRITE from-probe.txt > /dev/null; sleep 4
probe_log | grep 'fs write' | say
ls -ln "$H/Android/from-probe.txt" 2>&1 | say "host: "
[ -f "$H/Android/from-probe.txt" ] && sha256sum "$H/Android/from-probe.txt" | say "host sha256: "
ash sha256sum /storage/emulated/0/LordOS/from-probe.txt | say "Android sha256: "
[ "$(stat -c %u:%g "$H/Android/from-probe.txt" 2>/dev/null)" = "$U:$U" ] \
    && log "PASS (b): the app's write is the person's on the host ($(stat -c %u:%g:%a "$H/Android/from-probe.txt"))" || log "FAIL (b)"
ash ls -ln /data/media/0/LordOS | say "inside Android (lower fs): "
ash ls -ln /storage/emulated/0/LordOS | say "inside Android (/storage/emulated/0): "

# (c) share-targets lists the probe
T=$(as_person env LORD_DROID_PROG="$HERE/waydroid-shim" LORD_DROID_BIN="$LD" "$WM" share-targets image/png); rc=$?
printf '%s\n' "$T" | say "targets: "
printf '%s\n' "$T" | head -1 | grep -qx 'lordos-share-targets 1' && printf '%s\n' "$T" | grep -qx $PKG && [ $rc = 0 ] \
    && log "PASS (c): share-targets image/png lists $PKG (rc $rc)" || log "FAIL (c): rc $rc"

# (d) a drop handed to the probe's SEND screen (lord-server's drop, made here by hand, §9)
ID=$(head -c16 /dev/urandom | od -An -tx1 | tr -d ' \n')
as_person sh -c 'umask 077; d="$1/Android/From LordOS/$2"; mkdir -p "$d" && cp "$3" "$d/e2e picture.png" &&
    printf "lordos-share 1\nimage/png\te2e picture.png\n" > "$d/.lordos-share.tmp" && mv "$d/.lordos-share.tmp" "$d/.lordos-share"' _ "$H" "$ID" "$HERE/drop.png"
h=$(sha256sum "$HERE/drop.png" | cut -d' ' -f1)
log "== (d) drop $ID: e2e picture.png sha256 $h"
ash logcat -b all -c
as_person env LORD_DROID_PROG="$HERE/waydroid-shim" LORD_DROID_BIN="$LD" "$WM" share $PKG "$ID"; rc=$?
log "   lord-droid-wm share rc=$rc"
sleep 6
ash logcat -d -b all > "$R/logcat-d.txt"
probe_log | grep -E 'received|stream|done|recreated' | tee "$R/d.txt" | say
nrecv=$(grep -c 'ShareProbe: received' "$R/d.txt"); nerr=$(grep -c 'error=' "$R/d.txt")
if grep -q "sha256=$h" "$R/d.txt" && [ $rc = 0 ] && [ "$nrecv" = 1 ] && [ "$nerr" = 0 ] && grep -Eq 'received.*from=android-app://org\.lordos\.share([^.a-z]|$)' "$R/d.txt"; then
    log "PASS (d): rc 0, the probe got the drop once, from org.lordos.share, and read it (sha256 matches)"
else log "FAIL (d): rc $rc, handled $nrecv time(s), $nerr failed read(s)"; fi
log "   relaunches of the probe meanwhile: $(grep -c 'wm_relaunch_resume_activity.*shareprobe' "$R/logcat-d.txt")"
ashot drop; lshot drop
i=0; while [ $i -lt 20 ] && [ -e "$H/Android/From LordOS/$ID/e2e picture.png" ]; do sleep 1; i=$((i + 1)); done
ls -lan "$H/Android/From LordOS/$ID" 2>&1 | say "drop folder after the read: "
[ ! -e "$H/Android/From LordOS/$ID/e2e picture.png" ] && log "PASS (d2): the dropped copy is gone after the app read it (~$((i + 6))s after the share)" \
    || log "FAIL (d2): the dropped copy is still there after the read"
ash logcat -d | grep -E 'LordOSShare' | tail -4 | say "LordOSShare: "
ash logcat -d -b all | grep -E 'Failed to mount /mnt/appfuse' | tail -1 | say "vold: "

# (e) Share -> LordOS: the probe shares its picture to LordOSShareTarget; the supervisor moves it to ~/Android/Received
ash logcat -c
ash am start -n $PKG/.ProbeActivity --es org.lordos.test.shareprobe.SHARE org.lordos.share.target > /dev/null
sleep 8
probe_log | grep sharing | tee "$R/e.txt" | say
hs=$(sed -n 's/.*sha256=\([0-9a-f]*\).*/\1/p' "$R/e.txt" | head -1)
ls -ln "$H/Android/Received" 2>&1 | say "Received: "
got=$(find "$H/Android/Received" -maxdepth 1 -type f -name 'probe*.png' 2>/dev/null | head -1)
[ -n "$got" ] && sha256sum "$got" | say "host sha256: "
if [ -n "$got" ] && [ -n "$hs" ] && [ "$(sha256sum "$got" | cut -d' ' -f1)" = "$hs" ] && [ "$(stat -c %u:%a "$got")" = "$U:600" ]; then
    log "PASS (e): Received/$(basename "$got") is the person's, 0600, sha256 $hs matches"
else log "FAIL (e)"; fi
"$LD" logs "$U" 2>/dev/null | grep -i 'received' | tail -1 | say "log: "
# (f) Share -> LordOS of text only (LordOS QA 2026-12-13, N-7: it did nothing): the probe shares a line of text with
# the subject "e2e note"; it must land as Received/e2e note.txt, the person's, 0600, with the same bytes
ash logcat -c
ash am start -n $PKG/.ProbeActivity --es org.lordos.test.shareprobe.SHARE_TEXT org.lordos.share.target > /dev/null
sleep 8
probe_log | grep 'sharing text' | tee "$R/f.txt" | say
ht=$(sed -n 's/.*sharing text sha256=\([0-9a-f]*\).*/\1/p' "$R/f.txt" | head -1)
gt=$(find "$H/Android/Received" -maxdepth 1 -type f -name 'e2e note*.txt' 2>/dev/null | head -1)
if [ -n "$gt" ] && [ -n "$ht" ] && [ "$(sha256sum "$gt" | cut -d' ' -f1)" = "$ht" ] && [ "$(stat -c %u:%a "$gt")" = "$U:600" ]; then
    log "PASS (f): shared text is Received/$(basename "$gt"), the person's, 0600, sha256 $ht matches"
else log "FAIL (f): no Received/e2e note.txt with the shared text (${gt:-none})"; fi
ash am start -n $PKG/.ProbeActivity --es org.lordos.test.shareprobe.SHARE chooser > /dev/null
sleep 5; ashot chooser; lshot chooser
exit 0
