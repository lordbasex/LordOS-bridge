#!/bin/sh
# make-seeds.sh <dir> — fuzz seeds from the fixtures: the first byte picks the target in fdroid_fuzz.c
# (0 entry.jar, 1 entry.json, 2 index-v2.json, 3 one line, 4 an APK, 5 a binary AndroidManifest.xml, 6 a proof-of-rotation
# value, 7 an APK through --apk-verify, 8 --apk-verify output). Run from the repository root.
set -eu
d=$1
mkdir -p "$d"
fx=store/tests/fixtures
for f in "$fx"/jars/*.jar "$fx"/real/*.jar; do { printf '\000'; cat "$f"; } > "$d/jar-$(basename "$f")"; done
{ printf '\001'; unzip -p "$fx/jars/good.jar" entry.json; } > "$d/entry.json"
{ printf '\002'; cat "$fx/testrepo/index-v2.json"; } > "$d/index-test.json"
{ printf '\002'; cat "$fx/real/fdroid-excerpt-index-v2.json"; } > "$d/index-real.json"
{ printf '\003'; printf 'V\torg.a.b\t1\t1.0\t21\t33\tx86_64\t/a.apk\t%s\t10\t0\t\t0\t\tandroid.permission.INTERNET' \
    dac55a0d17b1edf7e7286b48cfbd70c7c52fbb32a00af062c68830a437c47959; } > "$d/line-v"
for f in "$fx"/apks/*.apk; do
    { printf '\004'; cat "$f"; } > "$d/apk-$(basename "$f")"
    { printf '\005'; unzip -p "$f" AndroidManifest.xml 2>/dev/null || true; } > "$d/axml-$(basename "$f" .apk)"
done
{ printf '\003'; printf 'P\torg.a.b\t4294967301\t%s\t21\t%s' dac55a0d17b1edf7e7286b48cfbd70c7c52fbb32a00af062c68830a437c47959 \
    66f96aae6d6eeaf3a3b4b380dd6fee49a2f4702480e96e1b94604760fea6c97c; } > "$d/line-p"
for f in "$fx"/vapks/*.apk; do { printf '\007'; cat "$f"; } > "$d/vapk-$(basename "$f")"; done
for f in v31-three v31-unverified-link v2-sha256 abis-all; do
    { printf '\010'; ./build/lordos-bridge-fdroid --apk-verify < "$fx/vapks/$f.apk"; } > "$d/vout-$f"
done
# the proof-of-rotation values of the rotated fixtures (the attribute 0x3ba06f8c inside a v3 / v3.1 signer)
python3 -I -c '
import struct, sys
d = sys.argv[1]
for f in sys.argv[2:]:
    b = open(f, "rb").read()
    i = b.find(struct.pack("<I", 0x3ba06f8c))
    if i < 4: continue
    n = struct.unpack_from("<I", b, i - 4)[0]
    open(d + "/lineage-" + f.rsplit("/", 1)[1][:-4], "wb").write(b"\6" + b[i + 4:i + n])
' "$d" "$fx"/apks/v3*-*.apk
