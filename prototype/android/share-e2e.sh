#!/bin/sh
# share-e2e.sh — TEST VM ONLY. End-to-end check of files between LordOS and Android apps
# (docs/proto/android-share-dnd.md): the ~/Android → /sdcard/LordOS idmapped bind, a drop handed to an app's SEND
# screen, and Share → LordOS into ~/Android/Received. Run as the person, with Android started by lord-droid and
# lord-droid / lord-droid-wm installed under /usr/lib/lordos/bin; needs passwordless `sudo -n lord-droid` (test VM).
#
#   sh share-e2e.sh <test package> <picture.png>
#
# The test package: an Android app with a SEND handler for image/png that shows its own screen for it. Any app that
# accepts shared pictures works (a mail or chat client from F-Droid); a tiny test APK whose activity takes SEND
# image/* and SEND_MULTIPLE image/* and shows the received URIs, built for the TEST image only, makes the screenshot
# check unambiguous. For step 5 any app with a Share button that offers pictures (the same test app, or Android's
# photo picker through it) works.
#
# Steps 1–3 and 6 check by themselves; steps 4 and 5 need a person (or Hands in human mode) and a screendump.
set -u
PKG=${1:?test package}
PIC=${2:?a PNG picture}
UID_=$(id -u)
BIN=/usr/lib/lordos/bin
fails=0
ok() { echo "ok   $*"; }
bad() { echo "FAIL $*"; fails=$((fails + 1)); }
ash() { sudo -n "$BIN/lord-droid" shell "$UID_" "$@"; }

"$BIN/lord-droid" status "$UID_" >/dev/null 2>&1 || sudo -n "$BIN/lord-droid" status "$UID_" >/dev/null || { echo "Android is not running"; exit 1; }

# 1. The bind: a host file (person's, 0600) is readable in Android through MediaProvider's FUSE
mkdir -p "$HOME/Android"
printf 'probe %s\n' "$$" > "$HOME/Android/.e2e-probe"
chmod 0600 "$HOME/Android/.e2e-probe"
cp "$PIC" "$HOME/Android/e2e-probe.png" && chmod 0600 "$HOME/Android/e2e-probe.png"
if ash cat /sdcard/LordOS/.e2e-probe 2>/dev/null | grep -q "probe $$"; then ok "host 0600 file readable as /sdcard/LordOS"
else bad "host 0600 file not readable in Android (MediaProvider reads the lower fs as its own uid + media_rw group)"; fi
ash ls -ln /data/media/0/LordOS/e2e-probe.png 2>&1 | sed 's/^/     lower fs: /'

# 2. Android writes through /sdcard land on the host as the person
ash sh -c 'echo from-android > /sdcard/LordOS/.e2e-from-android' 2>&1 | sed 's/^/     /'
if [ -f "$HOME/Android/.e2e-from-android" ] && [ "$(stat -c %u "$HOME/Android/.e2e-from-android")" = "$UID_" ]; then
    ok "a file Android wrote is the person's on the host"
else
    bad "Android's write into /sdcard/LordOS did not land as the person (EOVERFLOW: the writer's uid is not mapped)"
fi

# 3. share-targets lists the test package
T=$("$BIN/lord-droid-wm" share-targets image/png); rc=$?
if [ $rc = 0 ] && printf '%s\n' "$T" | head -1 | grep -qx 'lordos-share-targets 1' && printf '%s\n' "$T" | grep -qx "$PKG"; then
    ok "share-targets image/png lists $PKG"
else
    bad "share-targets image/png (rc $rc) does not list $PKG"
fi

# 4. A drop handed to the app (lord-server makes drops; here the same folder and manifest by hand, §9)
ID=$(head -c16 /dev/urandom | od -An -tx1 | tr -d ' \n')
D="$HOME/Android/From LordOS/$ID"
mkdir -p "$D" && cp "$PIC" "$D/e2e picture.png"
printf 'lordos-share 1\nimage/png\te2e picture.png\n' > "$D/.lordos-share.tmp" && mv "$D/.lordos-share.tmp" "$D/.lordos-share"
"$BIN/lord-droid-wm" share "$PKG" "$ID"; rc=$?
[ $rc = 0 ] && ok "share $PKG $ID started the app's send screen" || bad "share returned $rc (2 args, 3 off, 4 no handler)"
echo "     CHECK BY EYE (screendump): $PKG's share screen shows 'e2e picture.png'. Send or open it to the end, then"
echo "     the copy should go: ls \"$D\" → only .lordos-share left."
echo "     With LordOS's drop (S1): drag a picture from Files onto $PKG's window → the same screen."

# 5. Share → LordOS (by hand): in Android, open a picture and Share → "LordOS"
echo "     BY HAND: in $PKG (or any app), Share a picture → LordOS. Then press Enter here."
before=$(ls -1 "$HOME/Android/Received" 2>/dev/null | wc -l)
read -r _
sleep 5

# 6. It landed in ~/Android/Received, the person's, 0600, not a link
after=$(ls -1 "$HOME/Android/Received" 2>/dev/null | wc -l)
newest=$(ls -1t "$HOME/Android/Received" 2>/dev/null | head -1)
if [ "$after" -gt "$before" ] && [ -f "$HOME/Android/Received/$newest" ] && [ ! -L "$HOME/Android/Received/$newest" ] &&
   [ "$(stat -c %u:%a "$HOME/Android/Received/$newest")" = "$UID_:600" ]; then
    ok "received '$newest' (the person's, 0600)"
else
    bad "nothing new in ~/Android/Received (journal: lord-droid logs $UID_ | grep received)"
fi

rm -f "$HOME/Android/.e2e-probe" "$HOME/Android/e2e-probe.png" "$HOME/Android/.e2e-from-android"
[ $fails = 0 ] && echo "share-e2e: automatic checks passed" || { echo "share-e2e: $fails failure(s)"; exit 1; }
