#!/bin/sh
# build.sh — builds lordos-bridge-android_<version>_<arch>.deb (packaging/README.md): lord-droid and lord-droid-wm at
# /usr/lib/lordos/bin/, the two paths LordOS runs them from, for the machine's own architecture.
#
#   packaging/lordos-bridge-android/build.sh [--suffix +wsNNN] [--lordos-min VERSION] [--commit REV]
#                                            [--debug-dir DIR] <output folder>
#
# Reproducible: the sources are `git archive <REV>` (HEAD by default; never the working tree), SOURCE_DATE_EPOCH is
# that commit's time, the compiler maps the build folder to "." and every file gets the same owner, mode and time, so
# the same commit gives the same .deb byte for byte. Flags come from dpkg-buildflags (hardening=+all). The binaries are
# stripped; their debug info goes to <debug-dir>/<name>.debug (default <output>/lordos-bridge-android_<version>_<arch>.debug),
# linked back with .gnu_debuglink. Lintian runs if it is installed.
#
# Version: LB_VERSION of src/main.c, plus --suffix for test builds (0.0.2+ws233). --lordos-min sets the lower bound
# of Depends: lordos (see control.in; default 0.8.10.3: a test build against an earlier LordOS test build passes its
# own, e.g. --lordos-min 0.8.10.2+ws262). Needs make, a C compiler, dpkg-dev (dpkg-buildflags, dpkg-shlibdeps), binutils.
set -eu
umask 022

SUFFIX=
LORDOS_MIN=0.8.10.3
REV=HEAD
DEBUG_DIR=
while [ $# -gt 1 ]; do
    case "$1" in
        --suffix) SUFFIX=$2; shift 2 ;;
        --lordos-min) LORDOS_MIN=$2; shift 2 ;;
        --commit) REV=$2; shift 2 ;;
        --debug-dir) DEBUG_DIR=$2; shift 2 ;;
        *) break ;;
    esac
done
[ $# -eq 1 ] || { echo "usage: build.sh [--suffix +wsNNN] [--lordos-min VERSION] [--commit REV] [--debug-dir DIR] <output folder>" >&2; exit 2; }
OUT=$1
die() { echo "build.sh: $*" >&2; exit 1; }
case "$SUFFIX" in ''|+ws[0-9]*) ;; *) die "--suffix must look like +wsNNN" ;; esac
case "$SUFFIX" in *[!+a-z0-9]*) die "--suffix: only +, a-z and 0-9" ;; esac
printf %s "$LORDOS_MIN" | grep -Eq '^[0-9][0-9A-Za-z.+~-]*$' || die "--lordos-min: not a Debian version"

REPO=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
COMMIT=$(git -C "$REPO" rev-parse --verify "$REV^{commit}") || die "no such commit: $REV"
[ -d "$OUT" ] || die "no such folder: $OUT"
OUT=$(cd "$OUT" && pwd)

PKG=lordos-bridge-android
ARCH=$(dpkg --print-architecture)
SOURCE_DATE_EPOCH=$(git -C "$REPO" log -1 --format=%ct "$COMMIT")
export SOURCE_DATE_EPOCH
LC_ALL=C.UTF-8
TZ=UTC
export LC_ALL TZ

T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
chmod 755 "$T"
mkdir "$T/src"
git -C "$REPO" archive --format=tar "$COMMIT" | tar -x -C "$T/src"

BASE=$(sed -n 's/^#define LB_VERSION "\([^"]*\)"$/\1/p' "$T/src/src/main.c")
[ -n "$BASE" ] || die "no LB_VERSION in src/main.c"
V=$BASE$SUFFIX
DEB=$OUT/${PKG}_${V}_$ARCH.deb
[ -n "$DEBUG_DIR" ] || DEBUG_DIR=$OUT/${PKG}_${V}_$ARCH.debug
mkdir -p "$DEBUG_DIR"
DEBUG_DIR=$(cd "$DEBUG_DIR" && pwd)

