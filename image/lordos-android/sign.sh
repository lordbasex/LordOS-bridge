#!/bin/bash
# Signs a lordos-android build and verifies it. Run ONLY as the signing user (docs/ANDROID-IMAGE.md §6), never as
# the build user. Fails closed: a missing key, an untrusted tool, a test key or a certificate that is not ours
# stops it before any image is written.
#
#   sign.sh <dist dir from build.sh> <base>
#
# Trust rules:
# - Nothing executable comes from the build side. The tools (sign_target_files_apks, avbtool,
#   img_from_target_files) come from the SIGNING side's own otatools.zip ($OTATOOLS), built from the reviewed,
#   committed pinned manifest on the signing VM (or by a tools user that has no key access), and checked against a
#   sha256 the signing user recorded out of band in $TRUST/otatools-<base>.sha256 (0600, 0700 directory).
# - The build side's dist dir is only read: inputs are copied into a private tmpfs work dir and everything is
#   signed, verified and imaged from those copies.
# - The build's target-files are also configuration for the releasetools (META/misc_info.txt tool paths and
#   arguments, META/releasetools.py, tool_extensions, apexkeys sign_tool). signing/sanitize_target_files.py
#   rewrites that copy from a signing-side allowlist and drops device code and IMAGES/ before any tool sees it.
# - Images are rebuilt by the trusted tools inside a bubblewrap sandbox that cannot see the keys, the trusted
#   hashes or the passphrase, then extracted and compared file by file with the verified tree.
# - Results go only into a new directory owned by the signing user ($OUTROOT/<name>), never into the dist dir.
# - No sandboxed step can write anything this shell later runs, trusts or writes through (signing/sandbox.sh): the
#   otatools are extracted outside every writable place and bound read-only; this shell's PATH stays the system dirs;
#   each no-key step gets its own fresh scratch dir; the shell reads a step's output only as a regular file (never
#   a link) and writes only into paths that don't exist yet; our certificate digests, the verified signed copy and
#   its extracted tree live in directories no no-key sandbox can write; that verified copy is the one installed and
#   compared against.
set -euo pipefail
umask 077
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
HERE=$(cd "$(dirname "$0")" && pwd)
DIR=${1:?usage: sign.sh <dist dir> <base>}
BASE=${2:?usage: sign.sh <dist dir> <base>}
SIGNHOME=${SIGNHOME:-/home/lordos-sign}
KEYS=${KEYS:-$SIGNHOME/keys}
TRUST=${TRUST:-$SIGNHOME/trusted}
OTATOOLS=${OTATOOLS:-$SIGNHOME/otatools/$BASE/otatools.zip}
OUTROOT=${OUTROOT:-$SIGNHOME/out}
BASE_KEYS="releasekey platform shared media networkstack sdk_sandbox bluetooth nfc"
die() { echo "sign.sh: $*" >&2; exit 1; }
for t in apksigner bwrap debugfs java python3 unzip zip; do command -v $t >/dev/null || die "missing $t (Debian: apksigner, bubblewrap, e2fsprogs, openjdk-21-jre-headless, python3, unzip, zip)"; done
case $BASE in *[!A-Za-z0-9._-]*) die "bad base name" ;; esac

