#!/bin/sh
# make-seeds.sh <dir> — fuzz seeds from the fixtures: the first byte picks the target in fdroid_fuzz.c
# (0 entry.jar, 1 entry.json, 2 index-v2.json, 3 one line, 4 an APK, 5 a binary AndroidManifest.xml). Run from the repository root.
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
{ printf '\003'; printf 'P\torg.a.b\t4294967301\t%s\t21' dac55a0d17b1edf7e7286b48cfbd70c7c52fbb32a00af062c68830a437c47959; } > "$d/line-p"
