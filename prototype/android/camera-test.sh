#!/bin/sh
# camera-test.sh — test VM only (needs root, a running `lord-droid start <uid>`, and a "LordOS Android" loopback
# being fed). Checks lend/return of the camera (android/launcher/devices.c), including the container racing our
# names and keeping extra links to the node.
#   camera-test.sh [uid]
set -u
U=${1:-1000}
B=$((0x40000000 + (U - 1000) * 0x100000))
S="lord-droid shell $U"
fails=0
ok()   { echo "ok   $1"; }
bad()  { echo "FAIL $1"; fails=$((fails + 1)); }
allow() { systemctl show "lordos-android-$U.service" -p DeviceAllow | grep -c video; }

lord-droid camera "$U" return >/dev/null 2>&1
[ "$(allow)" = 0 ] && ok "baseline filter has no camera" || bad "baseline filter has a camera"

# 1. lend: the node is a char device owned by cameraserver:camera 0660
lord-droid camera "$U" lend || bad "lend"
m=$($S stat -c "%F:%u:%g:%a" /dev/video0 2>/dev/null)
case "$m" in "character special file:1047:1006:660"|"character device:1047:1006:660") true;; *) false;; esac && ok "video0 = $m" || bad "video0 = $m"
[ "$(allow)" = 1 ] && ok "filter allows the loopback while lent" || bad "filter while lent"

# 2. return also removes extra links the container made, and the filter grant
$S "ln /dev/video0 /dev/.hidden-cam; mkdir -p /dev/sub; ln /dev/video0 /dev/sub/cam" >/dev/null 2>&1
lord-droid camera "$U" return || bad "return"
left=$($S "ls /dev/video0 /dev/.hidden-cam /dev/sub/cam 2>/dev/null | wc -l")
[ "$left" = 0 ] && ok "every link of the node removed" || bad "$left link(s) left"
[ "$(allow)" = 0 ] && ok "filter grant removed on return" || bad "filter grant kept"
b=$(systemctl show "lordos-android-$U.service" -p DeviceAllow | grep -c -E "binder|fuse|pts|tun|loop")
[ "$b" -ge 8 ] && ok "baseline filter kept ($b entries)" || bad "baseline filter lost ($b)"

# 3. the container races our staging name with a symlink to a host-looking path: nothing outside changes
touch /root/lbr-canary; chown 0:0 /root/lbr-canary; chmod 0600 /root/lbr-canary
$S "while :; do ln -sf /root/lbr-canary /dev/.lord-camera 2>/dev/null; ln -sf /root/lbr-canary /dev/video0 2>/dev/null; done" >/dev/null 2>&1 &
racer=$!
for i in 1 2 3 4 5 6 7 8 9 10; do lord-droid camera "$U" lend >/dev/null 2>&1; lord-droid camera "$U" return >/dev/null 2>&1; done
kill $racer 2>/dev/null; $S "pkill -f 'ln -sf /root/lbr-canary'" >/dev/null 2>&1
c=$(stat -c "%u:%g:%a" /root/lbr-canary)
[ "$c" = "0:0:600" ] && ok "host file untouched under the race ($c)" || bad "host file changed: $c"
rm -f /root/lbr-canary
$S "rm -f /dev/.lord-camera /dev/video0 /dev/.hidden-cam; rm -rf /dev/sub" >/dev/null 2>&1

# 4. the lend still works after the race, and Android sees one camera
lord-droid camera "$U" lend || bad "lend after race"
sleep 3
n=$($S "dumpsys media.camera | grep -c 'Number of camera devices: 1'")
[ "$n" = 1 ] && ok "Android lists the camera" || bad "Android camera count"
lord-droid camera "$U" return
sleep 2
n=$($S "dumpsys media.camera | grep -c 'Number of camera devices: 0'")
[ "$n" = 1 ] && ok "Android dropped the camera" || bad "camera still listed"

# 5. the root-owned lease follows lend and return
R=/run/lordos-android
L=$(ls $R/camera-81-*.lease 2>/dev/null | head -1)
lord-droid camera "$U" lend >/dev/null 2>&1
L=$(ls $R/camera-81-*.lease 2>/dev/null | head -1)
[ -n "$L" ] && [ "$(cat "$L")" = "uid=$U" ] && [ "$(stat -c %u:%a "$L")" = "0:600" ] && ok "lease $(basename "$L") = uid=$U" || bad "lease while lent"
[ "$(stat -c %u:%a $R/camera.lock)" = "0:600" ] && ok "camera.lock root 0600" || bad "camera.lock"
lord-droid camera "$U" return >/dev/null 2>&1
[ ! -e "$L" ] && ok "lease released after a clean return" || bad "lease kept after return"

# 6. another person's live lease refuses the lend; a stale one (their Android gone) is taken
O=$((U + 1))
mkdir -p $R/$O; sleep 300 & holder=$!
echo "pid=$holder" > $R/$O/state
printf 'uid=%s\n' "$O" > "$L"; chmod 600 "$L"
lord-droid camera "$U" lend >/dev/null 2>&1 && bad "lend while another person holds it" || ok "lend refused while uid $O holds it"
[ "$($S 'ls /dev/video0 2>/dev/null | wc -l')" = 0 ] && ok "no node after the refusal" || bad "node after refusal"
printf 'garbage' > "$L"
lord-droid camera "$U" lend >/dev/null 2>&1 && bad "lend with an unreadable lease" || ok "unreadable lease = held"
printf 'uid=%s\n' "$O" > "$L"
kill $holder; wait $holder 2>/dev/null
lord-droid camera "$U" lend >/dev/null 2>&1 && [ "$(cat "$L")" = "uid=$U" ] && ok "stale lease taken over" || bad "stale lease"
lord-droid camera "$U" return >/dev/null 2>&1
rm -rf $R/$O

# 7. the shared "LordOS Android" device is refused once the computer has two people
if getent passwd "$O" >/dev/null; then echo "skip shared-device check: uid $O exists"; else
  useradd -M -u "$O" -s /usr/sbin/nologin lbrcamtest
  lord-droid camera "$U" lend >/dev/null 2>&1 && bad "shared camera lent with two people" || ok "shared camera refused with two people"
  userdel lbrcamtest
  lord-droid camera "$U" lend >/dev/null 2>&1 && ok "shared camera lent with one person" || bad "shared camera, one person"
  lord-droid camera "$U" return >/dev/null 2>&1
fi

echo "camera-test: $fails failure(s)"
[ "$fails" = 0 ]
