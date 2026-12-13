#!/bin/sh
# run-sandboxed.sh — builds the Store's commercial list (build-list.py) in two bubblewrap sandboxes, so the vendors'
# APKs (untrusted zip, resources, PNG/WebP and vector images decoded with PIL and rsvg-convert) are never opened on the
# machine's own filesystem view, next to the release key (security review L6, 2026-12-13; design §2.2):
#
#   1. fetch (network): build-list.py --fetch-only runs each entry's rule and downloads its APK into a scratch
#      directory; nothing in an APK is read. It sees /usr, the TLS and DNS files of /etc, the tool read only and the
#      scratch directory; no $HOME, no other file of yours.
#   2. decode (no network: --unshare-net, only loopback): build-list.py --decode-only checks each APK against its fetch
#      record, runs the bridge's sandboxed lordos-bridge-fdroid --apk-verify, the pin rule, decodes the icon, and
#      writes the list. It sees /usr, /etc/fonts, the tool, the sources, the helper and the scratch directory read only,
#      and writes only the new output directory; no $HOME, no network, no user namespace inside.
#
# Never signs: sign.sh refuses to run under this tool or inside either sandbox. Sign the result afterwards, from a
# shell of your own:  tools/commercial/sign.sh <out>/commercial-amd64.json
#
#   tools/commercial/run-sandboxed.sh --out <new or empty dir> [--prev <last published list>] [--sequence N]
#       [--only id,id] [--date YYYY-MM-DD] [--jobs N] [--sources <sources.json>] [--scratch <empty dir>]
#       [--fetched <a fetch directory: skip step 1>]
#
# Needs bwrap (Debian: bubblewrap), python3 with PIL, rsvg-convert, curl and build/lordos-bridge-fdroid (make).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
out= prev= seq= only= date= jobs= sources=$here/sources.json scratch= fetched=
while [ $# -gt 0 ]; do
    case "$1" in
        --out) out=$2 ;;
        --prev) prev=$2 ;;
        --sequence) seq=$2 ;;
        --only) only=$2 ;;
        --date) date=$2 ;;
        --jobs) jobs=$2 ;;
        --sources) sources=$2 ;;
        --scratch) scratch=$2 ;;
        --fetched) fetched=$2 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
    shift 2
done
[ -n "$out" ] || { echo "usage: $0 --out <new or empty dir> [...]" >&2; exit 2; }
command -v bwrap >/dev/null || { echo "bwrap is needed (Debian: apt install bubblewrap)" >&2; exit 1; }
helper=$repo/build/lordos-bridge-fdroid
[ -x "$helper" ] || { echo "no $helper: run make build/lordos-bridge-fdroid first" >&2; exit 1; }
[ -r "$sources" ] || { echo "no sources at $sources" >&2; exit 1; }
[ -z "$prev" ] || [ -r "$prev" ] || { echo "no previous list at $prev" >&2; exit 1; }
mkdir -p "$out"
[ -z "$(ls -A "$out")" ] || { echo "$out must be a new or empty directory" >&2; exit 1; }
out=$(cd "$out" && pwd)
sources=$(cd "$(dirname "$sources")" && pwd)/$(basename "$sources")
[ -z "$prev" ] || prev=$(cd "$(dirname "$prev")" && pwd)/$(basename "$prev")

for p in "$here" "$out" "$sources" "$prev" "$helper" "$scratch" "$fetched"; do
    case "$p" in *[[:space:]]*) echo "paths with spaces aren't supported: $p" >&2; exit 2 ;; esac
done

opts=
[ -z "$only" ] || opts="$opts --only $only"
[ -z "$date" ] || opts="$opts --date $date"
[ -z "$jobs" ] || opts="$opts --jobs $jobs"

# what both sandboxes share: the system's programs and libraries read only, a private /tmp, /proc and /dev, an empty
# environment, a new session (no terminal injection), every namespace new
base="--unshare-all --die-with-parent --new-session --clearenv --setenv PATH /usr/bin:/bin --setenv LANG C.UTF-8
      --setenv HOME /nonexistent --ro-bind /usr /usr --symlink usr/bin /bin --symlink usr/lib /lib --symlink usr/sbin /sbin
      --proc /proc --dev /dev --tmpfs /tmp --ro-bind $here /src --ro-bind $sources /sources.json --chdir /"
[ -e /usr/lib64 ] && base="$base --symlink usr/lib64 /lib64"

cleanup=
if [ -z "$fetched" ]; then
    if [ -z "$scratch" ]; then
        scratch=$(mktemp -d "${TMPDIR:-/tmp}/lordos-commercial.XXXXXX")
        cleanup=$scratch
    fi
    mkdir -p "$scratch"
    [ -z "$(ls -A "$scratch")" ] || { echo "$scratch must be an empty directory" >&2; exit 1; }
    scratch=$(cd "$scratch" && pwd)
    trap '[ -z "$cleanup" ] || rm -rf "$cleanup"' EXIT INT TERM
    net=
    for f in /etc/resolv.conf /etc/hosts /etc/nsswitch.conf /etc/host.conf /etc/gai.conf /etc/ssl /etc/ca-certificates; do
        [ -e "$f" ] && net="$net --ro-bind $(readlink -f "$f") $f"
    done
    echo "== fetch (network; the APKs into $scratch)"
    rc=0
    # shellcheck disable=SC2086
    bwrap $base --share-net $net --setenv LORDOS_COMMERCIAL_FETCH 1 --bind "$scratch" /work \
        python3 -I -B /src/build-list.py --fetch-only --sources /sources.json --scratch /work $opts || rc=$?
    [ $rc -le 1 ] || { echo "the fetch phase failed ($rc)" >&2; exit $rc; }
    fetched=$scratch
fi
fetched=$(cd "$fetched" && pwd)
[ -r "$fetched/fetch.json" ] || { echo "no fetch.json in $fetched" >&2; exit 1; }

dopts=$opts
[ -z "$seq" ] || dopts="$dopts --sequence $seq"
pbind=
[ -z "$prev" ] || { pbind="--ro-bind $prev /prev.json"; dopts="$dopts --prev /prev.json"; }
fonts=
[ -e /etc/fonts ] && fonts="--ro-bind /etc/fonts /etc/fonts"
echo "== decode (no network, no \$HOME; writes only $out)"
rc=0
# shellcheck disable=SC2086
bwrap $base --unshare-user --disable-userns $fonts --setenv LORDOS_COMMERCIAL_DECODE 1 --ro-bind "$fetched" /in --ro-bind "$helper" /helper \
    $pbind --bind "$out" /out \
    python3 -I -B /src/build-list.py --decode-only --sources /sources.json --fetched /in --helper /helper \
        --out /out/commercial-amd64.json $dopts || rc=$?
if { [ $rc -ne 0 ] && [ $rc -ne 1 ] && [ $rc -ne 3 ]; } || [ ! -s "$out/commercial-amd64.json" ]; then
    echo "the decode phase failed ($rc)" >&2
    exit $(( rc ? rc : 1 ))
fi
echo "built $out/commercial-amd64.json (unsigned). Review it and its .report.json, then sign it from a shell of your own:"
echo "  tools/commercial/sign.sh $out/commercial-amd64.json"
exit $rc
