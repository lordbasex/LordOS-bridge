#!/bin/sh
# build.sh — builds lordos-android-image_<version>_amd64.deb (packaging/README.md): the two Android images that
# lord-droid runs, at /var/lib/lordos/android/images/{system,vendor}.img. Data only: no maintainer scripts.
#
#   packaging/lordos-android-image/build.sh <sign.sh's output folder> <output folder>                 the release package
#   packaging/lordos-android-image/build.sh --test-keys [--version 17.0~b25b] <image folder> <output folder>   a test one
#   (both take --version V and --commit REV)
#
# <image folder> is what build-host.sh collect (TEST builds) or sign.sh (releases) leaves in dist/: the two images,
# lordos-android-system.img and lordos-android-vendor.img (or lordos-android-TEST-*.img), and SHA256SUMS listing both.
# Each image is checked against SHA256SUMS before it is packed, and again after it is unpacked from the built .deb.
#
# Version: read from the image unless --version gives it: <android>.0 with ~b<build> for a test build and +b<build> for a
# release (ro.build.version.release and ro.lordos.image.build; images before b26 have no build number and need
# --version). "~" sorts before the plain version and "+" after it, so 17.0~b25b << 17.0+b26 << 17.0+b27 << 18~: every
# release replaces every test build, and a test build never replaces a release. A --version that names another Android
# or another build than the image, or a test version for a release, is refused.
# Without --test-keys the image must be a release: ro.build.tags=release-keys (sign.sh) and a user build. An image signed
# with the AOSP test keys is packed only with --test-keys, and the package's changelog says so.
#
# Reproducible: SOURCE_DATE_EPOCH is the commit's time (HEAD by default), every file gets the same owner, mode and time,
# and xz runs with a fixed preset and more than one thread (liblzma's block size then depends only on the preset), so
# the same images and commit give the same .deb. The package engine keeps a .deb's size in 32 bits, so a .deb of
# 4 GiB or more is refused. Lintian runs if it is installed. Needs dpkg-dev, e2fsprogs (debugfs), coreutils and git.
# The images are large (about 2.7 GB): the staging folder is made under $TMPDIR, which must not be a small tmpfs.
set -eu
umask 022

VERSION=
TESTKEYS=0
REV=HEAD
while [ $# -gt 2 ]; do
    case "$1" in
        --version) VERSION=$2; shift 2 ;;
        --test-keys) TESTKEYS=1; shift ;;
        --commit) REV=$2; shift 2 ;;
        *) break ;;
    esac