me=$(id -un)
private_dir() { [ -d "$1" ] && [ ! -L "$1" ] && [ "$(stat -c %U:%a "$1")" = "$me:700" ] || die "$1 must be a real directory of $me, mode 0700"; }
private_dir "$KEYS"; private_dir "$TRUST"; private_dir "$OUTROOT"
[ -f "$TRUST/otatools-$BASE.sha256" ] && [ ! -L "$TRUST/otatools-$BASE.sha256" ] || die "no trusted otatools hash for $BASE"
[ "$(stat -c %U "$TRUST/otatools-$BASE.sha256")" = "$me" ] || die "trusted hash file not owned by $me"
case $(cd "$(dirname "$OTATOOLS")" && pwd -P)/ in "$(cd "$DIR" && pwd -P)"/*) die "otatools must not come from the build dist dir" ;; esac

# Directories in the signing user's own home (images are GBs, too big for tmpfs); passphrase file in tmpfs.
#   WORK     the input copies and the signing step's output (the only sandbox that writes it holds the keys)
#   TOOLDIR  the otatools (read-only in every sandbox)
#   REF      the verified signed copy and its tree (read-only at most in no-key sandboxes)
#   SAFE     our certificate digests and what the shell unpacks to compare (never bound into any sandbox)
#   IMG      the rebuilt images, extracted by the shell (read-only in the sandboxes that inspect them)
#   SCR      one fresh scratch dir per no-key step (new_scratch)
WORK=$(mktemp -d "$SIGNHOME/work.XXXXXX")
TOOLDIR=$(mktemp -d "$SIGNHOME/tools.XXXXXX")
REF=$(mktemp -d "$SIGNHOME/ref.XXXXXX")
SAFE=$(mktemp -d "$SIGNHOME/safe.XXXXXX")
IMG=$(mktemp -d "$SIGNHOME/img.XXXXXX")
SCR=$(mktemp -d "$SIGNHOME/scr.XXXXXX")
PWDIR=$(mktemp -d /dev/shm/lordos-sign.XXXXXX)
SK=$(mktemp -d /dev/shm/lordos-keys.XXXXXX)   # the signing step's RAM copy of the keys (signing_sandbox)
trap 'chmod -R u+w "$TOOLDIR" 2>/dev/null; rm -rf "$WORK" "$TOOLDIR" "$REF" "$SAFE" "$IMG" "$SCR" "$PWDIR" "$SK"' EXIT
TOOLS=$TOOLDIR/otatools
# shellcheck source=signing/sandbox.sh
. "$HERE/signing/sandbox.sh"

# Copy inputs first; from here on only the copies are used (no TOCTOU with the build user).
cp --no-dereference -- "$DIR/unsigned-target_files.zip" "$WORK/unsigned.zip"
[ -f "$WORK/unsigned.zip" ] && [ ! -L "$WORK/unsigned.zip" ] || die "unsigned target-files is not a regular file"
cp --no-dereference -- "$OTATOOLS" "$TOOLDIR/otatools.zip"
[ -f "$TOOLDIR/otatools.zip" ] && [ ! -L "$TOOLDIR/otatools.zip" ] || die "otatools is not a regular file"
want=$(awk '{print $1; exit}' "$TRUST/otatools-$BASE.sha256")
have=$(sha256sum "$TOOLDIR/otatools.zip" | cut -d' ' -f1)
[ -n "$want" ] && [ "$want" = "$have" ] || die "otatools.zip does not match the trusted hash"
UNSIGNED_SHA=$(sha256sum "$WORK/unsigned.zip" | cut -d' ' -f1)
echo "input unsigned target-files sha256 $UNSIGNED_SHA (content is checked after signing, not trusted)"
# Configuration and device code from the build never reach the releasetools: allowlisted META only, misc_info
# rewritten with the tool keys forced to trusted names, no releasetools.py, no sign_tool, no IMAGES/.
python3 -I "$HERE/signing/sanitize_target_files.py" "$HERE/signing/misc_info.allow" "$WORK/unsigned.zip" "$WORK/clean.zip"
rm -f "$WORK/unsigned.zip"
# A user build that says so in every property, with no debugging, adb root or test probe, and no signer the steps below
# would leave alone. build.sh checks the same; this is the check that counts (our copy, our script, before any key).
python3 -I "$HERE/tests/check-user-build.py" "$WORK/clean.zip" || die "not a release build; nothing was signed"

# Extract zips without creating links, following one, or leaving the target directory (signing/extract_zip.py).
extract() { python3 -I "$HERE/signing/extract_zip.py" "$1" "$2"; }

# 1. Every key we need must exist: the APK keys and one container + payload key per APEX in the build.
missing=()
for k in $BASE_KEYS; do
    [ -f "$KEYS/$k.pk8" ] && [ -f "$KEYS/$k.x509.pem" ] || missing+=("$k")
done
mapfile -t APEXES < <(unzip -p "$WORK/clean.zip" META/apexkeys.txt | sed -n 's/^name="\([^"]*\)".*/\1/p')
[ ${#APEXES[@]} -gt 0 ] || die "no APEX list in META/apexkeys.txt"
for a in "${APEXES[@]}"; do
    case $a in *[!A-Za-z0-9._-]*) die "odd APEX name: $a" ;; esac
    n=${a%.apex}; n=${n%.capex}
    for f in "$n.pk8" "$n.x509.pem" "$n.pem"; do [ -f "$KEYS/apex/$f" ] || missing+=("apex/$f"); done
done
# Mainline modules' own APKs: every APK whose certificate in META/apkcerts.txt is a module's
# (packages/modules/..., tests excluded) gets the key named after that certificate (keys/apk/<name>).
# An installed APK with any other non-base certificate makes sign_target_files_apks fail (fail closed).
mapfile -t MODAPKS < <(unzip -p "$WORK/clean.zip" META/apkcerts.txt \
    | sed -n 's/^name="\([^"]*\)" certificate="\(packages\/modules\/[^"]*\)\.x509\.pem".*/\1 \2/p' | grep -v '/tests\?/' || true)
MODKEYS=()
for e in "${MODAPKS[@]}"; do
    a=${e%% *} n=${e##*/}
    case $a$n in *[!A-Za-z0-9._-]*) die "odd module APK entry: $e" ;; esac
    for f in "$n.pk8" "$n.x509.pem"; do [ -f "$KEYS/apk/$f" ] || missing+=("apk/$f"); done
    MODKEYS+=("$n")
done
[ ${#missing[@]} -eq 0 ] || die "missing keys (keys/make-keys.sh base|apex): ${missing[*]}"

extract "$TOOLDIR/otatools.zip" "$TOOLS"
rm -f "$TOOLDIR/otatools.zip"
mkdir -p "$WORK/tmp"
chmod -R u+x "$TOOLS/bin"
chmod -R a-w "$TOOLS"                 # read-only on disk too, besides the read-only binds

# 2. Passphrase once, into a password file in a private tmpfs dir, read only by the trusted otatools. The signing
# step works on a RAM copy of the keys (SK, tmpfs): the releasetools chmod the files they zip, the OTA certificate
# included, which a read-only key dir refuses; the real key dir stays read-only and unmounted in every sandbox.
cp -a -- "$KEYS/." "$SK/"
read -rsp "lordos-android key passphrase: " PASS; echo
{
    for k in $BASE_KEYS; do printf '[[[ %s ]]] %s\n' "$PASS" "$SK/$k"; done
    for a in "${APEXES[@]}"; do n=${a%.apex}; n=${n%.capex}; printf '[[[ %s ]]] %s\n' "$PASS" "$SK/apex/$n"; done
    for n in $(printf '%s\n' "${MODKEYS[@]}" | sort -u); do printf '[[[ %s ]]] %s\n' "$PASS" "$SK/apk/$n"; done
} > "$PWDIR/pw"
unset PASS

args=(-o -d "$SK")
# -d maps only the fixed AOSP names (testkey/devkey, media, platform, shared, networkstack, sdk_sandbox, bluetooth);
# the NFC APEX's APK uses the AOSP nfc key, mapped explicitly
args+=(-k "build/make/target/product/security/nfc=$SK/nfc")
for a in "${APEXES[@]}"; do
    n=${a%.apex}; n=${n%.capex}
    args+=(--extra_apks "$a=$SK/apex/$n" --extra_apex_payload_key "$a=$SK/apex/$n.pem")
done
for e in "${MODAPKS[@]}"; do args+=(--extra_apks "${e%% *}=$SK/apk/${e##*/}"); done
# Signing itself needs the keys and the passphrase: sandboxed too, with only those read-only, no network.
signing_sandbox "$SK" "$PWDIR" sign_target_files_apks "${args[@]}" "$WORK/clean.zip" "$WORK/signed.zip"
rm -f "$PWDIR/pw"; rm -rf -- "$SK"
rm -f "$WORK/clean.zip"                # (disk: each copy of the target-files is about 2 GB)
# The verified copy: moved out of WORK before any no-key sandbox runs; checked, extracted and finally installed
# from REF, which those sandboxes see read-only at most.
take_file "$WORK/signed.zip" || die "no signed target-files"
put_file "$WORK/signed.zip" "$REF/signed.zip"
rm -f "$WORK/signed.zip"
SIGNED_SHA=$(sha256sum "$REF/signed.zip" | cut -d' ' -f1)

# 3. Verify the signed copy: every APK/APEX signer and every APEX payload key must be ours (or explicitly allowed).
ours=$SAFE/ours                       # never bound into a sandbox
for c in "$KEYS"/*.x509.pem "$KEYS"/apex/*.x509.pem "$KEYS"/apk/*.x509.pem; do
    openssl x509 -in "$c" -outform DER | sha256sum | cut -d' ' -f1
done > "$ours"
{ grep -v '^#' "$HERE/signing/presigned-allow.txt" || true; } | awk 'NF{print $1}' >> "$ours"   # empty on purpose: grep finds nothing
TF=$REF/tf
extract "$REF/signed.zip" "$TF"
bad=0 count=0
# (Debian's apksigner by its full path: Android 17's otatools bring their own, first in the sandbox's PATH, which prints
# "V3.0 Signer:" instead of "Signer #1", so every APK read as unsigned in the first 24.0 signing, 2026-12-23)
while IFS= read -r -d '' f; do
    count=$((count + 1))
    digest=$(sandboxed "$(new_scratch)" --ro "$TF" /usr/bin/apksigner verify --print-certs "$f" 2>/dev/null | sed -n 's/^Signer #1 certificate SHA-256 digest: //p' | head -1)
    if [ -z "$digest" ] || ! grep -qx "$digest" "$ours"; then
        echo "NOT OURS: ${f#"$TF"/} (${digest:-unsigned})" >&2; bad=1
    fi
done < <(find "$TF" -type f \( -name '*.apk' -o -name '*.apex' -o -name '*.capex' \) -print0)
[ "$count" -gt 0 ] || die "no APK found in the signed target-files"
for a in "${APEXES[@]}"; do
    n=${a%.apex}; n=${n%.capex}
    f=$(find "$TF" -type f -name "$a" -print -quit)
    [ -n "$f" ] || continue          # listed but not installed in this image
    rm -f "$SAFE/a.apex" "$SAFE/have"
    if [ "${a##*.}" = capex ]; then unzip -p "$f" original_apex > "$SAFE/a.apex"; f=$SAFE/a.apex; fi
    s=$(new_scratch)
    pubkey_sandbox "$KEYS/apex/$n.pem" "$s"           # avbtool sees that one key and writes only into $s
    take_file "$s/pubkey" || die "avbtool gave no public key for $a"
    unzip -p "$f" apex_pubkey > "$SAFE/have"
    cmp -s "$s/pubkey" "$SAFE/have" || { echo "APEX payload key not ours: $a" >&2; bad=1; }
done
grep -qx 'ro.build.tags=release-keys' "$TF/SYSTEM/build.prop" || { echo "ro.build.tags is not release-keys" >&2; bad=1; }
if grep -qs 'test-keys' "$TF/SYSTEM/build.prop" "$TF/VENDOR/build.prop"; then echo "test-keys in build.prop" >&2; bad=1; fi
extract "$TF/SYSTEM/etc/security/otacerts.zip" "$SAFE/ota"
# (the releasetools store each certificate under its full source path, e.g. dev/shm/lordos-keys.*/releasekey.x509.pem)
otan=0
while IFS= read -r -d '' c; do
    otan=$((otan + 1))
    d=$(openssl x509 -in "$c" -outform DER | sha256sum | cut -d' ' -f1)
    grep -qx "$d" "$ours" || { echo "OTA cert not ours: ${c#"$SAFE"/ota/}" >&2; bad=1; }
done < <(find "$SAFE/ota" -type f -print0)
[ "$otan" -gt 0 ] || { echo "no OTA certificate in otacerts.zip" >&2; bad=1; }
[ "$bad" -eq 0 ] || die "verification failed; no image written"
# The extracted tree served the checks above only (the image comparison reads the checked zip); about 6 GB back
chmod -R u+w "$TF" 2>/dev/null; rm -rf -- "$TF"
echo "verified: $count APK/APEX files and ${#APEXES[@]} APEX payload keys are ours"

# 3b. Flattened APEXes (docs/ANDROID-IMAGE.md §3.5, §6). lord-droid cannot loop-mount an APEX payload, so each
# SIGNED payload is unpacked next to its .apex, as the TEST build does in $OUT (flatten-apex.py). Unpacking
# parses payload images, so it runs in a no-key sandbox with the trusted otatools (deapexer, fs_config); the
# shell then checks that its zip is the verified one plus payload trees and their fs_config lines, nothing else.
s=$(new_scratch)
put_file "$REF/signed.zip" "$s/signed.zip"
# (--ro: every sandbox hides the signing home, and this checkout usually is in it)
sandboxed "$s" --ro "$HERE/signing" python3 -I "$HERE/signing/flatten_target_files.py" "$s/signed.zip" "$s/flat.zip" "$TOOLS"
take_file "$s/flat.zip" || die "no flattened target-files"
put_file "$s/flat.zip" "$REF/flat.zip"
python3 -I "$HERE/signing/check_flattened.py" zip "$REF/signed.zip" "$REF/flat.zip" \
    || die "the flattened target-files is not the verified one plus APEX payload trees"
FLAT_SHA=$(sha256sum "$REF/flat.zip" | cut -d' ' -f1)

# 4. Images only from the verified copy, rebuilt by the trusted tools in the sandbox (no keys, no passphrase).
# add_img_to_target_files -a rewrites the zip it is given: it gets a copy in its own scratch dir, never the
# verified one; img_from_target_files runs in that same dir. Only img.zip is taken from there.
s=$(new_scratch)
put_file "$REF/flat.zip" "$s/signed.zip"
sandboxed "$s" add_img_to_target_files -a "$s/signed.zip"
sandboxed "$s" img_from_target_files "$s/signed.zip" "$s/img.zip"
take_file "$s/img.zip" || die "no img.zip"
extract "$s/img.zip" "$IMG/x"
for i in system vendor; do
    take_file "$IMG/x/$i.img" || die "no $i.img"
    # No AVB on the signing side yet (misc_info refuses avb_enable): an image with an AVB footer is not ours.
    if sandboxed "$(new_scratch)" --ro "$IMG" avbtool info_image --image "$IMG/x/$i.img" >/dev/null 2>&1; then die "$i.img carries an AVB footer"; fi
    magic=$(od -An -tx1 -j1080 -N2 "$IMG/x/$i.img" | tr -d ' ')
    [ "$magic" = 53ef ] || die "$i.img is not ext4 (erofs check not written yet; fail closed)"
    s=$(new_scratch)
    mkdir "$s/check"                  # rdump writes into an existing directory
    sandboxed "$s" --ro "$IMG" debugfs -R "rdump / $s/check" "$IMG/x/$i.img" 2>&1 | grep -v 'changing ownership' || true
    [ -d "$s/check" ] && [ ! -L "$s/check" ] || die "debugfs gave no tree for $i.img"
    # The image must hold the verified tree plus the checked payload trees, read straight from flat.zip so
    # symlinks are compared as symlinks.
    # system.img is system-as-root: its root (ROOT/ in the zip) is compared too (--root).
    root=(); [ "$i" = system ] && root=(--root)
    python3 -I "$HERE/signing/compare_image_tree.py" "$s/check" --zip "$REF/flat.zip" "${i^^}" "${root[@]}" \
        || die "$i.img does not match the verified tree"
    # Owners, modes and capabilities too (rdump keeps neither owners nor xattrs): debugfs lists every directory
    # and reads every file's capability in a sandbox; the shell compares that with the checked fs_config.
    m=$(new_scratch)
    python3 -I "$HERE/signing/check_image_meta.py" cmds "$s/check" "$m/cmds" >/dev/null
    sandboxed "$m" --ro "$IMG" debugfs -f "$m/cmds" "$IMG/x/$i.img" > "$m/out" 2> "$m/err" || true
    take_file "$m/out" && take_file "$m/err" || die "debugfs gave no metadata for $i.img"
    python3 -I "$HERE/signing/check_image_meta.py" check "$m/cmds" "$m/out" "$m/err" "$REF/flat.zip" "${i^^}" \
        || die "$i.img: owners, modes or capabilities differ from the checked fs_config"
    # No APEX may be left unflattened: lord-droid could not activate it and Android would not boot (§3.5).
    flat=$(python3 -I "$HERE/signing/check_flattened.py" tree "$s/check") || die "$i.img has an unflattened APEX"
    echo "$i.img: $flat"
    if [ "$i" = system ]; then
        case $flat in *" 0 APEXes flattened") die "system.img holds no flattened APEX" ;; esac
    fi
done
[ "$(sha256sum "$REF/flat.zip" | cut -d' ' -f1)" = "$FLAT_SHA" ] || die "the flattened target-files changed"
OUT=$OUTROOT/$BASE-$(date +%Y%m%d-%H%M%S)
mkdir -m 700 -- "$OUT"            # fails if it exists: never write into something we did not just create
put_file "$IMG/x/system.img" "$OUT/lordos-android-system.img" 0644
put_file "$IMG/x/vendor.img" "$OUT/lordos-android-vendor.img" 0644
[ "$(sha256sum "$REF/signed.zip" | cut -d' ' -f1)" = "$SIGNED_SHA" ] || die "the verified target-files changed"
put_file "$REF/signed.zip" "$OUT/signed-target_files.zip" 0600
printf 'unsigned-target_files %s\notatools %s\n' "$UNSIGNED_SHA" "$have" > "$OUT/INPUTS"
(cd "$OUT" && sha256sum lordos-android-*.img > SHA256SUMS && cat SHA256SUMS)
echo "signed images in $OUT"
