#!/bin/sh
# camera-dos-test.sh — test VM only (root, `lord-droid start <uid>` running, FRAMEDIR of MJPEG frames). Another
# person's container with a hostile /dev (5000 entries, directories nested past the scan's depth) must not keep
# a person from lending their OWN loopback ("LordOS Android <uid>"); for the shared "LordOS Android" the same
# inconclusive scan counts as held. Reloads v4l2loopback twice and restores the plain shared device at the end.
#   camera-dos-test.sh [uid] [framedir]
set -u
U=${1:-1000}; F=${2:-/tmp/camframes}
O=$((U + 1)); OB=$((0x40000000 + (O - 1000) * 0x100000))
R=/run/lordos-android
fails=0
ok()  { echo "ok   $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }
loop() {   # (re)load the loopback with card $1 and feed it
    systemctl stop lbr-camfeed 2>/dev/null
    lord-droid camera "$U" return >/dev/null 2>&1
    modprobe -r v4l2loopback || return 1
    modprobe v4l2loopback devices=1 video_nr=48 card_label="$1" exclusive_caps=1 max_buffers=4 || return 1
    systemd-run -q --unit=lbr-camfeed --collect python3 "$(cd "$(dirname "$0")" && pwd)/camfeed.py" /dev/video48 "$F" 15
    sleep 2
    systemctl is-active -q lbr-camfeed
}

# the hostile container: its own mount namespace, /dev a tmpfs owned by its Android root, filled to defeat a scan
rm -f /tmp/lbr-hostile.ready
unshare -m --propagation private sh -c "mount -t tmpfs -o mode=755,uid=$OB,gid=$OB tmpfs /dev && cd /dev &&
  i=0; while [ \$i -lt 5000 ]; do : > f\$i; i=\$((i+1)); done; mkdir -p a/b/c/d/e/f/g && touch /tmp/lbr-hostile.ready &&
  exec sleep 600" &
H=$!
for i in $(seq 1 60); do [ -e /tmp/lbr-hostile.ready ] && break; sleep 1; done
mkdir -p $R/$O; echo "pid=$H" > $R/$O/state
[ "$(ls /proc/$H/root/dev | wc -l)" -ge 5000 ] && ok "hostile /dev for uid $O ready (pid $H)" || bad "hostile container not ready"

loop "LordOS Android $U" || bad "loopback reload"
lord-droid camera "$U" lend && ok "own loopback lent despite uid $O's hostile /dev" || bad "own loopback blocked by uid $O"
lord-droid shell "$U" ls /dev/video0 >/dev/null 2>&1 && ok "video0 in Android" || bad "no video0"
lord-droid camera "$U" return && ok "returned" || bad "return"

loop "LordOS Android" || bad "loopback reload"
lord-droid camera "$U" lend >/dev/null 2>&1 && bad "shared loopback lent with an inconclusive scan" || ok "shared loopback held when uid $O's /dev can't be read through"

kill $H 2>/dev/null; rm -rf $R/$O /tmp/lbr-hostile.ready
lord-droid camera "$U" lend >/dev/null 2>&1 && ok "shared loopback lent once uid $O is gone" || bad "shared loopback after cleanup"
lord-droid camera "$U" return >/dev/null 2>&1
echo "camera-dos-test: $fails failure(s)"
[ "$fails" = 0 ]