done
[ $# -eq 2 ] || { echo "usage: build.sh [--test-keys] [--version 17.0+b26] [--commit REV] <image folder> <output folder>" >&2; exit 2; }
IN=$1
OUT=$2
die() { echo "build.sh: $*" >&2; exit 1; }
version_ok() { printf %s "$1" | grep -Eq '^[1-9][0-9]*\.[0-9]+([~+]b[0-9]+[a-z]?)?$'; }
[ -z "$VERSION" ] || version_ok "$VERSION" || die "--version: like 17.0~b25b, 17.0 or 17.0+b26"

PKG=lordos-android-image
ARCH=amd64
DIR=$(cd "$(dirname "$0")" && pwd)
REPO=$(git -C "$DIR" rev-parse --show-toplevel)
COMMIT=$(git -C "$REPO" rev-parse --verify "$REV^{commit}") || die "no such commit: $REV"
[ -d "$IN" ] || die "no such folder: $IN"
[ -d "$OUT" ] || die "no such folder: $OUT"
IN=$(cd "$IN" && pwd)
OUT=$(cd "$OUT" && pwd)
command -v debugfs >/dev/null 2>&1 || PATH=$PATH:/sbin:/usr/sbin
command -v debugfs >/dev/null 2>&1 || die "needs debugfs (e2fsprogs)"

SOURCE_DATE_EPOCH=$(git -C "$REPO" log -1 --format=%ct "$COMMIT")
export SOURCE_DATE_EPOCH
LC_ALL=C.UTF-8
TZ=UTC
export LC_ALL TZ

T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
chmod 755 "$T"
git -C "$REPO" show "$COMMIT:packaging/$PKG/control.in" > "$T/control.in"
git -C "$REPO" show "$COMMIT:packaging/$PKG/copyright" > "$T/copyright"

# the two images, by their dist/ names, each listed once in SHA256SUMS
[ -f "$IN/SHA256SUMS" ] || die "no SHA256SUMS in $IN"
for s in system vendor; do
    n=
    for c in "lordos-android-$s.img" "lordos-android-TEST-$s.img"; do
        [ -f "$IN/$c" ] || continue
        [ -z "$n" ] || die "both lordos-android-$s.img and lordos-android-TEST-$s.img in $IN"
        n=$c
    done
    [ -n "$n" ] || die "no lordos-android-$s.img in $IN"
    [ ! -L "$IN/$n" ] || die "$n is a link"
    sum=$(awk -v f="$n" '$2 == f || $2 == "*" f { print $1 }' "$IN/SHA256SUMS")
    [ "$(printf '%s\n' "$sum" | grep -c .)" = 1 ] || die "$n: not listed exactly once in SHA256SUMS"
    printf %s "$sum" | grep -Eq '^[0-9a-f]{64}$' || die "$n: bad SHA256SUMS line"
    eval "NAME_$s=\$n SUM_$s=\$sum"
done

# what the system image says it is
PROP=$(debugfs -R "cat /system/build.prop" "$IN/$NAME_system" 2>/dev/null) || die "$NAME_system: no /system/build.prop"
REL=$(printf '%s\n' "$PROP" | sed -n 's/^ro\.build\.version\.release=//p' | head -1)
TAGS=$(printf '%s\n' "$PROP" | sed -n 's/^ro\.build\.tags=//p' | head -1)
BID=$(printf '%s\n' "$PROP" | sed -n 's/^ro\.build\.id=//p' | head -1)
BTYPE=$(printf '%s\n' "$PROP" | sed -n 's/^ro\.build\.type=//p' | head -1)
IB=$(debugfs -R "cat /system/product/etc/build.prop" "$IN/$NAME_system" 2>/dev/null | sed -n 's/^ro\.lordos\.image\.build=//p' | head -1)
case "$TAGS" in
    release-keys) [ "$TESTKEYS" = 0 ] || die "--test-keys, but the images say ro.build.tags=$TAGS"
        [ "$BTYPE" = user ] || die "a release is a user build, this one is '$BTYPE'"
        SEP=+ ;;
    test-keys) [ "$TESTKEYS" = 1 ] || die "the images are signed with the test keys: pass --test-keys for a test package"
        SEP='~' ;;
    *) die "ro.build.tags='$TAGS': neither sign.sh's release-keys nor test-keys" ;;
esac
if [ -z "$VERSION" ]; then
    [ -n "$IB" ] || die "the image has no build number (ro.lordos.image.build): pass --version"
    VERSION=$REL.0${SEP}b$IB
    version_ok "$VERSION" || die "no version from Android '$REL', build '$IB'"
fi
MAJOR=${VERSION%%.*}
[ "$REL" = "$MAJOR" ] || die "the system image is Android '$REL', the version says $MAJOR"
case "$VERSION" in
    *~b*) [ "$TESTKEYS" = 1 ] || die "$VERSION is a test build's version: a release is $REL.0+b${IB:-N}" ;;
    *) [ "$TESTKEYS" = 0 ] || die "$VERSION would replace a release: a test build is $REL.0~b${IB:-N}" ;;
esac
case "$VERSION" in
    *[~+]b*) [ -z "$IB" ] || [ "${VERSION##*[~+]b}" = "$IB" ] || die "the image is build $IB, the version says ${VERSION##*[~+]b}" ;;
esac

# the tree: root's, 0755 folders and 0644 files; the images are copied while hashing and compared with SHA256SUMS
R=$T/root
IMG=$R/var/lib/lordos/android/images
DOC=$R/usr/share/doc/$PKG
mkdir -p "$R/DEBIAN" "$IMG" "$DOC"
for s in system vendor; do
    eval "n=\$NAME_$s sum=\$SUM_$s"
    got=$(tee "$IMG/$s.img" < "$IN/$n" | sha256sum | cut -d' ' -f1)
    [ "$got" = "$sum" ] || die "$n: SHA-256 $got, SHA256SUMS says $sum"
    chmod 644 "$IMG/$s.img"