# the two programs, with Debian's hardening flags (run from the source folder: -ffile-prefix-map maps it to ".")
cd "$T/src"
export DEB_BUILD_MAINT_OPTIONS=hardening=+all
CF="$(dpkg-buildflags --get CPPFLAGS) $(dpkg-buildflags --get CFLAGS) $(dpkg-buildflags --get LDFLAGS)"
case "$CF" in *-ffile-prefix-map=*) ;; *) CF="$CF -ffile-prefix-map=$T/src=." ;; esac
make -s CFLAGS="$CF" build/lord-droid build/lord-droid-wm >/dev/null

# the tree: root's, 0755 programs and 0644 documents
R=$T/root
BIN=$R/usr/lib/lordos/bin
DOC=$R/usr/share/doc/$PKG
mkdir -p "$R/DEBIAN" "$BIN" "$DOC"
for p in lord-droid lord-droid-wm; do
    install -m 755 "build/$p" "$BIN/$p"
    objcopy --only-keep-debug --compress-debug-sections "$BIN/$p" "$DEBUG_DIR/$p.debug"
    chmod 644 "$DEBUG_DIR/$p.debug"
    strip --remove-section=.comment --remove-section=.note --strip-unneeded "$BIN/$p"
    (cd "$DEBUG_DIR" && objcopy --add-gnu-debuglink="$p.debug" "$BIN/$p")
done
install -m 644 packaging/$PKG/copyright "$DOC/copyright"
{
    printf '%s (%s) trixie; urgency=medium\n\n' "$PKG" "$V"
    printf '  * Built from LordBridge commit %s.\n\n' "$(printf %s "$COMMIT" | cut -c1-12)"
    printf ' -- LordOS <lord.basex@gmail.com>  %s\n' "$(date -u -R -d "@$SOURCE_DATE_EPOCH")"
} | gzip -9n > "$DOC/changelog.gz"
chmod 644 "$DOC/changelog.gz"

# Depends: libc from the binaries' own symbols, then control.in's fixed list
mkdir -p "$T/shl/debian"
printf 'Source: %s\n\nPackage: %s\nArchitecture: any\n' "$PKG" "$PKG" > "$T/shl/debian/control"
SHLIBS=$(cd "$T/shl" && dpkg-shlibdeps -O "$BIN/lord-droid" "$BIN/lord-droid-wm" 2>/dev/null | sed -n 's/^shlibs:Depends=//p')
[ -n "$SHLIBS" ] || die "dpkg-shlibdeps found no libraries"
# Installed-Size as dpkg-gencontrol counts it: each file's KiB rounded up, plus one for each folder
ISZ=$(cd "$R" && find usr -type f -printf '%s\n' | awk '{ k += int(($1 + 1023) / 1024) } END { print k }')
ISZ=$((ISZ + $(cd "$R" && find usr -type d | wc -l)))
grep -v '^#' "packaging/$PKG/control.in" | sed -e "s|@VERSION@|$V|" -e "s|@ARCH@|$ARCH|" -e "s|@INSTALLED_SIZE@|$ISZ|" \
    -e "s|@SHLIBS@|$SHLIBS|" -e "s|@LORDOS_MIN@|$LORDOS_MIN|" > "$R/DEBIAN/control"
grep '@[A-Z_]*@' "$R/DEBIAN/control" && die "control.in: a placeholder left"
(cd "$R" && find usr -type f | sort | xargs md5sum) > "$R/DEBIAN/md5sums"
chmod 644 "$R/DEBIAN/control" "$R/DEBIAN/md5sums"
find "$R" -type d -exec chmod 755 {} +
find "$R" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +

dpkg-deb --root-owner-group -Zxz -z9 --threads-max=1 --build "$R" "$DEB" >/dev/null

# what LordOS checks before it runs them: root's regular files, nobody else may write, executable
dpkg-deb -c "$DEB" > "$T/list"
for p in lord-droid lord-droid-wm; do
    grep -Eq "^-rwxr-xr-x root/root .* \./usr/lib/lordos/bin/$p\$" "$T/list" || die "$p: not -rwxr-xr-x root/root"
done
! grep -v ' root/root ' "$T/list" | grep -q . || die "a file not owned by root/root"
[ "$(dpkg-deb --ctrl-tarfile "$DEB" | tar -t | sort | tr '\n' ' ')" = "./ ./control ./md5sums " ] || die "maintainer scripts in the package"
if command -v lintian >/dev/null 2>&1; then lintian --fail-on error,warning "$DEB" >&2; fi
echo "$DEB"
