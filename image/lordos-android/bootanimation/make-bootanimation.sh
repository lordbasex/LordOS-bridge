#!/bin/sh
# Makes lordos-android's bootanimation.zip from LordOS's own crown (assets/brand/crown.svg in the LordOS
# repository; original LordOS art, no Android or Google marks) and the default wallpaper overlay from a
# LordOS signature wallpaper. Run on the build VM before `m`.
#   make-bootanimation.sh <path to the LordOS repository checkout>
# Needs rsvg-convert (librsvg2-bin), ImageMagick (convert) and zip.
set -eu
LORDOS=${1:?usage: make-bootanimation.sh <LordOS checkout>}
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$HERE/out
W=1280 H=800 FPS=30
rm -rf "$OUT" && mkdir -p "$OUT/part0" "$OUT/part1"
CROWN=$LORDOS/assets/brand/crown.svg
test -f "$CROWN"
rsvg-convert -w 256 -h 256 "$CROWN" -o "$OUT/crown.png"
# part0: the crown fades in (30 frames); part1: a slow glow loop (30 frames) until Android is up.
i=0
while [ $i -lt 30 ]; do
    a=$(( i * 100 / 29 ))
    convert -size ${W}x${H} xc:'#0B0B12' \( "$OUT/crown.png" -alpha set -channel A -evaluate multiply "0.$(printf %02d $(( a > 99 ? 99 : a )))" +channel \) \
        -gravity center -composite "$OUT/part0/$(printf %03d $i).png"
    g=$(( 90 + (i < 15 ? i : 30 - i) ))
    convert -size ${W}x${H} xc:'#0B0B12' \( "$OUT/crown.png" -modulate $g \) -gravity center -composite \
        "$OUT/part1/$(printf %03d $i).png"
    i=$((i + 1))
done
printf '%s %s %s\nc 1 0 part0 #0B0B12\nc 0 0 part1 #0B0B12\n' $W $H $FPS > "$OUT/desc.txt"
# bootanimation.zip must be stored, not compressed.
(cd "$OUT" && zip -0qr bootanimation.zip desc.txt part0 part1)

# Default wallpaper (framework drawable overlay); never committed (see .gitignore).
WP=$LORDOS/assets/wallpapers/signature/lordos-royal-flow.jpg
D=$HERE/../device/lordos/lordos_android_x86_64/overlay/frameworks/base/core/res/res/drawable-nodpi
mkdir -p "$D"
convert "$WP" -resize 2560x1600^ -gravity center -extent 2560x1600 "$D/default_wallpaper.png"
echo "$OUT/bootanimation.zip"