done
install -m 644 "$T/copyright" "$DOC/copyright"
{
    printf '%s (%s) trixie; urgency=medium\n\n' "$PKG" "$VERSION"
    printf '  * Android %s images, %s.\n' "$MAJOR" "$( [ "$TESTKEYS" = 1 ] && echo "a TEST build: AOSP test keys" || echo "signed with LordOS's keys")"
    printf '  * Build %s, %s, %s.\n' "${BID:-unknown}" "${BTYPE:-unknown}" "${TAGS:-unknown}"
    printf '  * system.img SHA-256:\n    %s\n' "$SUM_system"
    printf '  * vendor.img SHA-256:\n    %s\n' "$SUM_vendor"
    printf '  * Packed by LordBridge commit %s.\n\n' "$(printf %s "$COMMIT" | cut -c1-12)"
    printf ' -- LordOS <lord.basex@gmail.com>  %s\n' "$(date -u -R -d "@$SOURCE_DATE_EPOCH")"
} | gzip -9n > "$DOC/changelog.gz"
chmod 644 "$DOC/changelog.gz"

# Installed-Size as dpkg-gencontrol counts it: each file's KiB rounded up, plus one for each folder
ISZ=$(cd "$R" && find usr var -type f -printf '%s\n' | awk '{ k += int(($1 + 1023) / 1024) } END { print k }')
ISZ=$((ISZ + $(cd "$R" && find usr var -type d | wc -l)))
grep -v '^#' "$T/control.in" | sed -e "s|@VERSION@|$VERSION|" -e "s|@ARCH@|$ARCH|" -e "s|@INSTALLED_SIZE@|$ISZ|" \
    -e "s|@MAJOR@|$MAJOR|g" > "$R/DEBIAN/control"
grep '@[A-Z_]*@' "$R/DEBIAN/control" && die "control.in: a placeholder left"
(cd "$R" && find usr var -type f | sort | xargs md5sum) > "$R/DEBIAN/md5sums"
chmod 644 "$R/DEBIAN/control" "$R/DEBIAN/md5sums"
find "$R" -type d -exec chmod 755 {} +
find "$R" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +

DEB=$OUT/${PKG}_${VERSION}_$ARCH.deb
nice dpkg-deb --root-owner-group -Zxz -z9 --threads-max=4 --build "$R" "$DEB" >/dev/null

# the .deb as LordOS takes it: under 4 GiB, root's files only, no maintainer scripts, the images as they were listed
SZ=$(stat -c %s "$DEB")
[ "$SZ" -lt 4294967296 ] || { rm -f "$DEB"; die "the .deb is $SZ bytes: the package engine takes less than 4 GiB"; }
dpkg-deb -c "$DEB" > "$T/list"
for s in system vendor; do
    grep -Eq "^-rw-r--r-- root/root .* \./var/lib/lordos/android/images/$s\.img\$" "$T/list" || die "$s.img: not -rw-r--r-- root/root"
done
! grep -v ' root/root ' "$T/list" | grep -q . || die "a file not owned by root/root"
[ "$(dpkg-deb --ctrl-tarfile "$DEB" | tar -t | sort | tr '\n' ' ')" = "./ ./control ./md5sums " ] || die "maintainer scripts in the package"
for s in system vendor; do
    eval "sum=\$SUM_$s"
    got=$(dpkg-deb --fsys-tarfile "$DEB" | tar -xO "./var/lib/lordos/android/images/$s.img" | sha256sum | cut -d' ' -f1)
    [ "$got" = "$sum" ] || die "$s.img in the .deb: SHA-256 $got, SHA256SUMS says $sum"
done
if command -v lintian >/dev/null 2>&1; then lintian --fail-on error,warning "$DEB" >&2; fi
echo "$DEB"
