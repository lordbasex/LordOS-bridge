#!/bin/bash
# Signs a lordos-android build and verifies it. Run ONLY as the signing user (docs/ANDROID-IMAGE.md §6),
# never as the build user. Fails closed: a missing key, a test key or a certificate that is not ours stops it
# before any image is written.
#   sign.sh <dist dir from build.sh>          KEYS (default /home/lordos-sign/keys)
set -euo pipefail
umask 077
HERE=$(cd "$(dirname "$0")" && pwd)
DIR=$(cd "${1:?dist dir}" && pwd)
KEYS=${KEYS:-/home/lordos-sign/keys}
BASE_KEYS="releasekey platform shared media networkstack sdk_sandbox bluetooth"
die() { echo "sign.sh: $*" >&2; exit 1; }
command -v apksigner >/dev/null || die "missing apksigner (Debian package apksigner)"

[ "$(stat -c %U:%a "$KEYS")" = "$(id -un):700" ] || die "$KEYS must be the signing user's, mode 0700"
(cd "$DIR" && sha256sum -c --quiet unsigned.sha256) || die "unsigned target-files changed since the build"
TF=$DIR/unsigned-target_files.zip

# 1. Every key we need must exist: the APK keys and one container + payload key per APEX in the build.
missing=()
for k in $BASE_KEYS; do
    [ -f "$KEYS/$k.pk8" ] && [ -f "$KEYS/$k.x509.pem" ] || missing+=("$k")
done
mapfile -t APEXES < <(unzip -p "$TF" META/apexkeys.txt | sed -n 's/^name="\([^"]*\)".*/\1/p')
[ ${#APEXES[@]} -gt 0 ] || die "no APEX list in META/apexkeys.txt"
for a in "${APEXES[@]}"; do
    n=${a%.apex}; n=${n%.capex}
    for f in "$n.pk8" "$n.x509.pem" "$n.pem"; do [ -f "$KEYS/apex/$f" ] || missing+=("apex/$f"); done
done
[ ${#missing[@]} -eq 0 ] || die "missing keys (keys/make-keys.sh base|apex): ${missing[*]}"

WORK=$(mktemp -d /dev/shm/lordos-sign.XXXXXX)
trap 'rm -rf "$WORK"' EXIT
unzip -q "$DIR/otatools.zip" -d "$WORK/otatools"
export PATH=$WORK/otatools/bin:$PATH

# 2. Passphrase once, into a tmpfs password file sign_target_files_apks reads (deleted on exit).
read -rsp "lordos-android key passphrase: " PASS; echo
{
    for k in $BASE_KEYS; do printf '[[[ %s ]]] %s\n' "$PASS" "$KEYS/$k"; done
    for a in "${APEXES[@]}"; do n=${a%.apex}; n=${n%.capex}; printf '[[[ %s ]]] %s\n' "$PASS" "$KEYS/apex/$n"; done
} > "$WORK/pw"
unset PASS
export ANDROID_PW_FILE=$WORK/pw

args=(-o -d "$KEYS")
for a in "${APEXES[@]}"; do
    n=${a%.apex}; n=${n%.capex}
    args+=(--extra_apks "$a=$KEYS/apex/$n" --extra_apex_payload_key "$a=$KEYS/apex/$n.pem")
done
SIGNED=$DIR/signed-target_files.zip
sign_target_files_apks "${args[@]}" "$TF" "$SIGNED"

# 3. Verify: every APK/APEX signer and every APEX payload key must be ours (or explicitly allowed presigned).
ours=$WORK/ours
for c in "$KEYS"/*.x509.pem "$KEYS"/apex/*.x509.pem; do
    openssl x509 -in "$c" -outform DER | sha256sum | cut -d' ' -f1
done > "$ours"
grep -v '^#' "$HERE/signing/presigned-allow.txt" | awk 'NF{print $1}' >> "$ours"
mkdir -p "$WORK/tf" && unzip -q "$SIGNED" -d "$WORK/tf"
bad=0 count=0
while IFS= read -r -d '' f; do
    count=$((count + 1))
    digest=$(apksigner verify --print-certs "$f" 2>/dev/null | sed -n 's/^Signer #1 certificate SHA-256 digest: //p' | head -1)
    if [ -z "$digest" ] || ! grep -qx "$digest" "$ours"; then
        echo "NOT OURS: ${f#$WORK/tf/} (${digest:-unsigned})" >&2; bad=1
    fi
done < <(find "$WORK/tf" \( -name '*.apk' -o -name '*.apex' -o -name '*.capex' \) -print0)
[ "$count" -gt 0 ] || die "no APK found in the signed target-files"
for a in "${APEXES[@]}"; do
    n=${a%.apex}; n=${n%.capex}
    f=$(find "$WORK/tf" -name "$a" -print -quit)
    [ -n "$f" ] || continue          # listed but not installed in this image
    if [ "${a##*.}" = capex ]; then unzip -p "$f" original_apex > "$WORK/a.apex"; f=$WORK/a.apex; fi
    avbtool extract_public_key --key "$KEYS/apex/$n.pem" --output "$WORK/want"
    unzip -p "$f" apex_pubkey > "$WORK/have"
    cmp -s "$WORK/want" "$WORK/have" || { echo "APEX payload key not ours: $a" >&2; bad=1; }
done
grep -qx 'ro.build.tags=release-keys' "$WORK/tf/SYSTEM/build.prop" || { echo "ro.build.tags is not release-keys" >&2; bad=1; }
if grep -rqs 'test-keys' "$WORK/tf/SYSTEM/build.prop" "$WORK/tf/VENDOR/build.prop"; then echo "test-keys in build.prop" >&2; bad=1; fi
mkdir -p "$WORK/ota" && unzip -q "$WORK/tf/SYSTEM/etc/security/otacerts.zip" -d "$WORK/ota"
for c in "$WORK"/ota/*; do
    d=$(openssl x509 -in "$c" -outform DER | sha256sum | cut -d' ' -f1)
    grep -qx "$d" "$ours" || { echo "OTA cert not ours: ${c##*/}" >&2; bad=1; }
done
[ "$bad" -eq 0 ] || { rm -f "$SIGNED"; die "verification failed; no image written"; }
echo "verified: $count APK/APEX files and ${#APEXES[@]} APEX payload keys are ours"

# 4. Images only from the verified target-files.
img_from_target_files "$SIGNED" "$WORK/img.zip"
unzip -q -o "$WORK/img.zip" system.img vendor.img -d "$WORK/img"
mv "$WORK/img/system.img" "$DIR/lordos-android-system.img"
mv "$WORK/img/vendor.img" "$DIR/lordos-android-vendor.img"
(cd "$DIR" && sha256sum lordos-android-*.img > SHA256SUMS && cat SHA256SUMS)
