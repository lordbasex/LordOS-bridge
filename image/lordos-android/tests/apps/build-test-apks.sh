#!/bin/sh
# build-test-apks.sh — TEST — not for release. Builds, without Soong, the APKs the share e2e needs on a TEST image:
#   ShareProbe.apk         the test app (tests/apps/ShareProbe), AOSP test key (testkey); `pm install` it
#   WindowProbe.apk        boot-check's window app (tests/apps/WindowProbe: transparent start activity, a fixed
#                          portrait window), AOSP test key
#   CrashProbe.apk         boot-check's app that dies right after its window (tests/apps/CrashProbe), AOSP test key
#   MediaProbe.apk         boot-check's media app (tests/apps/MediaProbe: MediaRecorder, SoundPool, MediaCodec), AOSP
#                          test key
#   LordOSShare.apk        apps/LordOSShare against the SDK's system API, AOSP test platform key
#   LordOSShareTarget.apk  apps/LordOSShare/target, AOSP test platform key
# The last two are for build-host.sh swap into a hot-swapped copy of a TEST image only (test-keys images); a real
# image builds them with Soong. Only the Lineage tree's prebuilts are used, read only:
#   TOP=<Lineage 23.2 tree>  OUT=<scratch folder>  sh image/lordos-android/tests/apps/build-test-apks.sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
share="$here/../../device/lordos/lordos_android_x86_64/apps/LordOSShare"
: "${TOP:?the Lineage tree (read only)}" "${OUT:?a scratch folder}"
SDK=36
JAVA="$TOP/prebuilts/jdk/jdk21/linux-x86/bin"
BT="$TOP/prebuilts/sdk/tools/linux"
PUB="$TOP/prebuilts/sdk/$SDK/public/android.jar"
SYS="$TOP/prebuilts/sdk/$SDK/system/android.jar"
KEYS="$TOP/build/make/target/product/security"
for f in "$JAVA/javac" "$BT/bin/aapt2" "$TOP/prebuilts/r8/r8.jar" "$BT/lib/apksigner.jar" "$BT/bin/zipalign" "$PUB" "$SYS" \
         "$KEYS/testkey.pk8" "$KEYS/platform.pk8"; do
    [ -e "$f" ] || { echo "missing $f" >&2; exit 2; }
done
mkdir -p "$OUT"

# build <name> <manifest> <android.jar> <key> <assets dir or -> <java files...>
build() {
    name=$1 manifest=$2 jar=$3 key=$4 assets=$5
    shift 5
    w="$OUT/$name.work"
    rm -rf "$w" && mkdir -p "$w/classes" "$w/dex"
    "$JAVA/javac" -Xlint:all,-options -Werror --release 17 -d "$w/classes" -cp "$jar" "$@"
    "$JAVA/java" -cp "$TOP/prebuilts/r8/r8.jar" com.android.tools.r8.D8 --release --min-api "$SDK" --lib "$jar" \
        --output "$w/dex" $(find "$w/classes" -name '*.class')
    set -- "$BT/bin/aapt2" link -o "$w/base.apk" --manifest "$manifest" -I "$jar" \
        --min-sdk-version "$SDK" --target-sdk-version "$SDK" --version-code 1 --version-name TEST
    [ "$assets" = - ] || set -- "$@" -A "$assets"
    "$@"
    (cd "$w/dex" && zip -q -X "$w/base.apk" classes.dex)
    "$BT/bin/zipalign" -f -p 4 "$w/base.apk" "$w/aligned.apk"
    "$JAVA/java" -jar "$BT/lib/apksigner.jar" sign --key "$KEYS/$key.pk8" --cert "$KEYS/$key.x509.pem" \
        --out "$OUT/$name.apk" "$w/aligned.apk"
    rm -f "$OUT/$name.apk.idsig"
    echo "$name.apk ($key): $(sha256sum "$OUT/$name.apk" | cut -c1-16)"
}

# ShareProbe's picture: a 96x96 gradient PNG, made here (no binary in the repository), the same bytes every time
mkdir -p "$OUT/ShareProbe.assets"
python3 -I - "$OUT/ShareProbe.assets/probe.png" <<'PY'
import struct, sys, zlib
w = h = 96
raw = b"".join(b"\0" + bytes(v for x in range(w) for v in (x * 255 // w, y * 255 // h, 160)) for y in range(h))
def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + \
      chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
open(sys.argv[1], "wb").write(png)
PY

build ShareProbe "$here/ShareProbe/AndroidManifest.xml" "$PUB" testkey "$OUT/ShareProbe.assets" \
    "$here"/ShareProbe/src/org/lordos/test/shareprobe/*.java
build WindowProbe "$here/WindowProbe/AndroidManifest.xml" "$PUB" testkey - \
    "$here"/WindowProbe/src/org/lordos/test/windowprobe/*.java
build CrashProbe "$here/CrashProbe/AndroidManifest.xml" "$PUB" testkey - \
    "$here"/CrashProbe/src/org/lordos/test/crashprobe/*.java
build MediaProbe "$here/MediaProbe/AndroidManifest.xml" "$PUB" testkey - \
    "$here"/MediaProbe/src/org/lordos/test/mediaprobe/*.java
build LordOSShare "$share/AndroidManifest.xml" "$SYS" platform - "$share"/src/org/lordos/share/*.java
build LordOSShareTarget "$share/target/AndroidManifest.xml" "$PUB" platform - \
    "$share"/src/org/lordos/share/target/*.java "$share/src/org/lordos/share/OutboxIndex.java" \
    "$share/src/org/lordos/share/ShareRules.java"
echo "TEST — not for release" > "$OUT/TEST-NOT-FOR-RELEASE.txt"
